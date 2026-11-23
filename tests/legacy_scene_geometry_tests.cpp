#include <Windows.h>
#include <mmsystem.h>
#include MMS_MMD_REFERENCE_HEADER
#include "legacy_scene_memory.hpp"
#include "mikumikustudio/owned_text.hpp"
#include "mikumikustudio/pmx21_morph.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace mikumikustudio;
namespace {
void Check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
owned_text::Buffer Text(const wchar_t* value) {
    const auto bytes = (std::wcslen(value) + 1) * sizeof(wchar_t);
    owned_text::Buffer result(owned_text::AllocateBytes(bytes));
    std::memcpy(result.get(), value, bytes); return result;
}
void CheckRange(const plugins::LegacySceneMemory& snapshot, const void* data, size_t bytes) {
    const auto& info = snapshot.Descriptor();
    const auto* ranges = reinterpret_cast<const MmsLegacyMemoryRangeV1*>(info.ranges);
    for (uint32_t i = 0; i < info.rangeCount; ++i)
        if (ranges[i].address == reinterpret_cast<uint64_t>(data) && ranges[i].byteSize == bytes) return;
    throw std::runtime_error("published geometry/text allocation is missing its exact readable range");
}

void CheckMorphOwnership() {
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::MorphRecord morphs[11]{};
    mdl::MorphKey keys[11]{};
    mdl::PmdVertexMorphEntry vertices[1]{{7, {1, 2, 3}}};
    mdl::PmxBoneMorphEntry bones[1]{{2, {4, 5, 6}, {0, 0, 0, 1}}};
    mdl::PmxGroupMorphEntry groups[1]{{1, .6f}};
    mdl::PmxUvMorphEntry uv[5][1]{};
    mdl::PmxMaterialMorphEntry materials[1]{};
    pmx21::Impulse impulses[1]{};
    mdl::BoneMorphOffsetRecord boneBackup[1]{};
    mdl::MaterialMorphPool pools[3][1]{};
    mdl::ModelMaterialRecord material[1]{};
    auto name = Text(L"完整表情名称不受旧名称字段宽度限制");
    for (unsigned i = 0; i < 11; ++i) {
        morphs[i].type = static_cast<unsigned char>(i);
        morphs[i].value = i / 10.f;
        morphs[i].jpText = name.get();
    }
    for (unsigned i : {0u, 9u}) { morphs[i].groupCount = 1; morphs[i].groupEntries = groups; }
    morphs[1].offsetCount = 1; morphs[1].vertexEntries = vertices;
    morphs[2].boneCount = 1; morphs[2].boneEntries = bones;
    for (unsigned i = 0; i < 5; ++i) {
        uv[i][0].vertexIndex = 7; uv[i][0].offset[3] = i + .25f;
        morphs[i + 3].uvCounts[i] = 1; morphs[i + 3].uvEntries[i] = uv[i];
        model->uvMorphCounts.byFamily[i] = 1; model->uvMorphTables.byFamily[i] = uv[i];
    }
    materials[0].materialIndex = -1; materials[0].operation = 1;
    materials[0].channels.textureTint[2] = .8f;
    morphs[8].materialCount = 1; morphs[8].materialEntries = materials;
    impulses[0].rigid = 3; impulses[0].local = 1; impulses[0].torque[2] = 2.5f;
    morphs[10].offsetCount = 1;
    morphs[10].impulse2Entries = reinterpret_cast<unsigned char*>(impulses);
    model->morphCount = 11; model->morphs = morphs; model->morphKeys = keys;
    model->morph0Count = 1; model->morph0Table = vertices;
    model->boneMorphCount = 1; model->boneMorphTable = boneBackup;
    model->materialCount = 1; model->materials = material;
    model->materialMorphPools = {pools[0], pools[1], pools[2]};
    pools[0][0].channels.diffuse[0] = .4f;
    pools[1][0].channels.edgeSize = .2f;
    pools[2][0].channels.toonTint[3] = .7f;
    state->modelSlots[0] = model.get();
    plugins::LegacyMemoryCapacities caps; caps.models[0].morphs = 11;
    plugins::LegacySceneMemory snapshot(*state, caps, 1, 1, true);
    const auto* view = reinterpret_cast<const mmp::MMDModelData*>(snapshot.Root().modelSlots[0]);
    const auto* records = static_cast<const mdl::MorphRecord*>(view->morph_data);
    Check(records && records != morphs && view->morph_count == 11, "reference morph array");
    CheckRange(snapshot, records, sizeof(morphs));
    Check(records[0].groupEntries != groups && records[9].groupEntries[0].weight == .6f,
          "group and PMX 2.1 flip ownership");
    Check(records[1].vertexEntries != vertices && records[1].vertexEntries[0].offset[1] == 2,
          "vertex morph ownership");
    Check(records[2].boneEntries != bones && records[2].boneEntries[0].translation[2] == 6,
          "bone morph ownership");
    for (unsigned i = 0; i < 5; ++i) {
        Check(records[i + 3].uvEntries[i] != uv[i] && records[i + 3].uvEntries[i][0].offset[3] == i + .25f,
              "all five UV morph families");
        CheckRange(snapshot, records[i + 3].uvEntries[i], sizeof(uv[i]));
    }
    Check(records[8].materialEntries != materials && records[8].materialEntries[0].materialIndex == -1 &&
          records[8].materialEntries[0].channels.textureTint[2] == .8f, "all-material morph ownership");
    Check(!records[10].vertexEntries && records[10].impulse2Entries != reinterpret_cast<unsigned char*>(impulses) &&
          reinterpret_cast<const pmx21::Impulse*>(records[10].impulse2Entries)[0].torque[2] == 2.5f,
          "impulse count must not create a vertex table");
    Check(view->morph_material_count == 1 && view->morph_vertex_count == 1 && view->morph_bone_count == 1,
          "reference backup and material pool extents");
    CheckRange(snapshot, view->material_morph_orig, sizeof(pools[0]));
    CheckRange(snapshot, view->morph_vertex_backup, sizeof(vertices));
    name.reset(); model.reset(); state.reset();
    std::memset(morphs, 0, sizeof(morphs)); std::memset(materials, 0, sizeof(materials));
    Check(records[8].materialEntries[0].channels.textureTint[2] == .8f &&
          std::wcscmp(records[8].jpText, L"完整表情名称不受旧名称字段宽度限制") == 0,
          "morph definitions survive source retirement");

    auto invalidState = std::make_unique<MMDAppState>();
    auto invalid = std::make_unique<mdl::ModelRecord>();
    invalidState->modelSlots[0] = invalid.get(); invalid->morphCount = 1;
    invalid->morphs = morphs; invalid->morphKeys = keys;
    for (int badCount : {-1, 1}) {
        morphs[0].groupCount = badCount;
        bool rejected = false;
        try { plugins::LegacySceneMemory bad(*invalidState, caps, 1, 1, true); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected, "negative count or absent morph table accepted");
    }
}
}

#include "legacy_accessory_memory_checks.inc"
#include "legacy_scene_view_checks.inc"

int main() {
    try {
        CheckMorphOwnership();
        CheckAccessoryOwnership();
        CheckStableSceneView();
        auto app = std::make_unique<MMDAppState>();
        auto pmd = std::make_unique<mdl::ModelRecord>();
        auto pmx = std::make_unique<mdl::ModelRecord>();
        mdl::PmdVertex pmdVertices[3]{};
        mdl::PmxVertex pmxVertices[3]{};
        std::uint16_t pmdIndices[3]{2, 1, 0};
        std::uint32_t pmxIndices[3]{1, 2, 0};
        mdl::ModelMaterialRecord pmdMaterials[1]{}, pmxMaterials[2]{};
        mdl::BoneRecord bones[1]{};
        mdl::BoneKey keys[1]{};
        mdl::IkChain chains[1]{};
        std::uint16_t links[1]{0};
        std::uint32_t cursors[1]{0};
        unsigned char active[1]{1};
        auto modelName = Text(L"模型的完整名称");
        auto boneName = Text(L"超过 Shift-JIS 短名称长度的完整骨骼名称");
        pmdMaterials[0].diffuse[0] = .25f; pmdMaterials[0].diffuseMirror[0] = .5f;
        pmdMaterials[0].specular[1] = .7f; pmdMaterials[0].ambient[2] = .9f;
        pmdMaterials[0].specularPower = 12; pmdMaterials[0].doubleSided = 1;
        pmdMaterials[0].faceVertexCount = 3;
        pmdMaterials[0].sphereMode = 2; pmdMaterials[0].edgeColor[3] = .8f;
        std::wcscpy(pmdMaterials[0].texturePath, L"纹理.png");
        std::wcscpy(pmdMaterials[0].spherePath, L"反射.spa");
        std::wcscpy(pmdMaterials[0].toonPath, L"toon01.bmp");
        pmxMaterials[0].faceVertexCount = 3;
        pmxMaterials[0].flags = mmp::MMDMaterialData::kFlagDoubleSided;
        pmxMaterials[1].doubleSided = 1;
        pmxMaterials[1].flags = mmp::MMDMaterialData::kFlagDoubleSided | mmp::MMDMaterialData::kFlagEdge;
        pmdVertices[2].position[0] = 3.25f;
        pmxVertices[1].position[2] = -7.5f;
        pmxVertices[1].additionalUvByComponent[2][1] = .6f;
        for (auto* model : {pmd.get(), pmx.get()}) {
            model->vertexCount = 3; model->indexCount = 3;
        }
        pmd->materialCount = 1; pmd->materials = pmdMaterials;
        pmx->materialCount = 2; pmx->materials = pmxMaterials;
        pmx->physicsMode = 2;
        pmd->rawVertices = pmdVertices; pmd->indices = pmdIndices;
        pmx->pmxVertices = pmxVertices; pmx->indices = pmxIndices;
        // A narrow GPU index format must NOT truncate the PMX CPU array.
        pmx->pmxVertexIndexSize = 1; pmx->pmxAdditionalUvCount = 2;
        pmx->pmxBoneIndexSize = 4; pmx->pmxMaterialIndexSize = 1; pmx->pmxMorphIndexSize = 2;
        pmx->pmxTextBuffers[0] = modelName.get();
        pmx->boneCount = 1; pmx->boneTable = bones; pmx->boneKeys = keys;
        bones[0].jpText = boneName.get();
        pmx->ikChainCount = 1; pmx->ikChains = chains;
        chains[0].linkCount = 1; chains[0].links = links; chains[0].iterations = 40;
        pmx->boneKeyCursors = cursors; pmx->boneTrackActive = active;
        app->modelSlots[0] = pmd.get(); app->modelSlots[1] = pmx.get();
        plugins::LegacyMemoryCapacities caps; caps.models[1].bones = 1;
        plugins::LegacySceneMemory motionOnly(*app, caps, 3, 4);
        const auto* motionModel = reinterpret_cast<const mmp::MMDModelData*>(motionOnly.Root().modelSlots[1]);
        Check(!motionModel->pmx_vertex_records && !motionModel->index_array && !motionModel->materials,
              "ordinary motion capture must not copy mesh allocations");
        plugins::LegacySceneMemory snapshot(*app, caps, 3, 4, true);
        const auto* a = reinterpret_cast<const mmp::MMDModelData*>(snapshot.Root().modelSlots[0]);
        const auto* b = reinterpret_cast<const mmp::MMDModelData*>(snapshot.Root().modelSlots[1]);
        Check(a->vertex_count == 3 && a->index_count == 3 && a->material_count == 1, "PMD geometry counts");
        Check(a->index_array[0] == 2 && a->index_array[1] == 1 && a->index_array[2] == 0,
              "PMD uint16 source must expand to reference uint32 indices");
        Check(b->index_array[0] == 1 && b->index_array[1] == 2 && b->index_array[2] == 0,
              "PMX CPU width must not follow narrow GPU width");
        Check(b->bone_index_size == 4 && b->material_index_size == 1 && b->morph_index_size == 2,
              "PMX header fields require semantic relocation");
        Check(b->extra_uv_count == 2 && b->vertex_index_size == 1, "PMX vertex format");
        Check(std::wcscmp(b->pmx_name_jp_utf16, L"模型的完整名称") == 0 && b->pmx_name_jp_utf16 != modelName.get(), "owned model UTF-16");
        Check(std::wcscmp(b->bone_current_data[0].name_utf16, boneName.get()) == 0 &&
              b->bone_current_data[0].name_utf16 != boneName.get(), "owned full bone UTF-16");
        Check(a->materials != reinterpret_cast<const mmp::MMDMaterialData*>(pmdMaterials), "material isolation");
        const auto& material = a->materials[0];
        Check(material.material.Diffuse.r == .25f && material.material.Ambient.r == .5f &&
              material.material.Specular.g == .7f && material.material.Emissive.b == .9f &&
              material.material.Power == 12, "reference D3DMATERIAL9 channels");
        Check(material.edge_enabled == 1 && material.material_flag == 0 && material.sphere_mode == 2 &&
              material.face_index_count == 3 && std::wcscmp(material.texture_path, L"纹理.png") == 0,
              "reference material paths and flags");
        Check(b->material_count == 2 && b->materials[0].edge_enabled == 0 && b->materials[0].material_flag == 0x01 &&
              b->materials[1].edge_enabled == 1 && b->materials[1].material_flag == 0x11,
              "PMX double-sided materials retain independent edge flags");
        const auto* copiedChains = static_cast<const mdl::IkChain*>(b->ik_chains);
        Check(copiedChains != chains && copiedChains[0].links != links && copiedChains[0].links[0] == 0 &&
              copiedChains[0].iterations == 40, "IK chain nested ownership");
        Check(b->bone_kf_valid[0] == 1 && b->bone_kf_node_indices[0] == 0, "playback cursors");
        CheckRange(snapshot, a->index_array, 3 * sizeof(std::uint32_t));
        CheckRange(snapshot, b->pmx_vertex_records, sizeof(pmxVertices));
        CheckRange(snapshot, a->materials, sizeof(pmdMaterials));
        CheckRange(snapshot, b->materials, sizeof(pmxMaterials));
        CheckRange(snapshot, b->pmx_name_jp_utf16, (std::wcslen(modelName.get()) + 1) * sizeof(wchar_t));
        // Free source owners and overwrite stack-backed geometry after capture.
        modelName.reset(); boneName.reset(); pmx.reset(); pmd.reset(); app.reset();
        pmdIndices[0] = 0; pmxVertices[1].position[2] = 0; pmdMaterials[0].diffuse[0] = 0;
        Check(a->index_array[0] == 2 && a->materials[0].material.Diffuse.r == .25f &&
              static_cast<const mdl::PmxVertex*>(b->pmx_vertex_records)[1].position[2] == -7.5f &&
              std::wcscmp(b->pmx_name_jp_utf16, L"模型的完整名称") == 0, "geometry survives source retirement");
        // Invalid indices and untracked strings must be rejected, not read past
        // allocations or presented as a silently empty compatibility field.
        auto invalidApp = std::make_unique<MMDAppState>();
        auto invalid = std::make_unique<mdl::ModelRecord>(); invalidApp->modelSlots[0] = invalid.get();
        invalid->vertexCount = 3; invalid->rawVertices = pmdVertices;
        invalid->indexCount = 3; invalid->indices = pmdIndices; pmdIndices[0] = 3;
        bool rejected = false;
        try { plugins::LegacySceneMemory bad(*invalidApp, {}, 1, 1, true); } catch (const std::runtime_error&) { rejected = true; }
        Check(rejected, "out-of-range mesh index accepted");
        pmdIndices[0] = 0; invalid->pmxTextBuffers[0] = reinterpret_cast<wchar_t*>(UINT_PTR{1}); rejected = false;
        try { plugins::LegacySceneMemory bad(*invalidApp, {}, 1, 1, true); } catch (const std::runtime_error&) { rejected = true; }
        Check(rejected, "untracked text pointer was dereferenced");
        std::cout << "PASS reference CPU geometry/material/text: PMD/PMX conversion, ownership, ranges and rejection\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n'; return 1;
    }
}
