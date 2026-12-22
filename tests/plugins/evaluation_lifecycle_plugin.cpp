#include <mms/bone_motion_curve.h>
#include <cstring>
#include <string>

namespace {
template<class T> MmsHeader H() { return {sizeof(T), 1, 0}; }
MmsString Text(const char* text) { return {text, std::strlen(text)}; }
struct State {
    MmsHostV1 host{};
    MmsEvaluationApiV1 api{};
    MmsHandle source = 0;
    uint32_t stops = 0;
    bool holdOk = false;
} state;
void Log(const char* text) { state.host.log(state.host.context, 1, Text(text)); }
bool Negotiate() {
    static_assert(sizeof(MmsEvaluationApiV1) == 848 && offsetof(MmsEvaluationApiV1, queryData) == 792);
    static_assert(sizeof(MmsEvaluationSourceInfoV1) == 80);
    constexpr uint32_t bytes = sizeof(MmsEvaluationApiV1);
    struct Buffer { uint64_t front; MmsEvaluationApiV1 table; uint64_t back; } buffer;
    std::memset(&buffer, 0x5a, sizeof(buffer));
    unsigned char original[sizeof(buffer)];
    std::memcpy(original, &buffer, sizeof(buffer));
    const auto query = [&](uint32_t major, uint32_t minor, uint32_t size) {
        return state.host.queryService(state.host.context, Text("mms.scene.evaluate"), major, minor, size, &buffer.table);
    };
    const auto refused = [&](uint32_t major, uint32_t minor, uint32_t size, MmsResult expected) {
        return query(major, minor, size) == expected && !std::memcmp(&buffer, original, sizeof(buffer));
    };
    // No short table can negotiate a subset, including any former prefix.
    for (uint32_t n = 0; n < bytes; ++n)
        if (!refused(1, 0, n, MMS_E_ARGUMENT)) return false;
    for (uint32_t minor = 1; minor <= 35; ++minor)
        if (!refused(1, minor, bytes, MMS_E_VERSION)) return false;
    if (!refused(2, 0, bytes, MMS_E_VERSION) || !refused(1, UINT32_MAX, bytes, MMS_E_VERSION) ||
        state.host.queryService(state.host.context, Text("mms.scene.evaluate"), 1, 0, bytes, nullptr) != MMS_E_ARGUMENT)
        return false;

    constexpr uint64_t guard = 0x5a5a5a5a5a5a5a5aull;
    buffer.table = {};
    if (query(1, 0, bytes) != MMS_OK || buffer.front != guard || buffer.back != guard) return false;
    const auto& api = buffer.table;
    if (api.h.size != bytes || api.h.major != 1 || api.h.minor || !api.context ||
        !api.getCapabilities || !api.createSource || !api.describeSource || !api.boneAt || !api.sampleBone ||
        !api.retain || !api.release || !api.createSourceChannels || !api.describeSourceChannels ||
        !api.morphAt || !api.sampleMorph || !api.describeSourceDisplay || !api.ikAt || !api.selectorAt ||
        !api.sampleVisibility || !api.sampleIk || !api.sampleParent || !api.sampleParentState ||
        !api.getSceneCapabilities || !api.createSceneSource || !api.describeSceneSource || !api.sceneModelAt ||
        !api.sceneBoneAt || !api.evaluateFrame || !api.describeFrame || !api.frameModelAt || !api.readBonePose ||
        !api.getMeshCapabilities || !api.createMeshSceneSource || !api.describeMesh || !api.readMeshIndices ||
        !api.readMeshMaterials || !api.readMeshBindVertices || !api.readMeshVertices ||
        !api.getMaterialCapabilities || !api.createMaterialSceneSource || !api.materialAt || !api.readFrameMaterials ||
        !api.getReferenceCapabilities || !api.createReferenceSceneSource || !api.readMaterialReferences ||
        !api.readToonTable || !api.readBonePoses || !api.sampleBones || !api.sampleMorphs || !api.queryData ||
        !api.sampleCapabilities || !api.requestSamples || !api.querySamples || !api.readSample ||
        !api.cancelSamples || !api.releaseSamples)
        return false;
    state.api = api;
    // A larger destination still receives exactly one identical table.
    buffer.table = {};
    if (query(1, 0, bytes + sizeof(buffer.back)) != MMS_OK || buffer.front != guard || buffer.back != guard ||
        std::memcmp(&buffer.table, &state.api, bytes)) return false;
    Log("EVALUATION_NEGOTIATION_PASS");
    return true;
}
MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) {
    if (!host || !info || !out) return MMS_E_ARGUMENT;
    state = {}; state.host = *host; *out = nullptr;
    const std::string id(info->pluginId.data, static_cast<size_t>(info->pluginId.bytes));
    state.holdOk = id.find("holdok") != std::string::npos;
    if (!Negotiate()) return MMS_E_FAILED;
    MmsEvaluationSourceQueryV1 query{H<MmsEvaluationSourceQueryV1>(), {{11, 22}, 1}, 0, 0, 0};
    const auto result = id.find("legacy") != std::string::npos
        ? state.api.createSource(state.api.context, &query, &state.source)
        : state.api.createSourceChannels(state.api.context, &query,
            id.find("default-channels") != std::string::npos ? 3u : 7u, &state.source);
    if (result) return result;
    Log("EVALUATION_SOURCE_CREATED");
    if (id.find("failnull") != std::string::npos) { Log("EVALUATION_FAIL_NULL"); return MMS_E_FAILED; }
    *out = &state;
    if (id.find("failinstance") != std::string::npos) { Log("EVALUATION_FAIL_INSTANCE"); return MMS_E_FAILED; }
    return MMS_OK;
}
MmsResult MMS_CALL Start(void*) { Log("EVALUATION_START"); return MMS_OK; }
void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void*) {
    ++state.stops;
    if (state.source && !state.holdOk) { Log("EVALUATION_STOP_BUSY"); return MMS_E_BUSY; }
    Log("EVALUATION_STOP_OK"); return MMS_OK;
}
void MMS_CALL Destroy(void*) { Log("EVALUATION_DESTROY"); }
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestGet(MmsEvaluationApiV1* api, MmsHandle* source) {
    if (!api || !source) return MMS_E_ARGUMENT;
    *api = state.api; *source = state.source; return MMS_OK;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestQuery(MmsEvaluationApiV1* out) {
    return state.host.queryService(state.host.context, Text("mms.scene.evaluate"), 1, 0, sizeof(*out), out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestSceneCreate(const MmsEvaluationSceneQueryV1* query, MmsHandle* out) {
    return state.api.createSceneSource(state.api.context, query, out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestSceneEvaluate(const MmsEvaluationFrameQueryV1* query, MmsHandle* out) {
    return state.api.evaluateFrame(state.api.context, query, out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestRequestSamples(MmsHandle source, MmsHandle* job) {
    MmsEvaluationSceneInfoV1 scene{};
    const auto& api = state.api;
    if (const auto status = api.describeSceneSource(api.context, source, &scene)) return status;
    const MmsSampleTimeV1 times[] = {{H<MmsSampleTimeV1>(), 1, {1, 2}}, {H<MmsSampleTimeV1>(), 2, {1, 3}}};
    const MmsSampleRequestV1 request{H<MmsSampleRequestV1>(), source, scene.hostRevision, 1,
        {times, 2, sizeof(MmsSampleTimeV1), 1}, 0, 0, MMS_EVALUATION_SCENE_SKELETON,
        MMS_SAMPLE_STAGE_ANIMATION, MMS_SAMPLE_NO_PHYSICS, 0};
    return api.requestSamples(api.context, &request, job);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestMeshCreate(const MmsEvaluationSceneQueryV1* query,MmsHandle* out) {
    return state.api.createMeshSceneSource(state.api.context,query,out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestMeshIndices(MmsHandle source,uint32_t* out) {
    return state.api.readMeshIndices(state.api.context,source,0,0,3,out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestMeshVertices(MmsHandle frame,MmsEvaluationMeshVertexV1* out) {
    return state.api.readMeshVertices(state.api.context,frame,0,0,2,out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestMaterialCreate(const MmsEvaluationSceneQueryV1* query,MmsHandle* out) {
    return state.api.createMaterialSceneSource(state.api.context,query,out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestMaterialRead(MmsHandle frame,MmsEvaluationMaterialV1* out) {
    return state.api.readFrameMaterials(state.api.context,frame,0,0,1,out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestReferenceCreate(const MmsEvaluationSceneQueryV1* query,MmsHandle* out) {
    return state.api.createReferenceSceneSource(state.api.context,query,out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestReferenceRead(MmsHandle source,MmsEvaluationMaterialReferencesV1* out) {
    return state.api.readMaterialReferences(state.api.context,source,0,0,out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestReferenceToon(MmsHandle source,MmsEvaluationToonTableV1* out) {
    return state.api.readToonTable(state.api.context,source,0,out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestBoneCurve(MmsHandle source, MmsBoneCurvePageV1* page) {
    return state.api.queryData(state.api.context, source, 0, Text(MMS_EVALUATION_DATA_BONE_CURVE_KEYS), page, sizeof(*page));
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestParentState(uint32_t index, MmsTime time, MmsParentStateV1* out) {
    return state.api.sampleParentState(state.api.context, state.source, index, time, out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestParentLegacy(uint32_t index, MmsTime time, MmsParentSelectionV1* out) {
    return state.api.sampleParent(state.api.context, state.source, index, time, out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationTestRelease() {
    if (!state.source) return MMS_OK;
    const auto result = state.api.release(state.api.context, state.source);
    if (result == MMS_OK || result == MMS_E_NOT_FOUND) state.source = 0;
    return result;
}
extern "C" __declspec(dllexport) uint32_t MMS_CALL MmsEvaluationTestStopCount() { return state.stops; }
extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor) return MMS_E_VERSION;
    *out = {H<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy}; return MMS_OK;
}
