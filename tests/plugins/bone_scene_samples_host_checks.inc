// The ABI enumerates slots in ascending order. Native() puts the transitive
// dependent first, and stores frame 10 (inside both parent windows) at index 2.
void CheckSampleJobs(MMDApp* app, const Oracle& original, const Oracle& edited, uint32_t key) {
    using namespace mikumikustudio::plugins;
    using bone_evaluation_probe::Different;
    constexpr uint32_t slot = kSlots[0];
    const auto& before = original[2][0];
    const auto& after = edited[2][0];
    // An IK edit can rotate an attachment without moving its joint pivot.
    Check(Different(before, after), "target IK key changes the transitive dependent's pose");

    MmsBoneMotionKeyV1 negative{Header<MmsBoneMotionKeyV1>()};
    negative.frame = -5;
    negative.position[0] = 8;
    negative.rotation[3] = 1;
    negative.scale[0] = negative.scale[4] = negative.scale[8] = 1;
    std::shared_ptr<negative_frames::SelectedDeletion> change;
    Check(negative_frames::PlanBoneMotionRange(*app, slot, -5, -5, {{0, &negative, 1}}, false, change) == MMS_OK &&
          change, "register a negative root key for the transitive dependent");
    const auto publish = [&](bool forward) {
        std::unique_ptr<PreparedHistoryChange> prepared;
        Check(change->Prepare(forward, prepared) == MMS_OK && prepared && prepared->IsCurrent(),
              "prepare the signed bone motion fixture");
        prepared->Publish();
    };
    publish(true);

    const auto savedFrame = app->CurrentFrame();
    const auto savedCursor = app->PlaybackCursorSeconds();
    auto& clock = app->PlaybackPhysicsClock();
    const auto savedClock = clock;
    app->CurrentFrame() = 7;
    app->PlaybackCursorSeconds() = 7.25 / 30;
    clock.step = 123;
    clock.windSeed = 456;
    clock.lastPresentedSeconds = 7. / 30;
    const auto revision = app->SceneRevision(), generation = app->SceneGeneration();
    const auto resets = app->PhysicsResetGeneration();
    const auto pending = app->PhysicsResetPending();
    const Proof proof(app);

    EvaluationStore::Client client;
    auto store = CreateEvaluationStore(app);
    client.owner = store.get();
    const auto api = store->Api(client);
    const auto capture = [&](MmsEvaluationSceneInfoV1& info) {
        const MmsEvaluationSignedSceneQueryV1 query{Header<MmsEvaluationSignedSceneQueryV1>(), 0,
                                                   MMS_EVALUATION_SIGNED_SCENE_SKELETON, 0};
        MmsHandle source{};
        Check(api.createSignedSceneSource(api.context, &query, &source) == MMS_OK &&
              api.describeSceneSource(api.context, source, &info) == MMS_OK && info.modelCount == 3,
              "capture all three registered skeletons with signed motion");
        return source;
    };
    MmsEvaluationSceneInfoV1 info{};
    const auto source = capture(info);
    MmsEvaluationSceneModelV1 model{};
    Check(api.sceneModelAt(api.context, source, slot, &model) == MMS_OK &&
          model.boneCount == before.size() && model.boneCount != 0, "resolve the transitive dependent");
    std::vector<MmsId> identities(model.boneCount);
    for (uint32_t b = 0; b < model.boneCount; ++b) {
        MmsEvaluationSceneBoneV1 identity{};
        Check(api.sceneBoneAt(api.context, source, slot, b, &identity) == MMS_OK && identity.index == b,
              "resolve dependent bone identity");
        identities[b] = identity.bone;
    }
    const auto read = [&](MmsHandle frame) {
        MmsEvaluationSceneModelV1 current{};
        Check(api.frameModelAt(api.context, frame, slot, &current) == MMS_OK &&
              mikumikustudio::plugins::Same(current.object, model.object) && current.boneCount == model.boneCount,
              "every frame retains the dependent model identity and bone count");
        Poses poses(model.boneCount);
        for (uint32_t b = 0; b < model.boneCount; ++b) {
            MmsEvaluationScenePoseV1 pose{};
            Check(api.readBonePose(api.context, frame, slot, b, &pose) == MMS_OK &&
                  mikumikustudio::plugins::Same(identities[b], pose.bone), "read the same dependent bone from every frame");
            auto& out = poses[b];
            std::copy_n(pose.rigid, 16, out.rigid.begin());
            std::copy_n(pose.scaled, 16, out.scaled.begin());
            std::copy_n(pose.attachmentBefore, 16, out.attachment[0].begin());
            std::copy_n(pose.attachmentAfter, 16, out.attachment[1].begin());
            std::copy_n(pose.jointPosition, 3, out.jointPosition.begin());
        }
        return poses;
    };
    const auto single = [&](MmsHandle current, MmsTime time) {
        const MmsEvaluationFrameQueryV1 query{Header<MmsEvaluationFrameQueryV1>(), current, time};
        MmsHandle frame{};
        Check(api.evaluateSignedFrame(api.context, &query, &frame) == MMS_OK, "evaluate an independent signed frame");
        auto poses = read(frame);
        Check(api.release(api.context, frame) == MMS_OK, "release the independent frame");
        return poses;
    };
    const auto h = Header<MmsSampleTimeV1>();
    const MmsSampleTimeV1 times[]{{h, 79, {10, 30}}, {h, 55, {-5, 30}}, {h, 9, {0, 1}},
                                  {h, 33, {1, 3}}, {h, 41, {1, 60}}};
    constexpr uint32_t count = std::size(times);
    constexpr MmsTime normalized[count]{{1, 3}, {-1, 6}, {0, 1}, {1, 3}, {1, 60}};
    MmsSampleCapsV1 caps{};
    Check(api.sampleCapabilities(api.context, &caps) == MMS_OK && caps.maxSamples >= count &&
          (caps.channels & MMS_EVALUATION_SCENE_SKELETON) && caps.stage == MMS_SAMPLE_STAGE_ANIMATION &&
          (caps.physicsPolicies & MMS_SAMPLE_NO_PHYSICS), "host advertises registered skeleton sampling");
    std::array<Poses, count> expected{};
    for (uint32_t i = 0; i < count; ++i) expected[i] = single(source, times[i].time);
    Check(!Different(expected[0], before) && !Different(expected[2], original[0][0]) &&
          !bone_evaluation_probe::Same(expected[1][0].jointPosition, expected[2][0].jointPosition),
          "signed reference includes negative root motion and matches complete native poses");
    const MmsSampleRequestV1 request{Header<MmsSampleRequestV1>(), source, info.hostRevision, 97,
        {times, count, sizeof(MmsSampleTimeV1), 1}, 0, 0,
        MMS_EVALUATION_SCENE_SKELETON, MMS_SAMPLE_STAGE_ANIMATION, MMS_SAMPLE_NO_PHYSICS, 0};
    MmsHandle job{};
    Check(api.requestSamples(api.context, &request, &job) == MMS_OK && api.release(api.context, source) == MMS_OK,
          "queued job retains the signed source after its caller releases it");
    proof.Verify();

    // Edit only the upstream model, then read the original job while the live
    // scene still has the edited key. The two captures must stay independent.
    auto& target = mdl::Mdl(app->ModelSlot(1))->boneKeys[key].position[0];
    const auto saved = target;
    target += 1.75f;
    const Proof changed(app);
    MmsEvaluationSceneInfoV1 updated{};
    const auto replacement = capture(updated);
    Check(updated.captureId != info.captureId && !Different(single(replacement, times[0].time), after) &&
          api.release(api.context, replacement) == MMS_OK, "new capture follows the edited upstream IK motion");

    const auto deadline = GetTickCount64() + 10000;
    MmsSampleJobInfoV1 status{};
    for (;;) {
        Check(api.querySamples(api.context, job, &status) == MMS_OK, "query signed scene samples");
        if (status.state != MMS_SAMPLE_QUEUED && status.state != MMS_SAMPLE_RUNNING) break;
        Check(GetTickCount64() < deadline, "signed scene sampling completes within the timeout");
        Sleep(1);
    }
    Check(status.state == MMS_SAMPLE_COMPLETE && status.requestId == request.requestId &&
          status.captureId == info.captureId && status.hostRevision == info.hostRevision &&
          status.count == count && status.completed == count && status.succeeded == count,
          "completed samples identify the original frozen capture");
    std::array<MmsSampleResultV1, count> results{};
    for (uint32_t i = 0; i < count; ++i) {
        auto& result = results[i];
        Check(api.readSample(api.context, job, i, &result) == MMS_OK && result.status == MMS_OK &&
              result.sampleId == times[i].sampleId && result.physicsPolicy == MMS_SAMPLE_NO_PHYSICS && result.frame,
              "signed scene results retain input order and caller sample IDs");
    }
    Check(results[0].frame != results[3].frame && api.releaseSamples(api.context, job) == MMS_OK,
          "equal rational times yield independent frame leases");
    uint64_t firstFrameId = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const auto frame = results[i].frame;
        const auto time = results[i].time;
        MmsEvaluationFrameInfoV1 description{};
        Check(api.describeFrame(api.context, frame, &description) == MMS_OK && description.captureId == info.captureId &&
              description.hostRevision == info.hostRevision && description.modelCount == 3 &&
              description.time.numerator == time.numerator && description.time.denominator == time.denominator &&
              time.numerator == normalized[i].numerator && time.denominator == normalized[i].denominator &&
              !Different(read(frame), expected[i]), "all poses equal the independent sample after job release and edit");
        if (i == 0) firstFrameId = description.frameId;
        if (i == 3) Check(description.frameId == firstFrameId, "equal times share a frozen frame");
        Check(api.release(api.context, frame) == MMS_OK, "release signed scene sample frame");
    }
    Check(!store->HasLeases(client), "no worker or frame lease remains after the completed batch");
    changed.Verify();
    target = saved;
    proof.Verify();
    Check(app->SceneRevision() == revision && app->SceneGeneration() == generation &&
          app->PlaybackCursorSeconds() == 7.25 / 30 && clock.step == 123 && clock.windSeed == 456 &&
          clock.lastPresentedSeconds == 7. / 30 && clock.samples == savedClock.samples &&
          app->PhysicsResetGeneration() == resets && app->PhysicsResetPending() == pending,
          "sampling preserves project revision, playback cursor, physics step, samples and reset state");
    app->CurrentFrame() = savedFrame;
    app->PlaybackCursorSeconds() = savedCursor;
    clock = savedClock;
    publish(false);
    std::puts("Signed scene samples: frozen poses, native parity, playback and editing isolation passed");
}
