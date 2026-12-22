// Reuse the real 1.4-1.6 fake tables, then add a 1.7 source-only table.
#include <algorithm>
#include <mms/cpp/bone_motion_curve.hpp>
#define main existing_evaluation_sdk_main
#include "evaluation_cpp_sdk_tests.cpp"
#undef main

namespace {
struct ReferenceFake : MaterialFake {
    MmsEvaluationApiV1 reference{};
    unsigned referenceCalls=0,tableCalls=0;
    int fault=0;
    MmsResult referenceResult=MMS_OK;
    ReferenceFake() {
        std::memcpy(&reference,&material,sizeof(material));reference.h={sizeof(reference),1,0};
        reference.getReferenceCapabilities=Caps17;reference.createReferenceSceneSource=Create17;
        reference.readMaterialReferences=Read17;reference.readToonTable=Table17;
    }
    MmsHostV1 ReferenceHost(){auto host=Host();host.queryService=Query17;return host;}
    static ReferenceFake& Self17(void* context){return *static_cast<ReferenceFake*>(context);}
    static MmsResult MMS_CALL Query17(void* context,MmsString name,uint32_t major,uint32_t minor,uint32_t bytes,void* out){auto& f=Self17(context);
        f.queryMajor=major;f.queryMinor=minor;f.queryBytes=bytes;f.queriedName=name.bytes==18&&!std::memcmp(name.data,"mms.scene.evaluate",18);
        if(!out||bytes<sizeof(f.reference))return MMS_E_ARGUMENT;std::memcpy(out,&f.reference,sizeof(f.reference));return f.queryResult;
    }
    static MmsResult MMS_CALL Create17(void* context,const MmsEvaluationSceneQueryV1* query,MmsHandle* out){return Create(context,query,out);}
    static MmsResult MMS_CALL Caps17(void* context,MmsEvaluationReferenceCapsV1* out){auto& f=Self17(context);
        *out={H<MmsEvaluationReferenceCapsV1>(),MMS_EVALUATION_REFERENCE_CAP_RUNTIME_FIELDS,0};if(f.fault==1)out->reserved=1;return f.referenceResult;
    }
    static MmsResult MMS_CALL Read17(void* context,MmsHandle handle,uint32_t model,uint32_t index,MmsEvaluationMaterialReferencesV1* out){auto& f=Self17(context);++f.referenceCalls;
        if(!Range(f,handle,model,index,1,2,false))return MMS_E_NOT_FOUND;
        *out={};out->h=H<MmsEvaluationMaterialReferencesV1>();out->material={100+model,200+index};out->index=index;
        out->flags=model?MMS_EVALUATION_MATERIAL_FORMAT_PMD:MMS_EVALUATION_MATERIAL_FORMAT_PMX;
        out->texturePath[0]=0x9ad8;out->spherePath[0]='s';out->toonPath[0]='t';out->toonReference=0xfe;
        if(f.fault==2)out->h.major=2;if(f.fault==3)out->material={};if(f.fault==4)out->index++;
        if(f.fault==5)out->flags=0;if(f.fault==6)out->reserved=1;
        if(f.fault==7)std::fill(std::begin(out->texturePath),std::end(out->texturePath),uint16_t('x'));
        if(f.fault==8)std::fill(std::begin(out->spherePath),std::end(out->spherePath),uint16_t('x'));
        if(f.fault==9)std::fill(std::begin(out->toonPath),std::end(out->toonPath),uint16_t('x'));
        return f.referenceResult;
    }
    static MmsResult MMS_CALL Table17(void* context,MmsHandle handle,uint32_t model,MmsEvaluationToonTableV1* out){auto& f=Self17(context);++f.tableCalls;
        if(!f.Find(handle)||model>1)return MMS_E_NOT_FOUND;
        *out={};out->h=H<MmsEvaluationToonTableV1>();out->modelDirectory[0]='D';std::memset(out->fileNames[9],0x81,100);
        if(f.fault==10)out->h.major=2;if(f.fault==11)std::fill(std::begin(out->modelDirectory),std::end(out->modelDirectory),uint16_t('x'));
        return f.referenceResult;
    }
};
static_assert(!std::is_copy_constructible_v<sdk::EvaluationReferenceSource>);
static_assert(!std::is_move_assignable_v<sdk::EvaluationReferenceSource>);
static_assert(std::is_nothrow_move_constructible_v<sdk::EvaluationReferenceSource>);

template<class Api,class HostApi>
void CheckApi(const Api& api,uint16_t minor,const HostApi& hostApi){
    CHECK(api.h.size==sizeof(api));
    CHECK(api.h.major==1&&api.h.minor==minor);
    CHECK(api.context==hostApi.context&&api.retain==hostApi.retain&&api.release==hostApi.release);
}

template<class Material,class HostApi>
void CheckMaterialViews(const Material& material,const HostApi& hostApi){
    const auto& mesh=material.Mesh();
    CheckApi(material.api(),0,hostApi);
    CheckApi(mesh.api(),0,hostApi);
    CHECK(material.get()&&mesh.get()==material.get());
    CHECK(material.api().materialAt==hostApi.materialAt&&material.api().readFrameMaterials==hostApi.readFrameMaterials);
    CHECK(mesh.api().readBonePose==hostApi.readBonePose&&mesh.api().readMeshVertices==hostApi.readMeshVertices);
}

void PrefixViews(){
    stage="reference prefix views";ReferenceFake fake;
    const auto referenceTable=fake.reference;
    sdk::EvaluationReferenceServices referenceService;
    CHECK(sdk::EvaluationReferenceServices::Query(fake.ReferenceHost(),referenceService)==MMS_OK);
    sdk::EvaluationReferenceSource source,retained;
    CHECK(referenceService.Capture(source)==MMS_OK);
    CheckApi(source.api(),0,referenceTable);
    CheckMaterialViews(source.Material(),referenceTable);
    CHECK(source.get()==source.Material().get());
    CHECK(source.Retain(retained)==MMS_OK&&retained.get()!=source.get());
    sdk::EvaluationReferenceSource moved(std::move(retained));
    CHECK(!retained&&!retained.get());
    CheckApi(moved.api(),0,referenceTable);
    CheckMaterialViews(moved.Material(),referenceTable);
    CHECK(moved.get()==moved.Material().get());
    sdk::EvaluationMaterialFrame frame,retainedFrame;
    CHECK(moved.Material().Evaluate({1,2},frame)==MMS_OK);
    CheckMaterialViews(frame,referenceTable);
    CHECK(frame.Retain(retainedFrame)==MMS_OK&&retainedFrame.get()!=frame.get());
    CheckMaterialViews(retainedFrame,referenceTable);
    CHECK(source.Release()==MMS_OK&&moved.Release()==MMS_OK&&frame.Release()==MMS_OK);
    std::vector<MmsEvaluationMaterialV1> materials;
    std::vector<MmsEvaluationMeshVertexV1> vertices;
    CHECK(retainedFrame.ReadMaterials(0,1,1,materials)==MMS_OK&&materials.size()==1&&materials[0].index==1);
    CHECK(retainedFrame.Mesh().ReadVertices(0,1,1,vertices)==MMS_OK&&vertices.size()==1&&vertices[0].position[0]==11.f);
    CHECK(retainedFrame.Release()==MMS_OK&&fake.Live()==0);
    CheckApi(referenceService.api(),0,referenceTable);
    CHECK(Same(referenceService.api().h,referenceTable.h)&&Same(fake.reference.h,referenceTable.h));

    stage="material prefix views";
    const auto materialTable=fake.material;
    sdk::EvaluationMaterialServices materialService;sdk::EvaluationMaterialSource materialSource;
    CHECK(sdk::EvaluationMaterialServices::Query(fake.MaterialHost(),materialService)==MMS_OK);
    CHECK(materialService.Capture(materialSource)==MMS_OK);
    CheckMaterialViews(materialSource,materialTable);
    CHECK(materialSource.Evaluate({1,2},frame)==MMS_OK);
    CheckMaterialViews(frame,materialTable);
    const auto detachedApi=frame.Mesh().api();
    const auto handle=frame.detach();
    CHECK(handle&&!frame&&detachedApi.release(detachedApi.context,handle)==MMS_OK);
    CHECK(materialSource.Release()==MMS_OK&&fake.Live()==0);
    CheckApi(materialService.api(),0,materialTable);
    CHECK(Same(materialService.api().h,materialTable.h)&&Same(fake.material.h,materialTable.h));
}

template<class Service,class Source,class Api>
void CheckCompatibleQuery(const MmsHostV1& host,Api& hostApi,uint16_t minor){
    // This fake writes only the supplied prefix but advertises a newer table.
    // Keep compatible negotiation, without publishing bytes we never received.
    const auto original=hostApi.h;
    const MmsHeader advertised{static_cast<uint32_t>(sizeof(Api)+sizeof(void*)),1,static_cast<uint16_t>(minor+1)};
    hostApi.h=advertised;
    Service service;Source source;
    CHECK(Service::Query(host,service)==MMS_OK&&service.ready());
    CheckApi(service.api(),minor,hostApi);
    CHECK(service.Capture(source)==MMS_OK);
    CheckApi(source.api(),minor,hostApi);
    CHECK(source.Release()==MMS_OK&&Same(hostApi.h,advertised));
    hostApi.h=original;
}

void CompatibleQueries(){
    stage="compatible queries";ReferenceFake fake;
    CheckCompatibleQuery<sdk::EvaluationServices,sdk::EvaluationSceneSource>(fake.Host(),fake.table,0);
    CheckCompatibleQuery<sdk::EvaluationMeshServices,sdk::EvaluationMeshSource>(fake.MeshHost(),fake.mesh,0);
    CheckCompatibleQuery<sdk::EvaluationMaterialServices,sdk::EvaluationMaterialSource>(fake.MaterialHost(),fake.material,0);
    CheckCompatibleQuery<sdk::EvaluationReferenceServices,sdk::EvaluationReferenceSource>(fake.ReferenceHost(),fake.reference,0);
    CHECK(fake.Live()==0);
}

void InternalLeasePrefix(){
    // Mesh wrappers keep the unified 1.0 API table without altering api().
    stage="internal lease prefix";MeshFake fake;
    CheckApi(fake.mesh,0,fake.mesh);
}

void SignedSceneSdk() {
    stage = "signed scene SDK";
    struct SignedFake : ReferenceFake {
        MmsEvaluationApiV1 signedScene{};
        uint32_t kind = UINT32_MAX;
    } fake;
    std::memcpy(&fake.signedScene, &fake.reference, sizeof(fake.reference));
    *reinterpret_cast<MmsHeader*>(&fake.signedScene) = {sizeof(fake.signedScene), 1, 0};
    fake.signedScene.createSignedSceneSource = [](void* context, const MmsEvaluationSignedSceneQueryV1* query,
        MmsHandle* out) {
        auto& state = *static_cast<SignedFake*>(context);
        CHECK(query && Same(query->h, H<MmsEvaluationSignedSceneQueryV1>()) && !query->reserved);
        state.kind = query->kind;
        const MmsEvaluationSceneQueryV1 request{H<MmsEvaluationSceneQueryV1>(), query->maxRetainedBytes, 0, 0};
        return Fake::Create(context, &request, out);
    };
    fake.signedScene.evaluateSignedFrame = [](void* context, const MmsEvaluationFrameQueryV1* query, MmsHandle* out) {
        auto& state = *static_cast<SignedFake*>(context);
        const auto* slot = state.Find(query->source);
        CHECK(slot && !slot->frame && query->time.numerator == -7 && query->time.denominator == 20);
        *out = state.Issue({0, true, slot->capture, state.serial++, query->time});
        return *out ? MMS_OK : MMS_E_BUSY;
    };
    auto host = fake.ReferenceHost();
    host.queryService = [](void* context, MmsString name, uint32_t major, uint32_t minor, uint32_t bytes, void* out) {
        auto& state = *static_cast<SignedFake*>(context);
        CHECK(name.bytes == 18 && !std::memcmp(name.data, "mms.scene.evaluate", 18));
        CHECK(major == 1 && minor == 0 && bytes == sizeof(state.signedScene));
        std::memcpy(out, &state.signedScene, bytes);
        return MMS_OK;
    };
    sdk::EvaluationSignedSceneServices service;
    CHECK(sdk::EvaluationSignedSceneServices::Query(host, service) == MMS_OK);
    sdk::EvaluationSceneSource signedSource, retained;
    sdk::EvaluationSceneFrame frame;
    constexpr MmsTime negative{-7, 20};
    CHECK(service.Capture(signedSource, 4096) == MMS_OK && fake.kind == MMS_EVALUATION_SIGNED_SCENE_SKELETON &&
        fake.captureQuery.maxRetainedBytes == 4096);
    CHECK(signedSource.Retain(retained) == MMS_OK && signedSource.Release() == MMS_OK);
    sdk::EvaluationSceneSource moved(std::move(retained));
    CHECK(moved.Evaluate(negative, frame) == MMS_OK && moved.Release() == MMS_OK);
    MmsEvaluationFrameInfoV1 info{};
    CHECK(frame.Info(info) == MMS_OK && info.time.numerator == -7 && info.time.denominator == 20);
    MmsEvaluationScenePoseV1 pose{};
    CHECK(frame.ReadBonePose(0, 0, pose) == MMS_OK && pose.rigid[12] == -10.5f);
    CHECK(frame.Release() == MMS_OK);
    sdk::EvaluationMeshSource mesh;
    sdk::EvaluationMeshFrame meshFrame;
    CHECK(service.Capture(mesh) == MMS_OK && fake.kind == MMS_EVALUATION_SIGNED_SCENE_MESH);
    CHECK(mesh.Evaluate(negative, meshFrame) == MMS_OK && meshFrame.Info(info) == MMS_OK);
    CHECK(mesh.Release() == MMS_OK && meshFrame.Release() == MMS_OK);
    sdk::EvaluationMaterialSource material;
    sdk::EvaluationMaterialFrame materialFrame;
    CHECK(service.Capture(material) == MMS_OK && fake.kind == MMS_EVALUATION_SIGNED_SCENE_MATERIALS);
    CHECK(material.Evaluate(negative, materialFrame) == MMS_OK && materialFrame.Mesh().Info(info) == MMS_OK);
    CHECK(material.Release() == MMS_OK && materialFrame.Release() == MMS_OK);
    sdk::EvaluationReferenceSource reference;
    CHECK(service.Capture(reference) == MMS_OK && fake.kind == MMS_EVALUATION_SIGNED_SCENE_REFERENCES);
    CHECK(reference.Material().Evaluate(negative, materialFrame) == MMS_OK);
    CHECK(reference.Release() == MMS_OK && materialFrame.Release() == MMS_OK && !fake.Live());
    const auto evaluate = fake.signedScene.evaluateSignedFrame;
    fake.signedScene.evaluateSignedFrame = nullptr;
    CHECK(sdk::EvaluationSignedSceneServices::Query(host, service) == MMS_E_UNSUPPORTED && service.ready());
    fake.signedScene.evaluateSignedFrame = evaluate;
}

void EnvironmentMotionSdk() {
    stage = "environment motion SDK";
    struct EnvironmentFake : Fake {
        MmsEvaluationApiV1 table21;
        MmsEvaluationApiV1 table22;
        MmsEvaluationApiV1 table23;
        MmsEvaluationApiV1 table24;
        MmsEvaluationApiV1 table25;
        MmsEnvironmentMotionSampleV1 sample{};
        MmsEnvironmentTailInfoV1 tail{H<MmsEnvironmentTailInfoV1>(), MMS_ENVIRONMENT_SHADOW,
            MMS_ENVIRONMENT_CURVE_LEGACY, 0, 0};
        unsigned writes = 0, curveWrites = 0, positiveWrites = 0, positiveRemovals = 0;
        unsigned tailWrites = 0, tailModeChanges = 0;
        bool queryRejectsVersion = false;
    } fake;
    std::memset(&fake.table21, 0, sizeof(fake.table21));
    std::memcpy(&fake.table21, &fake.table, sizeof(fake.table));
    fake.table21.h = H<MmsEvaluationApiV1>();
    fake.table21.createEnvironmentMotionSource = Fake::Create;
    fake.table21.describeEnvironmentMotion = [](void* context, MmsHandle handle, MmsEnvironmentMotionInfoV1* out) {
        CHECK(Fake::Self(context).Find(handle) && Same(out->h, H<MmsEnvironmentMotionInfoV1>()));
        *out = {H<MmsEnvironmentMotionInfoV1>(), 7, 2, 3, 4096, {2, 2, 2}, 1};
        return MMS_OK;
    };
    fake.table21.readEnvironmentMotionKeys = [](void* context, MmsHandle handle, uint32_t track, uint32_t first,
        uint32_t count, MmsEnvironmentMotionKeyV1* out) {
        CHECK(Fake::Self(context).Find(handle) && track == MMS_ENVIRONMENT_SHADOW && !first && count == 2);
        out[0] = {H<MmsEnvironmentMotionKeyV1>(), -4, MMS_MOTION_KEY_SELECTED, {}};
        out[1] = {H<MmsEnvironmentMotionKeyV1>(), 0, 0, {}};
        out[0].value.shadow = {.25f, 1};
        out[1].value.shadow = {.5f, 2};
        return MMS_OK;
    };
    fake.table21.sampleEnvironmentMotion = [](void* context, MmsHandle handle, MmsTime time, uint32_t flags,
        MmsEnvironmentMotionSampleV1* out) {
        auto& state = *static_cast<EnvironmentFake*>(context);
        CHECK(state.Find(handle) && Same(out->h, H<MmsEnvironmentMotionSampleV1>()));
        CHECK(time.numerator == -7 && time.denominator == 20 && flags == MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW);
        *out = state.sample;
        return MMS_OK;
    };
    fake.table22 = fake.table21;
    fake.table22.h = H<MmsEvaluationApiV1>();
    fake.table22.replaceEnvironmentMotionRange = [](void* context, MmsHandle handle,
        const MmsEnvironmentMotionReplaceV1* edit) {
        auto& state = *static_cast<EnvironmentFake*>(context);
        CHECK(state.Find(handle) && Same(edit->h, H<MmsEnvironmentMotionReplaceV1>()));
        CHECK(edit->track == MMS_ENVIRONMENT_SHADOW && edit->firstFrame == -4 && edit->lastFrame == 0 &&
            !edit->reserved && edit->keys.count == 2 && edit->keys.stride == sizeof(MmsEnvironmentMotionKeyV1) &&
            edit->keys.recordVersion == 1);
        const auto* keys = static_cast<const MmsEnvironmentMotionKeyV1*>(edit->keys.data);
        CHECK(keys && keys[0].frame == -4 && keys[1].value.shadow.mode == 2);
        ++state.writes;
        return MMS_E_STALE;
    };
    fake.table23 = fake.table22;
    fake.table23.h = H<MmsEvaluationApiV1>();
    fake.table23.replaceNegativeEnvironmentCurves = [](void* context, MmsHandle handle,
        const MmsEnvironmentCurveReplaceV1* request) {
        auto& state = *static_cast<EnvironmentFake*>(context);
        CHECK(state.Find(handle) && Same(request->h, H<MmsEnvironmentCurveReplaceV1>()));
        CHECK(request->track == MMS_ENVIRONMENT_SHADOW && !request->reserved && request->edits.count == 1 &&
            request->edits.stride == sizeof(MmsEnvironmentCurveEditV1) && request->edits.recordVersion == 1);
        const auto* edit = static_cast<const MmsEnvironmentCurveEditV1*>(request->edits.data);
        CHECK(edit && Same(edit->h, H<MmsEnvironmentCurveEditV1>()) && edit->frame == -4 &&
            edit->mode == MMS_ENVIRONMENT_CURVE_AUTHORED && edit->lanes.count == 2 &&
            edit->lanes.stride == sizeof(MmsEnvironmentCurveLaneV1) && edit->lanes.recordVersion == 1);
        const auto* lanes = static_cast<const MmsEnvironmentCurveLaneV1*>(edit->lanes.data);
        CHECK(lanes && Same(lanes[0].h, H<MmsEnvironmentCurveLaneV1>()) && lanes[0].lane == 0 &&
            lanes[0].points.count == 2 && lanes[1].lane == 1 && lanes[1].points.count == 2 &&
            lanes[1].points.stride == sizeof(MmsEnvironmentCurvePointV1) && lanes[1].points.recordVersion == 1);
        const auto* points = static_cast<const MmsEnvironmentCurvePointV1*>(lanes[1].points.data);
        CHECK(points && Same(points[0].h, H<MmsEnvironmentCurvePointV1>()) && points[0].frame == -8 &&
            points[1].frame == -4 && points[1].interpolation == MMS_ENVIRONMENT_CURVE_BEZIER &&
            points[1].value == .25 && points[1].inSlope == .5);
        return ++state.curveWrites == 1 ? MMS_E_STALE : MMS_OK;
    };
    fake.table24 = fake.table23;
    fake.table24.h = H<MmsEvaluationApiV1>();
    fake.table24.replacePositiveEnvironmentCurves = [](void* context, MmsHandle handle,
        const MmsPositiveEnvironmentCurvesV1* request) {
        auto& state = *static_cast<EnvironmentFake*>(context);
        CHECK(state.Find(handle) && Same(request->h, H<MmsPositiveEnvironmentCurvesV1>()));
        CHECK(request->track == MMS_ENVIRONMENT_SHADOW && request->lanes.stride == sizeof(MmsEnvironmentCurveLaneV1) &&
            request->lanes.recordVersion == 1);
        if (request->flags == MMS_ENVIRONMENT_CURVE_REMOVE) {
            CHECK(!request->lanes.count && !request->lanes.data);
            ++state.positiveRemovals;
            return MMS_OK;
        }
        CHECK(!request->flags && request->lanes.count == 2);
        const auto* lanes = static_cast<const MmsEnvironmentCurveLaneV1*>(request->lanes.data);
        CHECK(lanes && Same(lanes[1].h, H<MmsEnvironmentCurveLaneV1>()) && lanes[1].lane == 1 &&
            lanes[1].points.count == 2 && lanes[1].points.stride == sizeof(MmsEnvironmentCurvePointV1) &&
            lanes[1].points.recordVersion == 1);
        const auto* points = static_cast<const MmsEnvironmentCurvePointV1*>(lanes[1].points.data);
        CHECK(points && Same(points[0].h, H<MmsEnvironmentCurvePointV1>()) && points[0].frame == 0 &&
            points[1].frame == 12 && points[1].interpolation == MMS_ENVIRONMENT_CURVE_BEZIER &&
            points[1].value == .125 && points[1].outWeight == .25);
        return ++state.positiveWrites == 1 ? MMS_E_STALE : MMS_OK;
    };
    fake.table25 = fake.table24;
    fake.table25.h = H<MmsEvaluationApiV1>();
    fake.table25.describeEnvironmentTail = [](void* context, MmsHandle handle, uint32_t track,
        MmsEnvironmentTailInfoV1* out) {
        auto& state = *static_cast<EnvironmentFake*>(context);
        CHECK(state.Find(handle) && track == MMS_ENVIRONMENT_SHADOW && Same(out->h, H<MmsEnvironmentTailInfoV1>()));
        *out = state.tail;
        return MMS_OK;
    };
    fake.table25.replaceEnvironmentTailCurves = [](void* context, MmsHandle handle, const MmsEnvironmentTailEditV1* edit) {
        auto& state = *static_cast<EnvironmentFake*>(context);
        CHECK(state.Find(handle) && Same(edit->h, H<MmsEnvironmentTailEditV1>()) &&
            edit->track == MMS_ENVIRONMENT_SHADOW && edit->lanes.stride == sizeof(MmsEnvironmentCurveLaneV1) &&
            edit->lanes.recordVersion == 1);
        if (edit->mode != MMS_ENVIRONMENT_CURVE_AUTHORED) {
            CHECK(edit->mode <= MMS_ENVIRONMENT_CURVE_NATIVE && !edit->lanes.count && !edit->lanes.data);
            ++state.tailModeChanges;
            return MMS_OK;
        }
        const auto* lanes = static_cast<const MmsEnvironmentCurveLaneV1*>(edit->lanes.data);
        CHECK(edit->lanes.count == 2 && lanes && Same(lanes[1].h, H<MmsEnvironmentCurveLaneV1>()) &&
            lanes[1].lane == 1 && lanes[1].points.count == 2 &&
            lanes[1].points.stride == sizeof(MmsEnvironmentCurvePointV1) && lanes[1].points.recordVersion == 1);
        const auto* points = static_cast<const MmsEnvironmentCurvePointV1*>(lanes[1].points.data);
        CHECK(points && Same(points[0].h, H<MmsEnvironmentCurvePointV1>()) && points[0].frame == -4 &&
            points[1].frame == 0 && points[1].interpolation == MMS_ENVIRONMENT_CURVE_BEZIER &&
            points[1].value == .5 && points[1].inSlope == -1);
        return ++state.tailWrites == 1 ? MMS_E_STALE : MMS_OK;
    };
    auto host = fake.Host();
    host.queryService = [](void* context, MmsString name, uint32_t major, uint32_t minor, uint32_t bytes, void* out) {
        const auto& state = *static_cast<EnvironmentFake*>(context);
        CHECK(name.bytes == 18 && !std::memcmp(name.data, "mms.scene.evaluate", 18));
        CHECK(major == 1 && minor == 0 && bytes == sizeof(state.table25));
        if (state.queryRejectsVersion) return MMS_E_VERSION;
        std::memcpy(out, &state.table25, bytes);
        return MMS_OK;
    };
    sdk::EvaluationEnvironmentMotionServices service;
    sdk::EvaluationEnvironmentMotionSource source, retained;
    CHECK(sdk::EvaluationEnvironmentMotionServices::Query(host, service) == MMS_OK);
    CHECK(service.Capture(source, 4096) == MMS_OK && fake.captureQuery.maxRetainedBytes == 4096);
    CHECK(source.Retain(retained) == MMS_OK && source.Release() == MMS_OK);
    MmsEnvironmentMotionInfoV1 info{};
    CHECK(retained.Describe(info) == MMS_OK && info.keyCounts[MMS_ENVIRONMENT_SHADOW] == 2);
    std::vector<MmsEnvironmentMotionKeyV1> keys;
    CHECK(retained.ReadKeys(MMS_ENVIRONMENT_SHADOW, 0, 2, keys) == MMS_OK && keys.size() == 2 &&
        keys[0].frame == -4 && keys[1].value.shadow.mode == 2);
    CHECK(retained.ReadKeys(3, 0, 1, keys) == MMS_E_ARGUMENT && keys.size() == 2);
    fake.sample.h = H<MmsEnvironmentMotionSampleV1>();
    fake.sample.gravity.noise = -13;
    MmsEnvironmentMotionSampleV1 sample{};
    MmsResult result = MMS_E_FAILED;
    std::thread worker([&] {
        result = retained.Sample({-7, 20}, sample, MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW);
    });
    worker.join();
    CHECK(result == MMS_OK && sample.gravity.noise == -13);
    fake.sample.gravity.noiseEnabled = 2;
    CHECK(retained.Sample({-7, 20}, sample, MMS_ENVIRONMENT_INTERPOLATE_ADJACENT_SHADOW) == MMS_E_FAILED &&
        sample.gravity.noise == -13 && sample.gravity.noiseEnabled == 0);
    CHECK(retained.Release() == MMS_OK && !fake.Live());
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryWrite(host, service) == MMS_OK);
    CHECK(service.Capture(source) == MMS_OK && source.Retain(retained) == MMS_OK && source.Release() == MMS_OK);
    CHECK(retained.ReplaceRange(MMS_ENVIRONMENT_SHADOW, -4, 0, keys) == MMS_E_STALE && fake.writes == 1);
    fake.queryRejectsVersion = true;
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryCurveWrite(host, service) == MMS_E_VERSION);
    fake.queryRejectsVersion = false;
    const auto curveWrite = fake.table25.replaceNegativeEnvironmentCurves;
    fake.table25.replaceNegativeEnvironmentCurves = nullptr;
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryCurveWrite(host, service) == MMS_E_UNSUPPORTED);
    fake.table25.replaceNegativeEnvironmentCurves = curveWrite;
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryCurveWrite(host, service) == MMS_OK);
    CHECK(retained.Release() == MMS_OK && !fake.Live());
    CHECK(retained.ReplaceRange(MMS_ENVIRONMENT_SHADOW, -4, 0, keys) == MMS_E_NOT_READY);

    const MmsEnvironmentCurvePointV1 modes[]{
        {H<MmsEnvironmentCurvePointV1>(), -8, MMS_ENVIRONMENT_CURVE_STEP, 2, 0, 0, .25, .25},
        {H<MmsEnvironmentCurvePointV1>(), -4, MMS_ENVIRONMENT_CURVE_STEP, 1, 0, 0, .25, .25}};
    const MmsEnvironmentCurvePointV1 distances[]{
        {H<MmsEnvironmentCurvePointV1>(), -8, MMS_ENVIRONMENT_CURVE_LINEAR, .5, 0, 0, .25, .25},
        {H<MmsEnvironmentCurvePointV1>(), -4, MMS_ENVIRONMENT_CURVE_BEZIER, .25, .5, 0, .25, .25}};
    const MmsEnvironmentCurveLaneV1 lanes[]{
        {H<MmsEnvironmentCurveLaneV1>(), 0, 0, {modes, 2, sizeof(MmsEnvironmentCurvePointV1), 1}},
        {H<MmsEnvironmentCurveLaneV1>(), 1, 0, {distances, 2, sizeof(MmsEnvironmentCurvePointV1), 1}}};
    const MmsEnvironmentCurveEditV1 edit{H<MmsEnvironmentCurveEditV1>(), -4, MMS_ENVIRONMENT_CURVE_AUTHORED,
        {lanes, 2, sizeof(MmsEnvironmentCurveLaneV1), 1}};
    CHECK(source.ReplaceNegativeCurves(MMS_ENVIRONMENT_SHADOW, &edit, 1) == MMS_E_NOT_READY);
    CHECK(service.Capture(source) == MMS_OK && source.Retain(retained) == MMS_OK && source.Release() == MMS_OK);
    const auto handle = retained.handle();
    CHECK(retained.ReplaceRange(MMS_ENVIRONMENT_SHADOW, -4, 0, keys) == MMS_E_STALE && fake.writes == 2);
    CHECK(retained.ReplaceNegativeCurves(MMS_ENVIRONMENT_SHADOW, &edit, 1) == MMS_E_STALE &&
        retained.handle() == handle && fake.Live() == 1);
    CHECK(retained.ReplaceNegativeCurves(MMS_ENVIRONMENT_SHADOW, &edit, 1) == MMS_OK &&
        retained.handle() == handle && fake.curveWrites == 2);

    stage = "positive environment curve SDK";
    const MmsEnvironmentCurvePointV1 positiveModes[]{
        {H<MmsEnvironmentCurvePointV1>(), 0, MMS_ENVIRONMENT_CURVE_STEP, 1, 0, 0, .25, .25},
        {H<MmsEnvironmentCurvePointV1>(), 12, MMS_ENVIRONMENT_CURVE_STEP, 2, 0, 0, .25, .25}};
    const MmsEnvironmentCurvePointV1 positiveDistances[]{
        {H<MmsEnvironmentCurvePointV1>(), 0, MMS_ENVIRONMENT_CURVE_LINEAR, .25, 0, 0, .25, .25},
        {H<MmsEnvironmentCurvePointV1>(), 12, MMS_ENVIRONMENT_CURVE_BEZIER, .125, 0, 0, .25, .25}};
    const MmsEnvironmentCurveLaneV1 positiveLanes[]{
        {H<MmsEnvironmentCurveLaneV1>(), 0, 0, {positiveModes, 2, sizeof(MmsEnvironmentCurvePointV1), 1}},
        {H<MmsEnvironmentCurveLaneV1>(), 1, 0, {positiveDistances, 2, sizeof(MmsEnvironmentCurvePointV1), 1}}};
    CHECK(source.RemovePositiveCurves(MMS_ENVIRONMENT_SHADOW) == MMS_E_NOT_READY);
    fake.queryRejectsVersion = true;
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryPositiveCurveWrite(host, service) == MMS_E_VERSION);
    fake.queryRejectsVersion = false;
    const auto positiveWrite = fake.table25.replacePositiveEnvironmentCurves;
    fake.table25.replacePositiveEnvironmentCurves = nullptr;
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryPositiveCurveWrite(host, service) == MMS_E_UNSUPPORTED);
    fake.table25.replacePositiveEnvironmentCurves = positiveWrite;
    auto& header25 = *reinterpret_cast<MmsHeader*>(&fake.table25);
    header25.size = sizeof(fake.table25) - 1;
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryPositiveCurveWrite(host, service) == MMS_E_VERSION);
    header25.size = sizeof(fake.table25);
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryPositiveCurveWrite(host, service) == MMS_OK);
    CHECK(retained.Release() == MMS_OK && !fake.Live());

    CHECK(service.Capture(source) == MMS_OK && source.Retain(retained) == MMS_OK && source.Release() == MMS_OK);
    const auto positiveHandle = retained.handle();
    CHECK(retained.ReplaceRange(MMS_ENVIRONMENT_SHADOW, -4, 0, keys) == MMS_E_STALE && fake.writes == 3);
    CHECK(retained.ReplaceNegativeCurves(MMS_ENVIRONMENT_SHADOW, &edit, 1) == MMS_OK && fake.curveWrites == 3);
    CHECK(retained.ReplacePositiveCurves(MMS_ENVIRONMENT_SHADOW, positiveLanes, 2) == MMS_E_STALE &&
        retained.handle() == positiveHandle && fake.Live() == 1);
    CHECK(retained.ReplacePositiveCurves(MMS_ENVIRONMENT_SHADOW, positiveLanes, 2) == MMS_OK && fake.positiveWrites == 2);
    CHECK(retained.RemovePositiveCurves(MMS_ENVIRONMENT_SHADOW) == MMS_OK && fake.positiveRemovals == 1 &&
        retained.handle() == positiveHandle);

    stage = "environment tail SDK";
    MmsEnvironmentTailInfoV1 tail = Poison<MmsEnvironmentTailInfoV1>();
    CHECK(source.DescribeTail(MMS_ENVIRONMENT_SHADOW, tail) == MMS_E_NOT_READY && Unchanged(tail));
    fake.queryRejectsVersion = true;
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryTail(host, service) == MMS_E_VERSION);
    fake.queryRejectsVersion = false;
    const auto describeTail = fake.table25.describeEnvironmentTail;
    fake.table25.describeEnvironmentTail = nullptr;
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryTail(host, service) == MMS_E_UNSUPPORTED);
    fake.table25.describeEnvironmentTail = describeTail;
    CHECK(sdk::EvaluationEnvironmentMotionServices::QueryTail(host, service) == MMS_OK);
    CHECK(retained.Release() == MMS_OK && !fake.Live());

    CHECK(service.Capture(source) == MMS_OK && source.Retain(retained) == MMS_OK && source.Release() == MMS_OK);
    CHECK(retained.DescribeTail(3, tail) == MMS_E_ARGUMENT && Unchanged(tail));
    CHECK(retained.DescribeTail(MMS_ENVIRONMENT_SHADOW, tail) == MMS_OK &&
        tail.track == MMS_ENVIRONMENT_SHADOW && tail.mode == MMS_ENVIRONMENT_CURVE_LEGACY && tail.firstFrame == 0);
    fake.tail.mode = MMS_ENVIRONMENT_CURVE_AUTHORED;
    tail = Poison<MmsEnvironmentTailInfoV1>();
    CHECK(retained.DescribeTail(MMS_ENVIRONMENT_SHADOW, tail) == MMS_E_FAILED && Unchanged(tail));
    fake.tail.firstFrame = -4;
    fake.tail.reserved = 1;
    CHECK(retained.DescribeTail(MMS_ENVIRONMENT_SHADOW, tail) == MMS_E_FAILED && Unchanged(tail));
    fake.tail.reserved = 0;
    fake.tail.track = MMS_ENVIRONMENT_LIGHT;
    CHECK(retained.DescribeTail(MMS_ENVIRONMENT_SHADOW, tail) == MMS_E_FAILED && Unchanged(tail));
    fake.tail.track = MMS_ENVIRONMENT_SHADOW;
    result = MMS_E_FAILED;
    std::thread tailWorker([&] { result = retained.DescribeTail(MMS_ENVIRONMENT_SHADOW, tail); });
    tailWorker.join();
    CHECK(result == MMS_OK && tail.firstFrame == -4 && tail.mode == MMS_ENVIRONMENT_CURVE_AUTHORED);

    const MmsEnvironmentCurvePointV1 tailModes[]{
        {H<MmsEnvironmentCurvePointV1>(), -4, MMS_ENVIRONMENT_CURVE_STEP, 1, 0, 0, .25, .25},
        {H<MmsEnvironmentCurvePointV1>(), 0, MMS_ENVIRONMENT_CURVE_STEP, 2, 0, 0, .25, .25}};
    const MmsEnvironmentCurvePointV1 tailDistances[]{
        {H<MmsEnvironmentCurvePointV1>(), -4, MMS_ENVIRONMENT_CURVE_LINEAR, .25, 0, 0, .25, .25},
        {H<MmsEnvironmentCurvePointV1>(), 0, MMS_ENVIRONMENT_CURVE_BEZIER, .5, -1, 0, .25, .25}};
    const MmsEnvironmentCurveLaneV1 tailLanes[]{
        {H<MmsEnvironmentCurveLaneV1>(), 0, 0, {tailModes, 2, sizeof(MmsEnvironmentCurvePointV1), 1}},
        {H<MmsEnvironmentCurveLaneV1>(), 1, 0, {tailDistances, 2, sizeof(MmsEnvironmentCurvePointV1), 1}}};
    const auto tailHandle = retained.handle();
    CHECK(retained.ReplaceRange(MMS_ENVIRONMENT_SHADOW, -4, 0, keys) == MMS_E_STALE && fake.writes == 4);
    CHECK(retained.ReplaceNegativeCurves(MMS_ENVIRONMENT_SHADOW, &edit, 1) == MMS_OK && fake.curveWrites == 4);
    CHECK(retained.ReplacePositiveCurves(MMS_ENVIRONMENT_SHADOW, positiveLanes, 2) == MMS_OK && fake.positiveWrites == 3);
    CHECK(retained.ReplaceTailCurves(MMS_ENVIRONMENT_SHADOW, MMS_ENVIRONMENT_CURVE_AUTHORED, tailLanes, 2) ==
        MMS_E_STALE && retained.handle() == tailHandle && fake.Live() == 1);
    CHECK(retained.ReplaceTailCurves(MMS_ENVIRONMENT_SHADOW, MMS_ENVIRONMENT_CURVE_AUTHORED, tailLanes, 2) ==
        MMS_OK && fake.tailWrites == 2);
    CHECK(retained.ReplaceTailCurves(MMS_ENVIRONMENT_SHADOW, MMS_ENVIRONMENT_CURVE_NATIVE) == MMS_OK);
    CHECK(retained.ReplaceTailCurves(MMS_ENVIRONMENT_SHADOW, MMS_ENVIRONMENT_CURVE_LEGACY) == MMS_OK &&
        fake.tailModeChanges == 2);
    CHECK(retained.DescribeTail(MMS_ENVIRONMENT_SHADOW, tail) == MMS_OK && tail.mode == MMS_ENVIRONMENT_CURVE_AUTHORED &&
        retained.handle() == tailHandle);
    CHECK(retained.Release() == MMS_OK && !fake.Live());
}

void References(){
    stage="reference sdk";ReferenceFake fake;sdk::EvaluationReferenceServices service;
    CHECK(sdk::EvaluationReferenceServices::Query(fake.ReferenceHost(),service)==MMS_OK&&service.ready());
    CHECK(fake.queryMajor==1&&fake.queryMinor==0&&fake.queryBytes==sizeof(MmsEvaluationApiV1)&&fake.queriedName);
    MmsEvaluationReferenceCapsV1 caps{};CHECK(service.Capabilities(caps)==MMS_OK&&caps.flags==MMS_EVALUATION_REFERENCE_CAP_RUNTIME_FIELDS);
    auto badCaps=Poison<MmsEvaluationReferenceCapsV1>();fake.fault=1;CHECK(service.Capabilities(badCaps)==MMS_E_FAILED&&Unchanged(badCaps));fake.fault=0;
    sdk::EvaluationReferenceSource source;CHECK(service.Capture(source,1234)==MMS_OK&&source.get());
    CHECK(source.Material().get()==source.get()&&source.Material().Mesh().get()==source.get()&&fake.captureQuery.maxRetainedBytes==1234);
    // Borrowed C tables describe their own prefix, with the same callbacks and
    // context as a direct C query for that version and the same source handle.
    CheckApiTable(source.api(),fake.reference);
    CheckApiTable(source.Material().api(),fake.reference);
    CheckApiTable(source.Material().Mesh().api(),fake.reference);
    MmsEvaluationMaterialIdV1 id{};
    const auto& material=source.Material().api();
    CHECK(material.materialAt(material.context,source.get(),0,1,&id)==MMS_OK&&id.material.hi==201);
    sdk::EvaluationMaterialFrame frame;
    CHECK(source.Material().Evaluate({1,2},frame)==MMS_OK&&frame.Mesh().get()==frame.get());
    CheckApiTable(frame.api(),fake.reference);
    CheckApiTable(frame.Mesh().api(),fake.reference);
    std::vector<MmsEvaluationMaterialV1> values;
    CHECK(frame.ReadMaterials(0,1,1,values)==MMS_OK&&values.size()==1&&values[0].material.hi==201);
    CHECK(frame.Release()==MMS_OK);
    CHECK(service.Capture(source)==MMS_E_BUSY);
    MmsEvaluationMaterialReferencesV1 refs{};CHECK(source.ReadMaterialReferences(0,1,refs)==MMS_OK&&refs.index==1&&refs.texturePath[0]==0x9ad8);
    MmsEvaluationToonTableV1 table{};CHECK(source.ReadToonTable(0,table)==MMS_OK&&table.fileNames[9][99]==0x81);
    auto poisonRefs=Poison<MmsEvaluationMaterialReferencesV1>();
    for(int fault:{2,3,4,5,6,7,8,9}){fake.fault=fault;CHECK(source.ReadMaterialReferences(0,1,poisonRefs)==(fault==2?MMS_E_VERSION:MMS_E_FAILED)&&Unchanged(poisonRefs));}
    auto poisonTable=Poison<MmsEvaluationToonTableV1>();
    for(int fault:{10,11}){fake.fault=fault;CHECK(source.ReadToonTable(0,poisonTable)==(fault==10?MMS_E_VERSION:MMS_E_FAILED)&&Unchanged(poisonTable));}
    fake.fault=0;fake.referenceResult=MMS_E_CANCELLED;CHECK(source.ReadMaterialReferences(0,1,poisonRefs)==MMS_E_CANCELLED&&Unchanged(poisonRefs));fake.referenceResult=MMS_OK;
    sdk::EvaluationReferenceSource retained;CHECK(source.Retain(retained)==MMS_OK&&retained.get()!=source.get());
    CheckApiTable(retained.Material().api(),fake.reference);
    CheckApiTable(retained.Material().Mesh().api(),fake.reference);
    CHECK(source.Retain(retained)==MMS_E_BUSY);
    const auto original=source.get();fake.results[Release]=MMS_E_BUSY;CHECK(source.Release()==MMS_E_BUSY&&source.get()==original);
    fake.results[Release]=MMS_OK;CHECK(source.Release()==MMS_OK&&!source);
    CHECK(retained.ReadToonTable(0,table)==MMS_OK&&retained.Release()==MMS_OK&&fake.Live()==0);
    sdk::EvaluationReferenceServices preserved=service;fake.queryResult=MMS_E_VERSION;
    CHECK(sdk::EvaluationReferenceServices::Query(fake.ReferenceHost(),preserved)==MMS_E_VERSION&&preserved.ready());
    Fake old;sdk::EvaluationReferenceServices absent;CHECK(sdk::EvaluationReferenceServices::Query(old.Host(),absent)==MMS_E_UNSUPPORTED&&!absent.ready());
}

struct BoneMotionFake : ReferenceFake {
    MmsEvaluationApiV1 motion{};
    MmsEvaluationSourceQueryV1 motionQuery{};
    unsigned keyReads=0;

    BoneMotionFake() {
        motion=reference;
        motion.h={sizeof(motion),1,0};
        motion.createBoneMotionSource=CreateMotion;
        motion.describeBoneMotion=Info;
        motion.boneMotionTrackAt=Track;
        motion.readBoneMotionKeys=Keys;
        motion.boneMotionIkAt=Ik;
    }
    MmsHostV1 MotionHost() {
        auto host=Host();
        host.queryService=QueryMotion;
        return host;
    }
    static BoneMotionFake& SelfMotion(void* context) { return *static_cast<BoneMotionFake*>(context); }
    static MmsResult MMS_CALL QueryMotion(void* context,MmsString name,uint32_t major,uint32_t minor,uint32_t bytes,void* out) {
        auto& fake=SelfMotion(context);
        fake.queryMajor=major;
        fake.queryMinor=minor;
        fake.queryBytes=bytes;
        fake.queriedName=name.bytes==18 && !std::memcmp(name.data,"mms.scene.evaluate",18);
        if(!out || bytes<sizeof(fake.motion)) return MMS_E_ARGUMENT;
        std::memcpy(out,&fake.motion,sizeof(fake.motion));
        return fake.Touch(Query);
    }
    static MmsResult MMS_CALL CreateMotion(void* context,const MmsEvaluationSourceQueryV1* query,MmsHandle* out) {
        auto& fake=SelfMotion(context);
        fake.motionQuery=*query;
        const MmsEvaluationSceneQueryV1 fixtureQuery{H<MmsEvaluationSceneQueryV1>(),query->maxRetainedBytes,0,0};
        return Create(context,&fixtureQuery,out);
    }
    static MmsResult MMS_CALL Info(void* context,MmsHandle handle,MmsBoneMotionInfoV1* out) {
        auto& fake=SelfMotion(context);
        const auto* slot=fake.Find(handle);
        if(!slot) return MMS_E_NOT_FOUND;
        *out={H<MmsBoneMotionInfoV1>(),{{5,6},7},slot->capture,2,4096,{33,44},-5,MMS_MOTION_ACTIVE_MODEL,1,2,1,0,{1}};
        fake.HeaderFault(SourceInfo,*out);
        if(fake.bad[SourceInfo]==4) out->object={};
        if(fake.bad[SourceInfo]==5) out->captureId=0;
        if(fake.bad[SourceInfo]==6) out->flags=0;
        return fake.Touch(SourceInfo);
    }
    static MmsResult MMS_CALL Track(void* context,MmsHandle handle,uint32_t index,MmsBoneMotionTrackV1* out) {
        auto& fake=SelfMotion(context);
        if(!fake.Find(handle) || index) return MMS_E_NOT_FOUND;
        *out={H<MmsBoneMotionTrackV1>(),{33,44},0,2,MMS_MOTION_BONE_SELECTED,0};
        fake.HeaderFault(SourceModel,*out);
        if(fake.bad[SourceModel]==4) out->bone={};
        if(fake.bad[SourceModel]==5) out->firstKey=UINT32_MAX;
        if(fake.bad[SourceModel]==6) out->reserved=1;
        return fake.Touch(SourceModel);
    }
    static MmsResult MMS_CALL Keys(void* context,MmsHandle handle,uint32_t first,uint32_t count,MmsBoneMotionKeyV1* out) {
        auto& fake=SelfMotion(context);
        ++fake.keyReads;
        if(!fake.Find(handle)) return MMS_E_NOT_FOUND;
        if(first>2 || count>2-first || bool(count)!=bool(out)) return MMS_E_ARGUMENT;
        for(uint32_t i=0;i<count;++i) {
            auto& key=out[i];
            key={};
            key.h=H<MmsBoneMotionKeyV1>();
            key.frame=first+i ? 10 : -7;
            key.flags=first+i ? MMS_MOTION_KEY_NATIVE_CONTROLS : MMS_MOTION_KEY_SELECTED;
            key.position[0]=first+i ? 3.5 : 8.5;
            key.rotation[3]=key.scale[0]=key.scale[4]=key.scale[8]=1.0;
            key.interpolation[2]=first+i ? 88 : 0;
        }
        if(count) {
            auto& key=out[count-1];
            fake.HeaderFault(Read,key);
            if(fake.bad[Read]==4) key.scale[8]=std::numeric_limits<double>::infinity();
            if(fake.bad[Read]==5) key.flags=MMS_MOTION_KEY_PHYSICS_DISABLED;
            if(fake.bad[Read]==6) key.reserved=1;
        }
        return fake.Touch(Read);
    }
    static MmsResult MMS_CALL Ik(void* context,MmsHandle handle,uint32_t index,MmsBoneMotionIkV1* out) {
        auto& fake=SelfMotion(context);
        if(!fake.Find(handle) || index) return MMS_E_NOT_FOUND;
        *out={H<MmsBoneMotionIkV1>(),{33,44},1,0};
        fake.HeaderFault(SourceBone,*out);
        if(fake.bad[SourceBone]==4) out->bone={};
        if(fake.bad[SourceBone]==5) out->enabled=2;
        if(fake.bad[SourceBone]==6) out->reserved=1;
        return fake.Touch(SourceBone);
    }
};

void BoneMotion(){
    stage="bone motion SDK";
    BoneMotionFake fake;
    sdk::EvaluationBoneMotionServices service;
    sdk::EvaluationBoneMotionSource source,held,empty;
    static_assert(!std::is_copy_constructible_v<decltype(source)> && !std::is_move_assignable_v<decltype(source)>);
    static_assert(std::is_nothrow_move_constructible_v<decltype(source)>);
    CHECK(!service.ready() && service.Capture(source)==MMS_E_NOT_READY);
    CHECK(sdk::EvaluationBoneMotionServices::Query(fake.MotionHost(),service)==MMS_OK && service.ready());
    CHECK(fake.queryMajor==1 && fake.queryMinor==0 && fake.queryBytes==sizeof(fake.motion) && fake.queriedName);
    CHECK(Same(service.api(),fake.motion));
    const auto advertised=MmsHeader{sizeof(fake.motion)+8,1,9};
    fake.motion.h=advertised;
    CHECK(sdk::EvaluationBoneMotionServices::Query(fake.MotionHost(),service)==MMS_OK);
    CHECK(service.api().h.size==sizeof(fake.motion) && service.api().h.minor==0 && Same(fake.motion.h,advertised));
    const auto negotiated=service.api();
    fake.motion.boneMotionIkAt=nullptr;
    CHECK(sdk::EvaluationBoneMotionServices::Query(fake.MotionHost(),service)==MMS_E_UNSUPPORTED && Same(service.api(),negotiated));
    Fake older;
    CHECK(sdk::EvaluationBoneMotionServices::Query(older.Host(),service)==MMS_E_UNSUPPORTED && Same(service.api(),negotiated));

    const MmsObjectRef selected{{17,71},4};
    fake.results[Capture]=MMS_E_CANCELLED;
    CHECK(service.Capture(empty)==MMS_E_CANCELLED && !empty && fake.Live()==0 && fake.calls[Release]==0);
    fake.results[Capture]=MMS_OK;
    fake.bad[Capture]=1;
    CHECK(service.Capture(empty)==MMS_E_FAILED && !empty && fake.Live()==0);
    fake.bad[Capture]=0;
    CHECK(service.Capture(source,selected,1234)==MMS_OK && source);
    CHECK(service.Capture(source)==MMS_E_BUSY && Same(fake.motionQuery.object,selected));
    CHECK(Same(fake.motionQuery.h,H<MmsEvaluationSourceQueryV1>()) && fake.motionQuery.maxRetainedBytes==1234 &&
          !fake.motionQuery.flags && !fake.motionQuery.reserved);
    CHECK(service.Capture(empty)==MMS_OK && !fake.motionQuery.object.generation && !fake.motionQuery.object.id.lo &&
          !fake.motionQuery.object.id.hi && empty.Release()==MMS_OK);
    MmsBoneMotionInfoV1 info{};
    MmsBoneMotionTrackV1 track{};
    MmsBoneMotionIkV1 ik{};
    CHECK(source.Info(info)==MMS_OK && info.playheadFrame==-5 && info.activeBone.lo==33 && info.registeredKeyDigest[0]==1);
    CHECK(source.TrackAt(0,track)==MMS_OK && track.bone.lo==33 && track.keyCount==2 && track.flags==MMS_MOTION_BONE_SELECTED);
    CHECK(source.IkAt(0,ik)==MMS_OK && ik.bone.lo==33 && ik.enabled==1);
    ReadFailures<MmsBoneMotionInfoV1>(fake,SourceInfo,[&](auto& out){return source.Info(out);});
    ReadFailures<MmsBoneMotionTrackV1>(fake,SourceModel,[&](auto& out){return source.TrackAt(0,out);});
    ReadFailures<MmsBoneMotionIkV1>(fake,SourceBone,[&](auto& out){return source.IkAt(0,out);});

    std::vector<MmsBoneMotionKeyV1> keys;
    CHECK(source.ReadKeys(0,2,keys)==MMS_OK && keys.size()==2 && keys[0].frame==-7 && keys[0].position[0]==8.5 &&
          keys[1].frame==10 && keys[1].interpolation[2]==88);
    const auto original=keys;
    const auto preserved=[&]{return keys.size()==2 && Same(keys[0],original[0]) && Same(keys[1],original[1]);};
    for(int fault:{1,2,3,4,5,6}) {
        fake.bad[Read]=fault;
        CHECK(source.ReadKeys(0,2,keys)==(fault<=3 ? MMS_E_VERSION : MMS_E_FAILED) && preserved());
    }
    fake.bad[Read]=0;
    fake.results[Read]=MMS_E_CANCELLED;
    CHECK(source.ReadKeys(0,2,keys)==MMS_E_CANCELLED && preserved());
    fake.results[Read]=MMS_OK;
    const auto reads=fake.keyReads;
    CHECK(source.ReadKeys(UINT32_MAX,2,keys)==MMS_E_ARGUMENT && preserved());
    CHECK(source.ReadKeys(0,MMS_MOTION_MAX_KEYS_PER_READ+1,keys)==MMS_E_ARGUMENT && preserved());
    failAfter=0;
    const auto allocation=source.ReadKeys(0,1,keys);
    failAfter=-1;
    CHECK(allocation==MMS_E_MEMORY && fake.keyReads==reads && preserved());
    CHECK(source.ReadKeys(3,0,keys)==MMS_E_ARGUMENT && preserved());
    CHECK(source.ReadKeys(2,0,keys)==MMS_OK && keys.empty());

    fake.bad[Retain]=2;
    CHECK(source.Retain(held)==MMS_E_FAILED && !held && source);
    fake.bad[Retain]=0;
    CHECK(source.Retain(held)==MMS_OK && held.get()!=source.get() && Same(held.api(),source.api()));
    CHECK(source.Retain(held)==MMS_E_BUSY);
    const auto handle=source.get();
    sdk::EvaluationBoneMotionSource moved(std::move(source));
    CHECK(!source && moved.get()==handle);
    fake.results[Release]=MMS_E_BUSY;
    CHECK(moved.Release()==MMS_E_BUSY && moved.get()==handle && moved.Info(info)==MMS_OK);
    fake.results[Release]=MMS_OK;
    CHECK(moved.Release()==MMS_OK && !moved && moved.Info(info)==MMS_E_NOT_READY);
    std::thread worker([&]{CHECK(held.ReadKeys(0,2,keys)==MMS_OK && preserved());});
    worker.join();
    const auto leaseApi=held.api();
    const auto detached=held.detach();
    CHECK(!held && detached && leaseApi.release(leaseApi.context,detached)==MMS_OK && fake.Live()==0);
    {
        sdk::EvaluationBoneMotionSource automatic;
        CHECK(service.Capture(automatic)==MMS_OK && fake.Live()==1);
    }
    CHECK(fake.Live()==0);
}
void SignedBoneValuesSdk() {
    stage = "signed bone value curves SDK";
    struct CurveHost : BoneMotionFake {
        MmsSignedBoneValuesV1 response{};
        static MmsResult MMS_CALL Values(void* context, MmsHandle handle, uint32_t index,
                                         MmsString id, void* buffer, uint32_t bytes) {
            auto& fake = *static_cast<CurveHost*>(context);
            constexpr char name[] = MMS_EVALUATION_DATA_SIGNED_BONE_VALUES;
            if (!fake.Find(handle)) return MMS_E_NOT_FOUND;
            if (!id.data || id.bytes != sizeof(name) - 1 || std::memcmp(id.data, name, id.bytes))
                return MMS_E_UNSUPPORTED;
            if (!buffer || bytes != sizeof(fake.response)) return MMS_E_ARGUMENT;
            auto& out = *static_cast<MmsSignedBoneValuesV1*>(buffer);
            if (!Same(out.h, H<MmsSignedBoneValuesV1>())) return MMS_E_VERSION;
            if (index == 1) return MMS_E_UNSUPPORTED;
            if (index > 1) return MMS_E_NOT_FOUND;
            out = fake.response;
            return fake.Touch(Read);
        }
    } fake;
    sdk::EvaluationBoneMotionServices service;
    sdk::EvaluationBoneMotionSource source, held;
    auto out = Poison<MmsSignedBoneValuesV1>();
    static_assert(noexcept(sdk::ReadSignedBoneValues(source, 0, out)));
    CHECK(sdk::ReadSignedBoneValues(source, 0, out) == MMS_E_NOT_READY && Unchanged(out));
    fake.motion.queryData = nullptr;
    CHECK(sdk::EvaluationBoneMotionServices::Query(fake.MotionHost(), service) == MMS_OK);
    CHECK(service.Capture(source) == MMS_OK);
    CHECK(sdk::ReadSignedBoneValues(source, 0, out) == MMS_E_UNSUPPORTED && Unchanged(out));
    CHECK(source.Release() == MMS_OK);

    fake.motion.queryData = CurveHost::Values;
    CHECK(sdk::EvaluationBoneMotionServices::Query(fake.MotionHost(), service) == MMS_OK);
    CHECK(fake.queriedName && fake.queryMajor == 1 && fake.queryMinor == 0 && fake.queryBytes == sizeof(fake.motion));
    CHECK(service.Capture(source) == MMS_OK);
    // X ends at this key. Z is stored but its original segment no longer ends here.
    const MmsSignedBoneValuesV1 valid{H<MmsSignedBoneValuesV1>(), {33, 44}, 0, -7,
        MMS_SIGNED_BONE_VALUE_X | MMS_SIGNED_BONE_VALUE_Z, MMS_SIGNED_BONE_VALUE_X, {
        {-18, -7, 2.125, 8.5, 0.25, -1.5, 0.375, 2.75},
        {},
        {-21, -9, 3.25, -1.0, 0.125, 4.5, 0.25, -0.75}
    }};
    fake.response = valid;
    CHECK(sdk::ReadSignedBoneValues(source, 1, out) == MMS_E_UNSUPPORTED && Unchanged(out));
    CHECK(sdk::ReadSignedBoneValues(source, 2, out) == MMS_E_NOT_FOUND && Unchanged(out));
    CHECK(sdk::ReadSignedBoneValues(source, 0, out) == MMS_OK && Same(out, valid));
    fake.response.axes[0].outSlope = 12;
    fake.results[Read] = MMS_E_STALE;
    CHECK(sdk::ReadSignedBoneValues(source, 0, out) == MMS_E_STALE && Same(out, valid));
    fake.results[Read] = MMS_OK;
    for (int fault : {1, 2, 3, 7}) {
        fake.response = valid;
        fake.bad[Read] = fault;
        fake.HeaderFault(Read, fake.response);
        CHECK(sdk::ReadSignedBoneValues(source, 0, out) == MMS_E_VERSION && Same(out, valid));
    }
    fake.bad[Read] = 0;
    const auto reject = [&](auto corrupt) {
        fake.response = valid;
        corrupt(fake.response);
        CHECK(sdk::ReadSignedBoneValues(source, 0, out) == MMS_E_FAILED && Same(out, valid));
    };
    reject([](auto& v) { v.bone = {}; });
    reject([](auto& v) { ++v.keyIndex; });
    reject([](auto& v) { v.frame = 0; });
    reject([](auto& v) { v.storedAxes |= 8; });
    reject([](auto& v) { v.activeAxes |= MMS_SIGNED_BONE_VALUE_Y; });
    reject([](auto& v) { v.activeAxes |= MMS_SIGNED_BONE_VALUE_Z; });
    reject([](auto& v) { v.activeAxes |= MMS_SIGNED_BONE_VALUE_Z; v.axes[2].lastFrame = v.frame; });
    reject([](auto& v) { v.axes[0].firstFrame = v.frame; });
    reject([](auto& v) { v.axes[0].outWeight = 0; });
    reject([](auto& v) { v.axes[0].inWeight = 0.75; });
    reject([](auto& v) { v.axes[0].outSlope = std::numeric_limits<double>::infinity(); });
    reject([](auto& v) { v.axes[1].startValue = 1; });
    reject([](auto& v) { v.axes[2].inWeight = std::numeric_limits<double>::quiet_NaN(); });

    fake.response = valid;
    fake.response.storedAxes = fake.response.activeAxes = 0;
    fake.response.axes[0] = fake.response.axes[2] = {};
    CHECK(source.Retain(held) == MMS_OK && source.Release() == MMS_OK);
    CHECK(sdk::ReadSignedBoneValues(source, 0, out) == MMS_E_NOT_READY && Same(out, valid));
    MmsResult result = MMS_E_FAILED;
    std::thread reader([&] { result = sdk::ReadSignedBoneValues(held, 0, out); });
    reader.join();
    CHECK(result == MMS_OK && Same(out, fake.response));
    CHECK(held.Release() == MMS_OK && !fake.Live());
}
void BoneCurveSdk() {
    stage = "independent bone curve tracks SDK";
    struct CurveHost : Fake {
        MmsBoneCurveInfoV1 info{};
        MmsBoneCurvePageV1 page{};
        uint32_t first = 0;
        static MmsResult MMS_CALL QueryCurve(void* context, MmsHandle handle, uint32_t index,
                                              MmsString id, void* buffer, uint32_t bytes) {
            auto& f = *static_cast<CurveHost*>(context);
            if (!f.Find(handle) || index != 7) return MMS_E_NOT_FOUND;
            const auto named = [&](const auto& name) {
                return id.data && id.bytes == sizeof(name) - 1 && !std::memcmp(id.data, name, id.bytes);
            };
            if (named(MMS_EVALUATION_DATA_BONE_CURVES)) {
                CHECK(buffer && bytes == sizeof(f.info));
                auto& out = *static_cast<MmsBoneCurveInfoV1*>(buffer);
                CHECK(Same(out.h, H<MmsBoneCurveInfoV1>()));
                out = f.info;
                f.HeaderFault(Read, out);
            } else if (named(MMS_EVALUATION_DATA_BONE_CURVE_KEYS)) {
                CHECK(buffer && bytes == sizeof(f.page));
                auto& out = *static_cast<MmsBoneCurvePageV1*>(buffer);
                CHECK(Same(out.h, H<MmsBoneCurvePageV1>()) && Same(out.bone, f.info.bone));
                CHECK(out.axis == 4 && out.firstKey == f.first);
                out = f.page;
                f.HeaderFault(Read, out);
            } else return MMS_E_UNSUPPORTED;
            return f.Touch(Read);
        }
    } host;
    auto& api = host.table;
    const auto source = host.Issue({0, false, 37});
    const MmsId bone{33, 44};
    auto info = Poison<MmsBoneCurveInfoV1>();
    auto page = Poison<MmsBoneCurvePageV1>();
    static_assert(noexcept(sdk::ReadBoneCurveInfo(api, source, 7, info)));
    static_assert(noexcept(sdk::ReadBoneCurvePage(api, source, 7, bone, 4, 0, page)));
    const auto describe = [&] { return sdk::ReadBoneCurveInfo(api, source, 7, info); };
    const auto read = [&] { return sdk::ReadBoneCurvePage(api, source, 7, bone, 4, host.first, page); };
    CHECK(describe() == MMS_E_UNSUPPORTED && read() == MMS_E_UNSUPPORTED);
    api.queryData = CurveHost::QueryCurve;
    for (int fault : {1, 2, 3, 7}) {
        host.bad[Query] = fault;
        host.HeaderFault(Query, api);
        CHECK(describe() == MMS_E_VERSION && read() == MMS_E_VERSION);
        api.h = H<MmsEvaluationApiV1>();
    }
    host.bad[Query] = 0;
    CHECK(sdk::ReadBoneCurveInfo(api, 0, 7, info) == MMS_E_NOT_READY);
    CHECK(sdk::ReadBoneCurvePage(api, 0, 7, bone, 4, 0, page) == MMS_E_NOT_READY);
    CHECK(sdk::ReadBoneCurvePage(api, source, 7, {}, 4, 0, page) == MMS_E_ARGUMENT);
    CHECK(sdk::ReadBoneCurvePage(api, source, 7, bone, 9, 0, page) == MMS_E_ARGUMENT);
    CHECK(!host.calls[Read] && Unchanged(page) && Unchanged(info));

    host.info = {H<MmsBoneCurveInfoV1>(), bone};
    CHECK(describe() == MMS_OK && Same(info, host.info));
    const MmsBoneCurveInfoV1 authored{H<MmsBoneCurveInfoV1>(), bone,
        MMS_BONE_CURVE_AUTHORED | MMS_BONE_CURVE_QUATERNION, {1, 2, 1, 3, 34, 6, 1, 1, 2}};
    host.info = authored;
    CHECK(describe() == MMS_OK && Same(info, authored));
    const auto badInfo = [&](auto corrupt) {
        host.info = authored;
        corrupt(host.info);
        CHECK(describe() == MMS_E_FAILED && Same(info, authored));
    };
    badInfo([](auto& v) { v.bone = {}; });
    badInfo([](auto& v) { v.flags |= 4; });
    badInfo([](auto& v) { v.flags = MMS_BONE_CURVE_QUATERNION; });
    badInfo([](auto& v) { v.flags = 0; });
    badInfo([](auto& v) { v.keyCounts[8] = 0; });
    badInfo([](auto& v) { v.keyCounts[0] = UINT32_MAX; });
    host.info = authored;

    MmsBoneCurvePageV1 full{H<MmsBoneCurvePageV1>(), bone, 4, 0, 32, 34};
    for (uint32_t i = 0; i < full.keyCount; ++i) {
        // Do not wrap Euler turns or recompute stored slopes on automatic keys.
        full.keys[i] = {int32_t(i * 3), i % 3, i % 5, 0, 719.987654321 + i,
            .012345678901, -.987654321012, .125000000001, .375000000002};
    }
    host.page = full;
    failAfter = 0;
    const auto result = read();
    failAfter = -1;
    CHECK(result == MMS_OK && Same(page, full));
    for (int fault : {1, 2, 3, 7}) {
        host.bad[Read] = fault;
        CHECK(describe() == MMS_E_VERSION && Same(info, authored));
        CHECK(read() == MMS_E_VERSION && Same(page, full));
    }
    host.bad[Read] = 0;
    const auto badPage = [&](auto corrupt) {
        host.page = full;
        corrupt(host.page);
        CHECK(read() == MMS_E_FAILED && Same(page, full));
    };
    badPage([](auto& v) { ++v.bone.hi; });
    badPage([](auto& v) { ++v.axis; });
    badPage([](auto& v) { ++v.firstKey; });
    badPage([](auto& v) { --v.keyCount; });
    badPage([](auto& v) { v.keyCount = UINT32_MAX; });
    badPage([](auto& v) { v.totalKeys = 31; });
    badPage([](auto& v) { v.totalKeys = UINT32_MAX; });
    badPage([](auto& v) { v.keys[0].frame = 1; });
    badPage([](auto& v) { v.keys[0].frame = -1; });
    badPage([](auto& v) { v.keys[31].frame = v.keys[30].frame; });
    badPage([](auto& v) { v.keys[31].frame = INT32_MAX; });
    badPage([](auto& v) { v.keys[31].reserved = 1; });
    badPage([](auto& v) { v.keys[31].interpolation = 3; });
    badPage([](auto& v) { v.keys[31].tangent = 5; });
    badPage([](auto& v) { v.keys[31].value = std::numeric_limits<double>::quiet_NaN(); });
    badPage([](auto& v) { v.keys[31].inSlope = std::numeric_limits<double>::infinity(); });
    badPage([](auto& v) { v.keys[31].outSlope = -std::numeric_limits<double>::infinity(); });
    badPage([](auto& v) { v.keys[31].inWeight = 0; });
    badPage([](auto& v) { v.keys[31].inWeight = .625; });
    badPage([](auto& v) { v.keys[31].outWeight = std::numeric_limits<double>::quiet_NaN(); });

    host.first = 32;
    host.page = {H<MmsBoneCurvePageV1>(), bone, 4, 32, 2, 34};
    host.page.keys[0] = full.keys[0];
    host.page.keys[1] = full.keys[1];
    host.page.keys[0].frame = 96;
    host.page.keys[1].frame = 101;
    host.results[Read] = MMS_E_STALE;
    host.info.flags = MMS_BONE_CURVE_AUTHORED;
    CHECK(describe() == MMS_E_STALE && Same(info, authored));
    CHECK(read() == MMS_E_STALE && Same(page, full));
    host.results[Read] = MMS_OK;
    host.throws[Read] = 1;
    CHECK(read() == MMS_E_MEMORY && Same(page, full));
    host.throws[Read] = 0;
    CHECK(describe() == MMS_OK && Same(info, host.info));
    CHECK(read() == MMS_OK && Same(page, host.page));
    const auto tail = page;
    host.page.keys[0].frame = 0;
    CHECK(read() == MMS_E_FAILED && Same(page, tail));
    host.first = 34;
    host.page = {H<MmsBoneCurvePageV1>(), bone, 4, 34, 0, 33};
    CHECK(read() == MMS_E_FAILED && Same(page, tail));
    host.page = {H<MmsBoneCurvePageV1>(), bone, 4, 34, 0, 34};
    CHECK(read() == MMS_OK && Same(page, host.page));
    CHECK(api.release(api.context, source) == MMS_OK && !host.Live());
    CHECK(read() == MMS_E_NOT_FOUND && Same(page, host.page));
}
void CameraMotionSdk() {
    stage = "camera motion sampling and editing SDK";
    struct CameraHost : Fake {
        MmsEvaluationApiV1 camera{};
        bool allowVersion = true;
        unsigned edits = 0, samples = 0, nativeCaptures = 0, authoredCaptures = 0, curveWrites = 0;
        MmsResult sampleResult = MMS_OK, authoredResult = MMS_OK, curveResult = MMS_OK;
        MmsCameraMotionSampleV1 sample{};
        const MmsCameraCurveEditV1* expectedEdits = nullptr;
        const MmsPositiveCameraCurvesV1* expectedPositive = nullptr;
        unsigned positiveWrites = 0;
        MmsResult positiveResult = MMS_OK;
        MmsCameraTransformV1 transform{};
        unsigned transforms = 0;
    } fake;
    std::memcpy(&fake.camera, &fake.table, sizeof(fake.table));
    auto& positiveTable = fake.camera;
    auto& negativeTable = positiveTable;
    auto& authoredTable = negativeTable;
    auto& samplingTable = authoredTable;
    auto& keyTable = samplingTable;
    keyTable.createCameraMotionSource = [](void* context, const MmsEvaluationSceneQueryV1* query, MmsHandle* out) {
        ++static_cast<CameraHost*>(context)->nativeCaptures;
        return Fake::Create(context, query, out);
    };
    keyTable.describeCameraMotion = [](void*, MmsHandle, MmsCameraMotionInfoV1*) { return MMS_E_UNSUPPORTED; };
    keyTable.readCameraMotionKeys = [](void*, MmsHandle, uint32_t, uint32_t, MmsCameraMotionKeyV1*) {
        return MMS_E_UNSUPPORTED;
    };
    samplingTable.replaceSignedCameraMotionRange = [](void* context, MmsHandle handle, const MmsCameraMotionReplaceV1* edit) {
        auto& host = *static_cast<CameraHost*>(context);
        CHECK(host.Find(handle) && edit && Same(edit->h, H<MmsCameraMotionReplaceV1>()));
        CHECK(edit->firstFrame == -12 && edit->lastFrame == -4 && !edit->keys.data && !edit->keys.count);
        CHECK(edit->keys.stride == sizeof(MmsCameraMotionKeyV1) && edit->keys.recordVersion == 1);
        ++host.edits;
        return MMS_E_STALE;
    };
    samplingTable.sampleCameraMotion = [](void* context, MmsHandle handle, MmsTime time, MmsCameraMotionSampleV1* out) {
        auto& state = *static_cast<CameraHost*>(context);
        CHECK(state.Find(handle) && out && Same(out->h, H<MmsCameraMotionSampleV1>()));
        CHECK(time.numerator == -11 && time.denominator == 60);
        ++state.samples;
        *out = state.sample;
        return state.sampleResult;
    };
    authoredTable.createCameraSamplingSource = [](void* context, const MmsEvaluationSceneQueryV1* query, MmsHandle* out) {
        auto& state = *static_cast<CameraHost*>(context);
        CHECK(query && Same(query->h, H<MmsEvaluationSceneQueryV1>()) && !query->flags && !query->reserved);
        CHECK(query->maxRetainedBytes == 4096);
        ++state.authoredCaptures;
        if (state.authoredResult == MMS_OK) return Fake::Create(context, query, out);
        *out = Fake::illegal;
        return state.authoredResult;
    };
    negativeTable.replaceNegativeCameraMotionCurves = [](void* context, MmsHandle handle, const MmsCameraCurveReplaceV1* request) {
        auto& state = *static_cast<CameraHost*>(context);
        if (std::this_thread::get_id() != state.ui) return MMS_E_THREAD;
        CHECK(state.Find(handle) && request && Same(request->h, H<MmsCameraCurveReplaceV1>()));
        CHECK(request->edits.data == state.expectedEdits && request->edits.count == 2);
        CHECK(request->edits.stride == sizeof(MmsCameraCurveEditV1) && request->edits.recordVersion == 1);
        ++state.curveWrites;
        return state.curveResult;
    };
    positiveTable.replacePositiveCameraMotionCurves = [](void* context, MmsHandle handle, const MmsPositiveCameraCurvesV1* request) {
        auto& state = *static_cast<CameraHost*>(context);
        if (std::this_thread::get_id() != state.ui) return MMS_E_THREAD;
        CHECK(state.Find(handle) && request && request == state.expectedPositive);
        CHECK(Same(request->h, H<MmsPositiveCameraCurvesV1>()) && request->flags == MMS_CAMERA_CURVE_REMOVE && !request->reserved);
        CHECK(!request->lanes.count && request->lanes.stride == sizeof(MmsCameraCurveLaneV1) && request->lanes.recordVersion == 1);
        CHECK(!request->parents.count && request->parents.stride == sizeof(MmsCameraCurveParentPointV1) && request->parents.recordVersion == 1);
        ++state.positiveWrites;
        return state.positiveResult;
    };
    const MmsCameraMotionSampleV1 valid{H<MmsCameraMotionSampleV1>(), {4.0, -2.0, 8.0}, {0.0, .5, -.125},
        -21.0, 57.25, 1, MMS_CAMERA_MOTION_PARENT_BONE, {{1, 2}, 3}, {4, 5}};
    fake.sample = valid;
    fake.camera.sampleCameraTransform = [](void* context, MmsHandle handle, MmsHandle frame, MmsTime time,
        MmsCameraTransformV1* out) {
        auto& state = *static_cast<CameraHost*>(context);
        CHECK(state.Find(handle) && !frame && out && Same(out->h, H<MmsCameraTransformV1>()));
        CHECK(time.numerator == -11 && time.denominator == 60);
        ++state.transforms;
        *out = state.transform;
        return MMS_OK;
    };
    auto host = fake.Host();
    host.queryService = [](void* context, MmsString name, uint32_t major, uint32_t minor, uint32_t bytes, void* out) {
        auto& state = *static_cast<CameraHost*>(context);
        CHECK(major == 1 && minor == 0 && bytes == sizeof(state.camera) && name.bytes == 18 &&
            !std::memcmp(name.data, "mms.scene.evaluate", 18));
        if (!state.allowVersion) return MMS_E_VERSION;
        std::memcpy(out, &state.camera, bytes);
        *static_cast<MmsHeader*>(out) = MmsHeader{sizeof(state.camera), 1, 0};
        return MMS_OK;
    };
    sdk::EvaluationCameraMotionServices service;
    sdk::EvaluationCameraMotionSource writable, source, retained;
    constexpr MmsTime time{-11, 60};
    auto out = Poison<MmsCameraMotionSampleV1>();
    fake.allowVersion = false;
    CHECK(sdk::EvaluationCameraMotionServices::Query(host, service) == MMS_E_VERSION);
    CHECK(sdk::EvaluationCameraMotionServices::QueryWritable(host, service) == MMS_E_VERSION);
    CHECK(sdk::EvaluationCameraMotionServices::QuerySampling(host, service) == MMS_E_VERSION);
    fake.allowVersion = true;
    CHECK(sdk::EvaluationCameraMotionServices::QueryWritable(host, service) == MMS_OK);
    CHECK(service.Capture(writable) == MMS_OK);
    CHECK(writable.ReplaceRange(-12, -4, nullptr, 0) == MMS_E_STALE && fake.edits == 1);
    CHECK(fake.samples == 0);

    CHECK(sdk::EvaluationCameraMotionServices::QuerySampling(host, service) == MMS_OK);
    const auto savedSample = samplingTable.sampleCameraMotion;
    samplingTable.sampleCameraMotion = nullptr;
    CHECK(sdk::EvaluationCameraMotionServices::QuerySampling(host, service) == MMS_E_UNSUPPORTED);
    samplingTable.sampleCameraMotion = savedSample;
    CHECK(service.Capture(source) == MMS_OK && source.Retain(retained) == MMS_OK);
    CHECK(source.Release() == MMS_OK && source.ReplaceRange(-12, -4, nullptr, 0) == MMS_E_NOT_READY);
    CHECK(source.Sample(time, out) == MMS_E_NOT_READY && Unchanged(out));
    CHECK(retained.ReplaceRange(-12, -4, nullptr, 0) == MMS_E_STALE && fake.edits == 2);
    MmsResult workerResult = MMS_E_FAILED;
    std::thread worker([&] { workerResult = retained.Sample(time, out); });
    worker.join();
    CHECK(workerResult == MMS_OK && Same(out, valid) && fake.samples == 1);

    fake.sampleResult = MMS_E_CANCELLED;
    fake.sample.position[0] = 90.0;
    CHECK(retained.Sample(time, out) == MMS_E_CANCELLED && Same(out, valid));
    fake.sampleResult = MMS_OK;
    auto badValue = [&](const auto& corrupt, MmsResult result = MMS_E_FAILED) {
        fake.sample = valid;
        corrupt(fake.sample);
        CHECK(retained.Sample(time, out) == result && Same(out, valid));
    };
    badValue([](auto& value) { --value.h.size; }, MMS_E_VERSION);
    badValue([](auto& value) { value.h.major = 2; }, MMS_E_VERSION);
    badValue([](auto& value) { value.h.minor = 1; }, MMS_E_VERSION);
    badValue([](auto& value) { value.position[2] = std::numeric_limits<double>::infinity(); });
    badValue([](auto& value) { value.rotationRadians[1] = std::numeric_limits<double>::quiet_NaN(); });
    badValue([](auto& value) { value.distance = std::numeric_limits<double>::infinity(); });
    badValue([](auto& value) { value.fovDegrees = std::numeric_limits<double>::quiet_NaN(); });
    badValue([](auto& value) { value.orthographic = 2; });
    badValue([](auto& value) { value.parentKind = 3; });
    badValue([](auto& value) { value.parentModel.id = {}; });
    badValue([](auto& value) { value.parentModel.generation = 0; });
    badValue([](auto& value) { value.parentBone = {}; });
    badValue([](auto& value) { value.parentKind = MMS_CAMERA_MOTION_PARENT_NONE; });
    badValue([](auto& value) { value.parentKind = MMS_CAMERA_MOTION_PARENT_UNRESOLVED; });
    for (const auto kind : {MMS_CAMERA_MOTION_PARENT_NONE, MMS_CAMERA_MOTION_PARENT_UNRESOLVED}) {
        fake.sample = valid;
        fake.sample.parentKind = kind;
        fake.sample.parentModel = {};
        fake.sample.parentBone = {};
        CHECK(retained.Sample(time, out) == MMS_OK && Same(out, fake.sample));
    }
    CHECK(writable.Release() == MMS_OK && retained.Release() == MMS_OK && !fake.Live());
    CHECK(fake.nativeCaptures == 2 && fake.authoredCaptures == 0);

    CHECK(sdk::EvaluationCameraMotionServices::QueryAuthoredSampling(host, service) == MMS_OK);
    const auto savedCreate = authoredTable.createCameraSamplingSource;
    authoredTable.createCameraSamplingSource = nullptr;
    CHECK(sdk::EvaluationCameraMotionServices::QueryAuthoredSampling(host, service) == MMS_E_UNSUPPORTED);
    authoredTable.createCameraSamplingSource = savedCreate;
    fake.authoredResult = MMS_E_MEMORY;
    CHECK(service.Capture(source, 4096) == MMS_E_MEMORY && !source && fake.Live() == 0);
    CHECK(fake.nativeCaptures == 2 && fake.authoredCaptures == 1);
    fake.authoredResult = MMS_OK;
    CHECK(service.Capture(source, 4096) == MMS_OK && source.Retain(retained) == MMS_OK && source.Release() == MMS_OK);
    CHECK(fake.nativeCaptures == 2 && fake.authoredCaptures == 2);
    std::thread authoredWorker([&] { workerResult = retained.Sample(time, out); });
    authoredWorker.join();
    CHECK(workerResult == MMS_OK && Same(out, fake.sample) && retained.Release() == MMS_OK);

    CHECK(sdk::EvaluationCameraMotionServices::QuerySampling(host, service) == MMS_OK);
    CHECK(service.Capture(source) == MMS_OK && source.Sample(time, out) == MMS_OK && source.Release() == MMS_OK);
    CHECK(fake.nativeCaptures == 3 && fake.authoredCaptures == 2 && !fake.Live());

    CHECK(sdk::EvaluationCameraMotionServices::QueryAuthoredEditing(host, service) == MMS_OK);
    const auto savedReplace = negativeTable.replaceNegativeCameraMotionCurves;
    negativeTable.replaceNegativeCameraMotionCurves = nullptr;
    CHECK(sdk::EvaluationCameraMotionServices::QueryAuthoredEditing(host, service) == MMS_E_UNSUPPORTED);
    negativeTable.replaceNegativeCameraMotionCurves = savedReplace;
    CHECK(service.Capture(source, 4096) == MMS_OK && source.Retain(retained) == MMS_OK && source.Release() == MMS_OK);
    const MmsSpan noLanes{nullptr, 0, sizeof(MmsCameraCurveLaneV1), 1};
    const MmsSpan noParents{nullptr, 0, sizeof(MmsCameraCurveParentPointV1), 1};
    const MmsPositiveCameraCurvesV1 positive{H<MmsPositiveCameraCurvesV1>(), MMS_CAMERA_CURVE_REMOVE, 0, noLanes, noParents};
    fake.expectedPositive = &positive;
    const MmsCameraCurveEditV1 edits[] = {
        {H<MmsCameraCurveEditV1>(), -12, MMS_CAMERA_CURVE_REMOVE, noLanes, noParents},
        {H<MmsCameraCurveEditV1>(), -4, MMS_CAMERA_CURVE_REMOVE, noLanes, noParents}
    };
    fake.expectedEdits = edits;
    CHECK(source.ReplaceNegativeCurves(edits, 2) == MMS_E_NOT_READY);
    const auto lease = retained.handle();
    fake.curveResult = MMS_E_STALE;
    CHECK(retained.ReplaceNegativeCurves(edits, 2) == MMS_E_STALE && retained.handle() == lease && fake.Live() == 1);
    std::thread editWorker([&] { workerResult = retained.ReplaceNegativeCurves(edits, 2); });
    editWorker.join();
    CHECK(workerResult == MMS_E_THREAD && retained.handle() == lease && fake.curveWrites == 1);
    fake.curveResult = MMS_OK;
    CHECK(retained.ReplaceNegativeCurves(edits, 2) == MMS_OK && retained.handle() == lease && fake.curveWrites == 2);
    CHECK(retained.Sample(time, out) == MMS_OK && Same(out, fake.sample) && retained.Release() == MMS_OK);

    CHECK(sdk::EvaluationCameraMotionServices::QueryAuthoredSampling(host, service) == MMS_OK);
    CHECK(service.Capture(source, 4096) == MMS_OK && source.Sample(time, out) == MMS_OK);
    CHECK(source.Release() == MMS_OK);
    CHECK(fake.nativeCaptures == 3 && fake.authoredCaptures == 4 && fake.curveWrites == 2 && !fake.Live());

    CHECK(sdk::EvaluationCameraMotionServices::QueryPositiveCurveEditing(host, service) == MMS_OK);
    const auto savedPositive = positiveTable.replacePositiveCameraMotionCurves;
    positiveTable.replacePositiveCameraMotionCurves = nullptr;
    CHECK(sdk::EvaluationCameraMotionServices::QueryPositiveCurveEditing(host, service) == MMS_E_UNSUPPORTED);
    positiveTable.replacePositiveCameraMotionCurves = savedPositive;
    CHECK(service.Capture(source, 4096) == MMS_OK && source.Retain(retained) == MMS_OK && source.Release() == MMS_OK);
    CHECK(source.ReplacePositiveCurves(positive) == MMS_E_NOT_READY);
    const auto positiveLease = retained.handle();
    fake.positiveResult = MMS_E_STALE;
    CHECK(retained.ReplacePositiveCurves(positive) == MMS_E_STALE && retained.handle() == positiveLease && fake.Live() == 1);
    std::thread positiveWorker([&] { workerResult = retained.ReplacePositiveCurves(positive); });
    positiveWorker.join();
    CHECK(workerResult == MMS_E_THREAD && retained.handle() == positiveLease && fake.positiveWrites == 1);
    fake.positiveResult = MMS_OK;
    CHECK(retained.ReplacePositiveCurves(positive) == MMS_OK && retained.handle() == positiveLease && fake.positiveWrites == 2);
    CHECK(retained.ReplaceNegativeCurves(edits, 2) == MMS_OK && fake.curveWrites == 3);
    CHECK(retained.Sample(time, out) == MMS_OK && Same(out, fake.sample) && retained.Release() == MMS_OK);

    CHECK(sdk::EvaluationCameraMotionServices::QueryAuthoredEditing(host, service) == MMS_OK);
    CHECK(service.Capture(source, 4096) == MMS_OK && source.ReplaceNegativeCurves(edits, 2) == MMS_OK);
    CHECK(source.Release() == MMS_OK);
    CHECK(fake.nativeCaptures == 3 && fake.authoredCaptures == 6 && fake.curveWrites == 4 && fake.positiveWrites == 2 && !fake.Live());

    auto transform = Poison<MmsCameraTransformV1>();
    CHECK(source.SampleTransform(time, transform) == MMS_E_NOT_READY && Unchanged(transform));
    const auto savedTransform = fake.camera.sampleCameraTransform;
    fake.camera.sampleCameraTransform = nullptr;
    CHECK(sdk::EvaluationCameraMotionServices::QueryTransform(host, service) == MMS_E_UNSUPPORTED);
    fake.camera.sampleCameraTransform = savedTransform;
    CHECK(sdk::EvaluationCameraMotionServices::QueryTransform(host, service) == MMS_OK);
    CHECK(service.Capture(source, 4096) == MMS_OK && source.Retain(retained) == MMS_OK && source.Release() == MMS_OK);
    fake.transform.h = H<MmsCameraTransformV1>();
    fake.transform.local = valid;
    fake.transform.local.parentKind = MMS_CAMERA_MOTION_PARENT_NONE;
    fake.transform.local.parentModel = {};
    fake.transform.local.parentBone = {};
    for (unsigned i = 0; i < 16; i += 5)
        fake.transform.worldToView[i] = fake.transform.viewToWorld[i] = 1;
    std::thread transformWorker([&] { workerResult = retained.SampleTransform(time, transform); });
    transformWorker.join();
    CHECK(workerResult == MMS_OK && Same(transform, fake.transform) && fake.transforms == 1);
    fake.transform.viewToWorld[12] = std::numeric_limits<double>::infinity();
    CHECK(retained.SampleTransform(time, transform) == MMS_E_FAILED && transform.viewToWorld[12] == 0);
    CHECK(retained.Release() == MMS_OK && !fake.Live());
}
static_assert(!std::is_copy_constructible_v<sdk::EvaluationAccessoryMotionSource>);
static_assert(!std::is_move_assignable_v<sdk::EvaluationAccessoryMotionSource>);
static_assert(std::is_nothrow_move_constructible_v<sdk::EvaluationAccessoryMotionSource>);

void AccessoryMotionSdk() {
    stage = "accessory motion SDK";
    struct AccessoryFake : Fake {
        MmsEvaluationApiV1 table31;
        MmsObjectRef object{{11, 12}, 13};
        MmsAccessoryMotionPoseV1 pose{};
        MmsAccessoryTransformV1 world{};
        MmsHandle lastWorldFrame = 0;
        MmsTime lastWorldTime{};
        MmsResult worldResult = MMS_OK;
        unsigned worldCalls = 0;
        MmsResult writeResult = MMS_OK;
        unsigned writeCalls = 0;
        unsigned curveCalls = 0;
        unsigned positiveCurveCalls = 0;
        MmsPositiveAccessoryCurvesV1 lastPositiveCurves{};
        MmsAccessoryTailInfoV1 tail{H<MmsAccessoryTailInfoV1>(), -8, MMS_ACCESSORY_CURVE_LEGACY};
        MmsAccessoryTailEditV1 lastTailEdit{};
        unsigned tailWrites = 0;
        int32_t firstEditedFrame = 0, lastEditedFrame = 0;
        std::vector<MmsAccessoryMotionKeyV1> submittedKeys;
        uint32_t reportedFlags = MMS_EVALUATION_CAP_ACCESSORY_MOTION;
        uint16_t version = 1;
        int keyFault = 0;
    } fake;
    std::memset(&fake.table31, 0, sizeof(fake.table31));
    auto& positiveTable = fake.table31;
    auto& negativeTable = positiveTable;
    auto& rangeTable = negativeTable;
    auto& transformTable = rangeTable;
    auto& accessory = transformTable;
    fake.table.getCapabilities = [](void* context, MmsEvaluationCapsV1* out) {
        auto& state = *static_cast<AccessoryFake*>(context);
        CHECK(Same(out->h, H<MmsEvaluationCapsV1>()));
        out->flags = state.reportedFlags;
        state.HeaderFault(Caps, *out);
        return state.Touch(Caps);
    };
    std::memcpy(&accessory, &fake.table, sizeof(fake.table));
    accessory.createAccessoryMotionSource = [](void* context, const MmsEvaluationSourceQueryV1* query,
        MmsHandle* out) -> MmsResult {
        auto& state = *static_cast<AccessoryFake*>(context);
        CHECK(Same(query->h, H<MmsEvaluationSourceQueryV1>()) && Same(query->object, state.object));
        CHECK(query->maxRetainedBytes == 4096 && !query->flags && !query->reserved);
        *out = Fake::illegal;
        if (const auto result = state.Touch(Capture); result != MMS_OK) return result;
        *out = state.Issue({0, false, state.serial++});
        return MMS_OK;
    };
    accessory.describeAccessoryMotion = [](void* context, MmsHandle handle, MmsAccessoryMotionSourceInfoV1* out) {
        auto& state = *static_cast<AccessoryFake*>(context);
        const auto* slot = state.Find(handle);
        CHECK(slot && Same(out->h, H<MmsAccessoryMotionSourceInfoV1>()));
        *out = {H<MmsAccessoryMotionSourceInfoV1>(), state.object, slot->capture, 2, 3, 4096, 2, 0};
        if (state.bad[SourceInfo] == 5) out->flags = 1;
        return state.Touch(SourceInfo);
    };
    accessory.readAccessoryMotionKeys = [](void* context, MmsHandle handle, uint32_t first, uint32_t count,
        MmsAccessoryMotionKeyV1* out) {
        auto& state = *static_cast<AccessoryFake*>(context);
        CHECK(state.Find(handle));
        if (!count) {
            CHECK(first == 2 && !out);
            return MMS_OK;
        }
        CHECK(first == 0 && count == 2 && out);
        out[0] = {H<MmsAccessoryMotionKeyV1>(), -8, MMS_MOTION_KEY_SELECTED, state.pose};
        out[1] = {H<MmsAccessoryMotionKeyV1>(), 0, 0, state.pose};
        if (state.keyFault == 1) out[1].pose.h.major = 2;
        if (state.keyFault == 2) out[1].frame = out[0].frame;
        if (state.keyFault == 3) out[1].flags = MMS_MOTION_KEY_SELECTED << 1;
        return state.Touch(Read);
    };
    accessory.sampleAccessoryMotion = [](void* context, MmsHandle handle, MmsTime time, MmsAccessoryMotionPoseV1* out) {
        auto& state = *static_cast<AccessoryFake*>(context);
        CHECK(state.Find(handle) && Same(out->h, H<MmsAccessoryMotionPoseV1>()));
        CHECK(time.numerator == -7 && time.denominator == 60);
        *out = state.pose;
        return state.Touch(Evaluate);
    };
    transformTable.sampleAccessoryTransform = [](void* context, MmsHandle handle, MmsHandle frame, MmsTime time,
        MmsAccessoryTransformV1* out) {
        auto& state = *static_cast<AccessoryFake*>(context);
        const auto* source = state.Find(handle);
        const auto* sceneFrame = state.Find(frame);
        CHECK(source && !source->frame && (!frame || (sceneFrame && sceneFrame->frame)));
        CHECK(Same(out->h, H<MmsAccessoryTransformV1>()));
        ++state.worldCalls;
        state.lastWorldFrame = frame;
        state.lastWorldTime = time;
        *out = state.world;
        return state.worldResult;
    };
    rangeTable.replaceAccessoryMotionRange = [](void* context, MmsHandle handle,
        const MmsAccessoryMotionReplaceV1* edit) {
        auto& state = *static_cast<AccessoryFake*>(context);
        const auto* source = state.Find(handle);
        CHECK(source && !source->frame && edit && Same(edit->h, H<MmsAccessoryMotionReplaceV1>()));
        CHECK(edit->keys.stride == sizeof(MmsAccessoryMotionKeyV1) && edit->keys.recordVersion == 1);
        if (std::this_thread::get_id() != state.ui) return MMS_E_THREAD;
        ++state.writeCalls;
        state.firstEditedFrame = edit->firstFrame;
        state.lastEditedFrame = edit->lastFrame;
        state.submittedKeys.clear();
        if (edit->keys.count) {
            const auto* rows = static_cast<const MmsAccessoryMotionKeyV1*>(edit->keys.data);
            CHECK(rows);
            state.submittedKeys.assign(rows, rows + edit->keys.count);
        } else {
            CHECK(!edit->keys.data);
        }
        return state.writeResult;
    };
    negativeTable.replaceNegativeAccessoryMotionCurves = [](void* context, MmsHandle handle,
        const MmsAccessoryCurveReplaceV1* edit) {
        auto& state = *static_cast<AccessoryFake*>(context);
        CHECK(state.Find(handle) && edit && Same(edit->h, H<MmsAccessoryCurveReplaceV1>()));
        CHECK(edit->edits.count == 1 && edit->edits.recordVersion == 1 &&
            edit->edits.stride == sizeof(MmsAccessoryCurveEditV1));
        const auto* row = static_cast<const MmsAccessoryCurveEditV1*>(edit->edits.data);
        CHECK(row && row->frame == -8 && row->mode == MMS_ACCESSORY_CURVE_NATIVE);
        ++state.curveCalls;
        return state.writeResult;
    };
    positiveTable.replacePositiveAccessoryMotionCurves = [](void* context, MmsHandle handle,
        const MmsPositiveAccessoryCurvesV1* edit) {
        auto& state = *static_cast<AccessoryFake*>(context);
        const auto* source = state.Find(handle);
        CHECK(source && !source->frame && edit && Same(edit->h, H<MmsPositiveAccessoryCurvesV1>()));
        CHECK(!edit->reserved && edit->lanes.recordVersion == 1 && edit->parents.recordVersion == 1);
        CHECK(edit->lanes.stride == sizeof(MmsEnvironmentCurveLaneV1) &&
            edit->parents.stride == sizeof(MmsCameraCurveParentPointV1));
        if (std::this_thread::get_id() != state.ui) return MMS_E_THREAD;
        ++state.positiveCurveCalls;
        state.lastPositiveCurves = *edit;
        return state.writeResult;
    };
    fake.table31.describeAccessoryTail = [](void* context, MmsHandle handle, MmsAccessoryTailInfoV1* out) {
        auto& state = *static_cast<AccessoryFake*>(context);
        CHECK(state.Find(handle) && Same(out->h, H<MmsAccessoryTailInfoV1>()));
        *out = state.tail;
        return MMS_OK;
    };
    fake.table31.replaceAccessoryTailCurves = [](void* context, MmsHandle handle, const MmsAccessoryTailEditV1* edit) {
        auto& state = *static_cast<AccessoryFake*>(context);
        CHECK(state.Find(handle) && edit && Same(edit->h, H<MmsAccessoryTailEditV1>()));
        CHECK(edit->mode <= MMS_ACCESSORY_CURVE_AUTHORED && !edit->reserved &&
            edit->lanes.stride == sizeof(MmsEnvironmentCurveLaneV1) && edit->lanes.recordVersion == 1 &&
            edit->parents.stride == sizeof(MmsCameraCurveParentPointV1) && edit->parents.recordVersion == 1);
        if (std::this_thread::get_id() != state.ui) return MMS_E_THREAD;
        ++state.tailWrites;
        state.lastTailEdit = *edit;
        return state.writeResult;
    };
    auto host = fake.Host();
    host.queryService = [](void* context, MmsString name, uint32_t major, uint32_t minor, uint32_t bytes,
        void* out) -> MmsResult {
        auto& state = *static_cast<AccessoryFake*>(context);
        CHECK(name.bytes == 18 && !std::memcmp(name.data, "mms.scene.evaluate", 18));
        CHECK(major == 1 && minor == 0 && bytes == sizeof(MmsEvaluationApiV1) && out);
        if (state.version == 0) return MMS_E_VERSION;
        const MmsHeader header{bytes, 1, 0};
        std::memcpy(out, &state.table31, bytes);
        std::memcpy(out, &header, sizeof(header));
        return MMS_OK;
    };
    fake.pose.h = H<MmsAccessoryMotionPoseV1>();
    fake.pose.position[0] = 3.f;
    fake.pose.rotation[2] = .125f;
    fake.pose.scale = 2.f;
    fake.pose.opacity = .5f;
    fake.pose.visible = 1;
    fake.pose.parentKind = MMS_ACCESSORY_MOTION_PARENT_BONE;
    fake.pose.parentModel = {{21, 22}, 23};
    fake.pose.parentBone = {31, 32};
    sdk::EvaluationAccessoryMotionServices service;
    sdk::EvaluationAccessoryMotionSource source, other;
    CHECK(service.Capture(source, fake.object, 4096) == MMS_E_NOT_READY);
    fake.version = 0;
    CHECK(sdk::EvaluationAccessoryMotionServices::Query(host, service) == MMS_E_VERSION && !service.ready());
    fake.version = 1;
    fake.reportedFlags = 0;
    CHECK(sdk::EvaluationAccessoryMotionServices::Query(host, service) == MMS_E_UNSUPPORTED && !service.ready());
    fake.reportedFlags = MMS_EVALUATION_CAP_ACCESSORY_MOTION;
    CHECK(sdk::EvaluationAccessoryMotionServices::Query(host, service) == MMS_OK && service.ready());
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryTransform(host, service) == MMS_E_UNSUPPORTED && service.ready());
    const auto sampleCallback = accessory.sampleAccessoryMotion;
    accessory.sampleAccessoryMotion = nullptr;
    CHECK(sdk::EvaluationAccessoryMotionServices::Query(host, service) == MMS_E_UNSUPPORTED && service.ready());
    accessory.sampleAccessoryMotion = sampleCallback;
    CHECK(service.Capture(source, {}, 4096) == MMS_E_ARGUMENT && !source);
    fake.results[Capture] = MMS_E_THREAD;
    CHECK(service.Capture(source, fake.object, 4096) == MMS_E_THREAD && !source && !fake.Live());
    fake.results[Capture] = MMS_OK;
    CHECK(service.Capture(source, fake.object, 4096) == MMS_OK && source);
    CHECK(service.Capture(source, fake.object, 4096) == MMS_E_BUSY);

    auto info = Poison<MmsAccessoryMotionSourceInfoV1>();
    fake.bad[SourceInfo] = 5;
    CHECK(source.Describe(info) == MMS_E_FAILED && Unchanged(info));
    fake.bad[SourceInfo] = 0;
    CHECK(source.Describe(info) == MMS_OK && Same(info.object, fake.object) && info.keyCount == 2);
    const auto captureId = info.captureId;
    std::vector<MmsAccessoryMotionKeyV1> keys;
    CHECK(source.ReadKeys(0, 2, keys) == MMS_OK && keys.size() == 2 && keys[0].frame == -8 && keys[1].frame == 0);
    CHECK(keys[0].flags == MMS_MOTION_KEY_SELECTED && Same(keys[0].pose, fake.pose));
    const auto originalKey = keys[1];
    CHECK(source.ReadKeys(UINT32_MAX, 2, keys) == MMS_E_ARGUMENT && Same(keys[1], originalKey));
    fake.keyFault = 1;
    CHECK(source.ReadKeys(0, 2, keys) == MMS_E_VERSION && Same(keys[1], originalKey));
    fake.keyFault = 2;
    CHECK(source.ReadKeys(0, 2, keys) == MMS_E_FAILED && Same(keys[1], originalKey));
    fake.keyFault = 3;
    CHECK(source.ReadKeys(0, 2, keys) == MMS_E_FAILED && Same(keys[1], originalKey));
    CHECK(source.ReadKeys(2, 0, keys) == MMS_OK && keys.empty());

    CHECK(source.Retain(other) == MMS_OK && other.handle() != source.handle());
    CHECK(source.Release() == MMS_OK && !source);
    sdk::EvaluationAccessoryMotionSource moved(std::move(other));
    CHECK(!other && moved.Describe(info) == MMS_OK && info.captureId == captureId);
    constexpr MmsTime time{-7, 60};
    auto pose = Poison<MmsAccessoryMotionPoseV1>();
    MmsResult workerStatus = MMS_E_FAILED;
    std::thread worker([&] { workerStatus = moved.Sample(time, pose); });
    worker.join();
    CHECK(workerStatus == MMS_OK && Same(pose, fake.pose));
    const auto previous = pose;
    fake.pose.parentKind = MMS_ACCESSORY_MOTION_PARENT_NONE;
    CHECK(moved.Sample(time, pose) == MMS_E_FAILED && Same(pose, previous));
    fake.pose.parentModel = {};
    fake.pose.parentBone = {};
    CHECK(moved.Sample(time, pose) == MMS_OK && pose.parentKind == MMS_ACCESSORY_MOTION_PARENT_NONE);
    fake.pose.opacity = std::numeric_limits<float>::infinity();
    pose = Poison<MmsAccessoryMotionPoseV1>();
    CHECK(moved.Sample(time, pose) == MMS_E_FAILED && Unchanged(pose));
    fake.results[Release] = MMS_E_BUSY;
    CHECK(moved.Release() == MMS_E_BUSY && moved);
    fake.results[Release] = MMS_OK;
    CHECK(moved.Release() == MMS_OK && !moved && !fake.Live());

    stage = "accessory world transform SDK";
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryTransform(host, service) == MMS_E_UNSUPPORTED && service.ready());
    fake.reportedFlags |= MMS_EVALUATION_CAP_ACCESSORY_TRANSFORM;
    const auto transformCallback = transformTable.sampleAccessoryTransform;
    transformTable.sampleAccessoryTransform = nullptr;
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryTransform(host, service) == MMS_E_UNSUPPORTED && service.ready());
    transformTable.sampleAccessoryTransform = transformCallback;
    auto transform = Poison<MmsAccessoryTransformV1>();
    CHECK(source.SampleTransform(time, transform) == MMS_E_NOT_READY && Unchanged(transform));
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryTransform(host, service) == MMS_OK);
    CHECK(service.Capture(source, fake.object, 4096) == MMS_OK);
    CHECK(source.Retain(other) == MMS_OK && source.Release() == MMS_OK);
    sdk::EvaluationAccessoryMotionSource worldSource(std::move(other));
    CHECK(!other);
    fake.world.h = H<MmsAccessoryTransformV1>();
    fake.world.local = fake.pose;
    fake.world.local.opacity = .5f;
    fake.world.local.scale = 0.f; // A singular matrix is a valid rendered pose.
    fake.world.localToWorld[12] = 3.f;
    fake.world.localToWorld[15] = 1.f;
    std::thread worldWorker([&] { workerStatus = worldSource.SampleTransform(time, transform); });
    worldWorker.join();
    CHECK(workerStatus == MMS_OK && Same(transform, fake.world) && fake.worldCalls == 1);
    CHECK(!fake.lastWorldFrame && Same(fake.lastWorldTime, time));
    const auto unbound = transform;
    fake.world.h.minor = 1;
    CHECK(worldSource.SampleTransform(time, transform) == MMS_E_VERSION && Same(transform, unbound));
    fake.world.h = H<MmsAccessoryTransformV1>();
    fake.world.localToWorld[6] = std::numeric_limits<float>::infinity();
    CHECK(worldSource.SampleTransform(time, transform) == MMS_E_FAILED && Same(transform, unbound));
    fake.world.localToWorld[6] = 0.f;
    fake.world.local.h.major = 2;
    CHECK(worldSource.SampleTransform(time, transform) == MMS_E_FAILED && Same(transform, unbound));
    fake.world.local.h = H<MmsAccessoryMotionPoseV1>();
    fake.world.local.parentKind = MMS_ACCESSORY_MOTION_PARENT_UNRESOLVED;
    CHECK(worldSource.SampleTransform(time, transform) == MMS_E_FAILED && Same(transform, unbound));

    Fake foreign;
    sdk::EvaluationSceneSource scene;
    sdk::EvaluationSceneFrame frame, foreignFrame, emptyFrame;
    const auto calls = fake.worldCalls;
    CHECK(worldSource.SampleTransform(time, transform, &emptyFrame) == MMS_E_NOT_READY && fake.worldCalls == calls);
    sdk::EvaluationSceneSource foreignSource;
    constexpr MmsTime boundTime{7, 60};
    CHECK(Service(foreign).Capture(foreignSource) == MMS_OK && foreignSource.Evaluate(boundTime, foreignFrame) == MMS_OK);
    CHECK(worldSource.SampleTransform(boundTime, transform, &foreignFrame) == MMS_E_ARGUMENT && fake.worldCalls == calls);
    CHECK(Same(transform, unbound) && foreignFrame.Release() == MMS_OK && foreignSource.Release() == MMS_OK);
    CHECK(Service(fake).Capture(scene) == MMS_OK && scene.Evaluate(boundTime, frame) == MMS_OK);
    fake.world.local.parentKind = MMS_ACCESSORY_MOTION_PARENT_BONE;
    fake.world.local.parentModel = {{21, 22}, 23};
    fake.world.local.parentBone = {31, 32};
    fake.worldResult = MMS_E_STALE;
    CHECK(worldSource.SampleTransform(boundTime, transform, &frame) == MMS_E_STALE && Same(transform, unbound));
    fake.worldResult = MMS_OK;
    CHECK(worldSource.SampleTransform(boundTime, transform, &frame) == MMS_OK && Same(transform, fake.world));
    CHECK(fake.lastWorldFrame == frame.get() && Same(fake.lastWorldTime, boundTime));
    CHECK(frame.Release() == MMS_OK && scene.Release() == MMS_OK && worldSource.Release() == MMS_OK && !fake.Live());

    stage = "accessory motion write SDK";
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryWrite(host, service) == MMS_E_UNSUPPORTED && service.ready());
    fake.reportedFlags |= MMS_EVALUATION_CAP_ACCESSORY_MOTION_WRITE;
    const auto writeCallback = rangeTable.replaceAccessoryMotionRange;
    rangeTable.replaceAccessoryMotionRange = nullptr;
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryWrite(host, service) == MMS_E_UNSUPPORTED && service.ready());
    rangeTable.replaceAccessoryMotionRange = writeCallback;
    CHECK(source.ReplaceRange(-8, -1, nullptr, 0) == MMS_E_NOT_READY);
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryWrite(host, service) == MMS_OK);
    CHECK(service.Capture(source, fake.object, 4096) == MMS_OK);
    CHECK(source.Retain(other) == MMS_OK && source.Release() == MMS_OK);
    sdk::EvaluationAccessoryMotionSource writer(std::move(other));
    const auto writeLease = writer.handle();
    fake.pose = fake.world.local;
    const MmsAccessoryMotionKeyV1 edited[] = {
        {H<MmsAccessoryMotionKeyV1>(), -8, MMS_MOTION_KEY_SELECTED, fake.pose},
        {H<MmsAccessoryMotionKeyV1>(), 0, 0, fake.pose},
        {H<MmsAccessoryMotionKeyV1>(), 16, 0, fake.pose},
    };
    CHECK(writer.ReplaceRange(-1, -8, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(writer.ReplaceRange(-8, 16, nullptr, 1) == MMS_E_ARGUMENT);
    CHECK(writer.ReplaceRange(-8, 16, edited, uint64_t(MMS_MOTION_MAX_KEYS_PER_WRITE) + 1) == MMS_E_ARGUMENT);
    CHECK(writer.ReplaceRange(-8, 16, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(writer.ReplaceRange(-8, 16, edited, 1) == MMS_E_ARGUMENT);
    CHECK(writer.ReplaceRange(-7, 16, edited, 3) == MMS_E_ARGUMENT);
    CHECK(writer.ReplaceRange(-8, 15, edited, 3) == MMS_E_ARGUMENT);
    const MmsAccessoryMotionKeyV1 unordered[]{edited[0], edited[2], edited[1]};
    CHECK(writer.ReplaceRange(-8, 16, unordered, 3) == MMS_E_ARGUMENT && !fake.writeCalls);
    std::thread writeWorker([&] { workerStatus = writer.ReplaceRange(-8, 16, edited, 3); });
    writeWorker.join();
    CHECK(workerStatus == MMS_E_THREAD && writer.handle() == writeLease && !fake.writeCalls);
    fake.writeResult = MMS_E_STALE;
    CHECK(writer.ReplaceRange(-8, 16, edited, 3) == MMS_E_STALE && writer.handle() == writeLease);
    CHECK(fake.firstEditedFrame == -8 && fake.lastEditedFrame == 16 && fake.submittedKeys.size() == 3);
    CHECK(Same(fake.submittedKeys[0], edited[0]) && Same(fake.submittedKeys[1], edited[1]) &&
        Same(fake.submittedKeys[2], edited[2]));
    fake.writeResult = MMS_OK;
    CHECK(writer.ReplaceRange(-8, 16, edited, 3) == MMS_OK);
    CHECK(writer.ReplaceRange(1, 16, nullptr, 0) == MMS_OK);
    CHECK(fake.firstEditedFrame == 1 && fake.lastEditedFrame == 16 && fake.submittedKeys.empty());
    CHECK(fake.writeCalls == 3 && writer.handle() == writeLease);
    CHECK(writer.Sample(time, pose) == MMS_OK && Same(pose, fake.pose));
    CHECK(writer.Release() == MMS_OK && !fake.Live());

    stage = "negative accessory curve write SDK";
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryCurveWrite(host, service) == MMS_E_UNSUPPORTED && service.ready());
    fake.reportedFlags |= MMS_EVALUATION_CAP_ACCESSORY_CURVE_WRITE;
    const MmsAccessoryCurveEditV1 native{H<MmsAccessoryCurveEditV1>(),-8,MMS_ACCESSORY_CURVE_NATIVE,
        {nullptr,0,sizeof(MmsEnvironmentCurveLaneV1),1},{nullptr,0,sizeof(MmsCameraCurveParentPointV1),1}};
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryCurveWrite(host, service) == MMS_OK);
    CHECK(service.Capture(source, fake.object, 4096) == MMS_OK);
    CHECK(source.ReplaceNegativeCurves(nullptr, 1) == MMS_E_ARGUMENT);
    const MmsAccessoryCurveEditV1 duplicate[]{native,native};
    CHECK(source.ReplaceNegativeCurves(duplicate, 2) == MMS_E_ARGUMENT && !fake.curveCalls);
    fake.writeResult = MMS_E_STALE;
    CHECK(source.ReplaceNegativeCurves(&native, 1) == MMS_E_STALE && source);
    fake.writeResult = MMS_OK;
    CHECK(source.ReplaceNegativeCurves(&native, 1) == MMS_OK && fake.curveCalls == 2);
    CHECK(source.Sample(time, pose) == MMS_OK && Same(pose, fake.pose));
    CHECK(source.Release() == MMS_OK && !fake.Live());

    stage = "positive accessory curve write SDK";
    CHECK(source.RemovePositiveCurves() == MMS_E_NOT_READY);
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryPositiveCurveWrite(host, service) == MMS_E_UNSUPPORTED &&
        service.ready());
    fake.reportedFlags |= MMS_EVALUATION_CAP_ACCESSORY_POSITIVE_CURVE_WRITE;
    const auto positiveCallback = positiveTable.replacePositiveAccessoryMotionCurves;
    positiveTable.replacePositiveAccessoryMotionCurves = nullptr;
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryPositiveCurveWrite(host, service) == MMS_E_UNSUPPORTED &&
        service.ready());
    positiveTable.replacePositiveAccessoryMotionCurves = positiveCallback;
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryPositiveCurveWrite(host, service) == MMS_OK);
    CHECK(service.Capture(source, fake.object, 4096) == MMS_OK);
    CHECK(source.Retain(other) == MMS_OK && source.Release() == MMS_OK);
    sdk::EvaluationAccessoryMotionSource positiveWriter(std::move(other));
    const auto positiveLease = positiveWriter.handle();
    MmsEnvironmentCurvePointV1 scalarPoints[10][2]{};
    MmsEnvironmentCurveLaneV1 lanes[10]{};
    for (uint32_t lane = 0; lane < 10; ++lane) {
        for (int point = 0; point < 2; ++point) {
            auto& entry = scalarPoints[lane][point];
            entry.h = H<MmsEnvironmentCurvePointV1>();
            entry.frame = point == 0 ? 0 : static_cast<int32_t>(10 + lane);
            entry.interpolation = lane >= 8 ? MMS_ENVIRONMENT_CURVE_STEP : MMS_ENVIRONMENT_CURVE_LINEAR;
            entry.value = lane >= 6 ? 1.0 : 0.0;
        }
        lanes[lane] = {H<MmsEnvironmentCurveLaneV1>(), lane, 0,
            {scalarPoints[lane], 2, sizeof(MmsEnvironmentCurvePointV1), 1}};
    }
    const MmsCameraCurveParentPointV1 parents[] = {
        {H<MmsCameraCurveParentPointV1>(), 0, MMS_ACCESSORY_MOTION_PARENT_NONE, {}, {}},
        {H<MmsCameraCurveParentPointV1>(), 12, MMS_ACCESSORY_MOTION_PARENT_BONE, fake.pose.parentModel, fake.pose.parentBone},
    };
    CHECK(positiveWriter.ReplacePositiveCurves(nullptr, 10, parents, 2) == MMS_E_ARGUMENT);
    CHECK(positiveWriter.ReplacePositiveCurves(lanes, 9, parents, 2) == MMS_E_ARGUMENT);
    CHECK(positiveWriter.ReplacePositiveCurves(lanes, 10, nullptr, 2) == MMS_E_ARGUMENT);
    CHECK(positiveWriter.ReplacePositiveCurves(lanes, 10, parents, 0) == MMS_E_ARGUMENT);
    CHECK(positiveWriter.ReplacePositiveCurves(lanes, 10, parents, MMS_ACCESSORY_CURVE_MAX_POINTS + 1) ==
        MMS_E_ARGUMENT && !fake.positiveCurveCalls);
    std::thread positiveWorker([&] { workerStatus = positiveWriter.ReplacePositiveCurves(lanes, 10, parents, 2); });
    positiveWorker.join();
    CHECK(workerStatus == MMS_E_THREAD && positiveWriter.handle() == positiveLease && !fake.positiveCurveCalls);
    fake.writeResult = MMS_E_STALE;
    CHECK(positiveWriter.ReplacePositiveCurves(lanes, 10, parents, 2) == MMS_E_STALE &&
        positiveWriter.handle() == positiveLease);
    fake.writeResult = MMS_OK;
    CHECK(positiveWriter.ReplacePositiveCurves(lanes, 10, parents, 2) == MMS_OK);
    CHECK(!fake.lastPositiveCurves.flags && fake.lastPositiveCurves.lanes.count == 10 &&
        fake.lastPositiveCurves.parents.count == 2 && fake.lastPositiveCurves.lanes.data == lanes &&
        fake.lastPositiveCurves.parents.data == parents);
    CHECK(positiveWriter.RemovePositiveCurves() == MMS_OK && fake.positiveCurveCalls == 3);
    CHECK(fake.lastPositiveCurves.flags == MMS_ACCESSORY_POSITIVE_CURVE_REMOVE &&
        !fake.lastPositiveCurves.lanes.data && !fake.lastPositiveCurves.lanes.count &&
        !fake.lastPositiveCurves.parents.data && !fake.lastPositiveCurves.parents.count);
    CHECK(positiveWriter.Sample(time, pose) == MMS_OK && Same(pose, fake.pose));
    CHECK(positiveWriter.Release() == MMS_OK && !fake.Live());

    stage = "accessory tail curve SDK";
    auto tail = Poison<MmsAccessoryTailInfoV1>();
    CHECK(source.DescribeTail(tail) == MMS_E_NOT_READY && Unchanged(tail));
    CHECK(source.ReplaceTailCurves(MMS_ACCESSORY_CURVE_LEGACY) == MMS_E_NOT_READY);
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryTail(host, service) == MMS_E_UNSUPPORTED && service.ready());
    fake.reportedFlags |= MMS_EVALUATION_CAP_ACCESSORY_TAIL_CURVE_WRITE;
    const auto describeTail = fake.table31.describeAccessoryTail;
    const auto replaceTail = fake.table31.replaceAccessoryTailCurves;
    fake.table31.describeAccessoryTail = nullptr;
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryTail(host, service) == MMS_E_UNSUPPORTED);
    fake.table31.describeAccessoryTail = describeTail;
    fake.table31.replaceAccessoryTailCurves = nullptr;
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryTail(host, service) == MMS_E_UNSUPPORTED);
    fake.table31.replaceAccessoryTailCurves = replaceTail;
    CHECK(sdk::EvaluationAccessoryMotionServices::QueryTail(host, service) == MMS_OK);
    CHECK(service.Capture(source, fake.object, 4096) == MMS_OK);
    CHECK(source.Retain(other) == MMS_OK && source.Release() == MMS_OK);
    sdk::EvaluationAccessoryMotionSource tailWriter(std::move(other));
    const auto tailHandle = tailWriter.handle();
    fake.tail.firstFrame = 0;
    CHECK(tailWriter.DescribeTail(tail) == MMS_OK && tail.firstFrame == 0 &&
        tail.mode == MMS_ACCESSORY_CURVE_LEGACY);
    tail = Poison<MmsAccessoryTailInfoV1>();
    fake.tail.mode = MMS_ACCESSORY_CURVE_NATIVE;
    CHECK(tailWriter.DescribeTail(tail) == MMS_E_FAILED && Unchanged(tail));
    fake.tail.firstFrame = 1;
    CHECK(tailWriter.DescribeTail(tail) == MMS_E_FAILED && Unchanged(tail));
    fake.tail.firstFrame = -8;
    fake.tail.mode = MMS_ACCESSORY_CURVE_AUTHORED + 1;
    CHECK(tailWriter.DescribeTail(tail) == MMS_E_FAILED && Unchanged(tail));
    fake.tail.mode = MMS_ACCESSORY_CURVE_AUTHORED;
    fake.tail.h.major = 2;
    CHECK(tailWriter.DescribeTail(tail) == MMS_E_VERSION && Unchanged(tail));
    fake.tail.h = H<MmsAccessoryTailInfoV1>();
    std::thread tailReader([&] { workerStatus = tailWriter.DescribeTail(tail); });
    tailReader.join();
    CHECK(workerStatus == MMS_OK && tail.firstFrame == -8 && tail.mode == MMS_ACCESSORY_CURVE_AUTHORED);

    for (auto& lane : scalarPoints) {
        lane[0].frame = -8;
        lane[1].frame = 0;
    }
    const MmsCameraCurveParentPointV1 tailParents[] = {
        {H<MmsCameraCurveParentPointV1>(), -8, MMS_ACCESSORY_MOTION_PARENT_NONE, {}, {}},
        {H<MmsCameraCurveParentPointV1>(), 0, MMS_ACCESSORY_MOTION_PARENT_BONE, fake.pose.parentModel, fake.pose.parentBone},
    };
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_AUTHORED + 1) == MMS_E_ARGUMENT);
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_NATIVE, lanes, 10) == MMS_E_ARGUMENT);
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_LEGACY, nullptr, 0, tailParents, 2) == MMS_E_ARGUMENT);
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_AUTHORED, nullptr, 10, tailParents, 2) == MMS_E_ARGUMENT);
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_AUTHORED, lanes, 9, tailParents, 2) == MMS_E_ARGUMENT);
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_AUTHORED, lanes, 10, nullptr, 2) == MMS_E_ARGUMENT);
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_AUTHORED, lanes, 10, tailParents, 0) == MMS_E_ARGUMENT);
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_AUTHORED, lanes, 10, tailParents,
        MMS_ACCESSORY_CURVE_MAX_POINTS + 1) == MMS_E_ARGUMENT && !fake.tailWrites);
    std::thread tailWorker([&] { workerStatus = tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_NATIVE); });
    tailWorker.join();
    CHECK(workerStatus == MMS_E_THREAD && !fake.tailWrites && tailWriter.handle() == tailHandle);
    fake.writeResult = MMS_E_NOT_FOUND;
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_NATIVE) == MMS_E_NOT_FOUND);
    fake.writeResult = MMS_E_STALE;
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_AUTHORED, lanes, 10, tailParents, 2) ==
        MMS_E_STALE && tailWriter.handle() == tailHandle);
    fake.writeResult = MMS_OK;
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_AUTHORED, lanes, 10, tailParents, 2) == MMS_OK);
    CHECK(fake.lastTailEdit.mode == MMS_ACCESSORY_CURVE_AUTHORED && fake.lastTailEdit.lanes.count == 10 &&
        fake.lastTailEdit.parents.count == 2 && fake.lastTailEdit.lanes.data == lanes &&
        fake.lastTailEdit.parents.data == tailParents);
    CHECK(tailWriter.ReplaceTailCurves(MMS_ACCESSORY_CURVE_LEGACY, lanes, 0, tailParents, 0) == MMS_OK &&
        fake.tailWrites == 4);
    CHECK(fake.lastTailEdit.mode == MMS_ACCESSORY_CURVE_LEGACY &&
        !fake.lastTailEdit.lanes.data && !fake.lastTailEdit.lanes.count &&
        !fake.lastTailEdit.parents.data && !fake.lastTailEdit.parents.count);
    CHECK(tailWriter.DescribeTail(tail) == MMS_OK && tail.mode == MMS_ACCESSORY_CURVE_AUTHORED &&
        tailWriter.Sample(time, pose) == MMS_OK && Same(pose, fake.pose));
    CHECK(tailWriter.Release() == MMS_OK && !fake.Live());
}
}
int main(){try{References();PrefixViews();CompatibleQueries();InternalLeasePrefix();SignedSceneSdk();EnvironmentMotionSdk();BoneMotion();SignedBoneValuesSdk();BoneCurveSdk();CameraMotionSdk();AccessoryMotionSdk();}catch(...){std::fprintf(stderr,"exception in %s\n",stage);return 1;}
    std::printf("evaluation_reference_cpp_tests: %u checks passed\n",checks);return 0;}
