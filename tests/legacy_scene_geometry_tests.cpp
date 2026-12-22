#include <Windows.h>
#include <mmsystem.h>
#include MMS_MMD_REFERENCE_HEADER
#include "legacy_scene_memory.hpp"
#include "legacy_model_marks_fixture.hpp"
#include "mikumikustudio/owned_text.hpp"
#include "mikumikustudio/pmx21_morph.hpp"
#include "mikumikustudio/global_key_layout.hpp"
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
    plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*state, 1}.Bind(caps), 1, 1, true);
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
        try { plugins::LegacySceneMemory bad(*invalidState, legacy_test::ModelMarks{*invalidState, 1}.Bind(caps), 1, 1, true); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected, "negative count or absent morph table accepted");
    }
}

void CheckGlobalKeyAndMaterialReadback() {
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::LightKey lights[4]{};
    lights[0].frame = 0; lights[0].previous = 0; lights[0].next = 1;
    lights[1].frame = 15; lights[1].previous = 0; lights[1].next = 2;
    lights[1].direction[0] = -0.25f; lights[1].direction[1] = -0.75f; lights[1].direction[2] = 0.5f;
    lights[1].color[0] = 0.9f; lights[1].color[1] = 0.6f; lights[1].color[2] = 0.3f;
    lights[1].selected = 1;
    lights[2].frame = 40; lights[2].previous = 1; lights[2].next = 0;
    lights[2].direction[0] = 0.1f; lights[2].color[2] = 0.8f;

    mdl::SelfShadowKey shadows[3]{};
    shadows[0].frame = 0; shadows[0].previous = 0; shadows[0].next = 1;
    shadows[1].frame = 20; shadows[1].previous = 0; shadows[1].next = 0;
    shadows[1].mode = 2;
    // Deliberately dirty the 3 reserved bytes; legacy snapshot must zero them
    // because old plugins read shadow_mode as a 32-bit int.
    shadows[1].reserved0[0] = 0xAA; shadows[1].reserved0[1] = 0xBB; shadows[1].reserved0[2] = 0xCC;
    shadows[1].distance = 0.0125f;
    shadows[1].selected = 1;

    mdl::GravityKey gravities[3]{};
    gravities[0].frame = 0; gravities[0].previous = 0; gravities[0].next = 1;
    gravities[1].frame = 30; gravities[1].previous = 0; gravities[1].next = 0;
    gravities[1].acceleration = 9.8f;
    gravities[1].direction[0] = 0.0f; gravities[1].direction[1] = -1.0f; gravities[1].direction[2] = 0.25f;
    gravities[1].noise = 12;
    gravities[1].noiseEnabled = 1;
    gravities[1].selected = 1;

    mdl::ModelMaterialRecord mats[1]{};
    std::wcscpy(mats[0].spherePath, L"spa\\metal.spa");
    std::wcscpy(mats[0].toonPath, L"toon\\custom03.bmp");
    mats[0].toonReference = 3;
    mats[0].edgeColor[0] = 0.1f; mats[0].edgeColor[1] = 0.2f;
    mats[0].edgeColor[2] = 0.3f; mats[0].edgeColor[3] = 0.75f;
    mats[0].edgeSize = 1.5f;
    mats[0].sphereMode = 2;
    mats[0].flags = mmp::MMDMaterialData::kFlagDoubleSided | mmp::MMDMaterialData::kFlagEdge;

    state->lightKeyTrack = lights;
    state->selfShadowKeyTrack = shadows;
    state->gravityKeyTrack = gravities;
    model->materialCount = 1;
    model->materials = mats;
    state->modelSlots[0] = model.get();

    plugins::LegacyMemoryCapacities caps{};
    caps.light = 4; caps.shadow = 3; caps.gravity = 3;
    plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*state, 1}.Bind(caps), 1, 1, true);
    const auto* mainView = reinterpret_cast<const mmp::MMDMainData*>(&snapshot.Root());
    const auto* modelView = reinterpret_cast<const mmp::MMDModelData*>(snapshot.Root().modelSlots[0]);

    const auto& lk = mainView->light_keyframe_list[1];
    Check(lk.frame == 15 && lk.prev_id == 0 && lk.next_id == 2 &&
          lk.dir_x == -0.25f && lk.dir_y == -0.75f && lk.dir_z == 0.5f &&
          lk.color_r == 0.9f && lk.color_g == 0.6f && lk.color_b == 0.3f && lk.selected == 1,
          "LightKeyFrameData full readback");
    CheckRange(snapshot, &mainView->light_keyframe_list[0], 3 * sizeof(mdl::LightKey));

    const auto& sk = mainView->shadow_keyframe_list[1];
    Check(sk.frame == 20 && sk.prev_id == 0 && sk.next_id == 0 &&
          sk.shadow_mode == 2 && sk.shadow_param == 0.0125f && sk.selected == 1,
          "ShadowKeyFrameData full readback with zeroed reserved0 pad");
    CheckRange(snapshot, &mainView->shadow_keyframe_list[0], 2 * sizeof(mdl::SelfShadowKey));

    const auto& gk = mainView->gravity_keyframe_list[1];
    Check(gk.frame == 30 && gk.prev_id == 0 && gk.next_id == 0 &&
          gk.gravity == 9.8f && gk.dir_x == 0.0f && gk.dir_y == -1.0f && gk.dir_z == 0.25f &&
          gk.noise_value == 12 && gk.noise_enable == 1 && gk.selected == 1,
          "GravityKeyFrameData full readback");
    static_assert(sizeof(mmp::MMDPhysicsKey) == sizeof(mdl::GravityKey));
    static_assert(offsetof(mmp::MMDPhysicsKey, frame) == offsetof(mdl::GravityKey, frame) &&
                  offsetof(mmp::MMDPhysicsKey, next) == offsetof(mdl::GravityKey, previous) &&
                  offsetof(mmp::MMDPhysicsKey, prev) == offsetof(mdl::GravityKey, next) &&
                  offsetof(mmp::MMDPhysicsKey, gravity_accel) == offsetof(mdl::GravityKey, acceleration) &&
                  offsetof(mmp::MMDPhysicsKey, gravity) == offsetof(mdl::GravityKey, direction) &&
                  offsetof(mmp::MMDPhysicsKey, gravity_noise) == offsetof(mdl::GravityKey, noise) &&
                  offsetof(mmp::MMDPhysicsKey, physics_enabled) == offsetof(mdl::GravityKey, noiseEnabled) &&
                  offsetof(mmp::MMDPhysicsKey, key_valid) == offsetof(mdl::GravityKey, selected));
    const auto* pkList = reinterpret_cast<const mmp::MMDPhysicsKey*>(mainView->gravity_keyframe_list);
    Check(pkList[0].frame == 0 && pkList[0].next == 0 && pkList[0].prev == 1 &&
          pkList[1].frame == 30 && pkList[1].next == 0 && pkList[1].prev == 0 &&
          pkList[1].gravity_accel == 9.8f &&
          pkList[1].gravity.x == 0.0f && pkList[1].gravity.y == -1.0f && pkList[1].gravity.z == 0.25f &&
          pkList[1].gravity_noise == 12 && pkList[1].physics_enabled == 1 && pkList[1].key_valid == 1,
          "MMDPhysicsKey full 8-field readback");
    CheckRange(snapshot, &mainView->gravity_keyframe_list[0], 2 * sizeof(mdl::GravityKey));

    const auto& mat = modelView->materials[0];
    Check(std::wcscmp(mat.sphere_path, L"spa\\metal.spa") == 0 &&
          std::wcscmp(mat.toon_path, L"toon\\custom03.bmp") == 0 &&
          mat.toon_index == 3 &&
          mat.edge_color[0] == 0.1f && mat.edge_color[1] == 0.2f &&
          mat.edge_color[2] == 0.3f && mat.edge_color[3] == 0.75f &&
          mat.edge_size == 1.5f && mat.sphere_mode == 2 &&
          mat.material_flag == (mmp::MMDMaterialData::kFlagDoubleSided | mmp::MMDMaterialData::kFlagEdge),
          "MMDMaterialData full readback");
    CheckRange(snapshot, modelView->materials, sizeof(mats));

    // Mutate and release host sources: isolated snapshot must remain unchanged.
    std::memset(lights, 0, sizeof(lights));
    std::memset(shadows, 0, sizeof(shadows));
    std::memset(gravities, 0, sizeof(gravities));
    std::memset(mats, 0, sizeof(mats));
    model.reset(); state.reset();
    Check(mainView->light_keyframe_list[1].color_r == 0.9f &&
          mainView->shadow_keyframe_list[1].shadow_mode == 2 &&
          mainView->gravity_keyframe_list[1].gravity == 9.8f &&
          std::wcscmp(modelView->materials[0].sphere_path, L"spa\\metal.spa") == 0 &&
          modelView->materials[0].sphere_mode == 2,
          "global keys and materials survive source retirement");
    std::cout << "PASS global key (Light/Shadow/Gravity) and MMDMaterialData runtime readback & isolation\n";
}

void CheckBoneAndModelMetadataReadback() {
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bones[2]{};
    mdl::PmxIkLinkRecord ikLinks[1]{{0, 1, {0, 0, 0}, {-1.0f, -0.5f, 0.0f}, {1.0f, 0.5f, 0.25f}}};
    mdl::IkChain ikChains[1]{};
    ikChains[0].targetBone = 1;
    mdl::BoneOrderEntry extParents[2]{
        {-1, 0, 0, -1, -1},
        {1, 10, 50, 2, 7},
    };
    unsigned char boneSel[2]{0, 1};
    unsigned char bonePhys[2]{0, 0};
    mdl::BoneKey boneKeys[2]{};

    auto jpBoneName = Text(L"右足ＩＫ");
    auto enBoneName = Text(L"RightLegIK");
    auto pmxNameJp = Text(L"测试模型");
    auto pmxNameEn = Text(L"TestModelEn");
    auto pmxCommentJp = Text(L"日文注释");
    auto pmxCommentEn = Text(L"EnglishComment");

    std::strcpy(bones[0].name, "root");
    std::strcpy(bones[0].nameEn, "RootEn");
    bones[0].parent = -1;
    bones[0].position[1] = 1.0f;

    std::strcpy(bones[1].name, "leg_ik");
    std::strcpy(bones[1].nameEn, "LegIK");
    bones[1].jpText = jpBoneName.get();
    bones[1].enText = enBoneName.get();
    bones[1].parent = 0;
    bones[1].matInit[0] = 1.25f; bones[1].matInit[15] = 1.0f;
    bones[1].matLocal[5] = 2.5f; bones[1].matLocal[15] = 1.0f;
    bones[1].matWorld[10] = 3.75f; bones[1].matWorld[15] = 1.0f;
    bones[1].matExtra[12] = 4.5f; bones[1].matExtra[15] = 1.0f;
    bones[1].position[0] = 1.5f; bones[1].position[1] = 2.5f; bones[1].position[2] = -3.5f;
    bones[1].rotQuat2[0] = 0.1f; bones[1].rotQuat2[3] = 0.99f;
    bones[1].physicsOffset[0] = 0.25f; bones[1].physicsOffset[1] = -0.5f; bones[1].physicsOffset[2] = 0.75f;
    bones[1].physicsQuat[1] = 0.2f; bones[1].physicsQuat[3] = 0.98f;
    bones[1].selState = 320;
    bones[1].selState2 = 240;
    bones[1].tailBone = 0;
    bones[1].type = mdl::BoneType::Ik;
    bones[1].flags = mdl::kBoneFlagVisible | mdl::kBoneFlagIk;
    bones[1].ikLinkCount = 1;
    bones[1].ikLinks = ikLinks;
    bones[1].slotIndex = 1;

    std::strcpy(model->name, "ModelJP");
    std::strcpy(model->nameEn, "ModelEN");
    model->pmxTextBuffers[0] = pmxNameJp.get();
    model->pmxTextBuffers[1] = pmxNameEn.get();
    model->pmxTextBuffers[2] = pmxCommentJp.get();
    model->pmxTextBuffers[3] = pmxCommentEn.get();
    model->localTransforms[0] = 0.5f; model->localTransforms[3] = 1.0f;
    model->poseHistory[2][4][1] = -7.25f;
    model->maxBoneLayer = 3;
    model->boneCount = 2;
    model->boneTable = bones;
    model->boneKeys = boneKeys;
    model->boneSelection = boneSel;
    model->bonePhysicsState = bonePhys;
    model->ikChainCount = 1;
    model->ikChains = ikChains;
    model->boneOrderCount = 2;
    model->boneOrderTable = extParents;
    model->centerBone = 1;
    state->modelSlots[0] = model.get();

    plugins::LegacyMemoryCapacities caps{};
    caps.models[0].bones = 2;
    plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*state, 1}.Bind(caps), 1, 1, true);
    const auto* m = reinterpret_cast<const mmp::MMDModelData*>(snapshot.Root().modelSlots[0]);
    Check(m && m->bone_current_data && m->bone_current_data != reinterpret_cast<const mmp::BoneCurrentData*>(bones),
          "isolated bone_current_data array");
    Check(std::strcmp(m->name_jp, "ModelJP") == 0 && std::strcmp(m->name_en, "ModelEN") == 0 &&
          std::wcscmp(m->pmx_name_en_utf16, L"TestModelEn") == 0 &&
          std::wcscmp(m->pmx_comment_jp_utf16, L"日文注释") == 0 &&
          std::wcscmp(m->pmx_comment_en_utf16, L"EnglishComment") == 0 &&
          m->bone_default_pose[0][0] == 0.5f && m->foot_ik_history[2][4][1] == -7.25f &&
          m->bone_layer_max == 3 && m->ik_count == 1 && m->center_bone_index == 1 &&
          m->external_parent_bone_count == 2 && m->external_parent_bones != nullptr &&
          m->external_parent_bones[1].bone_index == 1 &&
          m->external_parent_bones[1].parent_model_index == 2 &&
          m->external_parent_bones[1].parent_bone_index == 7,
          "MMDModelData metadata & external_parent_bones readback");
    CheckRange(snapshot, m->bone_current_data, sizeof(bones));
    CheckRange(snapshot, m->external_parent_bones, sizeof(extParents));

    const auto& b = m->bone_current_data[1];
    Check(std::strcmp(b.name, "leg_ik") == 0 && std::strcmp(b.name_en, "LegIK") == 0 &&
          std::wcscmp(b.name_utf16, L"右足ＩＫ") == 0 && std::wcscmp(b.name_en_utf16, L"RightLegIK") == 0 &&
          b.parent_index == 0 &&
          b.matrix_world._11 == 1.25f && b.matrix_local._22 == 2.5f &&
          b.matrix_parent._33 == 3.75f && b.matrix_publish._41 == 4.5f &&
          b.position.x == 1.5f && b.position.y == 2.5f && b.position.z == -3.5f &&
          b.ik_rotation_accum.x == 0.1f && b.ik_rotation_accum.w == 0.99f &&
          b.translate.x == 0.25f && b.translate.y == -0.5f && b.translate.z == 0.75f &&
          b.rotation.y == 0.2f && b.rotation.w == 0.98f &&
          b.screen_x == 320 && b.screen_y == 240 && b.tail_bone_index == 0 &&
          b.bone_type == static_cast<unsigned char>(mdl::BoneType::Ik) &&
          b.pmx_flags == (mdl::kBoneFlagVisible | mdl::kBoneFlagIk) &&
          b.ik_link_array != nullptr && b.ik_link_array != ikLinks &&
          static_cast<const mdl::PmxIkLinkRecord*>(b.ik_link_array)[0].maximum[2] == 0.25f &&
          b.extern_parent == 1,
          "BoneCurrentData full readback");
    CheckRange(snapshot, b.ik_link_array, sizeof(ikLinks));

    // Mutate and release all host sources: snapshot must remain valid and isolated.
    jpBoneName.reset(); enBoneName.reset();
    pmxNameJp.reset(); pmxNameEn.reset(); pmxCommentJp.reset(); pmxCommentEn.reset();
    std::memset(bones, 0, sizeof(bones));
    std::memset(ikLinks, 0, sizeof(ikLinks));
    std::memset(extParents, 0, sizeof(extParents));
    model.reset(); state.reset();
    Check(std::wcscmp(b.name_utf16, L"右足ＩＫ") == 0 &&
          b.matrix_publish._41 == 4.5f &&
          std::wcscmp(m->pmx_comment_en_utf16, L"EnglishComment") == 0 &&
          m->external_parent_bones[1].parent_bone_index == 7,
          "BoneCurrentData and MMDModelData survive source retirement");
    std::cout << "PASS BoneCurrentData (21) and MMDModelData (13) runtime readback & isolation\n";
}

void CheckPhysicsAndExtendedMetadataReadback() {
    auto state = std::make_unique<MMDAppState>();
    state->renderW = 1920;
    state->renderH = 1080;
    state->fpsLimit = 60.0f;
    state->englishUI = 1;

    auto model = std::make_unique<mdl::ModelRecord>();
    std::strcpy(model->comment, "SJIS comment");
    std::strcpy(model->commentEn, "EN comment");

    mdl::BoneRecord bones[2]{};
    mdl::BoneKey boneKeys[2]{};
    mdl::PmxIkLinkRecord ikLinks[1]{};
    ikLinks[0].boneIndex = 0;
    ikLinks[0].hasLimits = 1;
    ikLinks[0].minimum[0] = -0.5f;
    ikLinks[0].maximum[0] = 0.5f;
    bones[1].tailOffset[0] = 1.25f; bones[1].tailOffset[1] = -2.5f; bones[1].tailOffset[2] = 3.75f;
    bones[1].tailScreenX = 412; bones[1].tailScreenY = 298;
    bones[1].tailIdx = 0;
    bones[1].inheritRatio = 0.65f;
    bones[1].axis[0] = 0.0f; bones[1].axis[1] = 1.0f; bones[1].axis[2] = 0.0f;
    bones[1].localAxes[0] = 1.0f; bones[1].localAxes[4] = 1.0f;
    bones[1].extParent = 42;
    bones[1].ikTarget = 0;
    bones[1].ikLoop = 24;
    bones[1].ikAngle = 0.785f;
    bones[1].ikLinkCount = 1;
    bones[1].ikLinks = ikLinks;
    bones[1].twistEnable = 1;
    bones[1].ikLimitMin[1] = -0.3f;
    bones[1].ikLimitMax[1] = 0.4f;
    bones[1].hasFlag = 1;
    model->boneCount = 2; model->boneTable = bones; model->boneKeys = boneKeys;

    mdl::BoneOrderEntry extParents[2]{};
    extParents[0].boneIndex = -1; extParents[0].linkedModel = -1; extParents[0].linkedBone = -1;
    extParents[1].boneIndex = 1; extParents[1].windowStart = 10; extParents[1].windowEnd = 60;
    extParents[1].linkedModel = 2; extParents[1].linkedBone = 5;
    model->boneOrderCount = 2; model->boneOrderTable = extParents;

    mdl::RigidRecord rigids[2]{};
    auto rb0Jp = Text(L"頭剛体"); auto rb0En = Text(L"HeadRigid");
    auto rb1Jp = Text(L"髪剛体"); auto rb1En = Text(L"HairRigid");
    int dummyHostRigid = 0;
    std::strcpy(rigids[0].name, "HeadRB");
    rigids[0].jpText = rb0Jp.get(); rigids[0].enText = rb0En.get();
    rigids[0].boneIndex = 1; rigids[0].group = 2; rigids[0].noCollapse = 0xFFFB;
    rigids[0].shape = 2; // capsule
    rigids[0].size[0] = 0.5f; rigids[0].size[1] = 1.2f; rigids[0].size[2] = 0.75f;
    rigids[0].position[0] = 0.1f; rigids[0].position[1] = 0.2f; rigids[0].position[2] = -0.3f;
    rigids[0].rotation[0] = 0.05f; rigids[0].rotation[1] = -0.1f; rigids[0].rotation[2] = 0.15f;
    rigids[0].mass = 2.5f; rigids[0].mode = 2; rigids[0].kinematicFlag = 1; rigids[0].staticFlag = 0;
    rigids[0].keyData = reinterpret_cast<void*>(static_cast<std::intptr_t>(107));
    rigids[0].linearDamping = 0.35f; rigids[0].angularDamping = 0.45f;
    rigids[0].restitution = 0.125f; rigids[0].friction = 0.75f;
    rigids[0].body = &dummyHostRigid; // live host pointer must be nulled in snapshot
    rigids[0].invTransform[0] = 1.0f; rigids[0].invTransform[5] = 1.0f;
    rigids[0].invTransform[10] = 1.0f; rigids[0].invTransform[15] = 1.0f;
    rigids[0].invTransform[12] = -0.1f;

    std::strcpy(rigids[1].name, "HairRB");
    rigids[1].jpText = rb1Jp.get(); rigids[1].enText = rb1En.get();
    rigids[1].boneIndex = 0; rigids[1].mode = 0; rigids[1].staticFlag = 1;
    // Simulate a 64-bit host pointer stored in keyData (e.g. physics_bake btMotionState*);
    // snapshot must sanitize it to -1 rather than leaking heap bits.
    rigids[1].keyData = reinterpret_cast<void*>(std::uintptr_t{0x00007FF812345678ULL});
    rigids[1].linearDamping = 0.9f; rigids[1].friction = 0.2f;
    rigids[1].body = &dummyHostRigid;
    model->rigidCount = 2; model->rigidTable = rigids;

    mdl::JointRecord joints[1]{};
    auto j0Jp = Text(L"髪ジョイント"); auto j0En = Text(L"HairJoint");
    std::strcpy(joints[0].name, "HairJ");
    joints[0].jpText = j0Jp.get(); joints[0].enText = j0En.get();
    joints[0].rigidA = 0; joints[0].rigidB = 1;
    joints[0].position[0] = 1.0f; joints[0].position[1] = 2.0f; joints[0].position[2] = 3.0f;
    joints[0].rotation[0] = 0.1f; joints[0].rotation[1] = 0.2f; joints[0].rotation[2] = 0.3f;
    joints[0].limits[0] = 0.5f; joints[0].limits[1] = 0.6f; joints[0].limits[2] = 0.7f;
    joints[0].limits[3] = -0.5f; joints[0].limits[4] = -0.6f; joints[0].limits[5] = -0.7f;
    joints[0].limits[6] = 0.8f; joints[0].limits[7] = 0.9f; joints[0].limits[8] = 1.0f;
    joints[0].limits[9] = -0.8f; joints[0].limits[10] = -0.9f; joints[0].limits[11] = -1.0f;
    joints[0].springs[0] = 10.0f; joints[0].springs[1] = 11.0f; joints[0].springs[2] = 12.0f;
    joints[0].springs[3] = 20.0f; joints[0].springs[4] = 21.0f; joints[0].springs[5] = 22.0f;
    joints[0].constraint = 19;
    joints[0].radiusBound = 4.25f;
    model->jointCount = 1; model->jointTable = joints;

    state->modelSlots[0] = model.get();
    plugins::LegacyMemoryCapacities caps;
    caps.models[0].bones = 2;

    // Motion-only snapshot must NOT copy rigid/joint tables.
    plugins::LegacySceneMemory motionOnly(*state, legacy_test::ModelMarks{*state, 6}.Bind(caps), 5, 6);
    const auto* motionModel = reinterpret_cast<const mmp::MMDModelData*>(motionOnly.Root().modelSlots[0]);
    Check(!motionModel->rigid_bodies && !motionModel->joints &&
          motionModel->rigid_body_count == 0 && motionModel->joint_count == 0,
          "ordinary motion capture must not copy rigid/joint tables");

    // Full geometry snapshot projects rigids (exact MMDRigidBodyData layout), joints, and extended metadata.
    plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*state, 6}.Bind(caps), 5, 6, true);
    const auto* mainView = reinterpret_cast<const mmp::MMDMainData*>(&snapshot.Root());
    Check(mainView->output_width == 1920 && mainView->output_height == 1080 &&
          mainView->fps == 60.0f && mainView->english_mode == true,
          "MMDMainData output_width/output_height/fps/english_mode readback");

    const auto* m = reinterpret_cast<const mmp::MMDModelData*>(snapshot.Root().modelSlots[0]);
    Check(std::strcmp(m->comment_jp, "SJIS comment") == 0 &&
          std::strcmp(m->comment_en, "EN comment") == 0 &&
          m->external_parent_bone_count == 2 &&
          m->external_parent_bones[1].bone_index == 1 &&
          m->external_parent_bones[1].op_start_frame == 10 &&
          m->external_parent_bones[1].op_end_frame == 60 &&
          m->external_parent_bones[1].parent_model_index == 2 &&
          m->external_parent_bones[1].parent_bone_index == 5,
          "MMDModelData comment_jp/comment_en & ExternalParentBone (5) readback");

    const auto& b = m->bone_current_data[1];
    Check(b.tail_pos.x == 1.25f && b.tail_pos.y == -2.5f && b.tail_pos.z == 3.75f &&
          b.tail_screen_x == 412 && b.tail_screen_y == 298 &&
          b.inherit_index == 0 && b.append_weight == 0.65f &&
          b.fixed_axis.y == 1.0f && b.local_axis[0][0] == 1.0f &&
          b.unknown_228 == 42 && b.ik_target == 0 && b.ik_loop == 24 &&
          b.ik_limit == 0.785f && b.ik_link_count == 1 &&
          b.limit_enable == 1 && b.limit_a.y == -0.3f && b.limit_b.y == 0.4f &&
          b.deferred == 1,
          "BoneCurrentData extended metadata (16) readback");

    Check(m->rigid_body_count == 2 && m->rigid_bodies != nullptr &&
          m->rigid_bodies != reinterpret_cast<const mmp::MMDRigidBodyData*>(rigids),
          "MMDModelData rigid_bodies isolation");
    CheckRange(snapshot, m->rigid_bodies, sizeof(rigids));
    const auto& r0 = m->rigid_bodies[0];
    Check(std::strcmp(r0.name, "HeadRB") == 0 &&
          r0.name_jp != nullptr && r0.name_jp != rb0Jp.get() && std::wcscmp(r0.name_jp, L"頭剛体") == 0 &&
          r0.name_en != nullptr && r0.name_en != rb0En.get() && std::wcscmp(r0.name_en, L"HeadRigid") == 0 &&
          r0.bone_index == 1 && r0.group == 2 && r0.collision_mask == 0xFFFB && r0.shape == 2 &&
          r0.size[0] == 0.5f && r0.size[1] == 1.2f && r0.size[2] == 0.75f &&
          r0.position[0] == 0.1f && r0.position[1] == 0.2f && r0.position[2] == -0.3f &&
          r0.rotation[0] == 0.05f && r0.rotation[1] == -0.1f && r0.rotation[2] == 0.15f &&
          r0.mass == 2.5f && r0.mode == 2 && r0.physics_with_bone == true && r0.no_physics == false &&
          r0.body_serial == 107 &&
          r0.linear_damping == 0.35f && r0.angular_damping == 0.45f &&
          r0.restitution == 0.125f && r0.friction == 0.75f &&
          r0.body == nullptr &&
          r0.world_matrix_inv._11 == 1.0f && r0.world_matrix_inv._22 == 1.0f &&
          r0.world_matrix_inv._33 == 1.0f && r0.world_matrix_inv._44 == 1.0f &&
          r0.world_matrix_inv._41 == -0.1f,
          "MMDRigidBodyData exact 9.32 layout (including 4-byte body_serial/damping shift) & null body");
    const auto& r1 = m->rigid_bodies[1];
    Check(r1.body_serial == -1 && r1.linear_damping == 0.9f && r1.friction == 0.2f && r1.body == nullptr,
          "MMDRigidBodyData sanitizes 64-bit host pointer in keyData");

    Check(m->joint_count == 1 && m->joints != nullptr &&
          m->joints != reinterpret_cast<const mmp::MMDJointData*>(joints),
          "MMDModelData joints isolation");
    CheckRange(snapshot, m->joints, sizeof(joints));
    const auto& j0 = m->joints[0];
    Check(std::strcmp(j0.name, "HairJ") == 0 &&
          j0.name_jp != nullptr && j0.name_jp != j0Jp.get() && std::wcscmp(j0.name_jp, L"髪ジョイント") == 0 &&
          j0.name_en != nullptr && j0.name_en != j0En.get() && std::wcscmp(j0.name_en, L"HairJoint") == 0 &&
          j0.rigid_body_a_index == 0 && j0.rigid_body_b_index == 1 &&
          j0.position[0] == 1.0f && j0.position[1] == 2.0f && j0.position[2] == 3.0f &&
          j0.rotation[0] == 0.1f && j0.rotation[1] == 0.2f && j0.rotation[2] == 0.3f &&
          j0.translation_limit_upper[0] == 0.5f && j0.translation_limit_upper[1] == 0.6f && j0.translation_limit_upper[2] == 0.7f &&
          j0.translation_limit_lower[0] == -0.5f && j0.translation_limit_lower[1] == -0.6f && j0.translation_limit_lower[2] == -0.7f &&
          j0.rotation_limit_upper[0] == 0.8f && j0.rotation_limit_upper[1] == 0.9f && j0.rotation_limit_upper[2] == 1.0f &&
          j0.rotation_limit_lower[0] == -0.8f && j0.rotation_limit_lower[1] == -0.9f && j0.rotation_limit_lower[2] == -1.0f &&
          j0.spring_translation[0] == 10.0f && j0.spring_translation[1] == 11.0f && j0.spring_translation[2] == 12.0f &&
          j0.spring_rotation[0] == 20.0f && j0.spring_rotation[1] == 21.0f && j0.spring_rotation[2] == 22.0f &&
          j0.joint_index == 19 && j0.max_distance == 4.25f,
          "MMDJointData full 15-field readback");

    // Mutate and release all host sources: snapshot must remain valid and isolated.
    rb0Jp.reset(); rb0En.reset(); rb1Jp.reset(); rb1En.reset();
    j0Jp.reset(); j0En.reset();
    std::memset(rigids, 0, sizeof(rigids));
    std::memset(joints, 0, sizeof(joints));
    std::memset(bones, 0, sizeof(bones));
    std::memset(extParents, 0, sizeof(extParents));
    model.reset(); state.reset();
    Check(std::wcscmp(r0.name_jp, L"頭剛体") == 0 && r0.linear_damping == 0.35f &&
          std::wcscmp(j0.name_en, L"HairJoint") == 0 && j0.max_distance == 4.25f &&
          b.tail_pos.z == 3.75f && mainView->output_width == 1920,
          "MMDRigidBodyData/MMDJointData/extended metadata survive source retirement");
    std::cout << "PASS Round 15C MMDRigidBodyData (20), MMDJointData (15), BoneCurrentData (16), MMDModelData (12), MMDMainData (4) readback & isolation\n";
}

void CheckModelRenderStateAndFinalBoneFields() {
    auto state = std::make_unique<MMDAppState>();
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bones[1]{};
    mdl::BoneKey boneKeys[1]{};
    bones[0].rigidIdx = 45; // key_frame
    bones[0].ikWorkingPos[0] = 1.5f; bones[0].ikWorkingPos[1] = -2.5f; bones[0].ikWorkingPos[2] = 3.5f;
    bones[0].ikWorkingQuat[0] = 0.1f; bones[0].ikWorkingQuat[1] = 0.2f;
    bones[0].ikWorkingQuat[2] = 0.3f; bones[0].ikWorkingQuat[3] = 0.927f;
    bones[0].hasRigidBody = 1; // world_recalc_flags
    bones[0].layer = 120;      // eval_frame
    model->boneCount = 1; model->boneTable = bones; model->boneKeys = boneKeys;

    model->comboSelIndex = 3;      // render_order
    model->comboSelIndex2 = 4;     // update_order
    model->displayState = 1;       // character_transparency
    model->loadComplete = 1;       // is_visible
    model->undoState[0] = 7;       // bank_index
    model->undoState[1] = 9;       // snapshot_head_index
    model->undoDirty = 1;          // undo_enabled
    model->redoDirty = 1;          // redo_enabled
    model->postLoadFlag2 = 1;      // additive_blend
    model->edgeScale = 1.5f;       // render_alpha
    model->physicsFlags = 1;       // english_mode_cached
    model->toonFlag = 1;           // self_shadow_enabled
    model->toonShared = 6;         // current_material
    model->standardBonePositions[0][0] = 0.25f;
    model->standardBonePositions[22][2] = -0.75f;
    model->lightDir[0] = 8.5f;     // foot_ik_leg_length
    model->lightDir[1] = 92.0f;    // foot_ik_scale
    model->lightDir[2] = 11.0f;    // foot_ik_offset_y
    model->legIkXOffset = 1.25f;   // foot_ik_offset_x
    model->matMisc = 256;          // initial_pose_count
    model->openniVersion = 0x0F;   // openni_version_code
    model->physicsMode = 2;        // model_format (PMX)
    model->frameRegistrationSelection = 5; // display_frame_combo_index

    state->modelSlots[0] = model.get();
    plugins::LegacyMemoryCapacities caps;
    caps.models[0].bones = 1;
    plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*state, 7}.Bind(caps), 6, 7);
    const auto* m = reinterpret_cast<const mmp::MMDModelData*>(snapshot.Root().modelSlots[0]);
    const auto& b = m->bone_current_data[0];

    Check(b.key_frame == 45 &&
          b.prev_origin.x == 1.5f && b.prev_origin.y == -2.5f && b.prev_origin.z == 3.5f &&
          b.prev_rotation.x == 0.1f && b.prev_rotation.w == 0.927f &&
          b.world_recalc_flags == 1 && b.eval_frame == 120,
          "Final 5 BoneCurrentData fields readback");

    Check(m->render_order == 3 && m->update_order == 4 &&
          m->character_transparency == 1 && m->is_visible == 1 &&
          m->bank_index == 7 && m->snapshot_head_index == 9 &&
          m->undo_enabled == 1 && m->redo_enabled == 1 &&
          m->additive_blend == 1 && m->render_alpha == 1.5f &&
          m->english_mode_cached == true && m->self_shadow_enabled == 1 &&
          m->current_material == 6 &&
          m->foot_ik_vectors[0][0] == 0.25f && m->foot_ik_vectors[22][2] == -0.75f &&
          m->foot_ik_leg_length == 8.5f && m->foot_ik_scale == 92.0f &&
          m->foot_ik_offset_y == 11.0f && m->foot_ik_offset_x == 1.25f &&
          m->initial_pose_count == 256 && m->openni_version_code == 0x0F &&
          m->model_format == 2 && m->display_frame_combo_index == 5,
          "MMDModelData 22 scalar render/state fields readback");

    // Mutate and release sources; snapshot must stay isolated.
    std::memset(bones, 0, sizeof(bones));
    model.reset(); state.reset();
    Check(b.key_frame == 45 && b.eval_frame == 120 &&
          m->render_order == 3 && m->render_alpha == 1.5f &&
          m->model_format == 2 && m->display_frame_combo_index == 5,
          "Round 15D fields survive source retirement");
    std::cout << "PASS Round 15D BoneCurrentData final (5) and MMDModelData scalar render/state (22) readback & isolation\n";
}

void CheckMainDataExtendedScalarsAndPathsReadback() {
    auto state = std::make_unique<MMDAppState>();
    state->recordedFrameCount = 321;
    state->physicsEditorJointPage = 1;
    state->recordPlaybackStartPending = 1;
    state->recordSavedFrame = 44;
    state->fullscreenMode = 1;
    state->fullscreenFlagsSaved = 1;
    state->recRTW = 2560;
    state->recRTH = 1440;
    state->recordFullscreenActive = 1;
    state->stereoActivated = 1;
    state->a02B6 = 1;
    state->timelineAdvanceRequested = 1;
    state->depthDeviceEnabled = 1;
    state->openniVersion = 0x0E;
    state->physicsBodiesMoved = 1;
    state->savedPlaybackPhysicsMode = 3;
    state->a06B4 = 1; state->a06B5 = 1; state->a06B6 = 1;
    state->deltaTime = 0.0166667f;
    state->sidebarWidth = 310;
    state->waveEnabled = 1;
    std::wcscpy(state->exeDir, L"D:\\MMD-Next\\WorkDir");
    // Place dirty trailing bytes after NUL to prove safe wcsnlen_s copy.
    state->exeDir[25] = L'X';
    state->modelOffsetX = 1.5f; state->modelOffsetY = -2.5f; state->modelOffsetZ = 3.5f;
    std::wcscpy(state->envFileName, L"D:\\MMD-Next\\scene.pmm");
    state->envFileName[30] = L'Z';
    state->aviRecordStartFrame = 10;
    state->aviRecordEndFrame = 600;
    state->aviRecordFps = 60.0f;
    state->aviIncludeWave = 1;
    state->sceneModified = 1;
    state->enhancedModelDirty = 1;
    state->milliToSec = 0.001f;
    state->selectedRigidIndex = 4;
    state->selectedJointIndex = 7;
    state->rigidBodyDisplayEnabled = 1;
    state->selfShadowCompositionEnabled = 1;
    state->separateWindowSidebarWidth = 280;
    state->hideRight = 10; state->hideTop = 20; state->hideLeft = 1280; state->hideBottom = 720;
    state->separateWindowX = 50; state->separateWindowY = 60;
    state->separateWindowWidth = 1024; state->separateWindowHeight = 768;
    state->separateWindowMaximized = 1;
    state->aviStereoOutput = 1;
    state->aviStereoWidthMultiplier = 2;
    std::wcscpy(state->dirModel, L"UserFile\\Model");
    std::wcscpy(state->dirUser, L"UserFile");
    std::wcscpy(state->dirAccs, L"UserFile\\Accessory");
    std::wcscpy(state->dirMotion, L"UserFile\\Motion");
    std::wcscpy(state->dirPose, L"UserFile\\Pose");
    std::wcscpy(state->dirWave, L"UserFile\\Wave");
    std::wcscpy(state->dirBg, L"UserFile\\BackGround");
    state->frameVolumeControlEnabled = 1;
    state->frameNormalization = 85;
    state->sidebarRatio = 0.275f;

    plugins::LegacyMemoryCapacities caps;
    plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*state, 8}.Bind(caps), 7, 8);
    const auto* m = reinterpret_cast<const mmp::MMDMainData*>(&snapshot.Root());

    Check(m->recorded_frame_count == 321 && m->joint_edit_mode == true &&
          m->record_start_request == true && m->avi_record_start_frame == 44 &&
          m->fullscreen_active == true && m->placement_saved == true &&
          m->saved_backbuffer_width == 2560 && m->saved_backbuffer_height == 1440 &&
          m->fs_transition == true && m->nvapi_stereo_active == true &&
          m->audio_reinit_pending == true && m->rec_window_open == true &&
          m->openni_ready == true && m->openni_version_code == 0x0E &&
          m->physics_mode3_redraw_pending == true && m->physics_mode_backup == 3 &&
          m->warp_ignore_y == true && m->warp_ignore_x == true && m->warp_ignore_x_rect == true &&
          m->frame_delta == 0.0166667f && m->view_width == 310 && m->wav_loaded == true &&
          std::wcscmp(m->work_dir_path, L"D:\\MMD-Next\\WorkDir") == 0 && m->work_dir_path[25] == L'\0' &&
          m->bone_offset_x == 1.5f && m->bone_offset_y == -2.5f && m->bone_offset_z == 3.5f &&
          std::wcscmp(m->pmm_path, L"D:\\MMD-Next\\scene.pmm") == 0 && m->pmm_path[30] == L'\0' &&
          m->record_start_frame == 10 && m->record_end_frame == 600 &&
          m->record_fps == 60.0f && m->record_audio == true &&
          m->project_dirty == true && m->model_ext_dirty == true &&
          m->ms_to_sec == 0.001f &&
          m->selected_rigid_body == 4 && m->selected_joint == 7 &&
          m->display_bodies == true && m->shadow_map_preview == true &&
          m->view_width_backup == 280 &&
          m->client_rect.left == 10 && m->client_rect.top == 20 &&
          m->client_rect.right == 1280 && m->client_rect.bottom == 720 &&
          m->window_rect_normal.left == 50 && m->window_rect_normal.top == 60 &&
          m->window_rect_normal.right == 1024 && m->window_rect_normal.bottom == 768 &&
          m->window_maximized == 1 && m->record_fullscreen == 1 && m->record_output_mode == 2 &&
          std::wcscmp(m->dir_model, L"UserFile\\Model") == 0 &&
          std::wcscmp(m->dir_userfile, L"UserFile") == 0 &&
          std::wcscmp(m->dir_accessory, L"UserFile\\Accessory") == 0 &&
          std::wcscmp(m->dir_motion, L"UserFile\\Motion") == 0 &&
          std::wcscmp(m->dir_pose, L"UserFile\\Pose") == 0 &&
          std::wcscmp(m->dir_wave, L"UserFile\\Wave") == 0 &&
          std::wcscmp(m->dir_background, L"UserFile\\BackGround") == 0 &&
          m->save_cpu_power == true && m->master_volume == 85 && m->view_width_ratio == 0.275f,
          "MMDMainData 54 extended scalar/rect/path fields readback");

    state.reset();
    Check(m->recorded_frame_count == 321 && m->master_volume == 85 &&
          std::wcscmp(m->dir_background, L"UserFile\\BackGround") == 0 &&
          std::wcscmp(m->pmm_path, L"D:\\MMD-Next\\scene.pmm") == 0,
          "Round 15E MMDMainData fields survive source retirement");
    std::cout << "PASS Round 15E MMDMainData (54) scalar/rect/path runtime readback & isolation\n";
}

void CheckMainDataMatrixMediaAndUiReadback() {
    auto state = std::make_unique<MMDAppState>();
    state->sidebarResizeDragging = 1;
    std::wcscpy(state->wavPath, L"UserFile\\Wave\\bgm.wav");
    state->wavPath[30] = L'Q';
    state->playbackReturnsToStartFrame = 1;
    state->viewportToolHovered = 2;
    state->viewToolDragOperation = 3;
    state->interactionDragMode = 4;
    state->aviBackgroundEnabled = 1;
    state->viewportToolCenterX = 512; state->viewportToolCenterY = 384;
    state->selectedClipW = 42.5f;
    state->viewportToolOperation = 5;
    state->dragOriginX = 110; state->dragOriginY = 220;
    state->boneBoxStartX = 15; state->boneBoxStartY = 25;
    state->boneBoxSelectionActive = 1;
    state->copiedBoneCount = 11;
    state->clipboardCounts = {2, 3, 4, 5, 6, 7, 8, 9};
    std::wcscpy(state->aviBackgroundPath, L"UserFile\\BackGround\\bg.avi");
    state->aviStreamStart = 10; state->aviStreamEnd = 900;
    state->aviUsesThirtyFpsTiming = 1;
    state->aviOffsetX = 12; state->aviOffsetY = -8;
    state->aviScale = 1.25f;
    state->aviFrameWidth = 1280; state->aviFrameHeight = 720;
    state->pictureBackgroundEnabled = 1;
    state->pictureOffsetX = 4; state->pictureOffsetY = 6;
    state->pictureScale = 0.75f;
    state->pictureWidth = 800; state->pictureHeight = 600;
    std::wcscpy(state->pictureBackgroundPath, L"UserFile\\BackGround\\sky.bmp");
    state->aviBackgroundSample = 144;
    state->keyRepeatTimer = 0.25f;
    state->blinkPhase = 2;
    state->spriteOverlayPrimitiveCount = 64;
    state->textOverlayPrimitiveCount = 128;
    state->lineOverlayPrimitiveCount = 256;
    state->toonEdgeTable[0] = 0.1f; state->toonEdgeTable[29] = 0.95f;
    state->modelOutlineColorRed = 10; state->modelOutlineColorGreen = 20; state->modelOutlineColorBlue = 30;
    state->activeRenderPass = 2;
    state->cameraAttachmentBasis[0] = 1.0f; state->cameraAttachmentBasis[5] = 1.0f;
    state->cameraAttachmentBasis[10] = 1.0f; state->cameraAttachmentBasis[15] = 1.0f;
    state->cameraAttachmentBasis[12] = 7.25f;
    state->cameraAttachmentTransformSuppressed = 1;
    LOGFONTA lf{}; lf.lfHeight = -14; std::strcpy(lf.lfFaceName, "MS UI Gothic");
    std::memcpy(state->logFont, &lf, sizeof(lf));
    state->a0B10 = 3;
    state->autoRepeat = 2;
    state->messageSeen = 3;

    plugins::LegacyMemoryCapacities caps;
    plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*state, 9}.Bind(caps), 8, 9);
    const auto* m = reinterpret_cast<const mmp::MMDMainData*>(&snapshot.Root());

    Check(m->view_splitter_drag == true &&
          std::wcscmp(m->wav_file_path, L"UserFile\\Wave\\bgm.wav") == 0 && m->wav_file_path[30] == L'\0' &&
          m->stop_at_stop_frame == 1 && m->mouse_over_ui == 2 &&
          m->prev_gizmo_hover == 3 && m->mouse_region == 4,
          "Round 15F group 1: splitter/wav/gizmo");
    Check(m->avi_playing == 1 &&
          m->selected_bone_screen_x == 512 && m->selected_bone_screen_y == 384 &&
          m->camera_distance_abs == 42.5f && m->gizmo_hover_id == 5 &&
          m->bone_drag_anchor_x == 110 && m->bone_drag_anchor_y == 220 &&
          m->select_rect_x == 15 && m->select_rect_y == 25 && m->dragging == 1 &&
          m->array_counts[0] == 11 && m->array_counts[1] == 2 && m->array_counts[8] == 9,
          "Round 15F group 2: drag/selection/array_counts");
    Check(std::wcscmp(m->avi_path, L"UserFile\\BackGround\\bg.avi") == 0 &&
          m->avi_sample_first == 10 && m->avi_sample_last == 900 && m->avi_is_30fps == true &&
          m->avi_offset_x == 12 && m->avi_offset_y == -8 && m->avi_scale == 1.25f &&
          m->avi_width == 1280 && m->avi_height == 720,
          "Round 15F group 3: avi");
    Check(m->bmp_enabled == true && m->bmp_offset_x == 4 && m->bmp_offset_y == 6 &&
          m->bmp_scale == 0.75f && m->bmp_width == 800 && m->bmp_height == 600 &&
          std::wcscmp(m->bmp_path, L"UserFile\\BackGround\\sky.bmp") == 0 &&
          m->avi_out_frame == 144 && m->ui_refresh_timer == 0.25f && m->blink_interval_guard == 2,
          "Round 15F group 4: bmp/timer");
    Check(m->sprite_vertex_count == 64 && m->hud_vertex_count == 128 && m->line_vertex_count == 256 &&
          m->toon_color[0] == 0.1f && m->toon_color[29] == 0.95f &&
          m->color_dialog_r == 10 && m->color_dialog_g == 20 && m->color_dialog_b == 30 &&
          m->render_repeat_count == 2 &&
          m->camera_base_matrix._11 == 1.0f && m->camera_base_matrix._41 == 7.25f &&
          m->camera_matrix_dirty == true &&
          m->caption_font.lfHeight == -14 && std::strcmp(m->caption_font.lfFaceName, "MS UI Gothic") == 0 &&
          m->avi_sample_offset == 3 && m->menu124_timer_flag == 2 && m->ui_update_age == 3,
          "Round 15F group 5: overlay/toon/color/matrix/font");

    state.reset();
    Check(m->camera_base_matrix._41 == 7.25f && m->array_counts[8] == 9 &&
          std::wcscmp(m->bmp_path, L"UserFile\\BackGround\\sky.bmp") == 0,
          "Round 15F MMDMainData fields survive source retirement");
    std::cout << "PASS Round 15F MMDMainData (48) matrix/media/gizmo/clipboard-count/font readback & isolation\n";
}

void CheckClipboardDetailArraysReadback() {
    auto state = std::make_unique<MMDAppState>();
    mmp::MMDCopyBonePose srcBonePose{};
    std::strcpy(srcBonePose.name, "center");
    srcBonePose.foot_ik_offset = {1.0f, 2.0f, 3.0f};
    srcBonePose.local_rotation = {0.1f, 0.2f, 0.3f, 0.9f};

    mdl::BoneClipboardRecord srcBoneKey{};
    std::strcpy(srcBoneKey.name, "arm_L");
    srcBoneKey.frame = 15;
    srcBoneKey.rotation[0] = 0.0f; srcBoneKey.rotation[1] = 0.5f; srcBoneKey.rotation[2] = 0.0f; srcBoneKey.rotation[3] = 0.866f;
    srcBoneKey.position[0] = 4.0f; srcBoneKey.position[1] = 5.0f; srcBoneKey.position[2] = 6.0f;
    srcBoneKey.physicsDisabled = 1;
    for (int i = 0; i < 16; ++i) srcBoneKey.interpolation[i] = static_cast<unsigned char>(20 + i * 5);

    mdl::MorphClipboardRecord srcMorphKey{};
    std::strcpy(srcMorphKey.name, "blink");
    srcMorphKey.frame = 22;
    srcMorphKey.value = 0.75f;

    mdl::IkClipboardState srcIk{};
    std::strcpy(srcIk.boneName, "leg_ik_L");
    srcIk.enabled = 1;
    mdl::SelectorClipboardState srcOp{};
    std::strcpy(srcOp.boneName, "hand_R");
    srcOp.modelIndex = 2;
    srcOp.boneIndex = 17;
    mdl::DisplayClipboardRecord srcDisp{};
    srcDisp.frame = 30;
    srcDisp.visible = 1;
    srcDisp.ikCount = 1;
    srcDisp.ikStates = &srcIk;
    srcDisp.selectorCount = 1;
    srcDisp.selectorStates = &srcOp;

    mdl::CameraClipboardRecord srcCam{};
    srcCam.frame = 40;
    srcCam.eye[0] = 1.5f; srcCam.eye[1] = 10.0f; srcCam.eye[2] = -2.5f;
    srcCam.target[0] = 0.1f; srcCam.target[1] = 0.2f; srcCam.target[2] = 0.3f;
    srcCam.fov = 35;
    srcCam.perspective = 1;
    for (int i = 0; i < 24; ++i) srcCam.interpolation[i] = static_cast<unsigned char>(10 + i * 4);
    srcCam.distance = -45.0f;
    srcCam.parentModel = 1;
    srcCam.parentBone = 5;

    mdl::LightClipboardRecord srcLight{};
    srcLight.frame = 50;
    srcLight.direction[0] = -0.5f; srcLight.direction[1] = -1.0f; srcLight.direction[2] = 0.5f;
    srcLight.color[0] = 0.6f; srcLight.color[1] = 0.6f; srcLight.color[2] = 0.6f;

    mdl::ShadowClipboardRecord srcShadow{};
    srcShadow.frame = 60;
    srcShadow.mode = 2;
    srcShadow.distance = 0.015f;

    mdl::GravityClipboardRecord srcGrav{};
    srcGrav.frame = 70;
    srcGrav.acceleration = 9.8f;
    srcGrav.direction[0] = 0.0f; srcGrav.direction[1] = -1.0f; srcGrav.direction[2] = 0.0f;
    srcGrav.noise = 12;
    srcGrav.noiseEnabled = 1;

    mdl::AccessoryClipboardKey srcAcc{};
    srcAcc.frameOffset = 80;
    srcAcc.slot = 3;
    srcAcc.visible = 1;
    srcAcc.shadowEnabled = 1;
    srcAcc.parentModel = 0;
    srcAcc.parentBone = 9;
    srcAcc.position[0] = 1.0f; srcAcc.position[1] = 2.0f; srcAcc.position[2] = 3.0f;
    srcAcc.rotation[0] = 0.4f; srcAcc.rotation[1] = 0.5f; srcAcc.rotation[2] = 0.6f;
    srcAcc.scale = 1.5f;
    srcAcc.opacity = 0.8f;

    state->copiedBoneCount = 1;
    state->clipboardCounts = {1, 1, 1, 1, 1, 1, 1, 1};
    plugins::LegacyMemoryCapacities caps;
    caps.clipboard.bonePose = &srcBonePose;
    caps.clipboard.bones = &srcBoneKey;
    caps.clipboard.morphs = &srcMorphKey;
    caps.clipboard.displays = &srcDisp;
    caps.clipboard.cameras = &srcCam;
    caps.clipboard.lights = &srcLight;
    caps.clipboard.shadows = &srcShadow;
    caps.clipboard.gravity = &srcGrav;
    caps.clipboard.accessories = &srcAcc;

    plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*state, 10}.Bind(caps), 9, 10);
    const auto* m = reinterpret_cast<const mmp::MMDMainData*>(&snapshot.Root());

    // Mutate all host sources after capture to verify complete snapshot isolation.
    std::memset(&srcBonePose, 0, sizeof(srcBonePose));
    std::memset(&srcBoneKey, 0, sizeof(srcBoneKey));
    std::memset(&srcMorphKey, 0, sizeof(srcMorphKey));
    std::memset(&srcIk, 0, sizeof(srcIk));
    std::memset(&srcOp, 0, sizeof(srcOp));
    std::memset(&srcDisp, 0, sizeof(srcDisp));
    std::memset(&srcCam, 0, sizeof(srcCam));
    std::memset(&srcLight, 0, sizeof(srcLight));
    std::memset(&srcShadow, 0, sizeof(srcShadow));
    std::memset(&srcGrav, 0, sizeof(srcGrav));
    std::memset(&srcAcc, 0, sizeof(srcAcc));

    Check(m->bone_pose_cache && m->bone_pose_cache != &srcBonePose &&
          std::strcmp(m->bone_pose_cache[0].name, "center") == 0 &&
          m->bone_pose_cache[0].foot_ik_offset.x == 1.0f &&
          m->bone_pose_cache[0].foot_ik_offset.y == 2.0f &&
          m->bone_pose_cache[0].foot_ik_offset.z == 3.0f &&
          m->bone_pose_cache[0].local_rotation.x == 0.1f &&
          m->bone_pose_cache[0].local_rotation.y == 0.2f &&
          m->bone_pose_cache[0].local_rotation.z == 0.3f &&
          m->bone_pose_cache[0].local_rotation.w == 0.9f,
          "MMDCopyBonePose isolated readback (all fields)");
    bool boneInterpOk = m->bone_key_cache != nullptr;
    if (boneInterpOk) {
        for (int i = 0; i < 16; ++i)
            boneInterpOk = boneInterpOk && m->bone_key_cache[0].interpolation[i] == static_cast<unsigned char>(20 + i * 5);
    }
    Check(m->bone_key_cache && reinterpret_cast<const void*>(m->bone_key_cache) != &srcBoneKey &&
          std::strcmp(m->bone_key_cache[0].name, "arm_L") == 0 &&
          m->bone_key_cache[0].frame_delta == 15 &&
          m->bone_key_cache[0].rotation[0] == 0.0f && m->bone_key_cache[0].rotation[1] == 0.5f &&
          m->bone_key_cache[0].rotation[2] == 0.0f && m->bone_key_cache[0].rotation[3] == 0.866f &&
          m->bone_key_cache[0].position.x == 4.0f && m->bone_key_cache[0].position.y == 5.0f &&
          m->bone_key_cache[0].position.z == 6.0f &&
          m->bone_key_cache[0].physics_disabled == 1 && boneInterpOk,
          "MMDCopyBoneKey isolated readback (all fields)");
    Check(m->morph_key_cache && reinterpret_cast<const void*>(m->morph_key_cache) != &srcMorphKey &&
          std::strcmp(m->morph_key_cache[0].head, "blink") == 0 &&
          m->morph_key_cache[0].frame_delta == 22 && m->morph_key_cache[0].value == 0.75f,
          "MMDCopyMorphKey isolated readback (all fields)");
    Check(m->config_key_cache && reinterpret_cast<const void*>(m->config_key_cache) != &srcDisp &&
          m->config_key_cache[0].frame_delta == 30 && m->config_key_cache[0].is_visible == 1 &&
          m->config_key_cache[0].ik_count == 1 && m->config_key_cache[0].ik_bones &&
          reinterpret_cast<const void*>(m->config_key_cache[0].ik_bones) != &srcIk &&
          std::strcmp(reinterpret_cast<const char*>(m->config_key_cache[0].ik_bones[0].bone_snapshot), "leg_ik_L") == 0 &&
          m->config_key_cache[0].ik_bones[0].ik_enabled == 1 &&
          m->config_key_cache[0].op_count == 1 && m->config_key_cache[0].op_bones &&
          reinterpret_cast<const void*>(m->config_key_cache[0].op_bones) != &srcOp &&
          std::strcmp(reinterpret_cast<const char*>(m->config_key_cache[0].op_bones[0].bone_snapshot), "hand_R") == 0 &&
          m->config_key_cache[0].op_bones[0].parent_model_index == 2 &&
          m->config_key_cache[0].op_bones[0].parent_bone_index == 17,
          "MMDCopyConfigKey + nested ik_bones/op_bones isolated readback (all fields)");
    bool camInterpOk = m->camera_key_cache != nullptr;
    if (camInterpOk) {
        for (int i = 0; i < 24; ++i)
            camInterpOk = camInterpOk && m->camera_key_cache[0].interpolation[i] == static_cast<unsigned char>(10 + i * 4);
    }
    Check(m->camera_key_cache && reinterpret_cast<const void*>(m->camera_key_cache) != &srcCam &&
          m->camera_key_cache[0].frame_delta == 40 &&
          m->camera_key_cache[0].pos.x == 1.5f && m->camera_key_cache[0].pos.y == 10.0f && m->camera_key_cache[0].pos.z == -2.5f &&
          m->camera_key_cache[0].rot.x == 0.1f && m->camera_key_cache[0].rot.y == 0.2f && m->camera_key_cache[0].rot.z == 0.3f &&
          m->camera_key_cache[0].fov == 35 &&
          m->camera_key_cache[0].orthographic == 1 && m->camera_key_cache[0].distance == -45.0f &&
          m->camera_key_cache[0].watch_model == 1 && m->camera_key_cache[0].watch_bone == 5 &&
          camInterpOk,
          "MMDCopyCameraKey isolated readback (all fields)");
    Check(m->light_key_cache && reinterpret_cast<const void*>(m->light_key_cache) != &srcLight &&
          m->light_key_cache[0].frame_delta == 50 &&
          m->light_key_cache[0].direction.x == -0.5f && m->light_key_cache[0].direction.y == -1.0f && m->light_key_cache[0].direction.z == 0.5f &&
          m->light_key_cache[0].color.x == 0.6f && m->light_key_cache[0].color.y == 0.6f && m->light_key_cache[0].color.z == 0.6f,
          "MMDCopyLightKey isolated readback (all fields)");
    Check(m->shadow_key_cache && reinterpret_cast<const void*>(m->shadow_key_cache) != &srcShadow &&
          m->shadow_key_cache[0].frame_delta == 60 && m->shadow_key_cache[0].mode == 2 &&
          m->shadow_key_cache[0].distance == 0.015f,
          "MMDCopyShadowKey isolated readback (all fields)");
    Check(m->physics_key_cache && reinterpret_cast<const void*>(m->physics_key_cache) != &srcGrav &&
          m->physics_key_cache[0].frame_delta == 70 && m->physics_key_cache[0].gravity_accel == 9.8f &&
          m->physics_key_cache[0].gravity.x == 0.0f && m->physics_key_cache[0].gravity.y == -1.0f && m->physics_key_cache[0].gravity.z == 0.0f &&
          m->physics_key_cache[0].gravity_noise == 12 &&
          m->physics_key_cache[0].physics_enabled == 1,
          "MMDCopyPhysicsKey isolated readback (all fields)");
    Check(m->object_key_cache && reinterpret_cast<const void*>(m->object_key_cache) != &srcAcc &&
          m->object_key_cache[0].frame_delta == 80 && m->object_key_cache[0].object_slot == 3 &&
          m->object_key_cache[0].display == 1 && m->object_key_cache[0].shadow == 1 &&
          m->object_key_cache[0].follow_model == 0 && m->object_key_cache[0].follow_bone == 9 &&
          m->object_key_cache[0].position.x == 1.0f && m->object_key_cache[0].position.y == 2.0f && m->object_key_cache[0].position.z == 3.0f &&
          m->object_key_cache[0].rotation.x == 0.4f && m->object_key_cache[0].rotation.y == 0.5f && m->object_key_cache[0].rotation.z == 0.6f &&
          m->object_key_cache[0].scale == 1.5f && m->object_key_cache[0].transparency == 0.8f,
          "MMDCopyObjectKey isolated readback (all fields)");
    std::cout << "PASS Round 15G 9 clipboard detail arrays + nested config subarrays isolated readback (all 53 fields)\n";
}

void CheckMainDataKeyboardAndUiStateReadback() {
    auto state = std::make_unique<MMDAppState>();
    state->upKeyState = 1;
    state->downKeyState = 2;
    state->leftKeyState = 3;
    state->rightKeyState = 1;
    state->shiftModifierState = 3;
    state->spaceKeyState = 2;
    state->escKeyState = 1;
    for (int i = 0; i < 18; ++i) state->dialogFlags[i] = (i % 3) + 1;
    state->keyState221 = 2;
    state->keyState226 = 3;
    state->tabKeyState = 1;
    state->leftMouseButtonState = 3;
    state->rightMouseButtonState = 2;
    state->middleMouseButtonState = 1;
    for (int i = 0; i < 10; ++i) state->numpadKeyState[i] = (i % 3) + 1;
    state->deleteKeyState = 2;
    state->enterKeyState = 1;
    state->ctrlModifierState = 3;
    state->menuKeyState = 2;
    state->modelReloadPending = 1;
    state->eulerX = 12.5f;
    state->eulerY = -45.0f;
    state->eulerZ = 90.25f;
    state->buf656632[0] = 7;
    state->buf656632[199] = 9;
    state->timelineRangeApplyEnabled = 1;
    state->viewDirty = 1;
    state->b6568482 = 1;
    state->mouseJumped = 1;
    state->uiTextRed = 0x11;
    state->uiTextGreen = 0x22;
    state->uiTextBlue = 0x33;
    state->themeColors[0] = 0x00AABBCCu;
    state->themeColors[34] = 0x00112233u;
    state->accessoryEditDialogOpen = 1;
    state->playbackAlwaysOnOffMode = 1;
    state->timeNowLow = 0x12345678u;
    state->timeNowHigh = 0x0000000Au;

    plugins::LegacyMemoryCapacities caps;
    plugins::LegacySceneMemory snapshot(*state, legacy_test::ModelMarks{*state, 11}.Bind(caps), 10, 11);
    const auto* m = reinterpret_cast<const mmp::MMDMainData*>(&snapshot.Root());
    state.reset();

    Check(m->key_up == 1 && m->key_down == 2 && m->key_left == 3 && m->key_right == 1 &&
          m->key_shift == 3 && m->key_space == 2 && m->key_escape == 1 &&
          m->key_f9_or_x == 1 && m->key_f11_or_z == 2 && m->key_c == 3 && m->key_l == 3 &&
          m->key_close_bracket == 2 && m->key_backslash == 3 && m->key_tab == 1 &&
          m->key_mouse_l == 3 && m->key_mouse_r == 2 && m->key_mouse_m == 1 &&
          m->key_numpad_0 == 1 && m->key_numpad_9 == 1 &&
          m->key_delete == 2 && m->key_enter == 1 && m->key_ctrl == 3 && m->key_alt == 2 &&
          m->camera_rebuild_request == true &&
          m->euler_x == 12.5f && m->euler_y == -45.0f && m->euler_z == 90.25f &&
          m->row_highlight[0][0] == 7 && m->row_highlight[99][1] == 9 &&
          m->suppress_cell_select == true && m->camera_bone_trace_mode == true &&
          m->camera_bone_trace_clicked == true && m->mouse_warp_guard == true &&
          m->ui_color_table[0] == 0x00332211u && m->ui_color_table[1] == 0x00AABBCCu &&
          m->ui_color_table[35] == 0x00112233u &&
          m->op_dialog_open == true && m->menu_10f_flag == true &&
          m->time_ms == 0x0000000A12345678ull,
          "Round 15H MMDMainData 58 keyboard/UI state fields isolated readback");
    std::cout << "PASS Round 15H MMDMainData (58) keyboard/UI state/euler/row-highlight/theme/time_ms readback & isolation\n";
}
}

#include "legacy_accessory_memory_checks.inc"
#include "legacy_scene_view_checks.inc"

int main() {
    try {
        CheckMorphOwnership();
        CheckGlobalKeyAndMaterialReadback();
        CheckBoneAndModelMetadataReadback();
        CheckPhysicsAndExtendedMetadataReadback();
        CheckModelRenderStateAndFinalBoneFields();
        CheckMainDataExtendedScalarsAndPathsReadback();
        CheckMainDataMatrixMediaAndUiReadback();
        CheckClipboardDetailArraysReadback();
        CheckMainDataKeyboardAndUiStateReadback();
        CheckAccessoryOwnership();
        CheckStableSceneView();
        auto app = std::make_unique<MMDAppState>();
        auto pmd = std::make_unique<mdl::ModelRecord>();
        auto pmx = std::make_unique<mdl::ModelRecord>();
        mdl::PmdVertex pmdVertices[3]{};
        mdl::PmxVertex pmxVertices[3]{};
        // Mirror the PMD loader's four-byte CPU records. The high half is not an index.
        std::uint16_t pmdIndices[6]{2, 0xffff, 1, 0xdead, 0, 0xbeef};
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
        plugins::LegacySceneMemory motionOnly(*app, legacy_test::ModelMarks{*app, 4}.Bind(caps), 3, 4);
        const auto* motionModel = reinterpret_cast<const mmp::MMDModelData*>(motionOnly.Root().modelSlots[1]);
        Check(!motionModel->pmx_vertex_records && !motionModel->index_array && !motionModel->materials,
              "ordinary motion capture must not copy mesh allocations");
        plugins::LegacySceneMemory snapshot(*app, legacy_test::ModelMarks{*app, 4}.Bind(caps), 3, 4, true);
        const auto* a = reinterpret_cast<const mmp::MMDModelData*>(snapshot.Root().modelSlots[0]);
        const auto* b = reinterpret_cast<const mmp::MMDModelData*>(snapshot.Root().modelSlots[1]);
        Check(a->vertex_count == 3 && a->index_count == 3 && a->material_count == 1, "PMD geometry counts");
        Check(a->index_array[0] == 2 && a->index_array[1] == 1 && a->index_array[2] == 0,
              "PMD low halves must expand to reference uint32 indices");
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
        invalid->indexCount = 3; invalid->indices = pmdIndices; pmdIndices[4] = 3;
        bool rejected = false;
        try { plugins::LegacySceneMemory bad(*invalidApp, legacy_test::ModelMarks{*invalidApp, 1}.Bind(), 1, 1, true); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected, "out-of-range final PMD index accepted");
        pmdIndices[4] = 0; invalid->pmxTextBuffers[0] = reinterpret_cast<wchar_t*>(UINT_PTR{1}); rejected = false;
        try { plugins::LegacySceneMemory bad(*invalidApp, legacy_test::ModelMarks{*invalidApp, 1}.Bind(), 1, 1, true); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected, "untracked text pointer was dereferenced");
        std::cout << "PASS reference CPU geometry/material/text: PMD/PMX conversion, ownership, ranges and rejection\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n'; return 1;
    }
}
