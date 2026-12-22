#if !MMD_ORIGINAL_PROFILE
#include "../../src/animation/negative_authoring.hpp"
#include "../../src/animation/negative_history.hpp"
#include "../../src/plugins/evaluation_store.hpp"
#include "../../src/plugins/native_signed_key_delete.hpp"
#endif

namespace scene_host_checks {
#if !MMD_ORIGINAL_PROFILE
void FrozenCameraValues(MMDApp& app) {
    using namespace mikumikustudio::plugins;
    namespace nf = negative_frames;
    namespace au = nf::authoring;
    constexpr uint64_t budget = 64ull * 1024 * 1024;
    constexpr double radians = 3.14159265358979323846 / 180.;
    // Start with non-float registration values so endpoint matching cannot
    // accidentally use the rounded pose returned by the sampling API.
    constexpr double x = 2.123456789, angle = .3123456789;
    const int frames[]{-11, -7, -3, -2};
    std::vector<CameraMotionRangeKey> rows(4);
    for (int i = 0; i < 4; ++i) {
        auto& row = rows[i];
        row.frame = frames[i];
        row.values = {x, 8. * i, 9. - i, .2 * i, angle, -.3 * i, -50. + i, 45. + i,
                      double(i % 2), i == 0 ? 0. : -1., 0.};
        row.nativeControls = i == 1 || i == 3;
        if (row.nativeControls) for (unsigned lane = 0; lane < 6; ++lane) {
            row.controls[lane] = 12;
            row.controls[lane + 6] = 100;
            row.controls[lane + 12] = 90;
            row.controls[lane + 18] = 120;
        }
    }
    std::shared_ptr<nf::SelectedDeletion> change;
    const auto publish = [&](bool forward) {
        std::unique_ptr<PreparedHistoryChange> prepared;
        Check(change && change->Prepare(forward, prepared) == MMS_OK && prepared && prepared->IsCurrent(),
              "prepare signed camera sampling fixture");
        prepared->Publish();
    };
    Check(nf::PlanCameraMotionRange(app, -11, -2, rows, false, budget, change) == MMS_OK,
          "register native, legacy linear and adjacent negative camera intervals");
    publish(true);
    auto store = CreateEvaluationStore(&app);
    EvaluationStore::Client client;
    client.owner = store.get();
    const auto api = store->Api(client);
    const auto capture = [&](bool withAuthors = true) {
        MmsEvaluationSceneQueryV1 query{};
        query.h = Header<MmsEvaluationSceneQueryV1>();
        MmsHandle handle = 0;
        const auto create = withAuthors ? api.createCameraSamplingSource : api.createCameraMotionSource;
        Check(create(api.context, &query, &handle) == MMS_OK, "capture production camera source");
        return handle;
    };
    const auto base = capture();
    std::vector<NegativeCameraAuthorEdit> edits;
    for (int i = 1; i < 4; ++i) {
        au::Track track;
        track.family = au::Family::Camera;
        track.valueOverrides = true;
        for (unsigned axis : {0u, 4u, 6u, 7u}) {
            au::Lane lane;
            lane.index = axis;
            animation_curve::Key a, b;
            a.frame = frames[i - 1];
            b.frame = frames[i];
            a.value = b.value = axis == 0 ? x : angle / radians;
            if (axis >= 6) {
                a.value = rows[i - 1].values[axis];
                b.value = rows[i].values[axis];
            }
            a.tangent = b.tangent = animation_curve::Tangent::Free;
            a.outSlope = axis == 0 ? 4. : axis == 4 ? 12. : axis == 6 ? 8. : 200.;
            b.inSlope = -a.outSlope;
            lane.track.keys = {a, b};
            track.lanes.push_back(std::move(lane));
        }
        edits.push_back({frames[i], rows[i].values, au::Freeze(track)});
    }
    Check(nf::PlanCameraAuthorEdit(app, edits, budget, change) == MMS_OK,
          "author sparse position, rotation, distance and FOV axes");
    publish(true);
    const auto frozen = capture();
    const auto active = capture(false);
    MmsCameraMotionSampleV1 rejected{};
    Check(api.sampleCameraMotion(api.context, active, {-9, 30}, &rejected) == MMS_E_UNSUPPORTED &&
          api.release(api.context, active) == MMS_OK, "ordinary source rejects active sparse playback");
    MmsCameraMotionKeyV1 keys[4]{};
    Check(api.readCameraMotionKeys(api.context, frozen, 0, 4, keys) == MMS_OK &&
          (keys[1].flags & MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE) && (keys[1].flags & MMS_MOTION_KEY_NATIVE_CONTROLS) &&
          !(keys[2].flags & MMS_MOTION_KEY_NATIVE_CONTROLS) && keys[1].position[0] == x && keys[1].rotation[1] == angle,
          "sparse overrides retain exact camera registrations and native flags");
    publish(false);
    change.reset();
    // Simulate retained destinations after removing a predecessor, inserting
    // a nearer key, or changing one endpoint below float precision.
    const auto prototype = edits.front().curves->Data();
    edits.clear();
    for (int i = 0; i < 4; ++i) {
        auto dormant = prototype;
        for (auto& lane : dormant.lanes) {
            auto& pair = lane.track.keys;
            pair[0].frame = i < 2 ? -15 : frames[i - 1];
            pair[1].frame = frames[i];
            if (i >= 2) pair[i - 2].value += 1e-10;
        }
        edits.push_back({frames[i], rows[i].values, au::Freeze(dormant)});
    }
    Check(nf::PlanCameraAuthorEdit(app, edits, budget, change) == MMS_OK, "retain dormant sparse authors");
    publish(true);
    const auto registered = capture(false), dormant = capture();
    MmsCameraMotionInfoV1 info{};
    Check(api.describeCameraMotion(api.context, registered, &info) == MMS_OK &&
          (info.flags & MMS_CAMERA_MOTION_CURVE_OVERRIDE) &&
          api.readCameraMotionKeys(api.context, registered, 0, 4, keys) == MMS_OK &&
          std::all_of(keys, keys + 4, [](const auto& row) { return row.flags & MMS_CAMERA_MOTION_KEY_CURVE_OVERRIDE; }),
          "ordinary source retains dormant curve flags on the track and every destination");
    publish(false);
    change.reset();
    edits.clear();
    const auto compare = [&](MmsHandle source, MmsTime time, int span, double mid = 0) {
        MmsCameraMotionSampleV1 original{}, sampled{};
        if (api.sampleCameraMotion(api.context, base, time, &original) != MMS_OK ||
            api.sampleCameraMotion(api.context, source, time, &sampled) != MMS_OK) return false;
        return sampled.position[0] == (span ? float(x + span) : original.position[0]) &&
            sampled.rotationRadians[1] == (span ? float(angle + 3. * span * radians) : original.rotationRadians[1]) &&
            sampled.position[1] == original.position[1] && sampled.position[2] == original.position[2] &&
            sampled.rotationRadians[0] == original.rotationRadians[0] && sampled.rotationRadians[2] == original.rotationRadians[2] &&
            sampled.distance == (span ? -50. + mid + 2. * span : original.distance) &&
            sampled.fovDegrees == (span ? (std::min)(179., 45. + mid + 50. * span) : original.fovDegrees) &&
            sampled.orthographic == original.orthographic && sampled.parentKind == original.parentKind &&
            Same(sampled.parentModel, original.parentModel) && Same(sampled.parentBone, original.parentBone);
    };
    bool passed = false;
    std::thread worker([&] {
        passed = compare(frozen, {-9, 30}, 4, .5) && compare(frozen, {-5, 30}, 4, 1.5) &&
            compare(frozen, {-5, 60}, 1, 2.5) &&
            compare(frozen, {-7, 30}, 0) && compare(frozen, {-2, 30}, 0) &&
            compare(frozen, {-1, 30}, 0) && compare(frozen, {0, 30}, 0);
        for (const auto source : {registered, dormant})
            passed = passed && compare(source, {-13, 30}, 0) && compare(source, {-9, 30}, 0) &&
                compare(source, {-5, 30}, 0) && compare(source, {-5, 60}, 0);
    });
    worker.join();
    Check(passed && keys[0].parentKind == MMS_CAMERA_MOTION_PARENT_BONE,
          "worker retains frozen sparse axes after undo, including FOV limits, parent identity and the zero bridge");
    Check(api.release(api.context, registered) == MMS_OK && api.release(api.context, dormant) == MMS_OK &&
          api.release(api.context, frozen) == MMS_OK && api.release(api.context, base) == MMS_OK &&
          !store->HasLeases(client), "release frozen camera sampling sources");
}
#endif

void Run(MMDApp* app) {
    using namespace mikumikustudio::plugins;
    wchar_t modelPath[32768]{};
    Check(GetEnvironmentVariableW(L"MMS_SCENE_TEST_MODEL",modelPath,32768)>0,"scene model fixture supplied");
    LoadModelFile(app,modelPath,false);
    Check(app->ModelSlot(0)!=nullptr,"load real scene fixture");
    auto store=CreateSceneStore(app);SceneClient client;auto api=([&]{ MmsSceneApiV1 value{}; if (store->Api(client, value) != MMS_OK) throw std::runtime_error("scene API binding failed"); return value; }());
    MmsSceneQueryV1 query{};query.h=Header<MmsSceneQueryV1>();query.time={0,1};query.channels=MMS_CHANNEL_BONES;
    MmsSnapshotV1 old{};Check(api.acquire(api.context,&query,&old)==MMS_OK,"acquire real bind scene");
    MmsSpan objects{},bones{};
    Check(api.objects(api.context,old.handle,&objects)==MMS_OK && objects.count==1,"enumerate real model");
    auto object=*static_cast<const MmsObjectV1*>(objects.data);
    Check(object.kind==MMS_OBJECT_MODEL && !Empty(object.object.id) && object.object.generation,"opaque model ID and generation");
    Check(api.readChannel(api.context,old.handle,object.object,MMS_CHANNEL_BONES,&bones)==MMS_OK,"read real bone channel");
    const auto& model=*mdl::Mdl(app->ModelSlot(0));
    Check(bones.count==model.boneCount && bones.count>0,"bone count matches the loaded PMX");
    const auto bone=*static_cast<const MmsBoneV1*>(bones.data);
    for(unsigned axis=0;axis<3;++axis)
        Check(bone.bindWorld[12+axis]==model.boneTable[0].position[axis] && bone.inverseBindWorld[12+axis]==-model.boneTable[0].position[axis],"bind matrices use source bone origins");
    const std::string name=String(object.name),boneName=String(bone.name);
    const auto project=std::filesystem::absolute(L"scene-identity.pmm");
    Check(SaveSceneCopy(app,project.c_str()),"save real PMM with stable identity extension");
    ResetAppState(app);
    query.objects={&object.object,1,sizeof(MmsObjectRef),1};MmsSnapshotV1 ignored{};
    Check(api.acquire(api.context,&query,&ignored)==MMS_E_STALE,"deleted object reference is stale");
    Check(String(object.name)==name && String(bone.name)==boneName,"leased scene survives model teardown");
    wcscpy_s(app->state.envFileName,project.c_str());LoadSceneFile();
    Check(app->ModelSlot(0)!=nullptr,"reopen real PMM");
    query.objects={};MmsSnapshotV1 reopened{};
    Check(api.acquire(api.context,&query,&reopened)==MMS_OK,"acquire reopened scene");
    Check(api.objects(api.context,reopened.handle,&objects)==MMS_OK && objects.count==1,"enumerate reopened model");
    const auto restored=*static_cast<const MmsObjectV1*>(objects.data);
    Check(Same(restored.object.id,object.object.id) && restored.object.generation!=object.object.generation,"save/open preserves ID and changes runtime generation");
    Check(api.readChannel(api.context,reopened.handle,restored.object,MMS_CHANNEL_BONES,&bones)==MMS_OK && Same(static_cast<const MmsBoneV1*>(bones.data)->id,bone.id),"bone identity survives real PMM reopen");
    query.objects={&object.object,1,sizeof(MmsObjectRef),1};
    Check(api.acquire(api.context,&query,&ignored)==MMS_E_STALE,"pre-open reference cannot address reopened model");
    query.objects={};query.channels=MMS_CHANNEL_DRAW_ORDER;
    MmsSnapshotV1 ordered{};
    Check(api.acquire(api.context,&query,&ordered)==MMS_OK,"acquire published draw order channel");
    MmsSpan order{};
    Check(api.readChannel(api.context,ordered.handle,restored.object,MMS_CHANNEL_DRAW_ORDER,&order)==MMS_OK &&
          order.count==1 && order.stride==sizeof(MmsDrawOrderV1) &&
          static_cast<const MmsDrawOrderV1*>(order.data)->slot==0,"reopened object exposes its model slot");
    api.release(api.context,ordered.handle);
    query.channels=UINT64_C(1)<<63;
    Check(api.acquire(api.context,&query,&ignored)==MMS_E_ARGUMENT,"unknown channel bit is rejected");
    query.channels=MMS_CHANNEL_BONES;query.stage=MMS_STAGE_PHYSICS;
    Check(api.acquire(api.context,&query,&ignored)==MMS_E_UNSUPPORTED,"bind pose cannot masquerade as physics output");
    query.stage=MMS_STAGE_BIND;query.time={1,30};
    Check(api.acquire(api.context,&query,&ignored)==MMS_E_NOT_READY && app->CurrentFrame()==0,"snapshot query cannot seek the global timeline");
    MmsResult read=MMS_E_FAILED;std::thread worker([&]{MmsSpan records{};read=api.objects(api.context,old.handle,&records);api.release(api.context,old.handle);});worker.join();
    Check(read==MMS_OK,"old snapshot can be read and released on a worker");
    api.release(api.context,reopened.handle);Check(!store->HasLeases(client),"all scene leases released");
#if !MMD_ORIGINAL_PROFILE
    FrozenCameraValues(*app);
#endif
    ResetAppState(app);
    std::puts("Production scene snapshot, identity and PMM round-trip checks passed");
}
}
