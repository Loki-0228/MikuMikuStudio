bool EqualPose(MmsAccessoryMotionPoseV1 before, MmsAccessoryMotionPoseV1 after) {
    before.parentModel.generation = after.parentModel.generation = 0;
    return HeaderValid<MmsAccessoryMotionPoseV1>(before.h) && HeaderValid<MmsAccessoryMotionPoseV1>(after.h) &&
        std::equal(std::begin(before.position), std::end(before.position), std::begin(after.position)) &&
        std::equal(std::begin(before.rotation), std::end(before.rotation), std::begin(after.rotation)) &&
        before.scale == after.scale && before.opacity == after.opacity && before.visible == after.visible &&
        before.shadowEnabled == after.shadowEnabled && before.parentKind == after.parentKind &&
        Equal(before.parentModel, after.parentModel) && Equal(before.parentBone, after.parentBone);
}

MmsResult CheckStale(const Probe& p, MmsObjectRef removed) {
    MmsHandle canary = 42;
    const auto capture = p.Capture(removed, canary);
    if ((capture != MMS_E_STALE && capture != MMS_E_NOT_FOUND) || canary != 42)
        return p.Fail("deleted accessory is still available as a current scene object");
    return MMS_OK;
}

MmsResult CheckAbsent(const Probe& p, MmsObjectRef removed, unsigned expectedCount) {
    if (p.removedCount < expectedCount) return MMS_E_NOT_READY;
    if (p.removedCount != expectedCount || !Equal(p.removed[expectedCount - 1], removed))
        return p.Fail("object removal event did not carry the single pre-publication identity");
    const MmsSceneQueryV1 request{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME, 0};
    MmsSnapshotV1 snapshot{};
    if (auto result = p.scene.acquire(p.scene.context, &request, &snapshot)) return result;
    MmsSpan rows{};
    const auto result = p.scene.objects(p.scene.context, snapshot.handle, &rows);
    const bool onlyParent = rows.count == 1 && rows.data && rows.stride == sizeof(MmsObjectV1) &&
        static_cast<const MmsObjectV1*>(rows.data)->kind == MMS_OBJECT_MODEL &&
        Equal(static_cast<const MmsObjectV1*>(rows.data)->object, p.first.model);
    p.scene.release(p.scene.context, snapshot.handle);
    if (result != MMS_OK || !onlyParent) return p.Fail("deletion removed the wrong live object");
    if (auto status = CheckStale(p, removed)) return status;
    MmsAccessoryMotionSourceInfoV1 info{};
    if (auto status = p.api.describeAccessoryMotion(p.base.context, p.original.handle, &info)) return status;
    if (info.captureId != p.originalInfo.captureId || info.keyCount != p.originalInfo.keyCount)
        return p.Fail("previously retained motion source changed during deletion");
    return MMS_OK;
}

MmsResult CheckRestored(Probe& p, bool newGeneration) {
    SceneObjects live{};
    if (auto result = p.ReadScene(live, false)) return result;
    const auto prior = p.restored.generation ? p.restored : p.first.accessory;
    if (!Equal(live.accessory.id, prior.id) || (live.accessory.generation != prior.generation) != newGeneration ||
        !Equal(live.model.id, p.first.model.id) || !Equal(live.bones[0], p.first.bones[0]) ||
        !Equal(live.bones[1], p.first.bones[1]))
        return p.Fail("accessory restoration did not preserve logical identity and its original parent rig");
    Lease fresh(p.base);
    if (auto result = p.Capture(live.accessory, fresh.handle)) return result;
    MmsAccessoryMotionSourceInfoV1 info{};
    if (auto result = p.api.describeAccessoryMotion(p.base.context, fresh.handle, &info)) return result;
    if (info.keyCount != p.originalInfo.keyCount) return p.Fail("restoration changed registered key count");
    for (uint32_t i = 0; i < info.keyCount; ++i) {
        MmsAccessoryMotionKeyV1 before{}, after{};
        if (auto result = p.api.readAccessoryMotionKeys(p.base.context, p.original.handle, i, 1, &before)) return result;
        if (auto result = p.api.readAccessoryMotionKeys(p.base.context, fresh.handle, i, 1, &after)) return result;
        if (before.frame != after.frame || before.flags != after.flags || !EqualPose(before.pose, after.pose))
            return p.Fail("restoration changed a signed registration, its mark or parent binding");
    }
    constexpr std::array<MmsTime, 5> samples{{{-15, 60}, {-9, 60}, {-1, 60}, {9, 60}, {17, 60}}};
    for (const auto sample : samples) {
        MmsAccessoryMotionPoseV1 before{}, after{};
        if (auto result = p.api.sampleAccessoryMotion(p.base.context, p.original.handle, sample, &before)) return result;
        if (auto result = p.api.sampleAccessoryMotion(p.base.context, fresh.handle, sample, &after)) return result;
        if (!EqualPose(before, after)) return p.Fail("restoration changed a fractional authored accessory sample");
    }
    if (newGeneration) p.restored = live.accessory;
    return MMS_OK;
}

MmsResult CheckReplacement(Probe& p, bool redo) {
    SceneObjects live{};
    if (auto result = p.ReadScene(live, false)) return result;
    const auto old = p.replacement;
    if (p.removedCount != (redo ? 3u : 1u) || !Equal(live.model, p.first.model) ||
        Equal(live.accessory.id, p.first.accessory.id) ||
        (!redo && p.imported.generation && !Equal(live.accessory, p.imported)) ||
        (redo && (!Equal(live.accessory.id, old.id) || live.accessory.generation == old.generation)))
        return p.Fail("replacement changed the parent rig, reused A's logical identity, or lost B's identity on Redo");
    if (auto result = CheckStale(p, redo ? old : p.first.accessory)) return result;
    Lease motion(p.base);
    if (auto result = p.Capture(live.accessory, motion.handle)) return result;
    MmsAccessoryMotionSourceInfoV1 info{};
    if (auto result = p.api.describeAccessoryMotion(p.base.context, motion.handle, &info)) return result;
    if (!Equal(info.object, live.accessory) || info.keyCount != 1)
        return p.Fail("replacement inherited registered keys from the deleted accessory");
    MmsAccessoryMotionKeyV1 zero{};
    if (auto result = p.api.readAccessoryMotionKeys(p.base.context, motion.handle, 0, 1, &zero)) return result;
    if (zero.frame || zero.flags || zero.pose.parentKind != MMS_ACCESSORY_MOTION_PARENT_NONE)
        return p.Fail("replacement inherited a key mark or parent attachment");
    for (const auto time : std::array<MmsTime, 2>{{{-6, 30}, {9, 30}}}) {
        MmsAccessoryMotionPoseV1 sample{};
        if (auto result = p.api.sampleAccessoryMotion(p.base.context, motion.handle, time, &sample)) return result;
        if (!EqualPose(zero.pose, sample))
            return p.Fail("replacement inherited interpolation or an authored curve from the deleted accessory");
    }
    p.replacement = live.accessory;
    return MMS_OK;
}

MmsResult SchedulePluginRemoval(Probe& p, bool validTarget) {
    const auto& api = p.sceneEdit;
    if (!api.removeAccessory) return p.Fail("ordinary host did not publish scene editing");
    if (p.removalTaskPending) return MMS_E_CONFLICT;
    if (validTarget) {
        if (api.removeAccessory(api.context, p.first.accessory) != MMS_E_BUSY)
            return p.Fail("attachment removal admitted arbitrary window callback");
        MmsResult background = MMS_OK;
        std::thread worker([&] { background = api.removeAccessory(api.context, p.first.accessory); });
        worker.join();
        if (background != MMS_E_THREAD) return p.Fail("attachment removal admitted a background thread");
    }
    const auto run = validTarget ? +[](void* context) {
        auto& probe = *static_cast<Probe*>(context);
        const auto& edit = probe.sceneEdit;
        probe.removalTaskPending = false;
        if (edit.removeAccessory(edit.context, {}) != MMS_E_ARGUMENT ||
            edit.removeAccessory(edit.context, probe.first.model) != MMS_E_STALE) {
            probe.removalTaskResult = probe.Fail("attachment removal admitted an invalid or model reference");
            return;
        }
        probe.removalTaskResult = edit.removeAccessory(edit.context, probe.first.accessory);
    } : +[](void* context) {
        auto& probe = *static_cast<Probe*>(context);
        const auto& edit = probe.sceneEdit;
        probe.removalTaskPending = false;
        probe.removalTaskResult = edit.removeAccessory(edit.context, probe.first.accessory) == MMS_E_STALE
            ? MMS_OK : probe.Fail("attachment removal reused a retired object generation");
    };
    MmsHandle task{};
    const auto result = p.host->enqueueUi(p.host->context, run, [](void* context) {
        auto& probe = *static_cast<Probe*>(context);
        probe.removalTaskPending = false;
        probe.removalTaskResult = MMS_E_CANCELLED;
    }, &p, &task);
    p.removalTaskPending = result == MMS_OK;
    return result;
}

MmsResult SchedulePluginImport(Probe& p) {
    const auto& api = p.sceneImport;
    if (!api.importAccessory) return p.Fail("ordinary host did not publish accessory import");
    if (p.removalTaskPending) return MMS_E_CONFLICT;
    if (api.importAccessory(api.base.context, {}, &p.imported) != MMS_E_BUSY)
        return p.Fail("attachment import admitted arbitrary window callback");
    MmsResult background = MMS_OK;
    std::thread worker([&] { background = api.importAccessory(api.base.context, {}, &p.imported); });
    worker.join();
    if (background != MMS_E_THREAD) return p.Fail("attachment import admitted a background thread");
    MmsHandle task{};
    const auto result = p.host->enqueueUi(p.host->context, [](void* context) {
        auto& probe = *static_cast<Probe*>(context);
        probe.removalTaskPending = false;
        const auto& edit = probe.sceneImport;
        wchar_t wide[256]{};
        const auto length = GetEnvironmentVariableW(L"MMS_TEST_ACCESSORY_DROP_PATH", wide, DWORD(std::size(wide)));
        char path[768]{};
        const auto bytes = length && length < std::size(wide) ? WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, wide, int(length), path, int(std::size(path)), nullptr, nullptr) : 0;
        if (!bytes) { probe.removalTaskResult = probe.Fail("missing UTF-8 attachment import path"); return; }
        const std::string source(path, bytes);
        const auto directory = source.substr(0, source.find_last_of("/\\") + 1);
        const auto rejected = [&](MmsString input, MmsResult expected) {
            const MmsObjectRef sentinel{{9, 8}, 7};
            auto output = sentinel;
            return edit.importAccessory(edit.base.context, input, &output) == expected && Equal(output, sentinel);
        };
        const auto rejectedFile = [&](const char* name, MmsResult expected) {
            const auto file = directory + name;
            return rejected({file.data(), file.size()}, expected);
        };
        if (!rejected({"\xff", 1}, MMS_E_ARGUMENT) || !rejected({"a\0.x", 4}, MMS_E_ARGUMENT) ||
            !rejected({"relative.x", 10}, MMS_E_ARGUMENT) ||
            !rejectedFile("invalid.txt", MMS_E_UNSUPPORTED) || !rejectedFile("missing.x", MMS_E_NOT_FOUND) ||
            !rejectedFile("invalid.x", MMS_E_ARGUMENT)) {
            probe.removalTaskResult = probe.Fail("invalid import changed output or returned the wrong error");
            return;
        }
        probe.removalTaskResult = edit.importAccessory(edit.base.context, {path, uint64_t(bytes)}, &probe.imported);
    }, [](void* context) {
        auto& probe = *static_cast<Probe*>(context);
        probe.removalTaskPending = false;
        probe.removalTaskResult = MMS_E_CANCELLED;
    }, &p, &task);
    p.removalTaskPending = result == MMS_OK;
    return result;
}

MmsResult CheckDeleteStage(Probe& p, unsigned stage) {
    if (p.projectOpens < (stage == 7 ? 2u : 1u)) return MMS_E_NOT_READY;
    switch (stage) {
    case 1: {
        if (auto result = p.ReadScene(p.first, false)) return result;
        if (auto result = p.Capture(p.first.accessory, p.original.handle)) return result;
        if (auto result = p.api.describeAccessoryMotion(p.base.context, p.original.handle, &p.originalInfo)) return result;
        return p.originalInfo.keyCount >= 4 ? MMS_OK : p.Fail("fixture lacks positive and negative accessory keys");
    }
    case 2:
        return p.removedCount ? p.Fail("cancellation emitted a removal notification") : CheckRestored(p, false);
    case 3: return CheckAbsent(p, p.first.accessory, 1);
    case 4: return CheckRestored(p, true);
    case 5: return CheckAbsent(p, p.restored, 2);
    case 6:
    case 7: return CheckRestored(p, true);
    case 8: return CheckReplacement(p, false);
    case 9: return CheckAbsent(p, p.replacement, 2);
    case 10:
        if (auto status = CheckStale(p, p.replacement)) return status;
        return CheckRestored(p, true);
    case 11: return CheckAbsent(p, p.restored, 3);
    case 12: return CheckReplacement(p, true);
    case 13: return CheckAbsent(p, p.replacement, 4);
    case 14: return SchedulePluginRemoval(p, true);
    case 15:
        if (p.removalTaskPending) return MMS_E_NOT_READY;
        if (p.removalTaskResult != MMS_OK) {
            char error[95];
            std::snprintf(error, sizeof(error), "scheduled attachment edit failed: %d", p.removalTaskResult);
            return p.Fail(error);
        }
        return MMS_OK;
    case 16: return SchedulePluginRemoval(p, false);
    case 17: return SchedulePluginImport(p);
    case 18: {
        if (p.projectOpens < 3) return MMS_E_NOT_READY;
        SceneObjects live{};
        if (auto status = p.ReadScene(live, false)) return status;
        if (!Equal(live.accessory.id, p.replacement.id) || live.accessory.generation == p.replacement.generation)
            return p.Fail("imported accessory changed logical identity across PMM reopening");
        return MMS_OK;
    }
    default: return MMS_E_ARGUMENT;
    }
}
