// MAINTENANCE: regression-keep; purpose and cleanup conditions in tests/README.md.
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/gpu_model.hpp"
#include "../src/render/d3d12_vertex_history.hpp"
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <memory>
#include <cstring>
#include <vector>

using namespace mikumikustudio;
static void Check(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}

static void CheckParallelGeometryMorphs(MorphVertexChanges& changes) {
    // Non-divisible ranges, duplicate vertex entries, all five UV families,
    // grouped references and invalid indices exercise ownership and ordering.
    constexpr unsigned count=65539, fields=21;
    auto app=std::make_unique<MMDApp>();app->state=MMDAppState{};
    auto record=std::make_unique<mdl::ModelRecord>();
    std::vector<mdl::PmxVertex> vertices(count);
    std::vector<mdl::PmdVertexMorphEntry> base(count),offsets(count+3);
    std::array<std::vector<mdl::PmxUvMorphEntry>,5> uvBase,uvOffsets;
    std::array<mdl::MorphRecord,7> morphs{};
    mdl::PmxGroupMorphEntry refs[]={{0,.5f},{0,-.25f},{1,.75f},{5,-.5f},{-1,1},{99,1}};
    mdl::BoneRecord bone{};mdl::ModelMaterialRecord material{};
    float world[16]{};world[0]=world[5]=world[10]=world[15]=1;
    std::memcpy(bone.matInit,world,sizeof(world));
    record->vertexCount=count;record->boneCount=record->materialCount=1;
    record->loadComplete=1;record->physicsMode=2;record->pmxAdditionalUvCount=4;
    record->pmxVertices=vertices.data();record->boneTable=&bone;record->materials=&material;
    record->morphs=morphs.data();record->morphCount=unsigned(morphs.size());
    auto* model=reinterpret_cast<unsigned char*>(record.get());
    mdl::BaseVertexMorphTable(model)=base.data();mdl::BaseVertexMorphCount(model)=count;
    morphs[0].type=1;morphs[0].vertexEntries=offsets.data();morphs[0].offsetCount=unsigned(offsets.size());
    morphs[6].type=0;morphs[6].groupEntries=refs;morphs[6].groupCount=6;
    for(unsigned i=0;i<count;++i) {
        base[i].vertexIndex=i;offsets[i].vertexIndex=i;
        for(unsigned c=0;c<3;++c){base[i].offset[c]=float(i%37)*.125f;offsets[i].offset[c]=float(int(i%11)-5)*.0625f;}
    }
    offsets[count]={count/2,{16777216.f,1,2}};
    offsets[count+1]={count/2,{-16777216.f,-1,3}};
    offsets[count+2]={count+100,{1,2,3}};
    for(unsigned family=0;family<5;++family) {
        uvBase[family].resize(count);uvOffsets[family].resize(count+3);
        for(unsigned i=0;i<count;++i) {
            auto& b=uvBase[family][i];auto& d=uvOffsets[family][i];b.vertexIndex=d.vertexIndex=int(i);
            for(unsigned c=0;c<4;++c){b.offset[c]=float((i+c)%31)*.125f;d.offset[c]=float(int((i+c)%7)-3)*.0625f;}
        }
        uvOffsets[family][count]={int(count/2),{16777216.f,1,2,3}};
        uvOffsets[family][count+1]={int(count/2),{-16777216.f,-1,-2,-3}};
        uvOffsets[family][count+2]={-1,{1,1,1,1}};
        mdl::UvMorphTables(model).byFamily[family]=uvBase[family].data();
        mdl::UvMorphCounts(model).byFamily[family]=count;
        auto& morph=morphs[family+1];morph.type=3+family;
        morph.uvEntries[family]=uvOffsets[family].data();morph.uvCounts[family]=count+3;
    }
    GpuModelInput actual;
    PackedVertexHistory history;
    std::vector<gpu::Vertex> incremental;
    for(unsigned pose=0;pose<6;++pose) {
        const float direct=pose==0||pose==5?0.f:float(int(pose)-2)*.25f;
        const float group=pose==0||pose==5?0.f:float(pose)*-.125f;
        for(unsigned i=0;i<6;++i)morphs[i].value=direct;
        morphs[6].value=group;
        std::vector<float> expected(std::size_t(count)*fields);
        for(unsigned i=0;i<count;++i) {
            auto* p=expected.data()+std::size_t(i)*fields;
            std::memcpy(p,base[i].offset,12);
            for(unsigned f=0;f<5;++f)std::memcpy(p+(f?5+(f-1)*4:3),uvBase[f][i].offset,(f?4:2)*4);
        }
        const auto accumulate=[&](unsigned morph,float weight,float factor) {
            if(morph==0)for(const auto& e:offsets){if(e.vertexIndex>=count)continue;
                for(unsigned c=0;c<3;++c)expected[std::size_t(e.vertexIndex)*fields+c]+=e.offset[c]*weight*factor;}
            else for(const auto& e:uvOffsets[morph-1]){if(e.vertexIndex<0||unsigned(e.vertexIndex)>=count)continue;
                for(unsigned c=0;c<(morph==1?2u:4u);++c)
                    expected[std::size_t(e.vertexIndex)*fields+(morph==1?3:5+(morph-2)*4)+c]+=e.offset[c]*weight*factor;}
        };
        if(direct!=0)for(unsigned morph=0;morph<6;++morph)accumulate(morph,direct,1);
        if(group!=0){accumulate(0,group,.5f);accumulate(0,group,-.25f);accumulate(1,group,.75f);accumulate(5,group,-.5f);}
        if (pose) {
            RefreshGpuVertexMorphs(model, &changes);
            Check(history.UpdateMorphs(incremental, 0, *record, pose+1, &changes),
                  "grouped UV changes and their reset require a non-position update");
            Check(!changes.Sparse() && history.LastMorphScanCount() == count,
                  "dense targets compare all vertices even after a sparse model");
        }
        Check(PrepareGpuModelInput(app.get(),model,world,actual,true),"prepare large parallel geometry morph fixture");
        if (!pose) history.Update(incremental, 0, actual.vertices.data(), count, 1);
        Check(!std::memcmp(incremental.data(), actual.vertices.data(), count*sizeof(gpu::Vertex)),
              "incremental PMX positions, UVs and all static fields match full packing");
        std::vector<gpu::Vertex> bind;
        Check(PrepareGpuBindVertices(model, bind) && bind.size() == count, "capture authored GPU vertices");
        for (unsigned i = 0; i < count; ++i) {
            Check(!std::memcmp(bind[i].position, base[i].offset, 12) &&
                  !std::memcmp(bind[i].uv, uvBase[0][i].offset, 8), "bind position and UV ignore pose");
            for (unsigned f = 0; f < 4; ++f)
                Check(!std::memcmp(bind[i].additionalUv[f], uvBase[f + 1][i].offset, 16),
                      "bind additional UV ignores pose");
        }
        const auto saved = base[0].vertexIndex;
        base[0].vertexIndex = count;
        const auto* original = bind.data();
        Check(!PrepareGpuBindVertices(model, bind) && bind.data() == original, "reject invalid bind table atomically");
        base[0].vertexIndex = saved;
        for(unsigned i=0;i<count;++i) {
            const auto* p=expected.data()+std::size_t(i)*fields;const auto& v=actual.vertices[i];
            Check(!std::memcmp(p,v.position,12)&&!std::memcmp(p+3,v.uv,8),"parallel position and UV results retain serial bits");
            for(unsigned f=0;f<4;++f)Check(!std::memcmp(p+5+f*4,v.additionalUv[f],16),"parallel additional UV retains serial bits");
        }
    }
    std::puts("PASS parallel morph geometry: 6 poses x 65539 vertices, duplicate/group/UV/reset coverage");
}

static void CheckSparseMorphUpdates(bool pmx, MorphVertexChanges& changes) {
    // Both ends share a block with an adjacent model. Local vertex 1 is
    // the first vertex of the second absolute block.
    constexpr unsigned first = gpu::kVertexBlockSize - 1, count = 2*gpu::kVertexBlockSize + 4;
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{};
    auto record = std::make_unique<mdl::ModelRecord>();
    auto* model = reinterpret_cast<unsigned char*>(record.get());
    std::vector<mdl::PmdVertex> pmd(count);
    std::vector<mdl::PmxVertex> pmxVertices(count);
    mdl::BoneRecord bone{};
    mdl::ModelMaterialRecord material{};
    float world[16]{};
    world[0] = world[5] = world[10] = world[15] = 1;
    std::memcpy(bone.matInit, world, sizeof(world));
    record->boneCount = record->materialCount = record->loadComplete = 1;
    record->boneTable = &bone;
    record->materials = &material;
    record->vertexCount = count;
    record->physicsMode = pmx ? 2 : 0;
    record->rawVertices = pmx ? nullptr : pmd.data();
    record->pmxVertices = pmx ? pmxVertices.data() : nullptr;
    pmd.front().weightPercent = 35;
    pmd.front().uv[0] = .625f;
    pmxVertices.front().edgeScale = .75f;
    pmxVertices.front().normal[2] = -1;
    mdl::PmdVertexMorphEntry base[] = {{0,{2,3,4}}, {count-1,{1,0,0}}};
    mdl::PmdVertexMorphEntry delta[] = {{0,{1,2,3}}, {count-1,{4,5,6}}, {count,{7,8,9}}};
    mdl::MorphRecord morphs[3]{};
    record->morphs = morphs;
    record->morphCount = pmx ? 3 : 2;
    record->morph0Table = base;
    record->morph0Count = 2;
    morphs[1].type = 1;
    morphs[1].vertexEntries = delta;
    morphs[1].offsetCount = 3;
    mdl::PmxUvMorphEntry uvBase{1, {1,2,3,4}}, uvDelta{1, {3,5,7,9}};
    if (pmx) {
        record->pmxAdditionalUvCount = 2;
        record->uvMorphTables.byFamily[2] = &uvBase;
        record->uvMorphCounts.byFamily[2] = 1;
        morphs[2].type = 5;
        morphs[2].uvEntries[2] = &uvDelta;
        morphs[2].uvCounts[2] = 1;
    }

    PackedVertexHistory history;
    GpuModelInput full;
    std::vector<gpu::Vertex> expected(first+count+1), incremental;
    expected[first-1].position[0] = 37.f;
    expected.back().material = 77;
    const auto repack = [&] {
        Check(PrepareGpuModelInput(app.get(), model, world, full, true), "pack sparse reference model");
        for (auto& vertex : full.vertices) RebaseGpuVertex(vertex, 1, 4, 9);
        std::memcpy(expected.data()+first, full.vertices.data(), count*sizeof(gpu::Vertex));
    };
    repack();
    history.Update(incremental, 0, expected.data(), expected.size(), 1);
    const auto update = [&](unsigned revision, bool uvChanged, const std::vector<uint64_t>& blocks) {
        RefreshGpuVertexMorphs(model, &changes);
        Check(history.UpdateMorphs(incremental, first, *record, revision, &changes) == uvChanged,
              "distinguish position-only updates from UV edits");
        Check(changes.Sparse() && history.LastMorphScanCount() == (pmx ? 3u : 2u),
              "sparse updates visit each valid restored position and UV once");
        Check(history.Blocks() == blocks, "only changed absolute blocks advance their revisions");
        repack();
        Check(!std::memcmp(incremental.data(), expected.data(), expected.size()*sizeof(gpu::Vertex)),
              "incremental update preserves rebased attributes and adjacent vertices");
    };
    morphs[1].value = .5f;
    update(2, false, {2,1,1,2});
    update(3, false, {2,1,1,2});
    morphs[1].value = 0.f;
    update(4, false, {4,1,1,4});
    if (pmx) {
        morphs[2].value = .25f;
        update(5, true, {4,5,1,4});
        morphs[2].value = 0.f;
        update(6, true, {4,6,1,4});
    }
    record->morphCount = record->morph0Count = 0;
    record->uvMorphCounts = {};
    RefreshGpuVertexMorphs(model, &changes);
    Check(!history.UpdateMorphs(incremental, first, *record, 7, &changes) && !history.LastMorphScanCount(),
          "empty targets discard the previous model's scan set");

    record->morphCount = 2;
    morphs[1].value = .5f;
    if (!pmx) {
        // PMD still accumulates offsets when its base pointer is valid but the table is empty.
        RefreshGpuVertexMorphs(model, &changes);
        Check(!history.UpdateMorphs(incremental, first, *record, 8, &changes) &&
              history.LastMorphScanCount() == 2 && incremental[first].position[0] == 2.5f &&
              incremental[first+count-1].position[0] == 3.f,
              "PMD active targets survive an empty restore table");
        return;
    }
    morphs[0].type = 2;
    morphs[1].type = 8;
    RefreshGpuVertexMorphs(model, &changes);
    Check(changes.Count() == count && changes.Sparse() && changes.Words().empty() &&
          !history.UpdateMorphs(incremental, first, *record, 8, &changes) && !history.LastMorphScanCount(),
          "bone and material morphs skip both bitmap and vertex scans");
    record->vertexCount = count-1;
    incremental[first].position[0] = -1;
    Check(!history.UpdateMorphs(incremental, first, *record, 9, &changes) &&
          history.LastMorphScanCount() == count-1 && incremental[first].position[0] == 2.f,
          "empty change set with a mismatched vertex count still uses a full scan");

    record->vertexCount = count;
    record->morphCount = 3;
    record->uvMorphCounts.byFamily[2] = 1;
    morphs[2].value = .25f;
    RefreshGpuVertexMorphs(model, &changes);
    Check(history.UpdateMorphs(incremental, first, *record, 10, &changes) &&
          history.LastMorphScanCount() == 1 && incremental[first+1].additionalUv[1][0] == 1.75f,
          "UV-only restore entries resume sparse marking after an empty change set");
}

static void CheckParallelSparseMorphs(MorphVertexChanges& changes) {
    // The halfway split of this mesh is vertex 32769, inside a mask word.
    // Restore both sides, duplicate a target and exercise the final short word.
    constexpr unsigned count = 65539, first = 11, strideTargets = 16384;
    constexpr unsigned extra = count-4, untouched = count-3;
    auto record = std::make_unique<mdl::ModelRecord>();
    auto* model = reinterpret_cast<unsigned char*>(record.get());
    std::vector<mdl::PmxVertex> vertices(count);
    std::vector<mdl::PmdVertexMorphEntry> base;
    for (unsigned i = 0; i < strideTargets; ++i) base.push_back({4*i, {1,2,3}});
    for (unsigned i : {32767u, 32768u, 32769u, 32770u, count-1, count+1})
        base.push_back({i, {1,2,3}});
    mdl::PmdVertexMorphEntry offsets[] = {
        {32767,{2,0,0}}, {32769,{2,0,0}}, {32770,{2,0,0}}, {count-1,{2,0,0}},
        {extra,{1,0,0}}, {extra,{3,0,0}}, {count,{100,0,0}}
    };
    mdl::PmxUvMorphEntry uvBase[] = {{127,{1,2,3,4}}, {32769,{}}, {-1,{}}};
    mdl::PmxUvMorphEntry uvOffsets[] = {{127,{0,0,0,2}}, {int(count-2),{0,0,0,4}}, {-1,{}}, {int(count),{}}};
    mdl::PmxGroupMorphEntry refs[] = {{1,1.f}, {2,.5f}, {-1,1.f}};
    mdl::MorphRecord morphs[4]{};
    morphs[1].type = 1;
    morphs[1].vertexEntries = offsets;
    morphs[1].offsetCount = unsigned(std::size(offsets));
    morphs[2].type = 7;
    morphs[2].uvEntries[4] = uvOffsets;
    morphs[2].uvCounts[4] = int(std::size(uvOffsets));
    morphs[3].type = 0;
    morphs[3].groupEntries = refs;
    morphs[3].groupCount = int(std::size(refs));
    record->physicsMode = 2;
    record->vertexCount = count;
    record->pmxVertices = vertices.data();
    record->pmxAdditionalUvCount = 4;
    record->morphs = morphs;
    record->morphCount = unsigned(std::size(morphs));
    record->morph0Table = base.data();
    record->morph0Count = unsigned(base.size());
    record->uvMorphTables.byFamily[4] = uvBase;
    record->uvMorphCounts.byFamily[4] = int(std::size(uvBase));

    PackedVertexHistory sparse, full;
    std::vector<gpu::Vertex> initial(first+count+1), actual, expected;
    initial[first-1].position[0] = 13;
    initial[first+untouched].position[1] = vertices[untouched].position[1] = 17;
    initial.back().uv[0] = 29;
    sparse.Update(actual, 0, initial.data(), initial.size(), 1);
    full.Update(expected, 0, initial.data(), initial.size(), 1);
    for (unsigned step = 0; step < 8; ++step) {
        const bool active = step%2 == 0;
        morphs[3].value = active ? .5f : 0.f;
        // The two extra targets lack restore entries. Evaluate exactly once
        // so the full scan cannot accumulate their offsets a second time.
        RefreshGpuVertexMorphs(model, &changes);
        Check(sparse.UpdateMorphs(actual, first, *record, step+2, &changes) &&
              full.UpdateMorphs(expected, first, *record, step+2),
              "grouped sparse UV writes and resets reach both histories");
        // Four more distinct positions and one UV-only restore. The group
        // touches one additional position and one additional UV when active.
        Check(changes.Sparse() && sparse.LastMorphScanCount() == strideTargets+5+(active ? 2u : 0u),
              "parallel sparse scan counts the union of valid targets exactly once");
        Check(full.LastMorphScanCount() == count && sparse.Blocks() == full.Blocks() &&
              !std::memcmp(actual.data(), expected.data(), actual.size()*sizeof(gpu::Vertex)),
              "sparse and full scans agree on every byte and absolute block revision");
        Check(actual[first+32769].position[0] == (active ? 2.f : 1.f) &&
              actual[first+count-1].position[0] == (active ? 2.f : 1.f) &&
              actual[first+127].additionalUv[3][3] == (active ? 4.5f : 4.f) &&
              actual[first+extra].position[0] == 2.f*(step/2+1) &&
              actual[first+count-2].additionalUv[3][3] == float(step/2+1) &&
              actual[first+untouched].position[1] == 17.f,
              "word boundaries, tail, unbased targets and untouched neighbors stay correct");
    }
    std::puts("PASS parallel sparse PMX morph scans, duplicate targets, active-only writes and resets");
}

int main() {
    MorphVertexChanges changes;
    CheckParallelSparseMorphs(changes);
    CheckParallelGeometryMorphs(changes);
    CheckSparseMorphUpdates(false, changes);
    CheckSparseMorphUpdates(true, changes);
    std::puts("PASS incremental PMD/PMX morph packing, shared blocks, UV-only changes and reset");
    auto model = std::make_unique<mdl::ModelRecord>();
    auto* bytes = reinterpret_cast<unsigned char*>(model.get());
    std::array<mdl::BoneRecord, 128> bones{};
    std::array<mdl::MorphRecord, 3> morphs{};
    std::array<mdl::PmxBoneMorphEntry, 2> offsets{};
    // Only two entries, both referencing the final bone. The old allocation
    // held two records but the physics pass wrote record 127 into another heap
    // allocation. Repeated entries must also accumulate/apply only once.
    for (auto& entry : offsets) {
        entry.boneIndex = 127;
        entry.translation[0] = 2.f;
        entry.rotation[3] = 1.f;
    }
    mdl::PmxGroupMorphEntry refs[] = {{0, .5f}, {-1, 1.f}, {99, 1.f}};
    mdl::PmxBoneMorphEntry invalid{};
    invalid.boneIndex = 128; invalid.rotation[3] = 1.f;
    morphs[0].type = 2; morphs[0].value = .5f;
    morphs[0].boneCount = 2; morphs[0].boneEntries = offsets.data();
    morphs[1].type = 0; morphs[1].value = .5f;
    morphs[1].groupCount = 3; morphs[1].groupEntries = refs;
    morphs[2].type = 2; morphs[2].value = 1.f;
    morphs[2].boneCount = 1; morphs[2].boneEntries = &invalid;
    model->boneCount = static_cast<unsigned>(bones.size());
    model->boneTable = bones.data();
    model->morphs = morphs.data(); model->morphCount = 3;
    model->physicsMode = 2;
    model->maxBoneLayer = -1; // Isolate accumulation from the transform/IK solver.
    for (auto& bone : bones) bone.rotQuat[3] = 1.f;
    for (int reload = 0; reload < 20; ++reload) {
        InitializeBoneMorphOffsets(bytes); // Same allocation path as LoadPMX.
        Check(mdl::BoneMorphOffsetCount(bytes) == 128, "work pool covers every bone index");
        for (int frame = 0; frame < 4; ++frame) {
            ModelApplyMorphs(bytes);
            SetPhysicsMode(bytes, 0, nullptr, 0);
            Check(std::abs(bones[127].physicsOffset[0] - 3.f) < 1e-6f,
                  "direct and grouped morphs combine once on a sparse high-index bone");
            Check(bones[0].physicsOffset[0] == 0.f && bones[126].physicsOffset[0] == 0.f,
                  "unaffected bones stay at rest");
            Check(bones[127].physicsQuat[3] == 1.f, "identity rotation survives repeated frames");
        }
    }
    morphs[0].value = morphs[1].value = morphs[2].value = 0.f;
    ModelApplyMorphs(bytes); SetPhysicsMode(bytes, 0, nullptr, 0);
    Check(bones[127].physicsOffset[0] == 0.f, "zero morph weights reset previous offsets");
    model->morphCount = 0;
    InitializeBoneMorphOffsets(bytes);
    Check(!mdl::BoneMorphOffsets(bytes) && mdl::BoneMorphOffsetCount(bytes) == 0,
          "reload without bone morphs clears old work storage");
    std::puts("Bone morph runtime regressions passed");
}
