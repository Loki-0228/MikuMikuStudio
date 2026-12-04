#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mms/scene.h>
#include <mms/evaluation.h>
#include <mms/ui.h>
#include <array>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

namespace {
constexpr wchar_t WindowClass[] = L"MMSAccessoryAttachmentEditProbe";
constexpr UINT Inspect = 0x8090;
constexpr uint32_t MaximumAccessories = 16;
constexpr uint32_t MaximumKeys = 65536;

// WM 0x8090, wParam=stage. Queue stages return acceptance; poll stage 10
// until it stops returning NOT_READY. lParam on stage 0 selects the child's
// dense accessory ordinal, so a runner can target an unselected second child.
// 0 discover/baseline; 1 direct+worker refusals; 2 queued invalid requests;
// 3/5/7 queued bone0/bone1/detach; 4/6/8 check bone0/bone1/detached;
// 9 queued current-pair no-op; 10 poll; 11/12/13/14 command bone0/bone1/
// detach/no-op; 15 getState refusal; 16 queued nested getState refusal;
// 17 save an unchanged-state checkpoint; 18 compare that checkpoint;
// 19 queued parent-model removal; 20 verify absent model/detached live child;
// 21 verify restored stable model ID/new generation and exact original keys.
template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
template<class T> bool Valid(const T& value) {
    return value.h.size == sizeof(T) && value.h.major == 1 && value.h.minor == 0;
}
MmsString Text(const char* value) { return {value, std::strlen(value)}; }
MmsString Text(const std::string& value) { return {value.data(), value.size()}; }
bool Same(MmsId a, MmsId b) { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) { return Same(a.id, b.id) && a.generation == b.generation; }
bool Empty(MmsId value) { return !value.lo && !value.hi; }
bool Same(const MmsSceneAttachmentV1& a, const MmsSceneAttachmentV1& b) {
    return Same(a.parentObject, b.parentObject) && Same(a.parentBone, b.parentBone) &&
        a.parentBoneIndex == b.parentBoneIndex && a.reserved == b.reserved;
}
template<class F> MmsResult Guard(F&& operation) noexcept {
    try { return operation(); }
    catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
}
template<class T> void Append(std::vector<unsigned char>& output, const T& value) {
    const auto* bytes = reinterpret_cast<const unsigned char*>(&value);
    output.insert(output.end(), bytes, bytes + sizeof(value));
}
template<class T> bool Span(const MmsSpan& span) {
    return span.stride == sizeof(T) && span.recordVersion == 1 && (!span.count || span.data);
}
template<class T> T Row(const MmsSpan& span, size_t index) {
    T value{};
    std::memcpy(&value, static_cast<const unsigned char*>(span.data) + index * span.stride, sizeof(value));
    return value;
}
struct SceneLease {
    const MmsSceneApiV1& api;
    MmsSnapshotV1 snapshot{};
    ~SceneLease() { if (snapshot.handle) api.release(api.context, snapshot.handle); }
};
struct MotionLease {
    const MmsEvaluationApiV1& api;
    MmsHandle handle = 0;
    ~MotionLease() { if (handle) api.release(api.context, handle); }
};
struct Evidence {
    uint64_t sceneRevision = 0, structureRevision = 0, poseRevision = 0, listRevision = 0;
    std::vector<unsigned char> scene;
    std::vector<MmsSceneAttachmentV1> relations;
    std::vector<MmsAccessoryMotionKeyV1> keys;
};
bool SameKeys(const Evidence& a, const Evidence& b) {
    return a.keys.size() == b.keys.size() && (a.keys.empty() ||
        std::memcmp(a.keys.data(), b.keys.data(), a.keys.size() * sizeof(a.keys[0])) == 0);
}
bool SameRelations(const Evidence& a, const Evidence& b) {
    if (a.relations.size() != b.relations.size()) return false;
    for (size_t i = 0; i < a.relations.size(); ++i)
        if (!Same(a.relations[i], b.relations[i])) return false;
    return true;
}
bool Unchanged(const Evidence& a, const Evidence& b) {
    // Revision counters are logged, not used as a substitute for content.
    // Another read-only query shape can advance the host's capture revision.
    return a.scene == b.scene && SameRelations(a, b) && SameKeys(a, b);
}
enum class Action { InvalidRequests, Bone0, Bone1, Detach, NoOp, NestedState, RemoveParent };
struct Probe {
    MmsHostV1 host{};
    MmsSceneApiV1 scene{};
    MmsSceneEditApiV1 edit{};
    MmsEvaluationApiV1 evaluation{};
    MmsUiApiV1 ui{};
    std::string pluginId, commandId;
    MmsHandle command = 0, task = 0;
    HWND window = nullptr;
    HMODULE module = nullptr;
    DWORD thread = 0;
    bool registered = false, started = false, stopping = false, active = false, pending = false, messageActive = false;
    bool discovered = false, checkpointReady = false, stateWrite = false;
    bool removalReady = false, removalObserved = false;
    uint32_t childOrdinal = 0, stage = 0;
    Action action = Action::NoOp;
    MmsResult result = MMS_E_NOT_READY, lastSetter = MMS_E_NOT_READY, stateSetter = MMS_E_NOT_READY;
    unsigned stateCalls = 0;
    MmsObjectRef model{}, child{};
    MmsObjectRef removalModel{}, removalChild{};
    std::array<MmsId, 2> bones{};
    std::array<MmsId, 2> removalBones{};
    std::vector<MmsObjectRef> accessories;
    std::vector<MmsObjectRef> removalAccessories;
    MmsAccessoryAttachmentEditV1 stateRequest{};
    Evidence baseline, checkpoint, beforeRemoval;

    MmsResult Fail(const char* detail) const {
        host.log(host.context, 1, Text(detail));
        return MMS_E_FAILED;
    }
    MmsResult CaptureFailure(const char* phase, MmsResult result) const {
        char line[256]{};
        std::snprintf(line, sizeof(line),
            "accessory-attachment-edit-capture stage=%u phase=%s result=%d sceneStage=%u",
            stage, phase, int(result), unsigned(MMS_STAGE_BIND));
        host.log(host.context, 1, Text(line));
        return result;
    }
    void Log(const char* label, MmsResult setter, MmsResult check, const Evidence* evidence = nullptr) const {
        const MmsSceneAttachmentV1* relation = evidence && childOrdinal < evidence->relations.size()
            ? &evidence->relations[childOrdinal] : nullptr;
        char line[768]{};
        std::snprintf(line, sizeof(line),
            "accessory-attachment-edit stage=%u label=%s setter=%d check=%d pending=%u readback=%u "
            "child=%llx:%llx/%llu parent=%llx:%llx/%llu bone=%llx:%llx index=%u keys=%llu "
            "sceneRevision=%llu structureRevision=%llu poseRevision=%llu",
            stage, label, int(setter), int(check), unsigned(pending), unsigned(relation != nullptr),
            static_cast<unsigned long long>(child.id.lo), static_cast<unsigned long long>(child.id.hi),
            static_cast<unsigned long long>(child.generation),
            static_cast<unsigned long long>(relation ? relation->parentObject.id.lo : 0),
            static_cast<unsigned long long>(relation ? relation->parentObject.id.hi : 0),
            static_cast<unsigned long long>(relation ? relation->parentObject.generation : 0),
            static_cast<unsigned long long>(relation ? relation->parentBone.lo : 0),
            static_cast<unsigned long long>(relation ? relation->parentBone.hi : 0),
            relation ? relation->parentBoneIndex : UINT32_MAX,
            static_cast<unsigned long long>(evidence ? evidence->keys.size() : 0),
            static_cast<unsigned long long>(evidence ? evidence->sceneRevision : 0),
            static_cast<unsigned long long>(evidence ? evidence->structureRevision : 0),
            static_cast<unsigned long long>(evidence ? evidence->poseRevision : 0));
        host.log(host.context, 1, Text(line));
    }
};

MmsResult ReadLive(Probe& p, uint64_t& revision) {
    MmsSceneObjectListV1 list{Header<MmsSceneObjectListV1>()};
    if (const auto r = p.scene.describeLiveObjects(p.scene.context, &list)) return r;
    if (!Valid(list) || !list.revision || list.models != 1 || !list.accessories ||
        list.accessories > MaximumAccessories || p.childOrdinal >= list.accessories)
        return p.Fail("attachment edit fixture requires one model and a selected dense accessory ordinal");
    MmsSceneLiveObjectV1 model{};
    std::vector<MmsSceneLiveObjectV1> accessories(list.accessories);
    if (const auto r = p.scene.readLiveObjects(p.scene.context, list.revision, MMS_OBJECT_MODEL, 0, 1, &model)) return r;
    if (const auto r = p.scene.readLiveObjects(p.scene.context, list.revision, MMS_OBJECT_ACCESSORY,
            0, list.accessories, accessories.data())) return r;
    if (!Valid(model) || model.kind != MMS_OBJECT_MODEL || model.boneCount != 2 ||
        Empty(model.object.id) || !model.object.generation)
        return p.Fail("attachment edit model must expose two bones and a current native reference");
    p.accessories.clear();
    for (const auto& entry : accessories) {
        if (!Valid(entry) || entry.kind != MMS_OBJECT_ACCESSORY || entry.boneCount ||
            Empty(entry.object.id) || !entry.object.generation)
            return p.Fail("invalid live accessory record");
        p.accessories.push_back(entry.object);
    }
    if (p.discovered && (!Same(p.model, model.object) ||
        !Same(p.child, p.accessories[p.childOrdinal])))
        return p.Fail("fixture identity changed; run stage zero after project replacement");
    p.model = model.object;
    p.child = p.accessories[p.childOrdinal];
    revision = list.revision;
    return MMS_OK;
}

MmsResult Capture(Probe& p, Evidence& output) {
    Evidence next;
    if (const auto r = ReadLive(p, next.listRevision)) return p.CaptureFailure("live-objects", r);
    SceneLease lease{p.scene};
    // The public scene provider currently publishes binding-space snapshots.
    // These matrices prove binding content, not an evaluated live-pose capture.
    const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND,
        MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_BONES};
    if (const auto r = p.scene.acquire(p.scene.context, &query, &lease.snapshot)) return p.CaptureFailure("scene-acquire-bind", r);
    if (!Valid(lease.snapshot) || !lease.snapshot.handle) return p.Fail("invalid scene evidence snapshot");
    next.sceneRevision = lease.snapshot.sceneRevision;
    next.structureRevision = lease.snapshot.structureRevision;
    next.poseRevision = lease.snapshot.poseRevision;
    MmsSpan objects{};
    if (const auto r = p.scene.objects(p.scene.context, lease.snapshot.handle, &objects)) return p.CaptureFailure("scene-objects", r);
    if (!Span<MmsObjectV1>(objects) || objects.count != 1 + p.accessories.size())
        return p.Fail("snapshot object enumeration differs from live enumeration");
    for (size_t i = 0; i < objects.count; ++i) {
        const auto object = Row<MmsObjectV1>(objects, i);
        if (!Valid(object)) return p.Fail("invalid snapshot object header");
        Append(next.scene, object.object); Append(next.scene, object.kind);
        Append(next.scene, object.visible); Append(next.scene, object.world);
    }
    MmsSpan bones{};
    if (const auto r = p.scene.readChannel(p.scene.context, lease.snapshot.handle, p.model, MMS_CHANNEL_BONES, &bones))
        return p.CaptureFailure("scene-bones", r);
    if (!Span<MmsBoneV1>(bones) || bones.count != 2) return p.Fail("snapshot does not expose exactly two fixture bones");
    for (size_t i = 0; i < 2; ++i) {
        const auto bone = Row<MmsBoneV1>(bones, i);
        if (!Valid(bone) || Empty(bone.id)) return p.Fail("invalid stable bone identity");
        p.bones[i] = bone.id;
        Append(next.scene, bone.id); Append(next.scene, bone.sourceId); Append(next.scene, bone.parentId);
        Append(next.scene, bone.local); Append(next.scene, bone.world);
        Append(next.scene, bone.bindWorld); Append(next.scene, bone.inverseBindWorld);
        Append(next.scene, bone.flags); Append(next.scene, bone.reserved);
    }
    if (Same(p.bones[0], p.bones[1])) return p.Fail("fixture bones share an identity");
    for (const auto accessory : p.accessories) {
        MmsSceneAttachmentV1 relation{Header<MmsSceneAttachmentV1>()};
        if (const auto r = p.scene.readAccessoryAttachment(p.scene.context, accessory, &relation))
            return p.CaptureFailure("read-attachment", r);
        if (!Valid(relation) || relation.reserved) return p.Fail("invalid attachment readback");
        next.relations.push_back(relation);
    }
    MotionLease motion{p.evaluation};
    const MmsEvaluationSourceQueryV1 source{Header<MmsEvaluationSourceQueryV1>(), p.child, 16u * 1024u * 1024u, 0, 0};
    if (const auto r = p.evaluation.createAccessoryMotionSource(p.evaluation.context, &source, &motion.handle))
        return p.CaptureFailure("create-accessory-motion-source", r);
    MmsAccessoryMotionSourceInfoV1 info{};
    if (const auto r = p.evaluation.describeAccessoryMotion(p.evaluation.context, motion.handle, &info))
        return p.CaptureFailure("describe-accessory-motion", r);
    if (!Valid(info) || !Same(info.object, p.child) || info.keyCount > MaximumKeys)
        return p.Fail("invalid or oversized accessory key evidence");
    next.keys.resize(info.keyCount);
    if (info.keyCount) {
        if (const auto r = p.evaluation.readAccessoryMotionKeys(p.evaluation.context, motion.handle,
                0, info.keyCount, next.keys.data())) return p.CaptureFailure("read-accessory-motion-keys", r);
        for (const auto& key : next.keys)
            if (!Valid(key) || !Valid(key.pose)) return p.Fail("invalid captured accessory key");
    }
    output = std::move(next);
    return MMS_OK;
}

MmsAccessoryAttachmentEditV1 Request(const Probe& p, Action action, const Evidence& evidence) {
    MmsAccessoryAttachmentEditV1 request{Header<MmsAccessoryAttachmentEditV1>(), p.child};
    if (action == Action::Bone0 || action == Action::Bone1) {
        request.parentObject = p.model;
        request.parentBone = p.bones[action == Action::Bone1 ? 1 : 0];
    } else if (action == Action::NoOp) {
        request.parentObject = evidence.relations[p.childOrdinal].parentObject;
        request.parentBone = evidence.relations[p.childOrdinal].parentBone;
    }
    return request;
}
bool Expected(const Probe& p, const Evidence& evidence, int bone) {
    const auto& relation = evidence.relations[p.childOrdinal];
    if (bone < 0) return Empty(relation.parentObject.id) && !relation.parentObject.generation &&
        Empty(relation.parentBone) && relation.parentBoneIndex == UINT32_MAX;
    return Same(relation.parentObject, p.model) && Same(relation.parentBone, p.bones[size_t(bone)]) &&
        relation.parentBoneIndex == uint32_t(bone);
}
bool KeysAtRestoredIdentity(const Probe& p, const Evidence& expected, const Evidence& actual) {
    if (!p.removalReady || Same(p.model, p.removalModel)) return SameKeys(expected, actual);
    if (!Same(p.model.id, p.removalModel.id) || !p.model.generation ||
        expected.keys.size() != actual.keys.size()) return false;
    for (size_t i = 0; i < expected.keys.size(); ++i) {
        auto key = expected.keys[i];
        // Public motion sources resolve authored parent references to the
        // current live generation. Change only an exact original parent ref in
        // this expected copy, after separately validating the restored object.
        // Every other byte, including IDs, key flags and local pose, stays exact.
        if (Same(key.pose.parentModel, p.removalModel)) key.pose.parentModel = p.model;
        if (std::memcmp(&key, &actual.keys[i], sizeof(key)) != 0) return false;
    }
    return true;
}
MmsResult CheckPair(Probe& p, int bone) {
    Evidence current;
    if (const auto r = Capture(p, current)) return r;
    const auto r = Expected(p, current, bone) && KeysAtRestoredIdentity(p, p.baseline, current) ? MMS_OK :
        p.Fail("attachment pair or registered key evidence differs from expectation");
    p.Log("check-pair", p.lastSetter, r, &current);
    return r;
}
MmsResult Rejected(Probe& p, const char* label, const MmsAccessoryAttachmentEditV1* request,
                   MmsResult expected, bool worker = false) {
    Evidence before, after;
    if (const auto r = Capture(p, before)) return r;
    MmsResult actual = MMS_E_NOT_READY;
    if (worker) {
        std::thread background([&] { actual = p.edit.setAccessoryAttachment(p.edit.context, request); });
        background.join();
    } else actual = p.edit.setAccessoryAttachment(p.edit.context, request);
    p.lastSetter = actual;
    if (const auto r = Capture(p, after)) { p.Log(label, actual, r); return r; }
    const bool refused = actual == expected;
    const auto result = refused && Unchanged(before, after) ? MMS_OK :
        p.Fail("setter refusal changed native relation, binding snapshot content or registered keys");
    p.Log(label, actual, result, &after);
    return result;
}
MmsResult Change(Probe& p, Action action) {
    Evidence before, after;
    if (const auto r = Capture(p, before)) return r;
    const auto request = Request(p, action, before);
    const auto setter = p.edit.setAccessoryAttachment(p.edit.context, &request);
    p.lastSetter = setter;
    if (const auto r = Capture(p, after)) { p.Log("set-pair", setter, r); return r; }
    bool correct = setter == MMS_OK && SameKeys(before, after) && SameKeys(p.baseline, after);
    if (action == Action::NoOp) correct = correct && Unchanged(before, after);
    else correct = correct && Expected(p, after, action == Action::Bone0 ? 0 : action == Action::Bone1 ? 1 : -1);
    for (size_t i = 0; correct && i < before.relations.size(); ++i)
        if (i != p.childOrdinal) correct = Same(before.relations[i], after.relations[i]);
    const auto result = correct ? MMS_OK : p.Fail("complete pair setter failed or changed keys/another child's relation");
    p.Log(action == Action::NoOp ? "no-op" : action == Action::Detach ? "detach" :
        action == Action::Bone0 ? "bone0" : "bone1", setter, result, &after);
    return result;
}
MmsResult RemoveParent(Probe& p) {
    if (p.removalReady) return MMS_E_BUSY; // Never replace the pre-removal evidence.
    Evidence before;
    if (const auto r = Capture(p, before)) return r;
    if (!Expected(p, before, 1) || before.keys.size() != 5 || !SameKeys(p.baseline, before))
        return p.Fail("parent removal requires bone one and the unchanged five-key fixture baseline");
    p.removalModel = p.model; p.removalChild = p.child; p.removalBones = p.bones;
    p.removalAccessories = p.accessories;
    p.beforeRemoval = std::move(before);
    p.Log("model-removal-baseline", MMS_E_NOT_READY, MMS_OK, &p.beforeRemoval);
    const auto actual = p.edit.removeModel(p.edit.context, p.model);
    p.lastSetter = actual;
    p.removalReady = actual == MMS_OK;
    p.removalObserved = false;
    p.Log("remove-model", actual, actual);
    return actual;
}
MmsResult RemovalLive(Probe& p, uint32_t models, MmsSceneLiveObjectV1* model,
                      std::vector<MmsSceneLiveObjectV1>& accessories, uint64_t& revision) {
    MmsSceneObjectListV1 list{Header<MmsSceneObjectListV1>()};
    if (const auto r = p.scene.describeLiveObjects(p.scene.context, &list))
        return p.CaptureFailure("removal-live-list", r);
    if (!Valid(list) || !list.revision || list.models != models ||
        list.accessories != p.removalAccessories.size())
        return p.Fail("parent removal/restore changed the expected live model or accessory counts");
    if (models) {
        if (const auto r = p.scene.readLiveObjects(p.scene.context, list.revision, MMS_OBJECT_MODEL, 0, 1, model))
            return p.CaptureFailure("restored-live-model", r);
        if (!Valid(*model) || model->kind != MMS_OBJECT_MODEL || model->boneCount != 2)
            return p.Fail("restored live model metadata differs from the two-bone fixture");
    }
    accessories.resize(list.accessories);
    if (const auto r = p.scene.readLiveObjects(p.scene.context, list.revision, MMS_OBJECT_ACCESSORY,
            0, list.accessories, accessories.data())) return p.CaptureFailure("removal-live-accessories", r);
    for (size_t i = 0; i < accessories.size(); ++i)
        if (!Valid(accessories[i]) || accessories[i].kind != MMS_OBJECT_ACCESSORY ||
            accessories[i].boneCount || !Same(accessories[i].object, p.removalAccessories[i]))
            return p.Fail("parent removal/restore replaced an existing accessory ID or generation");
    revision = list.revision;
    return MMS_OK;
}
MmsResult CheckRemoved(Probe& p) {
    if (!p.removalReady) return MMS_E_NOT_READY;
    std::vector<MmsSceneLiveObjectV1> accessories;
    Evidence current;
    if (const auto r = RemovalLive(p, 0, nullptr, accessories, current.listRevision)) return r;
    // A removed parent can legitimately detach registered parent keys. This
    // stage uses only live enumeration and attachment reads; restoration must
    // later recover the original exact key evidence instead of rebasing it.
    for (const auto& accessory : accessories) {
        MmsSceneAttachmentV1 relation{Header<MmsSceneAttachmentV1>()};
        if (const auto r = p.scene.readAccessoryAttachment(p.scene.context, accessory.object, &relation))
            return p.CaptureFailure("removed-child-attachment", r);
        if (!Valid(relation) || relation.reserved) return p.Fail("invalid removed-parent attachment record");
        current.relations.push_back(relation);
    }
    const auto result = Same(p.child, p.removalChild) && Expected(p, current, -1) ? MMS_OK :
        p.Fail("removed parent is still present or the retained child is not detached");
    p.removalObserved = result == MMS_OK;
    p.Log("model-removed", p.lastSetter, result, &current);
    return result;
}
MmsResult CheckRestored(Probe& p) {
    if (!p.removalReady || !p.removalObserved) return MMS_E_NOT_READY;
    MmsSceneLiveObjectV1 model{};
    std::vector<MmsSceneLiveObjectV1> accessories;
    uint64_t revision = 0;
    if (const auto r = RemovalLive(p, 1, &model, accessories, revision)) return r;
    if (!Same(model.object.id, p.removalModel.id) || !model.object.generation ||
        model.object.generation == p.model.generation || model.object.generation == p.removalModel.generation ||
        !Same(p.child, p.removalChild))
        return p.Fail("restored parent must retain its stable ID with a new generation and the exact original child reference");
    // This accepts only the already-validated new model generation. It never
    // replaces the original keys, bone IDs, child references or baseline.
    p.model = model.object;
    Evidence current;
    if (const auto r = Capture(p, current)) return r;
    const auto result = Same(p.bones[0], p.removalBones[0]) && Same(p.bones[1], p.removalBones[1]) &&
        Expected(p, current, 1) && current.keys.size() == 5 && KeysAtRestoredIdentity(p, p.beforeRemoval, current) &&
        KeysAtRestoredIdentity(p, p.baseline, current) ? MMS_OK :
        p.Fail("restored parent lost stable bones, bone-one attachment or original five-key payload at the validated live identity");
    if (result != MMS_OK) {
        char detail[768]{};
        std::snprintf(detail, sizeof(detail),
            "accessory-attachment-edit-restore bones0=%u bones1=%u pair=%u keysBeforeExact=%u keysBaselineExact=%u",
            unsigned(Same(p.bones[0], p.removalBones[0])), unsigned(Same(p.bones[1], p.removalBones[1])),
            unsigned(Expected(p, current, 1)), unsigned(SameKeys(p.beforeRemoval, current)),
            unsigned(SameKeys(p.baseline, current)));
        p.host.log(p.host.context, 1, Text(detail));
        for (size_t i = 0; i < p.beforeRemoval.keys.size() && i < current.keys.size(); ++i) {
            const auto& before = p.beforeRemoval.keys[i]; const auto& after = current.keys[i];
            if (std::memcmp(&before, &after, sizeof(before)) == 0) continue;
            auto generationOnly = before;
            generationOnly.pose.parentModel.generation = after.pose.parentModel.generation;
            std::snprintf(detail, sizeof(detail),
                "accessory-attachment-edit-key-diff row=%llu frameBefore=%d frameAfter=%d "
                "onlyParentGeneration=%u beforeParent=%llx:%llx/%llu afterParent=%llx:%llx/%llu",
                static_cast<unsigned long long>(i), before.frame, after.frame,
                unsigned(std::memcmp(&generationOnly, &after, sizeof(after)) == 0),
                static_cast<unsigned long long>(before.pose.parentModel.id.lo),
                static_cast<unsigned long long>(before.pose.parentModel.id.hi),
                static_cast<unsigned long long>(before.pose.parentModel.generation),
                static_cast<unsigned long long>(after.pose.parentModel.id.lo),
                static_cast<unsigned long long>(after.pose.parentModel.id.hi),
                static_cast<unsigned long long>(after.pose.parentModel.generation));
            p.host.log(p.host.context, 1, Text(detail));
        }
    }
    if (result == MMS_OK) {
        char identity[256]{};
        std::snprintf(identity, sizeof(identity),
            "accessory-attachment-edit-restored-keys exactPayloads=1 originalGeneration=%llu currentGeneration=%llu "
            "onlyExpectedParentReferenceRefreshed=1 baselineRebuilt=0",
            static_cast<unsigned long long>(p.removalModel.generation),
            static_cast<unsigned long long>(p.model.generation));
        p.host.log(p.host.context, 1, Text(identity));
    }
    p.removalObserved = result != MMS_OK;
    p.Log("model-restored", p.lastSetter, result, &current);
    return result;
}
MmsResult InvalidRequests(Probe& p) {
    // A valid no-op first proves this scheduled callback really has write
    // authorization; otherwise BUSY for every invalid request would be a false pass.
    if (const auto r = Change(p, Action::NoOp)) return r;
    Evidence current;
    if (const auto r = Capture(p, current)) return r;
    const auto valid = Request(p, Action::Bone0, current);
    if (const auto r = Rejected(p, "null-request", nullptr, MMS_E_ARGUMENT)) return r;
    auto request = valid; --request.h.size;
    if (const auto r = Rejected(p, "short-header", &request, MMS_E_ARGUMENT)) return r;
    request = valid; request.h.major = 2;
    if (const auto r = Rejected(p, "wrong-major", &request, MMS_E_ARGUMENT)) return r;
    request = valid; request.h.minor = 1;
    if (const auto r = Rejected(p, "nonzero-minor", &request, MMS_E_ARGUMENT)) return r;
    request = valid; request.parentBone = {};
    if (const auto r = Rejected(p, "parent-without-bone", &request, MMS_E_ARGUMENT)) return r;
    request = valid; request.parentObject = {};
    if (const auto r = Rejected(p, "bone-without-parent", &request, MMS_E_ARGUMENT)) return r;
    request = valid; request.parentObject.id = {};
    if (const auto r = Rejected(p, "generation-without-parent-id", &request, MMS_E_ARGUMENT)) return r;
    request = valid; request.child = p.model;
    if (const auto r = Rejected(p, "model-as-child", &request, MMS_E_UNSUPPORTED)) return r;
    request = valid; request.parentObject = p.child;
    if (const auto r = Rejected(p, "accessory-as-parent", &request, MMS_E_UNSUPPORTED)) return r;
    request = valid; request.parentBone = {UINT64_MAX, UINT64_MAX};
    while (Same(request.parentBone, p.bones[0]) || Same(request.parentBone, p.bones[1])) --request.parentBone.lo;
    if (const auto r = Rejected(p, "nonmember-bone", &request, MMS_E_NOT_FOUND)) return r;
    MmsId unknown{UINT64_MAX, UINT64_MAX};
    for (;;) {
        bool exists = Same(unknown, p.model.id);
        for (const auto object : p.accessories) exists = exists || Same(unknown, object.id);
        if (!exists) break;
        --unknown.lo;
    }
    request = valid; request.child.id = unknown;
    if (const auto r = Rejected(p, "unknown-child-id", &request, MMS_E_STALE)) return r;
    request = valid; request.parentObject.id = unknown;
    if (const auto r = Rejected(p, "unknown-parent-id", &request, MMS_E_STALE)) return r;
    if (p.child.generation == UINT64_MAX || p.model.generation == UINT64_MAX)
        return p.Fail("fixture cannot construct a generation+1 rejection");
    request = valid; ++request.child.generation;
    if (const auto r = Rejected(p, "stale-child-generation", &request, MMS_E_STALE)) return r;
    request = valid; ++request.parentObject.generation;
    return Rejected(p, "stale-parent-generation", &request, MMS_E_STALE);
}

MmsResult MMS_CALL CommandState(void* context, MmsObjectRef, MmsCommandStateV1* out) noexcept {
    if (!context || !out) return MMS_E_ARGUMENT;
    auto& p = *static_cast<Probe*>(context);
    if (p.stateWrite) {
        ++p.stateCalls;
        p.stateSetter = p.edit.setAccessoryAttachment(p.edit.context, &p.stateRequest);
        p.lastSetter = p.stateSetter;
    }
    *out = {Header<MmsCommandStateV1>(), 1, 0, 1, 0, {}};
    return MMS_OK;
}
MmsResult WrongStateCallback(Probe& p) {
    Evidence before, after;
    if (const auto r = Capture(p, before)) return r;
    p.stateRequest = Request(p, Action::NoOp, before);
    const auto calls = p.stateCalls;
    p.stateSetter = MMS_E_NOT_READY;
    p.stateWrite = true;
    struct Clear { bool& flag; ~Clear() { flag = false; } } clear{p.stateWrite};
    MmsCommandStateV1 state{Header<MmsCommandStateV1>()};
    MmsHandle lease = 0;
    const auto status = p.ui.getCommandState(p.ui.context, Text(p.commandId), {}, &state, &lease);
    p.stateWrite = false;
    if (lease) p.ui.releaseValue(p.ui.context, lease);
    if (const auto r = Capture(p, after)) return r;
    const auto result = status == MMS_OK && p.stateCalls == calls + 1 && p.stateSetter == MMS_E_BUSY &&
        Unchanged(before, after) ? MMS_OK : p.Fail("getState callback inherited unauthorized scene-edit access");
    p.Log("get-state-callback", p.stateSetter, result, &after);
    return result;
}
MmsResult Execute(Probe& p, Action action) {
    if (action == Action::InvalidRequests) return InvalidRequests(p);
    if (action == Action::NestedState) return WrongStateCallback(p);
    if (action == Action::RemoveParent) return RemoveParent(p);
    return Change(p, action);
}
void MMS_CALL Run(void* context) noexcept {
    auto& p = *static_cast<Probe*>(context);
    p.active = true;
    p.result = Guard([&] { return p.stopping ? MMS_E_CANCELLED : Execute(p, p.action); });
    p.active = false;
    p.pending = false;
    p.task = 0;
    p.Log("task-complete", p.lastSetter, p.result);
}
void MMS_CALL Cancel(void* context) noexcept {
    auto& p = *static_cast<Probe*>(context);
    p.result = MMS_E_CANCELLED; p.pending = false; p.task = 0;
}
MmsResult Queue(Probe& p, Action action) {
    if (p.pending || p.active) return MMS_E_BUSY;
    p.action = action; p.result = MMS_E_NOT_READY; p.pending = true;
    const auto result = p.host.enqueueUi(p.host.context, Run, Cancel, &p, &p.task);
    if (result) { p.pending = false; p.task = 0; p.result = result; }
    p.Log("enqueue", p.lastSetter, result);
    return result;
}
MmsResult MMS_CALL Invoke(void* context, MmsObjectRef, MmsSpan, MmsHandle) noexcept {
    if (!context) return MMS_E_ARGUMENT;
    auto& p = *static_cast<Probe*>(context);
    if (p.active || p.pending || p.stopping) return MMS_E_BUSY;
    p.active = true;
    p.result = Guard([&] { return Execute(p, p.action); });
    p.active = false;
    return p.result;
}
MmsResult InvokeAction(Probe& p, Action action) {
    if (p.pending || p.active) return MMS_E_BUSY;
    p.action = action;
    return p.ui.invoke(p.ui.context, Text(p.commandId), {}, {});
}
MmsResult Stage(Probe& p, uint32_t stage, LPARAM argument) {
    if (GetCurrentThreadId() != p.thread) return MMS_E_THREAD;
    if (!p.started || p.stopping) return MMS_E_NOT_READY;
    if (stage == 10) return p.pending ? MMS_E_NOT_READY : p.result;
    if (p.pending || p.active) return MMS_E_BUSY;
    p.stage = stage;
    if (stage == 0) {
        if (argument < 0 || uint64_t(argument) >= MaximumAccessories) return MMS_E_ARGUMENT;
        p.childOrdinal = uint32_t(argument); p.discovered = false; p.checkpointReady = false;
        p.removalReady = false; p.removalObserved = false;
        if (const auto r = Capture(p, p.baseline)) return r;
        p.discovered = true; p.result = MMS_OK;
        p.Log("discover", MMS_E_NOT_READY, MMS_OK, &p.baseline);
        return MMS_OK;
    }
    if (!p.discovered) return MMS_E_NOT_READY;
    switch (stage) {
    case 1: {
        Evidence current;
        if (const auto r = Capture(p, current)) return r;
        const auto request = Request(p, Action::NoOp, current);
        if (const auto r = Rejected(p, "direct-outside-callback", &request, MMS_E_BUSY)) return r;
        return Rejected(p, "worker-thread", &request, MMS_E_THREAD, true);
    }
    case 2: return Queue(p, Action::InvalidRequests);
    case 3: return Queue(p, Action::Bone0);
    case 4: return CheckPair(p, 0);
    case 5: return Queue(p, Action::Bone1);
    case 6: return CheckPair(p, 1);
    case 7: return Queue(p, Action::Detach);
    case 8: return CheckPair(p, -1);
    case 9: return Queue(p, Action::NoOp);
    case 11: return InvokeAction(p, Action::Bone0);
    case 12: return InvokeAction(p, Action::Bone1);
    case 13: return InvokeAction(p, Action::Detach);
    case 14: return InvokeAction(p, Action::NoOp);
    case 15: return WrongStateCallback(p);
    case 16: return Queue(p, Action::NestedState);
    case 17:
        if (const auto r = Capture(p, p.checkpoint)) return r;
        p.checkpointReady = true;
        p.Log("checkpoint", p.lastSetter, MMS_OK, &p.checkpoint);
        return MMS_OK;
    case 18: {
        if (!p.checkpointReady) return MMS_E_NOT_READY;
        Evidence current;
        if (const auto r = Capture(p, current)) return r;
        const auto result = Unchanged(p.checkpoint, current) ? MMS_OK : p.Fail("unchanged-state checkpoint differs");
        p.Log("checkpoint-compare", p.lastSetter, result, &current);
        return result;
    }
    case 19: return Queue(p, Action::RemoveParent);
    case 20: return CheckRemoved(p);
    case 21: return CheckRestored(p);
    default: return MMS_E_ARGUMENT;
    }
}
LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM stage, LPARAM argument) {
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<CREATESTRUCTW*>(argument);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    if (message != Inspect) return DefWindowProcW(window, message, stage, argument);
    auto* p = reinterpret_cast<Probe*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!p || stage > UINT32_MAX) return MMS_E_ARGUMENT;
    if (p->messageActive) return MMS_E_BUSY;
    p->messageActive = true;
    struct Clear { bool& flag; ~Clear() { flag = false; } } clear{p->messageActive};
    return Guard([&] { return Stage(*p, uint32_t(stage), argument); });
}
MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) noexcept {
    if (!out) return MMS_E_ARGUMENT;
    *out = nullptr;
    if (!host || !info || !Valid(*host) || !Valid(*info) || !host->queryService || !host->log ||
        !host->enqueueUi || !host->cancelUi || !info->pluginId.data || !info->pluginId.bytes || info->pluginId.bytes > 4096)
        return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        auto* p = new Probe;
        try {
            p->host = *host; p->thread = GetCurrentThreadId();
            p->pluginId.assign(info->pluginId.data, size_t(info->pluginId.bytes));
            p->commandId = p->pluginId + ".set-accessory-attachment";
        } catch (...) { delete p; throw; }
        *out = p; return MMS_OK;
    });
}
MmsResult MMS_CALL Start(void* context) noexcept {
    if (!context) return MMS_E_ARGUMENT;
    auto& p = *static_cast<Probe*>(context);
    if (GetCurrentThreadId() != p.thread) return MMS_E_THREAD;
    return Guard([&]() -> MmsResult {
        const auto query = [&](const char* name, uint32_t bytes, void* output) {
            return p.host.queryService(p.host.context, Text(name), 1, 0, bytes, output);
        };
        if (const auto r = query("mms.scene", sizeof(p.scene), &p.scene)) return r;
        if (const auto r = query(MMS_SCENE_EDIT_SERVICE, sizeof(p.edit), &p.edit)) return r;
        if (const auto r = query("mms.scene.evaluate", sizeof(p.evaluation), &p.evaluation)) return r;
        if (const auto r = query("mms.ui", sizeof(p.ui), &p.ui)) return r;
        const auto rejectedQuery = [&](const char* name, uint32_t minor, uint32_t bytes, MmsResult expected) {
            alignas(8) std::array<unsigned char, sizeof(MmsSceneApiV1) + 8> output{};
            output.fill(0xa5);
            const auto original = output;
            const auto result = p.host.queryService(p.host.context, Text(name), 1, minor, bytes, output.data());
            return result == expected && output == original;
        };
        if (!rejectedQuery("mms.scene", 0, 64, MMS_E_ARGUMENT) ||
            !rejectedQuery(MMS_SCENE_EDIT_SERVICE, 0, 48, MMS_E_ARGUMENT) ||
            !rejectedQuery(MMS_SCENE_EDIT_SERVICE, 0, 56, MMS_E_ARGUMENT) ||
            !rejectedQuery(MMS_SCENE_EDIT_SERVICE, 0, 64, MMS_E_ARGUMENT) ||
            !rejectedQuery("mms.scene", 1, sizeof(p.scene), MMS_E_VERSION) ||
            !rejectedQuery(MMS_SCENE_EDIT_SERVICE, 1, sizeof(p.edit), MMS_E_VERSION))
            return p.Fail("scene services accepted a historical table/version or changed a rejected output");
        if (!Valid(p.scene) || !Valid(p.edit) || !Valid(p.evaluation) || !Valid(p.ui) ||
            !p.scene.acquire || !p.scene.release || !p.scene.objects || !p.scene.readChannel ||
            !p.scene.describeLiveObjects || !p.scene.readLiveObjects || !p.scene.readAccessoryAttachment ||
            !p.edit.setAccessoryAttachment || !p.edit.removeModel || !p.evaluation.createAccessoryMotionSource ||
            !p.evaluation.describeAccessoryMotion || !p.evaluation.readAccessoryMotionKeys || !p.evaluation.release ||
            !p.ui.registerCommand || !p.ui.unregisterItem || !p.ui.invoke || !p.ui.getCommandState || !p.ui.releaseValue)
            return p.Fail("attachment edit probe requires complete unified 1.0 service tables");
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                reinterpret_cast<LPCWSTR>(&WindowProc), &p.module)) return MMS_E_FAILED;
        WNDCLASSW klass{};
        klass.hInstance = p.module; klass.lpfnWndProc = WindowProc; klass.lpszClassName = WindowClass;
        if (!RegisterClassW(&klass)) return MMS_E_FAILED;
        p.registered = true;
        p.window = CreateWindowExW(0, WindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, p.module, &p);
        if (!p.window) return MMS_E_FAILED;
        MmsCommandDescV1 command{};
        command.info.h = Header<MmsCommandDescV1>();
        command.info.id = Text(p.commandId); command.info.ownerPlugin = Text(p.pluginId);
        command.info.label = Text("Accessory attachment edit host probe");
        command.info.flags = MMS_COMMAND_INVOKE_ONLY;
        command.context = &p; command.getState = CommandState; command.invoke = Invoke;
        if (const auto r = p.ui.registerCommand(p.ui.context, &command, &p.command)) return r;
        p.started = true;
        return MMS_OK;
    });
}
void MMS_CALL Event(void* context, const MmsEventV1* event) noexcept {
    if (!context || !event) return;
    auto& p = *static_cast<Probe*>(context);
    if (event->kind == MMS_EVENT_PROJECT_OPENED || event->kind == MMS_EVENT_PROJECT_CLOSED ||
        event->kind == MMS_EVENT_SCENE_RESET) {
        // The ordinary project notification is queued and can arrive after
        // stage zero already captured the replacement scene. Keep discovery
        // guarded by ReadLive's exact ID+generation comparison, so a late event
        // cannot invalidate those newly captured references. A replacement
        // without a fresh stage zero still fails the reference comparison.
        p.checkpointReady = false;
        char line[160]{};
        std::snprintf(line, sizeof(line), "accessory-attachment-edit-lifecycle kind=%u exactReferenceGuard=1",
            unsigned(event->kind));
        p.host.log(p.host.context, 1, Text(line));
    }
}
MmsResult MMS_CALL Stop(void* context) noexcept {
    if (!context) return MMS_E_ARGUMENT;
    auto& p = *static_cast<Probe*>(context);
    if (GetCurrentThreadId() != p.thread) return MMS_E_THREAD;
    if (p.active || p.messageActive) return MMS_E_BUSY;
    p.stopping = true;
    if (p.pending) {
        const auto result = p.host.cancelUi(p.host.context, p.task);
        if (result != MMS_OK && p.pending) return result;
        if (p.pending) return MMS_E_BUSY;
    }
    if (p.command) {
        const auto result = p.ui.unregisterItem(p.ui.context, p.command);
        if (result != MMS_OK) return result;
        p.command = 0;
    }
    if (p.window) {
        if (!DestroyWindow(p.window)) return MMS_E_FAILED;
        p.window = nullptr;
    }
    if (p.registered) {
        if (!UnregisterClassW(WindowClass, p.module)) return MMS_E_FAILED;
        p.registered = false;
    }
    p.started = false;
    return MMS_OK;
}
void MMS_CALL Destroy(void* context) noexcept {
    if (!context) return;
    auto* p = static_cast<Probe*>(context);
    if (!p->active && !p->pending && Stop(p) == MMS_OK) delete p;
}
static_assert(sizeof(MmsSceneApiV1) == 104 && sizeof(MmsSceneEditApiV1) == 72 &&
    sizeof(MmsAccessoryAttachmentEditV1) == 72, "unified attachment edit service layouts");
}
extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
