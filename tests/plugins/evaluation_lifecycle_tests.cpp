#include "manager.hpp"
#include "evaluation_store.hpp"
#include <mms/bone_motion_curve.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

// This manager-only fixture has no renderer or viewport device.
namespace mikumikustudio { bool D3D12NativeAvailable() { return false; } }

using namespace mikumikustudio::plugins;
namespace fs = std::filesystem;
static unsigned checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #x); } while (false)
static size_t Count(const std::vector<std::string>& logs, const char* marker) {
    return size_t(std::count_if(logs.begin(), logs.end(), [&](const auto& line) { return line.find(marker) != std::string::npos; }));
}
struct Gate {
    HANDLE entered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    HANDLE proceed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    ~Gate() { if (entered) CloseHandle(entered); if (proceed) CloseHandle(proceed); }
};
enum class GateKind { Bone, BoneCurve, Morph, Display, Parent, ParentState, Scene, MeshSource, MeshFrame, MaterialFrame, ReferenceSource };
static std::shared_ptr<EvaluationStore> Store(std::shared_ptr<Gate> gate = {}, GateKind kind = GateKind::Bone,
                                            bool legacy = false, uint32_t supported = 7) {
    EvaluationStore::CaptureChannels capture = [gate, kind](const MmsEvaluationSourceQueryV1& query, uint32_t channels, uint64_t budget,
        std::shared_ptr<const EvaluationData>& out) -> MmsResult {
        if (query.object.id.lo != 11 || query.object.id.hi != 22 || query.object.generation != 1) return MMS_E_STALE;
        if (budget < 1024) return MMS_E_MEMORY;
        auto data = std::make_shared<EvaluationData>();
        data->object = query.object; data->hostRevision = 77; data->retainedBytes = 1024;
        data->channels = channels;
        if (channels & MMS_EVALUATION_CAP_BONE_CHANNELS) {
            data->bones.push_back({Header<MmsEvaluationBoneV1>(), {33, 44}, MMS_EVALUATION_BONE_LOCAL, 0});
            if (kind == GateKind::BoneCurve) {
                using Tracks = std::array<mikumikustudio::animation_curve::Track, MMS_BONE_CURVE_AXIS_COUNT>;
                auto tracks = std::make_shared<Tracks>();
                for (auto& track : *tracks) track.keys.push_back({0, 1.0});
                (*tracks)[4].keys.push_back({17, 721.125});
                data->boneCurves = [gate, tracks](uint32_t index, bool& quaternion) -> const Tracks* {
                    if (index) return nullptr;
                    SetEvent(gate->entered);
                    if (WaitForSingleObject(gate->proceed, 15000) != WAIT_OBJECT_0) return nullptr;
                    quaternion = true;
                    return tracks.get();
                };
            }
            data->sample = [gate, kind](uint32_t index, double frame, MmsBoneChannelsV1& sample) -> MmsResult {
                if (index != 0) return MMS_E_NOT_FOUND;
                if (gate && kind == GateKind::Bone) {
                    SetEvent(gate->entered);
                    if (WaitForSingleObject(gate->proceed, 15000) != WAIT_OBJECT_0) return MMS_E_FAILED;
                }
                sample = {}; sample.h = Header<MmsBoneChannelsV1>();
                sample.position[0] = float(frame); sample.position[1] = 2; sample.position[2] = 3;
                sample.rotation[3] = 1; sample.scale[0] = sample.scale[4] = sample.scale[8] = 1;
                sample.flags = MMS_EVALUATION_PHYSICS_DISABLED; return MMS_OK;
            };
        }
        if (channels & MMS_EVALUATION_CAP_MORPH_WEIGHTS) {
            data->morphs.push_back({Header<MmsEvaluationMorphV1>(), {55, 66}, MMS_MORPH_VERTEX, 0});
            data->sampleMorph = [gate, kind](uint32_t index, double frame, MmsMorphWeightV1& sample) -> MmsResult {
                if (index != 0) return MMS_E_NOT_FOUND;
                if (gate && kind == GateKind::Morph) {
                    SetEvent(gate->entered);
                    if (WaitForSingleObject(gate->proceed, 15000) != WAIT_OBJECT_0) return MMS_E_FAILED;
                }
                sample = {Header<MmsMorphWeightV1>(), float(frame - 2), 0}; return MMS_OK;
            };
        }
        if (channels & MMS_EVALUATION_CAP_DISPLAY) {
            data->ik.push_back({Header<MmsEvaluationIkV1>(), {33, 44}});
            data->selectors.push_back({Header<MmsEvaluationSelectorV1>(), {}, MMS_EVALUATION_SELECTOR_GLOBAL, 0});
            data->selectors.push_back({Header<MmsEvaluationSelectorV1>(), {33, 44}, 0, 0});
            data->sampleVisibility = [gate, kind](double, MmsDisplayStateV1& out) -> MmsResult {
                if (gate && kind == GateKind::Display) {
                    SetEvent(gate->entered);
                    if (WaitForSingleObject(gate->proceed, 15000) != WAIT_OBJECT_0) return MMS_E_FAILED;
                }
                out = {Header<MmsDisplayStateV1>(), 197, 0}; return MMS_OK;
            };
            data->sampleIk = [](uint32_t index, double, MmsIkStateV1& out) -> MmsResult {
                if (index != 0) return MMS_E_NOT_FOUND;
                out = {Header<MmsIkStateV1>(), 255, 0}; return MMS_OK;
            };
            data->sampleParent = [gate, kind](uint32_t index, double frame, MmsParentSelectionV1& out) -> MmsResult {
                if (index > 1) return MMS_E_NOT_FOUND;
                if (gate && kind == GateKind::Parent) {
                    SetEvent(gate->entered);
                    if (WaitForSingleObject(gate->proceed, 15000) != WAIT_OBJECT_0) return MMS_E_FAILED;
                }
                out = {}; out.h = Header<MmsParentSelectionV1>();
                if (frame < 3) { out.windowEnd = 4; return MMS_OK; }
                out.target = {{77, 88}, frame == 3 ? 0u : 2u}; // Invalid trusted result at frame 3.
                out.bone = {99, 111}; out.flags = MMS_EVALUATION_PARENT_ACTIVE;
                out.windowStart = frame == 3 ? 0 : 4;
                out.windowEnd = frame < 4 ? 4 : (frame < 20 ? 20 : 0);
                return MMS_OK;
            };
            data->sampleParentState = [gate, kind, legacyParent=data->sampleParent](uint32_t index, double frame, MmsParentStateV1& out) -> MmsResult {
                if (index > 1) return MMS_E_NOT_FOUND;
                if (gate && kind == GateKind::ParentState) {
                    SetEvent(gate->entered);
                    if (WaitForSingleObject(gate->proceed, 15000) != WAIT_OBJECT_0) return MMS_E_FAILED;
                }
                out = {}; out.h = Header<MmsParentStateV1>();
                if (frame >= 30) { out.kind = MMS_EVALUATION_PARENT_GROUND; out.windowStart = 30; return MMS_OK; }
                MmsParentSelectionV1 old{}; const auto status = legacyParent(index, frame, old); if (status) return status;
                out.target = old.target; out.bone = old.bone; out.windowStart = old.windowStart; out.windowEnd = old.windowEnd;
                out.kind = old.flags ? MMS_EVALUATION_PARENT_MODEL : MMS_EVALUATION_PARENT_INHERIT;
                return MMS_OK;
            };
        }
        out = std::move(data); return MMS_OK;
    };
    if (kind == GateKind::MeshSource || kind == GateKind::MeshFrame || kind == GateKind::MaterialFrame || kind == GateKind::ReferenceSource) {
        EvaluationStore::CaptureScene mesh = [gate,kind](const MmsEvaluationSceneQueryV1&,uint64_t,
            std::shared_ptr<const EvaluationSceneSourceData>& out)->MmsResult {
            auto models=std::make_shared<EvaluationSceneModels>();models->push_back({{{11,22},1},{{33,44}}});
            auto data=std::make_shared<EvaluationSceneSourceData>();data->models=models;data->retainedBytes=8192;
            auto materialIds=std::make_shared<EvaluationMaterialIds>();
            if(kind==GateKind::MaterialFrame || kind==GateKind::ReferenceSource){materialIds->push_back({{55,66}});data->materialIds=materialIds;}
            if(kind==GateKind::ReferenceSource){
                data->references=[gate](uint32_t model,uint32_t index,MmsEvaluationMaterialReferencesV1& result)->MmsResult {
                    if(model||index)return MMS_E_NOT_FOUND;
                    if(gate){SetEvent(gate->entered);if(WaitForSingleObject(gate->proceed,15000)!=WAIT_OBJECT_0)return MMS_E_FAILED;}
                    result={};result.flags=MMS_EVALUATION_MATERIAL_FORMAT_PMX;result.texturePath[0]=0x9ad8;result.toonReference=0xfe;return MMS_OK;
                };
                data->toonTable=[](uint32_t model,MmsEvaluationToonTableV1& result)->MmsResult {
                    if(model)return MMS_E_NOT_FOUND;result={};result.modelDirectory[0]='D';result.fileNames[9][99]=0x81;return MMS_OK;
                };
            }
            data->meshInfo=[](uint32_t model,MmsEvaluationMeshInfoV1& v)->MmsResult {
                if(model)return MMS_E_NOT_FOUND;v={};v.object={{11,22},1};v.vertexCount=2;v.indexCount=3;v.materialCount=1;
                v.flags=MMS_EVALUATION_MESH_TOPOLOGY|MMS_EVALUATION_MESH_CPU_VERTICES;return MMS_OK;
            };
            data->meshIndex=[gate,kind](uint32_t,uint32_t index,uint32_t& out)->MmsResult {
                if(gate&&kind==GateKind::MeshSource){SetEvent(gate->entered);if(WaitForSingleObject(gate->proceed,15000)!=WAIT_OBJECT_0)return MMS_E_FAILED;}
                out=index==2?1:0;return MMS_OK;
            };
            data->meshMaterial=[](uint32_t,uint32_t,MmsEvaluationMeshMaterialV1& out)->MmsResult {out={};out.indexCount=3;return MMS_OK;};
            data->meshBindVertex=[](uint32_t,uint32_t index,MmsEvaluationMeshVertexV1& out)->MmsResult {out={};out.position[0]=float(index);return MMS_OK;};
            data->evaluate=[gate,kind,models,materialIds](const mikumikustudio::EvaluationTime&,uint64_t,uint64_t,std::shared_ptr<const EvaluationSceneFrameData>& result)->MmsResult {
                auto frame=std::make_shared<EvaluationSceneFrameData>();frame->models=models;frame->visibility={1};frame->retainedBytes=8192;
                frame->sample=[](uint32_t,uint32_t,MmsEvaluationScenePoseV1& pose)->MmsResult {pose={};return MMS_OK;};
                frame->meshVertexCounts={2};frame->meshAdditionalUvCounts={0};
                frame->meshVertex=[gate,kind](uint32_t,uint32_t index,MmsEvaluationMeshVertexV1& out)->MmsResult {
                    if(gate&&kind==GateKind::MeshFrame){SetEvent(gate->entered);if(WaitForSingleObject(gate->proceed,15000)!=WAIT_OBJECT_0)return MMS_E_FAILED;}
                    out={};out.position[0]=float(index+10);return MMS_OK;
                };
                if(kind==GateKind::MaterialFrame || kind==GateKind::ReferenceSource){
                    frame->materialIds=materialIds;
                    frame->material=[gate](uint32_t model,uint32_t index,MmsEvaluationMaterialV1& out)->MmsResult {
                        if(model||index)return MMS_E_NOT_FOUND;
                        if(gate){SetEvent(gate->entered);if(WaitForSingleObject(gate->proceed,15000)!=WAIT_OBJECT_0)return MMS_E_FAILED;}
                        out={};out.flags=MMS_EVALUATION_MATERIAL_FORMAT_PMX;out.nativeDiffuse[0]=.75f;out.diffuseMirrorAndAlpha[3]=.5f;return MMS_OK;
                    };
                }
                result=frame;return MMS_OK;
            };
            out=data;return MMS_OK;
        };
        if(kind==GateKind::ReferenceSource)
            return std::make_shared<EvaluationStore>(std::move(capture),supported,EvaluationStore::CaptureScene{},EvaluationStore::CaptureScene{},EvaluationStore::CaptureScene{},std::move(mesh));
        if(kind==GateKind::MaterialFrame)
            return std::make_shared<EvaluationStore>(std::move(capture),supported,EvaluationStore::CaptureScene{},EvaluationStore::CaptureScene{},std::move(mesh));
        return std::make_shared<EvaluationStore>(std::move(capture),supported,EvaluationStore::CaptureScene{},std::move(mesh));
    }
    if (kind == GateKind::Scene) {
        EvaluationStore::CaptureScene scene = [gate](const MmsEvaluationSceneQueryV1&, uint64_t,
                std::shared_ptr<const EvaluationSceneSourceData>& out) {
            auto models=std::make_shared<EvaluationSceneModels>();
            models->push_back({{{11,22},1},{{33,44}}});
            auto data=std::make_shared<EvaluationSceneSourceData>();data->models=models;data->retainedBytes=8192;
            data->evaluate=[gate,models](const mikumikustudio::EvaluationTime&,uint64_t,uint64_t,
                    std::shared_ptr<const EvaluationSceneFrameData>& result) {
                SetEvent(gate->entered);
                if(WaitForSingleObject(gate->proceed,15000)!=WAIT_OBJECT_0)return MMS_E_FAILED;
                auto frame=std::make_shared<EvaluationSceneFrameData>();frame->models=models;frame->visibility={1};frame->retainedBytes=8192;
                frame->sample=[](uint32_t,uint32_t,MmsEvaluationScenePoseV1& pose){pose={};return MMS_OK;};
                result=std::move(frame);return MMS_OK;
            };out=std::move(data);return MMS_OK;
        };
        return std::make_shared<EvaluationStore>(std::move(capture),supported,std::move(scene));
    }
    if (legacy) return std::make_shared<EvaluationStore>(EvaluationStore::Capture(
        [capture](const MmsEvaluationSourceQueryV1& query, uint64_t budget, std::shared_ptr<const EvaluationData>& out) {
            return capture(query, MMS_EVALUATION_CAP_BONE_CHANNELS, budget, out);
        }));
    if (supported == 3) return std::make_shared<EvaluationStore>(std::move(capture)); // Old default stays 3.
    return std::make_shared<EvaluationStore>(std::move(capture), supported);
}
static fs::path Package(const fs::path& plugins, const fs::path& fixture, const std::string& mode,
                        const std::string& dependency = {}) {
    const auto package = plugins / mode; CHECK(fs::create_directories(package));
    const auto filename = "evaluation-" + mode + ".dll";
    const auto dll = package / filename; CHECK(fs::copy_file(fixture, dll));
    std::ofstream out(package / "plugin.json", std::ios::binary);
    out << "{\"schemaVersion\":1,\"id\":\"org.example.evaluation-" << mode
        << "\",\"name\":\"Evaluation lifecycle\",\"version\":\"1.0.0\","
        "\"kind\":\"native\",\"abi\":{\"major\":1,\"minMinor\":0},\"entry\":\"" << filename
        << "\",\"architecture\":\"x64\",\"minWindows\":\"6.1.7601\",\"capabilities\":[\"scene.evaluate\"],"
        "\"requiresServices\":[{\"id\":\"mms.scene.evaluate\",\"major\":1,\"minMinor\":0}],\"dependencies\":[";
    if (!dependency.empty()) out << "{\"id\":\"" << dependency << "\",\"minVersion\":\"1.0.0\",\"maxVersionExclusive\":\"2.0.0\"}";
    out << "],\"nativeDependencies\":[],\"reloadPolicy\":\"restart\"}"; out.close(); CHECK(bool(out));
    return dll;
}
struct Probe {
    MmsEvaluationApiV1 api{};
    MmsHandle source = 0;
    MmsResult(MMS_CALL* query)(MmsEvaluationApiV1*) = nullptr;
    MmsResult(MMS_CALL* boneCurve)(MmsHandle, MmsBoneCurvePageV1*) = nullptr;
    MmsResult(MMS_CALL* parentState)(uint32_t, MmsTime, MmsParentStateV1*) = nullptr;
    MmsResult(MMS_CALL* parentLegacy)(uint32_t, MmsTime, MmsParentSelectionV1*) = nullptr;
    MmsResult(MMS_CALL* release)() = nullptr;
    uint32_t(MMS_CALL* stops)() = nullptr;
    explicit Probe(const fs::path& dll) {
        const auto module = GetModuleHandleW(dll.c_str()); CHECK(module != nullptr);
        using Get = MmsResult(MMS_CALL*)(MmsEvaluationApiV1*, MmsHandle*);
        const auto get = reinterpret_cast<Get>(GetProcAddress(module, "MmsEvaluationTestGet"));
        query = reinterpret_cast<decltype(query)>(GetProcAddress(module, "MmsEvaluationTestQuery"));
        boneCurve = reinterpret_cast<decltype(boneCurve)>(GetProcAddress(module, "MmsEvaluationTestBoneCurve"));
        parentState = reinterpret_cast<decltype(parentState)>(GetProcAddress(module, "MmsEvaluationTestParentState"));
        parentLegacy = reinterpret_cast<decltype(parentLegacy)>(GetProcAddress(module, "MmsEvaluationTestParentLegacy"));
        release = reinterpret_cast<decltype(release)>(GetProcAddress(module, "MmsEvaluationTestRelease"));
        stops = reinterpret_cast<decltype(stops)>(GetProcAddress(module, "MmsEvaluationTestStopCount"));
        CHECK(get && query && release && stops); CHECK(get(&api, &source) == MMS_OK && source);
        CHECK(boneCurve && parentState && parentLegacy);
        CHECK(api.h.size == sizeof(api) && api.h.major == 1 && !api.h.minor);
    }
};
static bool ValidSample(const MmsBoneChannelsV1& sample) {
    return sample.h.size == sizeof(sample) && sample.h.major == 1 && sample.h.minor == 0 &&
        sample.position[0] == 15 && sample.position[1] == 2 && sample.position[2] == 3 &&
        sample.rotation[0] == 0 && sample.rotation[1] == 0 && sample.rotation[2] == 0 && sample.rotation[3] == 1 &&
        sample.scale[0] == 1 && sample.scale[4] == 1 && sample.scale[8] == 1 &&
        sample.flags == MMS_EVALUATION_PHYSICS_DISABLED && sample.reserved == 0;
}
static bool ValidParent(const MmsParentSelectionV1& value) {
    return value.h.size == sizeof(value) && value.h.major == 1 && value.h.minor == 0 &&
        value.target.id.lo == 77 && value.target.id.hi == 88 && value.target.generation == 2 &&
        value.bone.lo == 99 && value.bone.hi == 111 && value.windowStart == 4 && value.windowEnd == 20 &&
        value.flags == MMS_EVALUATION_PARENT_ACTIVE && value.reserved == 0;
}
static bool ValidGround(const MmsParentStateV1& value) {
    return value.h.size == 64 && value.h.major == 1 && value.h.minor == 0 &&
        value.kind == MMS_EVALUATION_PARENT_GROUND && value.windowStart == 30 && value.windowEnd == 0 &&
        !value.target.id.lo && !value.target.id.hi && !value.target.generation && !value.bone.lo && !value.bone.hi && !value.reserved;
}
static void LiveReads(const Probe& probe, uint32_t expectedChannels = 7) {
    const bool legacy = expectedChannels == 1;
    auto api = probe.api;
    MmsEvaluationApiV1 repeated{}; CHECK(probe.query(&repeated) == MMS_OK);
    CHECK(!std::memcmp(&api, &repeated, sizeof(api)));
    const auto read = [&]() {
        MmsEvaluationCapsV1 caps{}; MmsEvaluationSourceInfoV1 info{}; MmsEvaluationBoneV1 bone{}; MmsBoneChannelsV1 sample{};
        MmsHandle retained = 0;
        if (api.getCapabilities(api.context, &caps) || caps.flags != expectedChannels ||
            api.describeSource(api.context, probe.source, &info) || info.object.id.lo != 11 || info.object.id.hi != 22 ||
            info.object.generation != 1 || !info.captureId || info.hostRevision != 77 || info.boneCount != 1 ||
            api.boneAt(api.context, probe.source, 0, &bone) || bone.id.lo != 33 || bone.id.hi != 44 || bone.flags != MMS_EVALUATION_BONE_LOCAL ||
            api.sampleBone(api.context, probe.source, bone.id, {1, 2}, &sample) || !ValidSample(sample) ||
            api.retain(api.context, probe.source, &retained) || !retained || retained == probe.source) return false;
        if (api.release(api.context, retained) != MMS_OK) return false;
        MmsEvaluationSourceInfoV1 full{};
        if (probe.api.describeSourceChannels(api.context, probe.source, &full) || full.captureId != info.captureId ||
            full.hostRevision != 77 || full.boneCount != 1 || full.morphCount != (legacy ? 0u : 1u) || full.flags != expectedChannels) return false;
        if (!legacy) {
            MmsEvaluationMorphV1 morph{}; MmsMorphWeightV1 weight{};
            if (probe.api.morphAt(api.context, probe.source, 0, &morph) || morph.id.lo != 55 || morph.id.hi != 66 ||
                morph.kind != MMS_MORPH_VERTEX ||
                probe.api.sampleMorph(api.context, probe.source, morph.id, {1, 2}, &weight) || weight.value != 13 ||
                probe.api.sampleMorph(api.context, probe.source, morph.id, {0, 1}, &weight) || weight.value != -2 ||
                weight.h.size != sizeof(weight) || weight.h.major != 1 || weight.h.minor != 0 || weight.reserved) return false;
        }
        MmsEvaluationSourceInfoV1 displayInfo{};
        const bool display = (expectedChannels & MMS_EVALUATION_CAP_DISPLAY) != 0;
        if (probe.api.describeSourceDisplay(api.context, probe.source, &displayInfo) ||
            displayInfo.h.size != sizeof(displayInfo) || displayInfo.h.major != 1 || displayInfo.h.minor ||
            displayInfo.reserved || !displayInfo.retainedBytes ||
            std::memcmp(&displayInfo, &info, sizeof(info)) || std::memcmp(&displayInfo, &full, sizeof(full)) ||
            displayInfo.captureId != info.captureId || displayInfo.hostRevision != 77 || displayInfo.flags != expectedChannels ||
            displayInfo.boneCount != full.boneCount || displayInfo.morphCount != full.morphCount ||
            displayInfo.ikCount != (display ? 1u : 0u) || displayInfo.selectorCount != (display ? 2u : 0u)) return false;
        if (display) {
            MmsEvaluationIkV1 ik{}; MmsEvaluationSelectorV1 selector{};
            MmsDisplayStateV1 visibility{}; MmsIkStateV1 enabled{}; MmsParentSelectionV1 parent{};
            if (probe.api.ikAt(api.context, probe.source, 0, &ik) || ik.bone.lo != 33 || ik.bone.hi != 44 ||
                probe.api.selectorAt(api.context, probe.source, 0, &selector) || selector.bone.lo || selector.bone.hi ||
                selector.flags != MMS_EVALUATION_SELECTOR_GLOBAL || selector.reserved ||
                probe.api.selectorAt(api.context, probe.source, 1, &selector) || selector.bone.lo != 33 || selector.bone.hi != 44 || selector.flags ||
                probe.api.sampleVisibility(api.context, probe.source, {1, 2}, &visibility) || visibility.visible != 197 || visibility.reserved ||
                probe.api.sampleIk(api.context, probe.source, 0, {1, 2}, &enabled) || enabled.enabled != 255 || enabled.reserved ||
                probe.api.sampleParent(api.context, probe.source, 0, {1, 2}, &parent) || !ValidParent(parent)) return false;
            if (probe.api.sampleParent(api.context, probe.source, 0, {0, 1}, &parent) || parent.flags ||
                parent.target.id.lo || parent.target.id.hi || parent.target.generation || parent.bone.lo || parent.bone.hi ||
                parent.windowStart || parent.windowEnd != 4) return false;
            std::memset(&parent, 0x5a, sizeof(parent)); const auto oldParent = parent;
            if (probe.api.sampleParent(api.context, probe.source, 0, {1, 10}, &parent) != MMS_E_FAILED ||
                std::memcmp(&parent, &oldParent, sizeof(parent))) return false;
            MmsParentStateV1 state{};
            // These exports execute plugin code on both sides of the host call.
            if (probe.parentState(0, {1, 1}, &state) || !ValidGround(state)) return false;
            if (probe.parentLegacy(0, {1, 1}, &parent) != MMS_E_UNSUPPORTED ||
                std::memcmp(&parent, &oldParent, sizeof(parent))) return false;
            if (probe.parentState(1, {1, 2}, &state) || state.kind != MMS_EVALUATION_PARENT_MODEL ||
                state.target.id.lo != 77 || state.target.id.hi != 88 || state.target.generation != 2 ||
                state.bone.lo != 99 || state.bone.hi != 111 || state.windowStart != 4 || state.windowEnd != 20 || state.reserved) return false;
            if (probe.parentState(0, {0, 1}, &state) || state.kind != MMS_EVALUATION_PARENT_INHERIT || state.windowStart || state.windowEnd != 4) return false;
            std::memset(&state, 0x5a, sizeof(state)); const auto oldState = state;
            if (probe.parentState(0, {1, 10}, &state) != MMS_E_FAILED || std::memcmp(&state, &oldState, sizeof(state))) return false;
        }
        return true;
    };
    CHECK(read());
    bool workerRead = false; MmsResult workerCapture = MMS_OK, channelCapture = MMS_OK; MmsHandle workerOut = 123, channelOut = 456;
    std::thread worker([&] {
        workerRead = read();
        const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), {{11, 22}, 1}, 0, 0, 0};
        workerCapture = api.createSource(api.context, &query, &workerOut);
        channelCapture = probe.api.createSourceChannels(api.context, &query, expectedChannels, &channelOut);
    }); worker.join();
    CHECK(workerRead); CHECK(workerCapture == MMS_E_THREAD && workerOut == 123);
    CHECK(channelCapture == MMS_E_THREAD && channelOut == 456);
    // Even on a channel-aware host, the unchanged V1 creator requests only bones.
    const MmsEvaluationSourceQueryV1 boneQuery{Header<MmsEvaluationSourceQueryV1>(), {{11, 22}, 1}, 0, 0, 0};
    MmsHandle boneOnly = 0;
    CHECK(api.createSource(api.context, &boneQuery, &boneOnly) == MMS_OK && boneOnly);
    MmsEvaluationSourceInfoV1 boneInfo{};
    CHECK(probe.api.describeSourceChannels(api.context, boneOnly, &boneInfo) == MMS_OK &&
        boneInfo.flags == MMS_EVALUATION_CAP_BONE_CHANNELS && boneInfo.boneCount == 1 && boneInfo.morphCount == 0);
    MmsMorphWeightV1 absent; std::memset(&absent, 0x5a, sizeof(absent)); const auto oldAbsent = absent;
    CHECK(probe.api.sampleMorph(api.context, boneOnly, {55, 66}, {1, 2}, &absent) == MMS_E_UNSUPPORTED &&
        !std::memcmp(&absent, &oldAbsent, sizeof(absent)));
    MmsParentStateV1 noDisplay; std::memset(&noDisplay, 0x5a, sizeof(noDisplay)); const auto oldNoDisplay = noDisplay;
    CHECK(probe.api.sampleParentState(api.context, boneOnly, 0, {1, 1}, &noDisplay) == MMS_E_UNSUPPORTED &&
        !std::memcmp(&noDisplay, &oldNoDisplay, sizeof(noDisplay)));
    CHECK(api.release(api.context, boneOnly) == MMS_OK);
    if (expectedChannels != 7) {
        MmsHandle unsupportedDisplay = 789;
        CHECK(probe.api.createSourceChannels(api.context, &boneQuery, MMS_EVALUATION_CAP_DISPLAY, &unsupportedDisplay) ==
            MMS_E_UNSUPPORTED && unsupportedDisplay == 789);
    }
    if (legacy) {
        const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), {{11, 22}, 1}, 0, 0, 0};
        MmsHandle unsupported = 777;
        CHECK(probe.api.createSourceChannels(api.context, &query, 3, &unsupported) == MMS_E_UNSUPPORTED && unsupported == 777);
    }
}
static void Retired(const Probe& probe, uint32_t supportedChannels = 7) {
    auto api = probe.api;
    const MmsEvaluationSourceQueryV1 query{Header<MmsEvaluationSourceQueryV1>(), {{11, 22}, 1}, 0, 0, 0};
    MmsHandle out = 123;
    CHECK(api.createSource(api.context, &query, &out) == MMS_E_NOT_READY && out == 123);
    CHECK(api.retain(api.context, probe.source, &out) == MMS_E_NOT_READY && out == 123);
    MmsEvaluationSourceInfoV1 info; std::memset(&info, 0x5a, sizeof(info)); const auto oldInfo = info;
    CHECK(api.describeSource(api.context, probe.source, &info) == MMS_E_NOT_READY && !std::memcmp(&info, &oldInfo, sizeof(info)));
    MmsEvaluationBoneV1 bone; std::memset(&bone, 0x5a, sizeof(bone)); const auto oldBone = bone;
    CHECK(api.boneAt(api.context, probe.source, 0, &bone) == MMS_E_NOT_READY && !std::memcmp(&bone, &oldBone, sizeof(bone)));
    MmsBoneChannelsV1 sample; std::memset(&sample, 0x5a, sizeof(sample)); const auto oldSample = sample;
    CHECK(api.sampleBone(api.context, probe.source, {33, 44}, {1, 2}, &sample) == MMS_E_NOT_READY && !std::memcmp(&sample, &oldSample, sizeof(sample)));
    MmsEvaluationCapsV1 caps; std::memset(&caps, 0x5a, sizeof(caps)); const auto oldCaps = caps;
    CHECK(api.getCapabilities(api.context, &caps) == MMS_E_NOT_READY && !std::memcmp(&caps, &oldCaps, sizeof(caps)));
    MmsEvaluationApiV1 table; std::memset(&table, 0x5a, sizeof(table)); const auto oldTable = table;
    CHECK(probe.query(&table) == MMS_E_NOT_READY && !std::memcmp(&table, &oldTable, sizeof(table)));
    CHECK(probe.api.createSourceChannels(api.context, &query, supportedChannels, &out) == MMS_E_NOT_READY && out == 123);
    MmsEvaluationSourceInfoV1 full; std::memset(&full, 0x5a, sizeof(full)); const auto oldFull = full;
    CHECK(probe.api.describeSourceChannels(api.context, probe.source, &full) == MMS_E_NOT_READY && !std::memcmp(&full, &oldFull, sizeof(full)));
    MmsEvaluationMorphV1 morph; std::memset(&morph, 0x5a, sizeof(morph)); const auto oldMorph = morph;
    CHECK(probe.api.morphAt(api.context, probe.source, 0, &morph) == MMS_E_NOT_READY && !std::memcmp(&morph, &oldMorph, sizeof(morph)));
    MmsMorphWeightV1 weight; std::memset(&weight, 0x5a, sizeof(weight)); const auto oldWeight = weight;
    CHECK(probe.api.sampleMorph(api.context, probe.source, {55, 66}, {1, 2}, &weight) == MMS_E_NOT_READY && !std::memcmp(&weight, &oldWeight, sizeof(weight)));
    MmsEvaluationSourceInfoV1 displayInfo; std::memset(&displayInfo, 0x5a, sizeof(displayInfo)); const auto oldDisplayInfo = displayInfo;
    CHECK(probe.api.describeSourceDisplay(api.context, probe.source, &displayInfo) == MMS_E_NOT_READY && !std::memcmp(&displayInfo, &oldDisplayInfo, sizeof(displayInfo)));
    MmsEvaluationIkV1 ik; std::memset(&ik, 0x5a, sizeof(ik)); const auto oldIk = ik;
    CHECK(probe.api.ikAt(api.context, probe.source, 0, &ik) == MMS_E_NOT_READY && !std::memcmp(&ik, &oldIk, sizeof(ik)));
    MmsEvaluationSelectorV1 selector; std::memset(&selector, 0x5a, sizeof(selector)); const auto oldSelector = selector;
    CHECK(probe.api.selectorAt(api.context, probe.source, 0, &selector) == MMS_E_NOT_READY && !std::memcmp(&selector, &oldSelector, sizeof(selector)));
    MmsDisplayStateV1 visibility; std::memset(&visibility, 0x5a, sizeof(visibility)); const auto oldVisibility = visibility;
    CHECK(probe.api.sampleVisibility(api.context, probe.source, {1, 2}, &visibility) == MMS_E_NOT_READY && !std::memcmp(&visibility, &oldVisibility, sizeof(visibility)));
    MmsIkStateV1 enabled; std::memset(&enabled, 0x5a, sizeof(enabled)); const auto oldEnabled = enabled;
    CHECK(probe.api.sampleIk(api.context, probe.source, 0, {1, 2}, &enabled) == MMS_E_NOT_READY && !std::memcmp(&enabled, &oldEnabled, sizeof(enabled)));
    MmsParentSelectionV1 parent; std::memset(&parent, 0x5a, sizeof(parent)); const auto oldParent = parent;
    CHECK(probe.api.sampleParent(api.context, probe.source, 0, {1, 2}, &parent) == MMS_E_NOT_READY && !std::memcmp(&parent, &oldParent, sizeof(parent)));
    MmsParentStateV1 state; std::memset(&state, 0x5a, sizeof(state)); const auto oldState = state;
    CHECK(probe.parentState(0, {1, 1}, &state) == MMS_E_NOT_READY && !std::memcmp(&state, &oldState, sizeof(state)));
    MmsBoneCurvePageV1 page{Header<MmsBoneCurvePageV1>(), {33, 44}, 4};
    page.keys[0].value = 123.5;
    const auto oldPage = page;
    CHECK(probe.boneCurve(probe.source, &page) == MMS_E_NOT_READY && !std::memcmp(&page, &oldPage, sizeof(page)));
}
static void RunCase(const fs::path& root, const fs::path& fixture, const std::string& mode) {
    const auto base = root / mode; const auto dll = Package(base / "PLUGINS", fixture, mode);
    const bool legacy = mode == "legacy";
    const uint32_t channels = legacy ? 1u : (mode == "default-channels" ? 3u : 7u);
    auto store = Store({}, GateKind::Bone, legacy, channels);
    auto logs = std::make_shared<std::vector<std::string>>();
    // The shared log remains valid if a deliberately invalid create forces
    // Manager to retain itself and its callback context until process exit.
    Manager manager(base / "data", [logs](const auto& s) { logs->push_back(s); std::cout << s << '\n'; }, {}, false, {}, false, store);
    manager.Load(base / "PLUGINS");
    CHECK(Count(*logs, "EVALUATION_NEGOTIATION_PASS") == 1 && Count(*logs, "EVALUATION_SOURCE_CREATED") == 1);
    const bool failed = mode == "failnull" || mode == "failinstance";
    const auto status = manager.Status(); CHECK(status.size() == 1 && status[0].stage == (failed ? "stopping" : "started"));
    Probe probe(dll);
    if (!failed) LiveReads(probe, channels);
    CHECK(!manager.Stop()); CHECK(GetModuleHandleW(dll.c_str()) != nullptr);
    CHECK(Count(*logs, "EVALUATION_DESTROY") == 0);
    CHECK(probe.stops() == (failed ? 0u : 1u));
    Retired(probe, channels);
    MmsResult released = MMS_E_FAILED; std::thread worker([&] { released = probe.release(); }); worker.join();
    CHECK(released == MMS_OK);
    if (mode == "failinstance") {
        // A plugin returning a failed create with a nonnull instance violates
        // the ABI. Host policy pins it rather than calling unvalidated teardown.
        CHECK(!manager.Stop()); CHECK(GetModuleHandleW(dll.c_str()) != nullptr);
        CHECK(probe.stops() == 0 && Count(*logs, "EVALUATION_DESTROY") == 0);
    } else {
        CHECK(manager.Stop()); CHECK(GetModuleHandleW(dll.c_str()) == nullptr);
        CHECK(Count(*logs, "EVALUATION_DESTROY") == (failed ? 0u : 1u));
    }
    std::cout << mode << " PASS\n";
}
static void DependencyShutdown(const fs::path& root, const fs::path& fixture) {
    const auto base = root / "dependency";
    const auto baseDll = Package(base / "PLUGINS", fixture, "base");
    const auto dependentDll = Package(base / "PLUGINS", fixture, "dependent", "org.example.evaluation-base");
    auto store = Store(); std::vector<std::string> logs;
    Manager manager(base / "data", [&](const auto& s) { logs.push_back(s); }, {}, false, {}, false, store);
    manager.Load(base / "PLUGINS"); CHECK(Count(logs, "EVALUATION_START") == 2);
    Probe first(baseDll), second(dependentDll);
    CHECK(!manager.Stop()); CHECK(first.stops() == 0 && second.stops() == 1);
    Retired(first); Retired(second);
    CHECK(first.release() == MMS_OK && second.release() == MMS_OK);
    CHECK(manager.Stop()); CHECK(Count(logs, "EVALUATION_DESTROY") == 2);
    CHECK(GetModuleHandleW(baseDll.c_str()) == nullptr && GetModuleHandleW(dependentDll.c_str()) == nullptr);
    std::cout << "dependency PASS\n";
}
static void InFlight(const fs::path& root, const fs::path& fixture, GateKind kind = GateKind::Bone) {
    const std::string mode = kind == GateKind::BoneCurve ? "bone-curve-inflight-holdok" :
        kind == GateKind::Morph ? "morph-inflight-holdok" :
        (kind == GateKind::Display ? "display-inflight-holdok" :
        (kind == GateKind::Parent ? "parent-inflight-holdok" :
        (kind == GateKind::ParentState ? "parent-state-inflight-holdok" : "inflight-holdok")));
    const auto base = root / mode; const auto dll = Package(base / "PLUGINS", fixture, mode);
    auto gate = std::make_shared<Gate>(); CHECK(gate->entered && gate->proceed);
    auto store = Store(gate, kind); std::vector<std::string> logs;
    Manager manager(base / "data", [&](const auto& s) { logs.push_back(s); }, {}, false, {}, false, store);
    manager.Load(base / "PLUGINS"); Probe probe(dll);
    MmsResult result = MMS_E_FAILED; MmsBoneChannelsV1 sample{}; MmsMorphWeightV1 weight{};
    MmsDisplayStateV1 visibility{}; MmsParentSelectionV1 parent{};
    MmsParentStateV1 parentState{};
    MmsBoneCurvePageV1 page{Header<MmsBoneCurvePageV1>(), {33, 44}, 4};
    struct Join {
        std::shared_ptr<Gate> gate;
        std::thread worker;
        ~Join() { SetEvent(gate->proceed); if (worker.joinable()) worker.join(); }
    } join{gate, std::thread([&] {
        switch (kind) {
        case GateKind::BoneCurve: result = probe.boneCurve(probe.source, &page); break;
        case GateKind::Bone: result = probe.api.sampleBone(probe.api.context, probe.source, {33, 44}, {1, 2}, &sample); break;
        case GateKind::Morph: result = probe.api.sampleMorph(probe.api.context, probe.source, {55, 66}, {1, 2}, &weight); break;
        case GateKind::Display: result = probe.api.sampleVisibility(probe.api.context, probe.source, {1, 2}, &visibility); break;
        case GateKind::Parent: result = probe.api.sampleParent(probe.api.context, probe.source, 0, {1, 2}, &parent); break;
        case GateKind::ParentState: result = probe.parentState(0, {1, 1}, &parentState); break;
        case GateKind::Scene: case GateKind::MeshSource: case GateKind::MeshFrame: case GateKind::MaterialFrame: case GateKind::ReferenceSource: break; // Separate DLL paths below.
        }
    })};
    CHECK(WaitForSingleObject(gate->entered, 10000) == WAIT_OBJECT_0);
    CHECK(probe.release() == MMS_OK);
    CHECK(!manager.Stop());
    CHECK(Count(logs, "EVALUATION_STOP_OK") == 1 && Count(logs, "EVALUATION_DESTROY") == 0);
    CHECK(GetModuleHandleW(dll.c_str()) != nullptr); Retired(probe);
    SetEvent(gate->proceed); join.worker.join();
    CHECK(result == MMS_OK);
    switch (kind) {
    case GateKind::BoneCurve:
        CHECK(page.h.size == sizeof(page) && page.h.major == 1 && page.h.minor == 0);
        CHECK(page.bone.lo == 33 && page.bone.hi == 44 && page.axis == 4 && !page.firstKey);
        CHECK(page.totalKeys == 2 && page.keyCount == 2 && page.keys[0].frame == 0 &&
              page.keys[1].frame == 17 && page.keys[1].value == 721.125);
        break;
    case GateKind::Bone: CHECK(ValidSample(sample)); break;
    case GateKind::Morph: CHECK(weight.h.size == sizeof(weight) && weight.h.major == 1 && weight.h.minor == 0 && weight.value == 13 && weight.reserved == 0); break;
    case GateKind::Display: CHECK(visibility.h.size == sizeof(visibility) && visibility.h.major == 1 && visibility.h.minor == 0 && visibility.visible == 197 && visibility.reserved == 0); break;
    case GateKind::Parent: CHECK(ValidParent(parent)); break;
    case GateKind::ParentState: CHECK(ValidGround(parentState)); break;
    case GateKind::Scene: case GateKind::MeshSource: case GateKind::MeshFrame: case GateKind::MaterialFrame: case GateKind::ReferenceSource: break;
    }
    CHECK(manager.Stop()); CHECK(Count(logs, "EVALUATION_DESTROY") == 1);
    CHECK(GetModuleHandleW(dll.c_str()) == nullptr);
    std::cout << mode << " PASS\n";
}
static void SamplesInFlight(const fs::path& root, const fs::path& fixture) {
    const std::string mode = "samples-inflight-holdok";
    const auto base = root / mode;
    const auto dll = Package(base / "PLUGINS", fixture, mode);
    auto gate = std::make_shared<Gate>();
    auto store = Store(gate, GateKind::Scene);
    std::vector<std::string> logs;
    Manager manager(base / "data", [&](const auto& text) { logs.push_back(text); }, {}, false, {}, false, store);
    manager.Load(base / "PLUGINS");
    Probe probe(dll);
    const auto module = GetModuleHandleW(dll.c_str());
    CHECK(module);
    using Submit = MmsResult(MMS_CALL*)(MmsHandle, MmsHandle*);
    const auto submit = reinterpret_cast<Submit>(GetProcAddress(module, "MmsEvaluationTestRequestSamples"));
    const auto& api = probe.api;
    const MmsEvaluationSceneQueryV1 query{Header<MmsEvaluationSceneQueryV1>()};
    MmsHandle source = 0, job = 0;
    CHECK(submit && api.createSceneSource(api.context, &query, &source) == MMS_OK);
    struct Unblock { Gate& gate; ~Unblock() { SetEvent(gate.proceed); } } unblock{*gate};
    CHECK(submit(source, &job) == MMS_OK && job && WaitForSingleObject(gate->entered, 10000) == WAIT_OBJECT_0);
    CHECK(api.release(api.context, source) == MMS_OK && probe.release() == MMS_OK);
    // There are no borrowed public handles. The host worker alone pins the
    // client. Only the UI thread can release the gate after Stop returns.
    CHECK(!manager.Stop() && GetModuleHandleW(dll.c_str()) && !Count(logs, "EVALUATION_DESTROY"));
    MmsSampleJobInfoV1 info{};
    CHECK(api.querySamples(api.context, job, &info) == MMS_E_NOT_READY);
    SetEvent(gate->proceed);
    const auto start = GetTickCount64();
    while (!manager.Stop()) {
        CHECK(GetTickCount64() - start < 5000);
        Sleep(1);
    }
    CHECK(!GetModuleHandleW(dll.c_str()) && Count(logs, "EVALUATION_DESTROY") == 1);
    std::cout << mode << " PASS\n";
}
static void SceneInFlight(const fs::path& root,const fs::path& fixture) {
    const std::string mode="scene-inflight-holdok";const auto base=root/mode;const auto dll=Package(base/"PLUGINS",fixture,mode);
    auto gate=std::make_shared<Gate>();CHECK(gate->entered&&gate->proceed);auto store=Store(gate,GateKind::Scene);std::vector<std::string> logs;
    Manager manager(base/"data",[&](const auto& s){logs.push_back(s);},{},false,{},false,store);manager.Load(base/"PLUGINS");Probe probe(dll);
    const auto module=GetModuleHandleW(dll.c_str());CHECK(module);
    using Create=MmsResult(MMS_CALL*)(const MmsEvaluationSceneQueryV1*,MmsHandle*);
    using Evaluate=MmsResult(MMS_CALL*)(const MmsEvaluationFrameQueryV1*,MmsHandle*);
    const auto create=reinterpret_cast<Create>(GetProcAddress(module,"MmsEvaluationTestSceneCreate"));
    const auto evaluate=reinterpret_cast<Evaluate>(GetProcAddress(module,"MmsEvaluationTestSceneEvaluate"));
    const auto& api=probe.api;MmsEvaluationSceneQueryV1 query{};query.h=Header<MmsEvaluationSceneQueryV1>();MmsHandle source=0;
    CHECK(create&&evaluate&&create(&query,&source)==MMS_OK);
    MmsEvaluationFrameQueryV1 request{};request.h=Header<MmsEvaluationFrameQueryV1>();request.source=source;request.time={1,2};
    MmsHandle frame=0x123456;MmsResult result=MMS_E_FAILED;
    struct Join {std::shared_ptr<Gate> gate;std::thread worker;~Join(){SetEvent(gate->proceed);if(worker.joinable())worker.join();}};
    Join join{gate,std::thread([&]{result=evaluate(&request,&frame);})};
    CHECK(WaitForSingleObject(gate->entered,10000)==WAIT_OBJECT_0);
    CHECK(api.release(api.context,source)==MMS_OK&&probe.release()==MMS_OK);
    CHECK(!manager.Stop()&&GetModuleHandleW(dll.c_str())!=nullptr&&Count(logs,"EVALUATION_DESTROY")==0);
    SetEvent(gate->proceed);join.worker.join();CHECK(result==MMS_E_NOT_READY&&frame==0x123456);
    CHECK(manager.Stop()&&GetModuleHandleW(dll.c_str())==nullptr&&Count(logs,"EVALUATION_DESTROY")==1);
    std::cout<<"scene-inflight-holdok PASS\n";
}
static void MeshInFlight(const fs::path& root,const fs::path& fixture,GateKind kind) {
    const bool frameRead=kind==GateKind::MeshFrame;
    const std::string mode=frameRead?"mesh-frame-inflight-holdok":"mesh-source-inflight-holdok";
    const auto base=root/mode;const auto dll=Package(base/"PLUGINS",fixture,mode);
    auto gate=std::make_shared<Gate>();CHECK(gate->entered&&gate->proceed);
    auto store=Store(gate,kind);std::vector<std::string> logs;
    Manager manager(base/"data",[&](const auto& s){logs.push_back(s);},{},false,{},false,store);manager.Load(base/"PLUGINS");Probe probe(dll);
    const auto module=GetModuleHandleW(dll.c_str());CHECK(module);
    using Create=MmsResult(MMS_CALL*)(const MmsEvaluationSceneQueryV1*,MmsHandle*);
    using Evaluate=MmsResult(MMS_CALL*)(const MmsEvaluationFrameQueryV1*,MmsHandle*);
    using Indices=MmsResult(MMS_CALL*)(MmsHandle,uint32_t*);
    using Vertices=MmsResult(MMS_CALL*)(MmsHandle,MmsEvaluationMeshVertexV1*);
    const auto create=reinterpret_cast<Create>(GetProcAddress(module,"MmsEvaluationTestMeshCreate"));
    const auto evaluate=reinterpret_cast<Evaluate>(GetProcAddress(module,"MmsEvaluationTestSceneEvaluate"));
    const auto indices=reinterpret_cast<Indices>(GetProcAddress(module,"MmsEvaluationTestMeshIndices"));
    const auto vertices=reinterpret_cast<Vertices>(GetProcAddress(module,"MmsEvaluationTestMeshVertices"));
    const auto& api=probe.api;MmsEvaluationSceneQueryV1 query{};query.h=Header<MmsEvaluationSceneQueryV1>();MmsHandle source=0;
    CHECK(create&&evaluate&&indices&&vertices&&create(&query,&source)==MMS_OK);
    auto* client=static_cast<EvaluationStore::Client*>(api.context);CHECK(client&&client->owner==store.get());
    MmsHandle handle=source;
    if(frameRead){MmsEvaluationFrameQueryV1 request{};request.h=Header<MmsEvaluationFrameQueryV1>();request.source=source;request.time={1,2};
        handle=0;CHECK(evaluate(&request,&handle)==MMS_OK&&handle);CHECK(api.release(api.context,source)==MMS_OK);}
    uint32_t indexOutput[3]{0x5a5a5a5a,0x5a5a5a5a,0x5a5a5a5a};
    MmsEvaluationMeshVertexV1 vertexOutput[2];std::memset(vertexOutput,0x5a,sizeof(vertexOutput));
    MmsResult result=MMS_E_FAILED;
    struct Join {std::shared_ptr<Gate> gate;std::thread worker;~Join(){SetEvent(gate->proceed);if(worker.joinable())worker.join();}};
    Join join{gate,std::thread([&]{result=frameRead?vertices(handle,vertexOutput):indices(handle,indexOutput);})};
    CHECK(WaitForSingleObject(gate->entered,10000)==WAIT_OBJECT_0);
    CHECK(api.release(api.context,handle)==MMS_OK&&probe.release()==MMS_OK);
    const auto charged=client->bytes;CHECK(charged>0&&client->active==1&&client->handles==0&&store->HasLeases(*client));
    CHECK(!manager.Stop()&&GetModuleHandleW(dll.c_str())!=nullptr&&Count(logs,"EVALUATION_DESTROY")==0);
    CHECK(client->bytes==charged&&client->active==1);
    uint32_t refused[3]{0x12345678,0x12345678,0x12345678};
    CHECK(indices(handle,refused)==MMS_E_NOT_READY&&refused[0]==0x12345678&&refused[1]==0x12345678&&refused[2]==0x12345678);
    SetEvent(gate->proceed);join.worker.join();
    CHECK(result==MMS_OK&&client->active==0&&client->bytes==0&&!store->HasLeases(*client));
    if(frameRead)CHECK(vertexOutput[0].position[0]==10&&vertexOutput[1].position[0]==11);
    else CHECK(indexOutput[0]==0&&indexOutput[1]==0&&indexOutput[2]==1);
    CHECK(manager.Stop()&&GetModuleHandleW(dll.c_str())==nullptr&&Count(logs,"EVALUATION_DESTROY")==1);
    std::cout<<mode<<" PASS\n";
}
static void MaterialInFlight(const fs::path& root,const fs::path& fixture) {
    const std::string mode="material-frame-inflight-holdok";
    const auto base=root/mode;const auto dll=Package(base/"PLUGINS",fixture,mode);
    auto gate=std::make_shared<Gate>();CHECK(gate->entered&&gate->proceed);
    auto store=Store(gate,GateKind::MaterialFrame);std::vector<std::string> logs;
    Manager manager(base/"data",[&](const auto& s){logs.push_back(s);},{},false,{},false,store);manager.Load(base/"PLUGINS");Probe probe(dll);
    const auto module=GetModuleHandleW(dll.c_str());CHECK(module);
    using Create=MmsResult(MMS_CALL*)(const MmsEvaluationSceneQueryV1*,MmsHandle*);
    using Evaluate=MmsResult(MMS_CALL*)(const MmsEvaluationFrameQueryV1*,MmsHandle*);
    using Read=MmsResult(MMS_CALL*)(MmsHandle,MmsEvaluationMaterialV1*);
    const auto create=reinterpret_cast<Create>(GetProcAddress(module,"MmsEvaluationTestMaterialCreate"));
    const auto evaluate=reinterpret_cast<Evaluate>(GetProcAddress(module,"MmsEvaluationTestSceneEvaluate"));
    const auto read=reinterpret_cast<Read>(GetProcAddress(module,"MmsEvaluationTestMaterialRead"));
    const auto& api=probe.api;MmsEvaluationSceneQueryV1 query{};query.h=Header<MmsEvaluationSceneQueryV1>();MmsHandle source=0;
    CHECK(create&&evaluate&&read&&create(&query,&source)==MMS_OK);
    auto* client=static_cast<EvaluationStore::Client*>(api.context);CHECK(client&&client->owner==store.get());
    MmsEvaluationMaterialIdV1 materialId{};CHECK(api.materialAt(api.context,source,0,0,&materialId)==MMS_OK);
    CHECK(materialId.material.lo==55&&materialId.material.hi==66&&materialId.index==0&&!materialId.reserved);
    MmsEvaluationSceneInfoV1 sourceInfo{};CHECK(api.describeSceneSource(api.context,source,&sourceInfo)==MMS_OK);
    MmsEvaluationFrameQueryV1 request{};request.h=Header<MmsEvaluationFrameQueryV1>();request.source=source;request.time={1,2};
    MmsHandle frame=0;CHECK(evaluate(&request,&frame)==MMS_OK&&frame);
    MmsEvaluationFrameInfoV1 frameInfo{};CHECK(api.describeFrame(api.context,frame,&frameInfo)==MMS_OK&&frameInfo.captureId==sourceInfo.captureId);
    CHECK(api.release(api.context,source)==MMS_OK);
    MmsEvaluationMaterialV1 output;std::memset(&output,0x5a,sizeof(output));MmsResult result=MMS_E_FAILED;
    struct Join {std::shared_ptr<Gate> gate;std::thread worker;~Join(){SetEvent(gate->proceed);if(worker.joinable())worker.join();}};
    Join join{gate,std::thread([&]{result=read(frame,&output);})};
    CHECK(WaitForSingleObject(gate->entered,10000)==WAIT_OBJECT_0);
    CHECK(api.release(api.context,frame)==MMS_OK&&probe.release()==MMS_OK);
    const auto charged=client->bytes;CHECK(charged>0&&client->active==1&&client->handles==0&&store->HasLeases(*client));
    CHECK(!manager.Stop()&&GetModuleHandleW(dll.c_str())!=nullptr&&Count(logs,"EVALUATION_DESTROY")==0);
    CHECK(client->bytes==charged&&client->active==1);
    MmsEvaluationMaterialV1 refused;std::memset(&refused,0x5a,sizeof(refused));const auto before=refused;
    CHECK(read(frame,&refused)==MMS_E_NOT_READY&&std::memcmp(&refused,&before,sizeof(refused))==0);
    SetEvent(gate->proceed);join.worker.join();
    CHECK(result==MMS_OK&&client->active==0&&client->bytes==0&&client->workspaceBytes==0&&!store->HasLeases(*client));
    CHECK(output.h.size==sizeof(output)&&output.material.lo==55&&output.material.hi==66&&output.index==0&&
          output.flags==MMS_EVALUATION_MATERIAL_FORMAT_PMX&&output.nativeDiffuse[0]==.75f&&output.diffuseMirrorAndAlpha[3]==.5f);
    CHECK(manager.Stop()&&GetModuleHandleW(dll.c_str())==nullptr&&Count(logs,"EVALUATION_DESTROY")==1);
    std::cout<<mode<<" PASS\n";
}
static void ReferenceInFlight(const fs::path& root,const fs::path& fixture) {
    const std::string mode="reference-source-inflight-holdok";
    const auto base=root/mode;const auto dll=Package(base/"PLUGINS",fixture,mode);
    auto gate=std::make_shared<Gate>();CHECK(gate->entered&&gate->proceed);
    auto store=Store(gate,GateKind::ReferenceSource);std::vector<std::string> logs;
    Manager manager(base/"data",[&](const auto& s){logs.push_back(s);},{},false,{},false,store);manager.Load(base/"PLUGINS");Probe probe(dll);
    const auto module=GetModuleHandleW(dll.c_str());CHECK(module);
    using Create=MmsResult(MMS_CALL*)(const MmsEvaluationSceneQueryV1*,MmsHandle*);
    using Read=MmsResult(MMS_CALL*)(MmsHandle,MmsEvaluationMaterialReferencesV1*);
    using Toon=MmsResult(MMS_CALL*)(MmsHandle,MmsEvaluationToonTableV1*);
    const auto create=reinterpret_cast<Create>(GetProcAddress(module,"MmsEvaluationTestReferenceCreate"));
    const auto read=reinterpret_cast<Read>(GetProcAddress(module,"MmsEvaluationTestReferenceRead"));
    const auto toon=reinterpret_cast<Toon>(GetProcAddress(module,"MmsEvaluationTestReferenceToon"));
    const auto& api=probe.api;MmsEvaluationSceneQueryV1 query{};query.h=Header<MmsEvaluationSceneQueryV1>();MmsHandle source=0;
    CHECK(create&&read&&toon&&create(&query,&source)==MMS_OK&&source);
    MmsEvaluationReferenceCapsV1 caps{};CHECK(api.getReferenceCapabilities(api.context,&caps)==MMS_OK && (caps.flags&MMS_EVALUATION_REFERENCE_CAP_RUNTIME_FIELDS));
    MmsEvaluationToonTableV1 table{};CHECK(toon(source,&table)==MMS_OK&&table.modelDirectory[0]=='D'&&table.fileNames[9][99]==0x81);
    auto* client=static_cast<EvaluationStore::Client*>(api.context);CHECK(client&&client->owner==store.get());
    MmsEvaluationMaterialReferencesV1 output;std::memset(&output,0x5a,sizeof(output));MmsResult result=MMS_E_FAILED;
    struct Join {std::shared_ptr<Gate> gate;std::thread worker;~Join(){SetEvent(gate->proceed);if(worker.joinable())worker.join();}};
    Join join{gate,std::thread([&]{result=read(source,&output);})};
    CHECK(WaitForSingleObject(gate->entered,10000)==WAIT_OBJECT_0);
    CHECK(api.release(api.context,source)==MMS_OK&&probe.release()==MMS_OK);
    const auto charged=client->bytes;CHECK(charged>0&&client->active==1&&client->handles==0&&store->HasLeases(*client));
    CHECK(!manager.Stop()&&GetModuleHandleW(dll.c_str())!=nullptr&&Count(logs,"EVALUATION_DESTROY")==0);
    MmsEvaluationMaterialReferencesV1 refused;std::memset(&refused,0x5a,sizeof(refused));const auto before=refused;
    CHECK(read(source,&refused)==MMS_E_NOT_READY&&std::memcmp(&refused,&before,sizeof(refused))==0);
    SetEvent(gate->proceed);join.worker.join();
    CHECK(result==MMS_OK&&client->active==0&&client->bytes==0&&!store->HasLeases(*client));
    CHECK(output.h.size==sizeof(output)&&output.material.lo==55&&output.material.hi==66&&output.index==0&&
          output.flags==MMS_EVALUATION_MATERIAL_FORMAT_PMX&&output.texturePath[0]==0x9ad8&&output.toonReference==0xfe);
    CHECK(manager.Stop()&&GetModuleHandleW(dll.c_str())==nullptr&&Count(logs,"EVALUATION_DESTROY")==1);
    CHECK(output.texturePath[0]==0x9ad8&&table.modelDirectory[0]=='D'&&table.fileNames[9][99]==0x81);
    std::cout<<mode<<" PASS\n";
}
int wmain(int argc, wchar_t** argv) {
    if (argc != 3) { std::fprintf(stderr, "usage: evaluation_lifecycle_tests <output-parent> <fixture.dll>\n"); return 2; }
    try {
        const auto root = fs::absolute(argv[1]) / ("run-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
        CHECK(!fs::exists(root) && fs::create_directories(root));
        const auto fixture = fs::absolute(argv[2]); CHECK(fs::is_regular_file(fixture));
        RunCase(root, fixture, "normal"); RunCase(root, fixture, "holdok"); RunCase(root, fixture, "failnull");
        RunCase(root, fixture, "legacy"); RunCase(root, fixture, "default-channels");
        DependencyShutdown(root, fixture); InFlight(root, fixture); InFlight(root, fixture, GateKind::Morph);
        InFlight(root, fixture, GateKind::BoneCurve);
        InFlight(root, fixture, GateKind::Display); InFlight(root, fixture, GateKind::Parent);
        InFlight(root, fixture, GateKind::ParentState);
        SceneInFlight(root, fixture);
        SamplesInFlight(root, fixture);
        MeshInFlight(root,fixture,GateKind::MeshSource);MeshInFlight(root,fixture,GateKind::MeshFrame);
        MaterialInFlight(root,fixture);
        ReferenceInFlight(root,fixture);
        RunCase(root, fixture, "failinstance");
        std::cout << "Evaluation lifecycle PASS: " << checks << " checks\n"; return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL after " << checks << " checks: " << error.what() << '\n'; return 1; }
}
