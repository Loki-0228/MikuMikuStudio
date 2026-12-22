#include <mms/evaluation.h>
#include <mms/cpp/evaluation.hpp>
#include <cstring>
#pragma comment(linker, "/EXPORT:MMSPluginGetApi")
namespace {
MmsEvaluationApiV1 api{};
static_assert(sizeof(MmsEvaluationApiV1) == 848);
mms::sdk::EvaluationServices sdkServices;
mms::sdk::EvaluationMeshServices sdkMeshServices;
mms::sdk::EvaluationMaterialServices sdkMaterialServices;
mms::sdk::EvaluationReferenceServices sdkReferenceServices;
MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    if (!host || !out) return MMS_E_ARGUMENT;
    constexpr char service[] = "mms.scene.evaluate";
    const auto status = host->queryService(host->context, {service, sizeof(service)-1}, 1, 0, sizeof(api), &api);
    if (status != MMS_OK) return status;
    if (api.h.size != sizeof(api) || api.h.major != 1 || api.h.minor != 0 || !api.context ||
        !api.sampleCapabilities || !api.requestSamples || !api.querySamples || !api.readSample ||
        !api.cancelSamples || !api.releaseSamples) return MMS_E_VERSION;
    const auto sdk = mms::sdk::EvaluationServices::Query(*host, sdkServices);
    if (sdk != MMS_OK) return sdk;
    const auto meshSdk = mms::sdk::EvaluationMeshServices::Query(*host, sdkMeshServices);
    if (meshSdk != MMS_OK) return meshSdk;
    const auto materialSdk = mms::sdk::EvaluationMaterialServices::Query(*host, sdkMaterialServices);
    if (materialSdk != MMS_OK) return materialSdk;
    const auto referenceSdk = mms::sdk::EvaluationReferenceServices::Query(*host, sdkReferenceServices);
    if (referenceSdk != MMS_OK) return referenceSdk;
    *out = &api;
    return MMS_OK;
}
MmsResult MMS_CALL Start(void*) { return MMS_OK; }
void MMS_CALL Event(void*, const MmsEventV1*) {}
MmsResult MMS_CALL Stop(void*) { return MMS_OK; }
void MMS_CALL Destroy(void*) { api = {}; sdkServices = {}; sdkMeshServices = {}; sdkMaterialServices = {}; sdkReferenceServices = {}; }
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationHostGetApi(MmsEvaluationApiV1* out) {
    if (!out || !api.context) return MMS_E_NOT_READY;
    *out = api; return MMS_OK;
}
// Values are copied before release; the test fixture may retain the output.
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationHostSdkReferences(
    MmsEvaluationMaterialReferencesV1* refs, MmsEvaluationToonTableV1* toon) {
    if (!refs || !toon) return MMS_E_ARGUMENT;
    mms::sdk::EvaluationReferenceSource source;
    MmsEvaluationMaterialReferencesV1 copied[2]{}; MmsEvaluationToonTableV1 table{};
    auto result=sdkReferenceServices.Capture(source);
    if(result==MMS_OK)result=source.ReadMaterialReferences(0,0,copied[0]);
    if(result==MMS_OK)result=source.ReadMaterialReferences(0,1,copied[1]);
    if(result==MMS_OK)result=source.ReadToonTable(0,table);
    if(source) { const auto released=source.Release(); if(result==MMS_OK)result=released; }
    if(result==MMS_OK){std::memcpy(refs,copied,sizeof(copied));*toon=table;}
    return result;
}
// Called by the host fixture only. The plugin owns the wrappers and releases
// the source before reading its frame, proving the SDK uses independent leases.
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationHostSdkMaterials(
    MmsEvaluationMaterialIdV1* ids, MmsEvaluationMaterialV1* values, uint32_t count) {
    if(!ids || !values || count!=2)return MMS_E_ARGUMENT;
    mms::sdk::EvaluationMaterialSource source;
    mms::sdk::EvaluationMaterialFrame frame;
    MmsEvaluationMaterialIdV1 copiedIds[2]{};
    std::vector<MmsEvaluationMaterialV1> copiedValues;
    auto result=sdkMaterialServices.Capture(source);
    if(result==MMS_OK)result=source.MaterialAt(0,0,copiedIds[0]);
    if(result==MMS_OK)result=source.MaterialAt(0,1,copiedIds[1]);
    if(result==MMS_OK)result=source.Evaluate({0,1},frame);
    if(result==MMS_OK)result=source.Release();
    if(result==MMS_OK)result=frame.ReadMaterials(0,0,count,copiedValues);
    if(result==MMS_OK && copiedValues.size()!=count)result=MMS_E_FAILED;
    if(result==MMS_OK)result=frame.Release();
    if(result==MMS_OK){std::memcpy(ids,copiedIds,sizeof(copiedIds));std::memcpy(values,copiedValues.data(),count*sizeof(*values));}
    return result;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationHostSdkMesh(
    MmsEvaluationMeshInfoV1* info, uint32_t* index, MmsEvaluationMeshMaterialV1* material,
    MmsEvaluationMeshVertexV1* bindVertex, MmsEvaluationMeshVertexV1* frameVertex,
    MmsEvaluationSceneModelV1* model) {
    if(!info||!index||!material||!bindVertex||!frameVertex||!model)return MMS_E_ARGUMENT;
    mms::sdk::EvaluationMeshSource source, alias;
    mms::sdk::EvaluationMeshFrame frame, frameAlias;
    MmsEvaluationMeshInfoV1 infoCopy{};MmsEvaluationSceneModelV1 modelCopy{};
    std::vector<uint32_t> indices;std::vector<MmsEvaluationMeshMaterialV1> materials;
    std::vector<MmsEvaluationMeshVertexV1> binding, vertices;
    auto result=sdkMeshServices.Capture(source);
    if(result==MMS_OK)result=source.Retain(alias);
    if(result==MMS_OK)result=source.Release();
    if(result==MMS_OK)result=alias.MeshInfo(0,infoCopy);
    if(result==MMS_OK&&(!infoCopy.vertexCount||!infoCopy.indexCount||!infoCopy.materialCount))result=MMS_E_NOT_FOUND;
    if(result==MMS_OK)result=alias.ReadIndices(0,0,1,indices);
    if(result==MMS_OK)result=alias.ReadMaterials(0,0,1,materials);
    if(result==MMS_OK)result=alias.ReadBindVertices(0,0,1,binding);
    if(result==MMS_OK)result=alias.Evaluate({1,3},frame);
    if(result==MMS_OK)result=alias.Release();
    if(result==MMS_OK)result=frame.Retain(frameAlias);
    if(result==MMS_OK)result=frame.Release();
    if(result==MMS_OK)result=frameAlias.ModelAt(0,modelCopy);
    if(result==MMS_OK)result=frameAlias.ReadVertices(0,0,1,vertices);
    if(result==MMS_OK)result=frameAlias.Release();
    if(result==MMS_OK){*info=infoCopy;*index=indices[0];*material=materials[0];*bindVertex=binding[0];*frameVertex=vertices[0];*model=modelCopy;}
    return result;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsEvaluationHostSdkFrame(MmsEvaluationSceneModelV1* model, MmsEvaluationScenePoseV1* pose) {
    if (!model || !pose) return MMS_E_ARGUMENT;
    mms::sdk::EvaluationSceneSource source;
    mms::sdk::EvaluationSceneFrame frame;
    MmsEvaluationSceneModelV1 modelCopy{};MmsEvaluationScenePoseV1 poseCopy{};
    auto result=sdkServices.Capture(source);
    if(result==MMS_OK)result=source.Evaluate({1,3},frame);
    if(result==MMS_OK)result=source.Release();
    if(result==MMS_OK)result=frame.ModelAt(0,modelCopy);
    if(result==MMS_OK)result=frame.ReadBonePose(0,0,poseCopy);
    if(result==MMS_OK)result=frame.Release();
    if(result==MMS_OK){*model=modelCopy;*pose=poseCopy;}
    return result;
}
extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor,
    uint32_t bytes, MmsPluginApiV1* out) {
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor) return MMS_E_VERSION;
    *out = {{sizeof(*out),1,0},Create,Start,Event,Stop,Destroy}; return MMS_OK;
}
