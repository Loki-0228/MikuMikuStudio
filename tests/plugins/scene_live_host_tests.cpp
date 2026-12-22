#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/pmm_extension.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/scene_metadata_read.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "scene_store.hpp"
#include "scene_geometry.hpp"
#include "scene_history.hpp"
#include "mikumikustudio/texture_lookup.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <iterator>
#include <limits>
#include <memory>
#include <new>
#include <stdexcept>
#include <thread>
#include <vector>

namespace { thread_local int failAfter = -1; }
void* operator new(size_t bytes) {
    if (!failAfter) throw std::bad_alloc();
    if (failAfter > 0) --failAfter;
    if (auto* result = std::malloc(bytes ? bytes : 1)) return result;
    throw std::bad_alloc();
}
void* operator new[](size_t bytes) { return ::operator new(bytes); }
void operator delete(void* value) noexcept { std::free(value); }
void operator delete[](void* value) noexcept { std::free(value); }
void operator delete(void* value, size_t) noexcept { std::free(value); }
void operator delete[](void* value, size_t) noexcept { std::free(value); }

using namespace mikumikustudio;
using namespace mikumikustudio::plugins;

namespace {
void Check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
struct AllocationFault {
    int previous = failAfter;
    explicit AllocationFault(int count) { failAfter = count; }
    ~AllocationFault() { failAfter = previous; }
};
template<class T> T Sentinel() {
    T value;
    std::memset(&value, 0xa5, sizeof(value));
    value.h = Header<T>();
    return value;
}
template<class T> bool BytesEqual(const T& a, const T& b) {
    return std::memcmp(&a, &b, sizeof(T)) == 0;
}
bool SameRow(const MmsSceneLiveObjectV1& a, const MmsSceneLiveObjectV1& b) {
    return a.h.size == b.h.size && a.h.major == b.h.major && a.h.minor == b.h.minor &&
        Same(a.object, b.object) && a.kind == b.kind && a.boneCount == b.boneCount;
}

// These records are borrowed by the app only for this test. They have no
// windows, device objects, geometry storage, key pools or registered tracks.
struct Scene {
    std::unique_ptr<MMDApp> app = std::make_unique<MMDApp>();
    std::unique_ptr<mdl::ModelRecord> modelA = std::make_unique<mdl::ModelRecord>();
    std::unique_ptr<mdl::ModelRecord> modelB = std::make_unique<mdl::ModelRecord>();
    std::unique_ptr<mdl::ModelRecord> replacementModel = std::make_unique<mdl::ModelRecord>();
    std::array<mdl::BoneRecord, 1> bonesA{};
    std::array<mdl::BoneRecord, 3> bonesB{};
    std::array<mdl::BoneRecord, 4> changedBones{};
    mdl::AccessoryRecord accessoryA{}, accessoryB{}, replacementAccessory{};
    SceneClient client;
    std::shared_ptr<SceneStore> store;
    MmsSceneApiV1 api{};

    Scene() {
        ResetSceneIdentity();
        std::memset(&app->state, 0, sizeof(app->state));
        app->WindowLayoutReady() = 1;
        modelA->boneTable = bonesA.data(); modelA->boneCount = uint32_t(bonesA.size());
        modelB->boneTable = bonesB.data(); modelB->boneCount = uint32_t(bonesB.size());
        replacementModel->boneTable = bonesA.data(); replacementModel->boneCount = 1;
        // Nonempty geometry counts with absent storage must not prevent the
        // live metadata path from working or send it through snapshot capture.
        modelA->vertexCount = 7; modelA->indexCount = 9; modelA->materialCount = 2;
        accessoryA.parentModel = accessoryB.parentModel = replacementAccessory.parentModel = -1;
        app->ModelSlot(2) = reinterpret_cast<unsigned char*>(modelA.get());
        app->ModelSlot(7) = reinterpret_cast<unsigned char*>(modelB.get());
        app->AccessorySlot(1) = &accessoryA;
        app->AccessorySlot(9) = &accessoryB;
        store = CreateSceneStore(app.get());
        Check(store && store->Api(client, api) == MMS_OK, "create real scene host service");
        Check(api.describeLiveObjects && api.readLiveObjects && api.readAccessoryAttachment && api.readName && api.readSourcePath,
              "real scene host omitted live metadata functions");
    }
    ~Scene() {
        client.store.store(nullptr);
        store.reset();
        for (int slot = 0; slot < 255; ++slot) {
            app->ModelSlot(slot) = nullptr;
            app->AccessorySlot(slot) = nullptr;
        }
        ResetSceneIdentity();
        text_encoding::ForgetMaterialNames(*modelA);
        text_encoding::ForgetMaterialNames(*modelB);
        text_encoding::ForgetMaterialNames(*replacementModel);
    }
    MmsSceneObjectListV1 Describe() {
        MmsSceneObjectListV1 value{Header<MmsSceneObjectListV1>()};
        Check(api.describeLiveObjects(api.context, &value) == MMS_OK, "describe real host objects");
        return value;
    }
    std::array<MmsSceneLiveObjectV1, 2> Rows(uint64_t revision, uint32_t kind) {
        std::array<MmsSceneLiveObjectV1, 2> value{};
        Check(api.readLiveObjects(api.context, revision, kind, 0, uint32_t(value.size()), value.data()) == MMS_OK,
              "read real host object rows");
        return value;
    }
    MmsSceneAttachmentV1 Attachment(MmsObjectRef object) {
        MmsSceneAttachmentV1 value{Header<MmsSceneAttachmentV1>()};
        Check(api.readAccessoryAttachment(api.context, object, &value) == MMS_OK,
              "read real host live accessory parent");
        return value;
    }
    void RejectDescribe(MmsResult expected) {
        auto value = Sentinel<MmsSceneObjectListV1>(); const auto before = value;
        Check(api.describeLiveObjects(api.context, &value) == expected && BytesEqual(value, before),
              "failed description changed output or returned an unexpected result");
    }
    void RejectRead(uint64_t revision, uint32_t kind, uint32_t first, uint32_t count, MmsResult expected) {
        std::array<MmsSceneLiveObjectV1, 2> value;
        std::memset(value.data(), 0xa5, sizeof(value)); const auto before = value;
        Check(count <= value.size(), "test read output capacity");
        Check(api.readLiveObjects(api.context, revision, kind, first, count, value.data()) == expected &&
              BytesEqual(value, before), "failed row read changed output or returned an unexpected result");
    }
    void RejectAttachment(MmsObjectRef object, MmsResult expected) {
        auto value = Sentinel<MmsSceneAttachmentV1>(); const auto before = value;
        Check(api.readAccessoryAttachment(api.context, object, &value) == expected && BytesEqual(value, before),
              "failed attachment read changed output or returned an unexpected result");
    }
    void RejectName(const MmsSceneNameQueryV1& query, MmsResult expected) {
        auto value = Sentinel<MmsSceneNameInfoV1>(); const auto before = value;
        std::array<char, 4096> buffer; buffer.fill('@'); const auto original = buffer;
        Check(api.readName(api.context, &query, &value, buffer.data(), buffer.size()) == expected &&
              BytesEqual(value, before) && buffer == original,
              "failed name read changed output or returned an unexpected result");
    }
    void RejectPath(MmsObjectRef object, MmsResult expected) {
        auto value = Sentinel<MmsSceneSourcePathInfoV1>(); const auto before = value;
        std::array<char, 2048> buffer; buffer.fill('@'); const auto original = buffer;
        Check(api.readSourcePath(api.context, object, &value, buffer.data(), buffer.size()) == expected &&
              BytesEqual(value, before) && buffer == original,
              "failed source-path read changed output or returned an unexpected result");
    }
};

MmsSceneNameQueryV1 NameQuery(MmsObjectRef object, uint32_t kind, uint32_t index = 0,
                            uint32_t language = MMS_SCENE_NAME_PRIMARY, uint32_t form = MMS_SCENE_NAME_RAW) {
    return {Header<MmsSceneNameQueryV1>(), object, {}, kind, index, language, form};
}
struct NameResult { MmsSceneNameInfoV1 info; std::string text; };
NameResult ReadName(Scene& scene, const MmsSceneNameQueryV1& query) {
    MmsSceneNameInfoV1 info{Header<MmsSceneNameInfoV1>()};
    Check(scene.api.readName(scene.api.context, &query, &info, nullptr, 0) == MMS_OK,
          "describe real host UTF-8 name");
    std::vector<char> buffer(size_t(info.utf8Bytes) + 2, '@');
    auto copied = Sentinel<MmsSceneNameInfoV1>();
    Check(scene.api.readName(scene.api.context, &query, &copied, buffer.data(), info.utf8Bytes + 1) == MMS_OK &&
          Same(copied.element, info.element) && copied.utf8Bytes == info.utf8Bytes &&
          buffer[size_t(info.utf8Bytes)] == '\0' && buffer.back() == '@',
          "copy exact UTF-8 name with one NUL and no extra writes");
    return {copied, std::string(buffer.data(), size_t(info.utf8Bytes))};
}
std::string ReadSourcePath(Scene& scene, MmsObjectRef object) {
    MmsSceneSourcePathInfoV1 info{Header<MmsSceneSourcePathInfoV1>()};
    Check(scene.api.readSourcePath(scene.api.context, object, &info, nullptr, 0) == MMS_OK,
          "describe real host UTF-8 source path");
    std::vector<char> buffer(size_t(info.utf8Bytes) + 2, '@');
    auto copied = Sentinel<MmsSceneSourcePathInfoV1>();
    Check(scene.api.readSourcePath(scene.api.context, object, &copied, buffer.data(), info.utf8Bytes + 1) == MMS_OK &&
          copied.utf8Bytes == info.utf8Bytes && buffer[size_t(info.utf8Bytes)] == 0 && buffer.back() == '@',
          "source path copy changed extent, omitted NUL or wrote beyond capacity");
    return std::string(buffer.data(), size_t(info.utf8Bytes));
}

void DiscoveryAndValidation() {
    Scene scene;
    const auto knownAccessory = SceneObjectIdentity(&scene.accessoryA);
    scene.RejectRead(1, MMS_OBJECT_MODEL, 0, 1, MMS_E_NOT_READY);
    scene.RejectAttachment(knownAccessory, MMS_E_NOT_READY);
    const auto list = scene.Describe();
    Check(list.revision && list.models == 2 && list.accessories == 2, "dense live object counts");
    const auto models = scene.Rows(list.revision, MMS_OBJECT_MODEL);
    const auto accessories = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY);
    Check(Same(models[0].object, SceneObjectIdentity(scene.modelA.get())) &&
          Same(models[1].object, SceneObjectIdentity(scene.modelB.get())) &&
          models[0].boneCount == 1 && models[1].boneCount == 3 &&
          models[0].kind == MMS_OBJECT_MODEL && models[1].kind == MMS_OBJECT_MODEL,
          "dense model order, identities and bone counts");
    Check(Same(accessories[0].object, knownAccessory) &&
          Same(accessories[1].object, SceneObjectIdentity(&scene.accessoryB)) &&
          accessories[0].kind == MMS_OBJECT_ACCESSORY && accessories[1].kind == MMS_OBJECT_ACCESSORY &&
          !accessories[0].boneCount && !accessories[1].boneCount, "dense accessory order and identities");
    Check(!scene.store->HasLeases(scene.client), "live metadata retained a snapshot lease");
    Check(scene.api.readLiveObjects(scene.api.context, list.revision, MMS_OBJECT_MODEL, 2, 0, nullptr) == MMS_OK,
          "empty range at the end must permit null output");
    scene.RejectRead(list.revision, MMS_OBJECT_MODEL, 3, 0, MMS_E_ARGUMENT);
    scene.RejectRead(list.revision, MMS_OBJECT_MODEL, 1, 2, MMS_E_ARGUMENT);
    scene.RejectRead(list.revision, MMS_OBJECT_MODEL, UINT32_MAX, 2, MMS_E_ARGUMENT);
    scene.RejectRead(list.revision, 0, 0, 1, MMS_E_ARGUMENT);
    scene.RejectRead(0, MMS_OBJECT_MODEL, 0, 1, MMS_E_ARGUMENT);
    scene.RejectRead(list.revision + 1, MMS_OBJECT_MODEL, 0, 2, MMS_E_STALE);
    Check(scene.api.readLiveObjects(scene.api.context, list.revision, MMS_OBJECT_MODEL, 0, 1, nullptr) == MMS_E_ARGUMENT,
          "nonempty live range requires output");
    auto invalidList = Sentinel<MmsSceneObjectListV1>(); invalidList.h.size = 0; const auto originalList = invalidList;
    Check(scene.api.describeLiveObjects(scene.api.context, &invalidList) == MMS_E_ARGUMENT &&
          BytesEqual(invalidList, originalList), "malformed describe header");
    auto invalidParent = Sentinel<MmsSceneAttachmentV1>(); invalidParent.h.size = 0; const auto originalParent = invalidParent;
    Check(scene.api.readAccessoryAttachment(scene.api.context, knownAccessory, &invalidParent) == MMS_E_ARGUMENT &&
          BytesEqual(invalidParent, originalParent), "malformed attachment header");
    scene.RejectAttachment({}, MMS_E_ARGUMENT);
    auto invalidObject = knownAccessory; invalidObject.generation = 0;
    scene.RejectAttachment(invalidObject, MMS_E_ARGUMENT);
    auto wrongGeneration = knownAccessory; ++wrongGeneration.generation;
    scene.RejectAttachment(wrongGeneration, MMS_E_STALE);
    auto unknown = knownAccessory;
    do {
        ++unknown.id.lo;
    } while (Empty(unknown.id) || Same(unknown.id, models[0].object.id) || Same(unknown.id, models[1].object.id) ||
             Same(unknown.id, accessories[0].object.id) || Same(unknown.id, accessories[1].object.id));
    scene.RejectAttachment(unknown, MMS_E_NOT_FOUND);
    scene.RejectAttachment(models[0].object, MMS_E_UNSUPPORTED);
}

void LiveDraftParentsAndAllocationFreeReads() {
    Scene scene;
    const auto list = scene.Describe();
    const auto models = scene.Rows(list.revision, MMS_OBJECT_MODEL);
    const auto accessory = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
    scene.accessoryA.parentModel = 2; scene.accessoryA.parentBone = 0;
    const auto first = scene.Attachment(accessory);
    Check(Same(first.parentObject, models[0].object) && !Empty(first.parentBone) &&
          first.parentBoneIndex == 0 && !first.reserved, "parent bone ordinal zero is a valid attachment");
    scene.accessoryA.parentModel = 7; scene.accessoryA.parentBone = 1;
    const auto second = scene.Attachment(accessory);
    scene.accessoryA.parentBone = 2;
    const auto third = scene.Attachment(accessory);
    Check(Same(second.parentObject, models[1].object) && second.parentBoneIndex == 1 &&
          third.parentBoneIndex == 2 && !Same(second.parentBone, third.parentBone),
          "unregistered parent edits did not expose distinct stable bone identities");
    scene.accessoryA.parentBone = 1;
    Check(Same(scene.Attachment(accessory).parentBone, second.parentBone), "unchanged parent bone identity drifted");
    scene.accessoryA.parentModel = 2; scene.accessoryA.parentBone = 0;
    Check(Same(scene.Attachment(accessory).parentBone, first.parentBone), "returning to a parent changed its bone identity");
    scene.accessoryA.parentModel = -1;
    const auto unparented = scene.Attachment(accessory);
    Check(Empty(unparented.parentObject.id) && !unparented.parentObject.generation &&
          Empty(unparented.parentBone) && unparented.parentBoneIndex == UINT32_MAX && !unparented.reserved,
          "unparented accessory exposed a fabricated parent or bone zero");
    for (int parent : {(std::numeric_limits<int>::min)(), -7, -2, 0, 255, (std::numeric_limits<int>::max)()}) {
        scene.accessoryA.parentModel = parent;
        scene.RejectAttachment(accessory, MMS_E_NOT_READY);
    }
    scene.accessoryA.parentModel = 7;
    for (int bone : {-1, 3, (std::numeric_limits<int>::max)()}) {
        scene.accessoryA.parentBone = bone;
        scene.RejectAttachment(accessory, MMS_E_NOT_READY);
    }
    scene.accessoryA.parentBone = 1;
    scene.app->CurrentFrame() = 27; scene.app->SceneModified() = 1;
    scene.accessoryA.position[0] = 12; scene.bonesB[1].trans[0] = 8;
    auto unchanged = Sentinel<MmsSceneObjectListV1>();
    std::array<MmsSceneLiveObjectV1, 2> rows{};
    auto parent = Sentinel<MmsSceneAttachmentV1>();
    MmsResult describeResult, rowsResult, parentResult;
    {
        AllocationFault fault(0);
        describeResult = scene.api.describeLiveObjects(scene.api.context, &unchanged);
        rowsResult = scene.api.readLiveObjects(scene.api.context, list.revision, MMS_OBJECT_MODEL, 0, 2, rows.data());
        parentResult = scene.api.readAccessoryAttachment(scene.api.context, accessory, &parent);
    }
    Check(describeResult == MMS_OK && rowsResult == MMS_OK && parentResult == MMS_OK,
          "prepared live reads or unchanged description allocated");
    Check(unchanged.revision == list.revision && SameRow(rows[0], models[0]) && SameRow(rows[1], models[1]) &&
          Same(parent.parentObject, second.parentObject) && Same(parent.parentBone, second.parentBone),
          "draft/pose edits changed list revision or cached stable identities");
    Check(!scene.store->HasLeases(scene.client), "allocation-free metadata reads retained snapshot data");
}

void ServiceGates() {
    Scene scene;
    const auto list = scene.Describe();
    const auto accessory = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
    auto rejectAll = [&] {
        scene.RejectDescribe(MMS_E_NOT_READY);
        scene.RejectRead(list.revision, MMS_OBJECT_MODEL, 0, 2, MMS_E_NOT_READY);
        scene.RejectAttachment(accessory, MMS_E_NOT_READY);
    };
    scene.client.stopping = true; rejectAll(); scene.client.stopping = false;
    scene.client.store.store(nullptr); rejectAll();
    scene.client.store.store(scene.store.get());
    scene.app->WindowLayoutReady() = 0; rejectAll(); scene.app->WindowLayoutReady() = 1;
    scene.app->sceneRecoveryPending = true; rejectAll(); scene.app->sceneRecoveryPending = false;
    {
        ScopedSceneMutation mutation(*scene.app, false);
        // Keep the independent layout gate open to test the mutation gate.
        scene.app->WindowLayoutReady() = 1;
        Check(scene.app->SceneMutationInProgress(), "real mutation gate was not established");
        rejectAll();
    }
    Check(!scene.app->SceneMutationInProgress() && scene.app->WindowLayoutReady(), "mutation scope did not restore readiness");
    auto description = Sentinel<MmsSceneObjectListV1>(); const auto originalDescription = description;
    auto attachment = Sentinel<MmsSceneAttachmentV1>(); const auto originalAttachment = attachment;
    std::array<MmsSceneLiveObjectV1, 2> rows;
    std::memset(rows.data(), 0xa5, sizeof(rows)); const auto originalRows = rows;
    std::array<MmsResult, 3> results{};
    std::thread worker([&] {
        results[0] = scene.api.describeLiveObjects(scene.api.context, &description);
        results[1] = scene.api.readLiveObjects(scene.api.context, list.revision, MMS_OBJECT_MODEL, 0, 2, rows.data());
        results[2] = scene.api.readAccessoryAttachment(scene.api.context, accessory, &attachment);
    });
    worker.join();
    Check(results[0] == MMS_E_THREAD && results[1] == MMS_E_THREAD && results[2] == MMS_E_THREAD &&
          BytesEqual(description, originalDescription) && BytesEqual(attachment, originalAttachment) &&
          BytesEqual(rows, originalRows), "worker thread metadata request touched output or passed the owner-thread gate");
    Check(scene.Describe().revision == list.revision, "gating changed the prepared object list");
}

void StructuralChangesAndRejections() {
    Scene scene;
    auto list = scene.Describe();
    const auto oldModels = scene.Rows(list.revision, MMS_OBJECT_MODEL);
    const auto accessory = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
    scene.accessoryA.parentModel = 7; scene.accessoryA.parentBone = 1;
    const auto parent = scene.Attachment(accessory);
    scene.modelB->boneCount = 2;
    scene.RejectRead(list.revision, MMS_OBJECT_MODEL, 0, 2, MMS_E_STALE);
    scene.RejectAttachment(accessory, MMS_E_STALE);
    const auto changedCount = scene.Describe();
    Check(changedCount.revision > list.revision && scene.Rows(changedCount.revision, MMS_OBJECT_MODEL)[1].boneCount == 2,
          "bone count change did not publish a new list revision");
    scene.RejectRead(list.revision, MMS_OBJECT_MODEL, 0, 2, MMS_E_STALE);
    list = changedCount;
    scene.modelB->boneTable = scene.changedBones.data();
    const auto changedTable = scene.Describe();
    Check(changedTable.revision > list.revision && Same(scene.Attachment(accessory).parentBone, parent.parentBone),
          "bone table replacement did not refresh structure or lost the stable ordinal identity");
    list = changedTable;
    scene.modelB->boneTable = nullptr;
    scene.RejectDescribe(MMS_E_NOT_READY);
    scene.modelB->boneTable = scene.changedBones.data();
    scene.modelB->boneCount = UINT32_MAX;
    scene.RejectDescribe(MMS_E_MEMORY);
    scene.modelB->boneCount = 2;
    Check(scene.Describe().revision == list.revision, "invalid preparation changed the published list");
    scene.app->ModelSlot(4) = scene.app->ModelSlot(2);
    scene.RejectDescribe(MMS_E_FAILED);
    scene.app->ModelSlot(4) = nullptr;
    Check(scene.Describe().revision == list.revision, "duplicate native object partially published a list");
    // Moving a native slot is structural, but the unchanged object and bone
    // table retain their identities. No hidden slot number enters the ABI.
    scene.app->ModelSlot(5) = scene.app->ModelSlot(2); scene.app->ModelSlot(2) = nullptr;
    const auto moved = scene.Describe();
    Check(moved.revision > list.revision && Same(scene.Rows(moved.revision, MMS_OBJECT_MODEL)[0].object, oldModels[0].object),
          "slot relocation changed object identity or failed to refresh list order");
    scene.accessoryA.parentModel = 5; scene.accessoryA.parentBone = 0;
    const auto movedBone = scene.Attachment(accessory).parentBone;
    scene.app->ModelSlot(2) = scene.app->ModelSlot(5); scene.app->ModelSlot(5) = nullptr;
    const auto movedBack = scene.Describe();
    scene.accessoryA.parentModel = 2;
    Check(movedBack.revision > moved.revision && Same(scene.Attachment(accessory).parentBone, movedBone),
          "slot relocation rebuilt stable bone identities");
}

void IdentityRetirementAndSceneReplacement() {
    Scene scene;
    auto list = scene.Describe();
    const auto oldAccessory = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
    const auto oldModel = scene.Rows(list.revision, MMS_OBJECT_MODEL)[0].object;
    scene.app->AccessorySlot(1) = &scene.replacementAccessory;
    scene.RejectAttachment(oldAccessory, MMS_E_STALE);
    list = scene.Describe();
    auto accessory = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
    Check(!Same(accessory, oldAccessory), "same accessory slot revived the previous object reference");
    scene.RejectAttachment(oldAccessory, MMS_E_NOT_FOUND);
    scene.replacementAccessory.parentModel = 2; scene.replacementAccessory.parentBone = 0;
    scene.app->ModelSlot(2) = reinterpret_cast<unsigned char*>(scene.replacementModel.get());
    scene.RejectAttachment(accessory, MMS_E_STALE);
    scene.RejectAttachment(oldModel, MMS_E_STALE);
    list = scene.Describe();
    const auto newModel = scene.Rows(list.revision, MMS_OBJECT_MODEL)[0].object;
    Check(!Same(oldModel, newModel) && Same(scene.Attachment(accessory).parentObject, newModel),
          "replacement parent reused an old reference or retained the former parent");
    scene.RejectAttachment(oldModel, MMS_E_NOT_FOUND);
    // Native deletion/undo boundaries retire a token even when its storage is
    // subsequently reused at the very same address and slot.
    ForgetSceneObject(&scene.replacementAccessory);
    scene.RejectAttachment(accessory, MMS_E_STALE);
    const auto renewed = SceneObjectIdentity(&scene.replacementAccessory);
    Check(!Same(renewed, accessory), "forgotten native address revived its retired generation");
    scene.RejectAttachment(accessory, MMS_E_STALE);
    list = scene.Describe();
    accessory = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
    Check(Same(accessory, renewed), "host did not publish the new same-address identity");
    const auto beforeReset = list.revision;
    ResetSceneIdentity();
    scene.RejectRead(list.revision, MMS_OBJECT_MODEL, 0, 2, MMS_E_STALE);
    scene.RejectAttachment(accessory, MMS_E_STALE);
    list = scene.Describe();
    Check(list.revision > beforeReset, "native identity reset did not refresh live metadata");
    const auto afterReset = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
    Check(!Same(afterReset, accessory), "native identity reset revived an old reference");
    scene.RejectAttachment(accessory, MMS_E_NOT_FOUND);
    const auto beforeScene = list.revision;
    scene.app->AdvanceSceneGeneration();
    scene.RejectRead(list.revision, MMS_OBJECT_MODEL, 0, 2, MMS_E_STALE);
    scene.RejectAttachment(afterReset, MMS_E_STALE);
    scene.RejectDescribe(MMS_E_STALE);
    ResetSceneIdentity();
    list = scene.Describe();
    const auto afterScene = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
    Check(list.revision > beforeScene && !Same(afterScene, afterReset),
          "new scene at identical native addresses retained the preceding scene's identity");
    scene.RejectAttachment(afterReset, MMS_E_NOT_FOUND);
}

void PreparationAllocationFailures() {
    int failures = 0;
    bool reachedSuccess = false;
    // Walk all allocations of this bounded structural update. The terminating
    // success, rather than a fixed allocation count, avoids STL-specific tests.
    for (int budget = 0; budget < 256; ++budget) {
        Scene scene;
        const auto list = scene.Describe();
        const auto models = scene.Rows(list.revision, MMS_OBJECT_MODEL);
        const auto accessory = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
        scene.accessoryA.parentModel = 2; scene.accessoryA.parentBone = 0;
        const auto parent = scene.Attachment(accessory);
        scene.modelB->boneTable = scene.changedBones.data(); scene.modelB->boneCount = 4;
        auto candidate = Sentinel<MmsSceneObjectListV1>(); const auto originalCandidate = candidate;
        MmsResult result;
        {
            AllocationFault fault(budget);
            result = scene.api.describeLiveObjects(scene.api.context, &candidate);
        }
        Check(result == MMS_E_MEMORY || result == MMS_OK, "preparation allocation failure escaped its ABI result");
        if (result == MMS_OK) {
            Check(candidate.revision > list.revision &&
                  scene.Rows(candidate.revision, MMS_OBJECT_MODEL)[1].boneCount == 4,
                  "successful preparation failed to publish the complete candidate");
            reachedSuccess = true;
            break;
        }
        ++failures;
        Check(BytesEqual(candidate, originalCandidate), "failed preparation changed caller output");
        // B was deliberately edited and is stale. A and its attachment must
        // still read from the old published revision after every failure.
        MmsSceneLiveObjectV1 survivor{};
        Check(scene.api.readLiveObjects(scene.api.context, list.revision, MMS_OBJECT_MODEL, 0, 1, &survivor) == MMS_OK &&
              SameRow(survivor, models[0]), "failed preparation partially replaced the published list");
        Check(Same(scene.Attachment(accessory).parentBone, parent.parentBone),
              "failed preparation partially replaced attachment lookup indices");
        const auto retry = scene.Describe();
        Check(retry.revision > list.revision && scene.Rows(retry.revision, MMS_OBJECT_MODEL)[1].boneCount == 4,
              "preparation could not recover after allocation failure");
    }
    Check(failures > 0 && reachedSuccess, "allocation sweep did not cover failure and complete preparation");
}

struct NamePreferences {
    unsigned char language = gModelInfoLanguagePreference;
    bool translation = gModelNameAutoTranslation;
    NamePreferences() {
        SetModelInfoLanguagePreference(kModelInfoLanguageAuto);
        SetModelNameAutoTranslation(false);
    }
    ~NamePreferences() {
        SetModelInfoLanguagePreference(language);
        SetModelNameAutoTranslation(translation);
    }
};

void LiveNamesAndStableSourceElements() {
    NamePreferences preferences;
    Scene scene;
    std::wstring primary = L"模型\U0001f340" + std::wstring(600, L'名');
    std::wstring alternate = L"Model alternate";
    std::wstring center = L"センター", blink = L"まばたき", empty;
    std::array<mdl::MorphRecord, 2> morphs{};
    scene.modelA->pmxTextBuffers[0] = primary.data();
    scene.modelA->pmxTextBuffers[1] = alternate.data();
    scene.bonesA[0].jpText = center.data(); scene.bonesA[0].enText = empty.data();
    morphs[0].jpText = blink.data(); morphs[0].enText = empty.data();
    scene.modelA->morphs = morphs.data(); scene.modelA->morphCount = uint32_t(morphs.size());
    text_encoding::SetMaterialNames(*scene.modelA, {{L"布料", L"Dress"}, {blink, L""}});
    const std::string legacyName = "\xef\xbb\xbf" + Utf8(L"附件名");
    std::memcpy(scene.accessoryA.name, legacyName.c_str(), legacyName.size() + 1);
    wcscpy_s(scene.accessoryB.sourcePath, L"D:\\models\\stage.abc");
    const auto list = scene.Describe();
    const auto model = scene.Rows(list.revision, MMS_OBJECT_MODEL)[0].object;
    const auto accessories = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY);
    const auto objectQuery = NameQuery(model, MMS_SCENE_NAME_OBJECT);
    const auto objectName = ReadName(scene, objectQuery);
    Check(objectName.text == Utf8(primary) && objectName.info.utf8Bytes > 256 &&
          Same(objectName.info.element, model.id), "Unicode model name was truncated or lost object identity");
    auto query = NameQuery(model, MMS_SCENE_NAME_OBJECT, 0, MMS_SCENE_NAME_ALTERNATE);
    Check(ReadName(scene, query).text == Utf8(alternate), "model alternate name selection");
    query = NameQuery(model, MMS_SCENE_NAME_BONE);
    const auto bone = ReadName(scene, query);
    Check(bone.text == Utf8(center) && !Empty(bone.info.element), "raw primary bone name");
    scene.accessoryA.parentModel = 2; scene.accessoryA.parentBone = 0;
    Check(Same(bone.info.element, scene.Attachment(accessories[0].object).parentBone),
          "name and attachment services disagree about stable bone identity");
    uint32_t index = UINT32_MAX;
    Check(FindSceneElementIndex(scene.modelA.get(), MMS_CHANNEL_BONES, bone.info.element, index) && !index,
          "name bone identity is not the host's existing scene element");
    query.expectedElement = bone.info.element;
    query.language = MMS_SCENE_NAME_ALTERNATE;
    Check(ReadName(scene, query).text == Utf8(center), "empty alternate bone field did not fall back to primary");
    SetModelNameAutoTranslation(true);
    query.form = MMS_SCENE_NAME_DISPLAY;
    Check(ReadName(scene, query).text == "center", "display name did not use existing dictionary policy");
    query.form = MMS_SCENE_NAME_RAW;
    Check(ReadName(scene, query).text == Utf8(center), "raw name was changed by display translation");
    scene.app->EnglishUI() = kUiChinese;
    query = NameQuery(model, MMS_SCENE_NAME_OBJECT, 0, MMS_SCENE_NAME_UI);
    Check(ReadName(scene, query).text == Utf8(primary), "Chinese UI incorrectly selected alternate model name");
    SetModelInfoLanguagePreference(kModelInfoLanguageEnglish);
    Check(ReadName(scene, query).text == Utf8(alternate), "UI name ignored model-language preference");
    SetModelInfoLanguagePreference(kModelInfoLanguageAuto);
    scene.app->EnglishUI() = kUiEnglish;
    Check(ReadName(scene, query).text == Utf8(alternate), "English UI name selection");
    query = NameQuery(model, MMS_SCENE_NAME_MORPH, 0, MMS_SCENE_NAME_ALTERNATE, MMS_SCENE_NAME_DISPLAY);
    const auto morph = ReadName(scene, query);
    Check(morph.text == "blink" && !Empty(morph.info.element) && !Same(morph.info.element, bone.info.element) &&
          FindSceneElementIndex(scene.modelA.get(), MMS_CHANNEL_MORPHS, morph.info.element, index) && !index,
          "morph display name or stable identity is not the source semantic element");
    query = NameQuery(model, MMS_SCENE_NAME_MATERIAL, 0, MMS_SCENE_NAME_ALTERNATE);
    const auto material = ReadName(scene, query);
    Check(material.text == "Dress" && !Empty(material.info.element) &&
          FindSceneElementIndex(scene.modelA.get(), MMS_CHANNEL_MATERIALS, material.info.element, index) && !index,
          "material alternate name or stable identity is not the source semantic element");
    query = NameQuery(model, MMS_SCENE_NAME_MATERIAL, 1, MMS_SCENE_NAME_ALTERNATE, MMS_SCENE_NAME_DISPLAY);
    Check(ReadName(scene, query).text == "blink", "material display-name dictionary fallback");
    query = NameQuery(model, MMS_SCENE_NAME_RENDER_MATERIAL, 0, MMS_SCENE_NAME_ALTERNATE);
    const auto render = ReadName(scene, query);
    Check(render.text == "Dress" && Empty(render.info.element),
          "current render name fallback forged a stable generated-material identity");
    Check(ReadName(scene, NameQuery(accessories[0].object, MMS_SCENE_NAME_OBJECT)).text == Utf8(L"附件名") &&
          ReadName(scene, NameQuery(accessories[1].object, MMS_SCENE_NAME_OBJECT)).text == "stage",
          "accessory Unicode label or source filename fallback");
    std::memcpy(scene.bonesB[0].name, "\x83\x5a\x83\x93\x83\x5e\x81\x5b", 9);
    const auto modelB = scene.Rows(list.revision, MMS_OBJECT_MODEL)[1].object;
    Check(ReadName(scene, NameQuery(modelB, MMS_SCENE_NAME_BONE)).text == Utf8(center),
          "fixed CP932 bone name decoding changed with UI or system locale");
    std::wstring renamed = L"draft name";
    scene.bonesA[0].jpText = renamed.data();
    const auto draft = ReadName(scene, NameQuery(model, MMS_SCENE_NAME_BONE));
    Check(draft.text == "draft name" && Same(draft.info.element, bone.info.element) &&
          scene.Describe().revision == list.revision, "same-frame name edit was cached as an old snapshot");
    Check(!scene.store->HasLeases(scene.client), "name service captured a full scene snapshot");
}

void NameFailuresPreserveAllOutputs() {
    NamePreferences preferences;
    Scene scene;
    auto model = SceneObjectIdentity(scene.modelA.get());
    const auto list = scene.Describe();
    const auto accessory = scene.Rows(list.revision, MMS_OBJECT_ACCESSORY)[0].object;
    const auto bone = ReadName(scene, NameQuery(model, MMS_SCENE_NAME_BONE));
    auto query = NameQuery(model, MMS_SCENE_NAME_BONE);
    query.expectedElement = model.id; scene.RejectName(query, MMS_E_STALE);
    query = NameQuery(model, MMS_SCENE_NAME_OBJECT); query.index = 1; scene.RejectName(query, MMS_E_ARGUMENT);
    query = NameQuery(model, MMS_SCENE_NAME_RENDER_MATERIAL); query.expectedElement = bone.info.element;
    scene.RejectName(query, MMS_E_UNSUPPORTED);
    scene.RejectName(NameQuery(model, MMS_SCENE_NAME_BONE, 1), MMS_E_NOT_FOUND);
    scene.RejectName(NameQuery(model, MMS_SCENE_NAME_MATERIAL, 2), MMS_E_NOT_FOUND);
    scene.RejectName(NameQuery(model, MMS_SCENE_NAME_RENDER_MATERIAL, 2), MMS_E_NOT_FOUND);
    scene.RejectName(NameQuery(accessory, MMS_SCENE_NAME_BONE), MMS_E_UNSUPPORTED);
    scene.RejectName(NameQuery(accessory, MMS_SCENE_NAME_MORPH), MMS_E_UNSUPPORTED);
    query = NameQuery(model, MMS_SCENE_NAME_MORPH); scene.modelA->morphCount = 1;
    scene.RejectName(query, MMS_E_NOT_READY); scene.modelA->morphCount = 0;
    query = NameQuery(model, MMS_SCENE_NAME_OBJECT);
    auto wrongGeneration = query; ++wrongGeneration.object.generation;
    scene.RejectName(wrongGeneration, MMS_E_STALE);
    auto unknown = query; unknown.object.id = {UINT64_MAX, UINT64_MAX};
    scene.RejectName(unknown, MMS_E_NOT_FOUND);
    for (auto bad : {NameQuery({}, MMS_SCENE_NAME_OBJECT), NameQuery(model, UINT32_MAX),
                     NameQuery(model, MMS_SCENE_NAME_OBJECT, 0, UINT32_MAX),
                     NameQuery(model, MMS_SCENE_NAME_OBJECT, 0, MMS_SCENE_NAME_PRIMARY, UINT32_MAX)})
        scene.RejectName(bad, MMS_E_ARGUMENT);
    auto malformed = query; malformed.h.size = sizeof(malformed) - 1;
    scene.RejectName(malformed, MMS_E_ARGUMENT);
    std::wstring primary(700, L'中');
    scene.modelA->pmxTextBuffers[0] = primary.data();
    const auto name = ReadName(scene, query);
    auto info = Sentinel<MmsSceneNameInfoV1>(); const auto before = info;
    std::vector<char> shortBuffer(size_t(name.info.utf8Bytes), '@'); const auto originalBuffer = shortBuffer;
    Check(scene.api.readName(scene.api.context, &query, &info, shortBuffer.data(), shortBuffer.size()) == MMS_E_MEMORY &&
          BytesEqual(info, before) && shortBuffer == originalBuffer, "short buffer changed name bytes or metadata");
    char one = '@';
    Check(scene.api.readName(scene.api.context, &query, &info, &one, 0) == MMS_E_MEMORY &&
          scene.api.readName(scene.api.context, &query, &info, nullptr, 1) == MMS_E_ARGUMENT &&
          BytesEqual(info, before) && one == '@', "invalid name buffer contract changed outputs");
    wchar_t invalidUtf16[] = {wchar_t(0xd800), 0};
    scene.modelA->pmxTextBuffers[0] = invalidUtf16;
    scene.RejectName(query, MMS_E_NOT_READY);
    std::wstring excessive(size_t(MMS_SCENE_NAME_MAX_UTF8_BYTES) / 3 + 1, L'中');
    scene.modelA->pmxTextBuffers[0] = excessive.data();
    scene.RejectName(query, MMS_E_MEMORY);
    scene.modelA->pmxTextBuffers[0] = primary.data();
    scene.client.stopping = true; scene.RejectName(query, MMS_E_NOT_READY); scene.client.stopping = false;
    scene.client.store.store(nullptr); scene.RejectName(query, MMS_E_NOT_READY);
    scene.client.store.store(scene.store.get());
    scene.app->sceneRecoveryPending = true; scene.RejectName(query, MMS_E_NOT_READY); scene.app->sceneRecoveryPending = false;
    scene.app->WindowLayoutReady() = 0; scene.RejectName(query, MMS_E_NOT_READY); scene.app->WindowLayoutReady() = 1;
    {
        ScopedSceneMutation mutation(*scene.app, false); scene.app->WindowLayoutReady() = 1;
        scene.RejectName(query, MMS_E_NOT_READY);
    }
    std::array<char, 4096> threadBuffer; threadBuffer.fill('@'); const auto threadBefore = threadBuffer;
    MmsResult threadResult = MMS_OK;
    std::thread worker([&] {
        threadResult = scene.api.readName(scene.api.context, &query, &info, threadBuffer.data(), threadBuffer.size());
    });
    worker.join();
    Check(threadResult == MMS_E_THREAD && BytesEqual(info, before) && threadBuffer == threadBefore,
          "foreign-thread name request changed output or escaped owner-thread gate");
    int failures = 0; bool success = false;
    for (int budget = 0; budget < 64; ++budget) {
        auto candidate = before; std::array<char, 4096> buffer; buffer.fill('@'); const auto original = buffer;
        MmsResult result;
        { AllocationFault fault(budget);
          result = scene.api.readName(scene.api.context, &query, &candidate, buffer.data(), buffer.size()); }
        if (result == MMS_OK) {
            Check(candidate.utf8Bytes == name.info.utf8Bytes &&
                  std::string(buffer.data()) == name.text, "name retry after OOM returned partial UTF-8");
            success = true; break;
        }
        Check(result == MMS_E_MEMORY && BytesEqual(candidate, before) && buffer == original,
              "name allocation failure changed either caller output");
        ++failures;
    }
    Check(failures && success && scene.Describe().revision == list.revision,
          "name allocation sweep did not recover or changed structural revision");
    ForgetSceneObject(scene.modelA.get());
    scene.RejectName(query, MMS_E_STALE);
    model = SceneObjectIdentity(scene.modelA.get());
    Check(!Same(model, query.object), "same-address native name object revived a retired reference");
    scene.Describe(); scene.RejectName(query, MMS_E_NOT_FOUND);
    query = NameQuery(model, MMS_SCENE_NAME_OBJECT);
    Check(ReadName(scene, query).text == name.text, "new generation could not read existing name metadata");
    scene.app->AdvanceSceneGeneration(); scene.RejectName(query, MMS_E_STALE);
}

void FullFixedNamesRemainBounded() {
    NamePreferences preferences;
    Scene scene;
    std::array<mdl::MorphRecord, 1> morphs{};
    scene.modelA->morphs = morphs.data(); scene.modelA->morphCount = uint32_t(morphs.size());
    std::memset(scene.modelA->name, 'J', sizeof scene.modelA->name);
    std::memset(scene.modelA->nameEn, 'E', sizeof scene.modelA->nameEn);
    // Poison the neighboring recovered gaps as well, so an unbounded decoder
    // cannot accidentally pass by finding a zero immediately after the field.
    std::memset(&scene.modelA->gap8, 'x', sizeof scene.modelA->gap8);
    std::memset(&scene.modelA->gap9, 'y', sizeof scene.modelA->gap9);
    std::memset(scene.bonesA[0].name, 'B', sizeof scene.bonesA[0].name);
    std::memset(scene.bonesA[0].nameEn, 'b', sizeof scene.bonesA[0].nameEn);
    std::memset(morphs[0].name, 'M', sizeof morphs[0].name);
    std::memset(morphs[0].nameEn, 'm', sizeof morphs[0].nameEn);
    std::wstring modelWide = L"完整模型😀", modelEnglish = L"Full model😀";
    std::wstring boneWide = L"完整骨骼😀", morphWide = L"完整表情😀";
    scene.modelA->pmxTextBuffers[0] = modelWide.data();
    scene.modelA->pmxTextBuffers[1] = modelEnglish.data();
    scene.bonesA[0].jpText = boneWide.data(); morphs[0].jpText = morphWide.data();
    const auto model = SceneObjectIdentity(scene.modelA.get());
    Check(ReadName(scene, NameQuery(model, MMS_SCENE_NAME_OBJECT)).text == Utf8(modelWide) &&
          ReadName(scene, NameQuery(model, MMS_SCENE_NAME_OBJECT, 0, MMS_SCENE_NAME_ALTERNATE)).text == Utf8(modelEnglish),
          "full non-NUL model mirrors blocked authoritative Unicode metadata");
    Check(ReadName(scene, NameQuery(model, MMS_SCENE_NAME_BONE)).text == Utf8(boneWide) &&
          ReadName(scene, NameQuery(model, MMS_SCENE_NAME_MORPH)).text == Utf8(morphWide),
          "full non-NUL bone or morph mirrors blocked authoritative Unicode metadata");
    scene.modelA->pmxTextBuffers[0] = scene.modelA->pmxTextBuffers[1] = nullptr;
    scene.bonesA[0].jpText = nullptr; morphs[0].jpText = nullptr;
    Check(ReadName(scene, NameQuery(model, MMS_SCENE_NAME_OBJECT)).text == std::string(sizeof scene.modelA->name, 'J') &&
          ReadName(scene, NameQuery(model, MMS_SCENE_NAME_OBJECT, 0, MMS_SCENE_NAME_ALTERNATE)).text ==
              std::string(sizeof scene.modelA->nameEn, 'E'), "model name decoder read beyond a full fixed field");
    Check(ReadName(scene, NameQuery(model, MMS_SCENE_NAME_BONE)).text == std::string(sizeof scene.bonesA[0].name, 'B') &&
          ReadName(scene, NameQuery(model, MMS_SCENE_NAME_MORPH)).text == std::string(sizeof morphs[0].name, 'M'),
          "bone or morph bounded legacy-name decoding changed");
    for (size_t i = 0; i < sizeof scene.modelA->name; i += 2) {
        scene.modelA->name[i] = char(0x82); scene.modelA->name[i + 1] = char(0xa0);
    }
    Check(ReadName(scene, NameQuery(model, MMS_SCENE_NAME_OBJECT)).text == Utf8(std::wstring(10, L'あ')),
          "full CP932 model field lost its bounded source encoding");
    const std::string markedUtf8 = "\xef\xbb\xbf" + std::string(sizeof scene.modelA->name - 3, 'U');
    std::memcpy(scene.modelA->name, markedUtf8.data(), markedUtf8.size());
    Check(ReadName(scene, NameQuery(model, MMS_SCENE_NAME_OBJECT)).text == std::string(17, 'U'),
          "bounded model field lost its marked UTF-8 decoding policy");
    scene.modelA->name[0] = 0;
    Check(ReadName(scene, NameQuery(model, MMS_SCENE_NAME_OBJECT)).text == std::string(20, 'E'),
          "empty primary model field did not use a bounded full alternate field");
    std::memset(scene.accessoryA.name, 'A', sizeof scene.accessoryA.name);
    const auto accessory = SceneObjectIdentity(&scene.accessoryA);
    Check(ReadName(scene, NameQuery(accessory, MMS_SCENE_NAME_OBJECT)).text == std::string(sizeof scene.accessoryA.name, 'A'),
          "full non-NUL accessory field was rejected or read beyond its capacity");
    Check(std::all_of(std::begin(scene.accessoryA.name), std::end(scene.accessoryA.name),
          [](char value) { return value == 'A'; }), "accessory name read changed the fixed source bytes");
    wchar_t invalidUtf16[] = {wchar_t(0xd800), 0};
    scene.modelA->pmxTextBuffers[0] = invalidUtf16;
    scene.RejectName(NameQuery(model, MMS_SCENE_NAME_OBJECT), MMS_E_NOT_READY);
    scene.bonesA[0].jpText = invalidUtf16;
    scene.RejectName(NameQuery(model, MMS_SCENE_NAME_BONE), MMS_E_NOT_READY);
    morphs[0].jpText = invalidUtf16;
    scene.RejectName(NameQuery(model, MMS_SCENE_NAME_MORPH), MMS_E_NOT_READY);
}

void SourcePathsUseNativeIdentityAndLiveMetadata() {
    Scene scene;
    const std::wstring path = L"Z:\\不存在的目录\\全角Ｆｏｌｄｅｒ\\名称_日本😀\U00010437.pmx";
    wcscpy_s(scene.modelA->path, path.c_str());
    // Path retrieval must not inspect display names or attempt a snapshot.
    std::memset(scene.modelA->name, 0xff, sizeof scene.modelA->name);
    std::memset(scene.modelA->nameEn, 0xff, sizeof scene.modelA->nameEn);
    wchar_t invalidName[] = {wchar_t(0xd800), 0};
    scene.bonesA[0].jpText = invalidName;
    std::string legacy;
    Check(!text_encoding::EncodeExact(path.c_str(), 932, legacy), "path fixture must exceed CP932 representation");
    const auto model = SceneObjectIdentity(scene.modelA.get());
    Check(ReadSourcePath(scene, model) == Utf8(path),
          "standalone native path lost Unicode or required prior live enumeration");
    const auto revision = scene.Describe().revision;
    scene.modelB->boneTable = nullptr;
    Check(ReadSourcePath(scene, model) == Utf8(path), "current source-path lookup scanned an unrelated incomplete model");
    scene.modelB->boneTable = scene.bonesB.data();
    const auto accessory = SceneObjectIdentity(&scene.accessoryA);
    const std::wstring accessoryPath = L"Z:\\附件\U0001f340\\全角ＡＢＣ.x";
    wcscpy_s(scene.accessoryA.sourcePath, accessoryPath.c_str());
    Check(ReadSourcePath(scene, accessory) == Utf8(accessoryPath), "accessory source path changed its Unicode encoding");
    scene.app->CurrentFrame() = 17; scene.app->SceneModified() = 1;
    const std::wstring changed = L"Z:\\同一帧修改😀\\changed.pmx";
    wcscpy_s(scene.modelA->path, changed.c_str());
    Check(ReadSourcePath(scene, model) == Utf8(changed) && scene.Describe().revision == revision &&
          scene.app->CurrentFrame() == 17 && scene.app->SceneModified() == 1,
          "same-object path edit was cached by structural revision or modified scene state");
    scene.modelA->path[0] = 0;
    Check(ReadSourcePath(scene, model).empty(), "empty source path was rejected or replaced with a display name");
    std::fill(std::begin(scene.modelA->path), std::end(scene.modelA->path), L'界');
    scene.RejectPath(model, MMS_E_NOT_READY);
    scene.modelA->path[255] = 0;
    Check(ReadSourcePath(scene, model) == Utf8(std::wstring(255, L'界')), "maximum terminated native path was truncated");
    scene.modelA->path[0] = wchar_t(0xd800); scene.modelA->path[1] = 0;
    scene.RejectPath(model, MMS_E_NOT_READY);
    wcscpy_s(scene.modelA->path, path.c_str());
    std::fill(std::begin(scene.accessoryA.sourcePath), std::end(scene.accessoryA.sourcePath), L'界');
    scene.RejectPath(accessory, MMS_E_NOT_READY);
    scene.accessoryA.sourcePath[0] = wchar_t(0xdc00); scene.accessoryA.sourcePath[1] = 0;
    scene.RejectPath(accessory, MMS_E_NOT_READY);
    wcscpy_s(scene.accessoryA.sourcePath, accessoryPath.c_str());
    scene.RejectPath({}, MMS_E_ARGUMENT);
    auto invalid = model; invalid.generation = 0; scene.RejectPath(invalid, MMS_E_ARGUMENT);
    auto wrongGeneration = model; ++wrongGeneration.generation; scene.RejectPath(wrongGeneration, MMS_E_STALE);
    auto unknown = model; unknown.id = {UINT64_MAX, UINT64_MAX}; scene.RejectPath(unknown, MMS_E_NOT_FOUND);
    scene.client.stopping = true; scene.RejectPath(model, MMS_E_NOT_READY); scene.client.stopping = false;
    scene.client.store.store(nullptr); scene.RejectPath(model, MMS_E_NOT_READY); scene.client.store.store(scene.store.get());
    scene.app->WindowLayoutReady() = 0; scene.RejectPath(model, MMS_E_NOT_READY); scene.app->WindowLayoutReady() = 1;
    scene.app->sceneRecoveryPending = true; scene.RejectPath(model, MMS_E_NOT_READY); scene.app->sceneRecoveryPending = false;
    {
        ScopedSceneMutation mutation(*scene.app, false); scene.app->WindowLayoutReady() = 1;
        scene.RejectPath(model, MMS_E_NOT_READY);
    }
    auto info = Sentinel<MmsSceneSourcePathInfoV1>(); const auto before = info;
    std::array<char, 2048> buffer; buffer.fill('@'); const auto original = buffer;
    MmsResult threaded = MMS_OK;
    std::thread worker([&] {
        threaded = scene.api.readSourcePath(scene.api.context, model, &info, buffer.data(), buffer.size());
    });
    worker.join();
    Check(threaded == MMS_E_THREAD && BytesEqual(info, before) && buffer == original,
          "foreign-thread source-path query bypassed the gate or changed output");
    int failures = 0; bool success = false;
    for (int budget = 0; budget < 64; ++budget) {
        auto candidate = before; buffer.fill('@'); MmsResult result;
        { AllocationFault fault(budget);
          result = scene.api.readSourcePath(scene.api.context, model, &candidate, buffer.data(), buffer.size()); }
        if (result == MMS_OK) {
            Check(std::string(buffer.data()) == Utf8(path), "source path recovered from OOM with incorrect UTF-8");
            success = true; break;
        }
        Check(result == MMS_E_MEMORY && BytesEqual(candidate, before) && buffer == original,
              "source-path allocation failure partially changed caller outputs");
        ++failures;
    }
    Check(failures && success && !scene.store->HasLeases(scene.client),
          "source-path OOM did not recover or metadata retained a full snapshot");
    wcscpy_s(scene.replacementModel->path, L"Z:\\new-import😀.pmx");
    scene.app->ModelSlot(2) = reinterpret_cast<unsigned char*>(scene.replacementModel.get());
    scene.RejectPath(model, MMS_E_STALE);
    const auto replacement = SceneObjectIdentity(scene.replacementModel.get());
    Check(ReadSourcePath(scene, replacement) == Utf8(L"Z:\\new-import😀.pmx"),
          "replacement object could not read a path without explicit enumeration");
    scene.RejectPath(model, MMS_E_NOT_FOUND);
    wcscpy_s(scene.replacementAccessory.sourcePath, L"Z:\\new-accessory😀.x");
    scene.app->AccessorySlot(1) = &scene.replacementAccessory;
    scene.RejectPath(accessory, MMS_E_STALE);
    const auto newAccessory = SceneObjectIdentity(&scene.replacementAccessory);
    Check(ReadSourcePath(scene, newAccessory) == Utf8(L"Z:\\new-accessory😀.x"), "replacement accessory path was stale");
    scene.app->AdvanceSceneGeneration(); scene.RejectPath(replacement, MMS_E_STALE);
    ResetSceneIdentity();
    const auto reopened = SceneObjectIdentity(scene.replacementModel.get());
    Check(!Same(reopened, replacement) && ReadSourcePath(scene, reopened) == Utf8(L"Z:\\new-import😀.pmx"),
          "reopened source path revived an old generation or required explicit enumeration");
    scene.RejectPath(replacement, MMS_E_NOT_FOUND);
}

void ScopedStableMetadataReadsDuringFullMutation() {
    Scene scene;
    wcscpy_s(scene.modelA->path, L"Z:\\元数据窗口😀.pmx");
    std::wstring label = L"稳定模型😀";
    scene.modelA->pmxTextBuffers[0] = label.data();
    const auto model = SceneObjectIdentity(scene.modelA.get());
    const auto accessory = SceneObjectIdentity(&scene.accessoryA);
    scene.accessoryA.parentModel = 2; scene.accessoryA.parentBone = 0;
    auto other = std::make_unique<MMDApp>();
    std::memset(&other->state, 0, sizeof(other->state)); other->WindowLayoutReady() = 0;
    SceneClient otherClient;
    auto otherStore = CreateSceneStore(other.get()); MmsSceneApiV1 otherApi{};
    Check(otherStore->Api(otherClient, otherApi) == MMS_OK, "create second independent metadata host");
    const auto generation = scene.app->SceneGeneration(), revision = scene.app->SceneRevision();
    const auto frame = scene.app->CurrentFrame();
    uint64_t listRevision = 1;
    auto rejectAll = [&] {
        scene.RejectDescribe(MMS_E_NOT_READY);
        scene.RejectRead(listRevision, MMS_OBJECT_MODEL, 0, 1, MMS_E_NOT_READY);
        scene.RejectName(NameQuery(model, MMS_SCENE_NAME_OBJECT), MMS_E_NOT_READY);
        scene.RejectPath(model, MMS_E_NOT_READY);
        scene.RejectAttachment(accessory, MMS_E_NOT_READY);
    };
    auto unchangedFlags = [&] {
        Check(!scene.app->WindowLayoutReady() && scene.app->SceneMutationInProgress() &&
              scene.app->SceneGeneration() == generation && scene.app->SceneRevision() == revision &&
              scene.app->CurrentFrame() == frame && !other->WindowLayoutReady() && !other->SceneMutationInProgress(),
              "metadata permission modified layout, mutation, revision, generation or time");
    };
    Check(!SceneMetadataReadAllowed(scene.app.get()) && !SceneMetadataReadAllowed(other.get()),
          "metadata permission escaped its host scope");
    {
        ScopedSceneMutation mutation(*scene.app, false);
        unchangedFlags(); rejectAll();
        bool scopeEntered = false;
        {
            AllocationFault fault(0);
            ScopedSceneMetadataRead declaration(*scene.app);
            scopeEntered = SceneMetadataReadAllowed(scene.app.get());
        }
        Check(scopeEntered && !SceneMetadataReadAllowed(scene.app.get()), "metadata scope allocated or did not unwind");
        unchangedFlags(); rejectAll();
        {
            ScopedSceneMetadataRead declaration(*scene.app);
            Check(SceneMetadataReadAllowed(*scene.app) && !SceneMetadataReadAllowed(other.get()),
                  "metadata declaration granted a different app permission");
            {
                AllocationFault fault(0);
                ScopedSceneMetadataRead nested(*scene.app);
            }
            Check(SceneMetadataReadAllowed(*scene.app), "same-app nesting cleared the outer metadata declaration");
            const auto list = scene.Describe(); listRevision = list.revision;
            const auto models = scene.Rows(list.revision, MMS_OBJECT_MODEL);
            Check(Same(models[0].object, model) && models[0].boneCount == 1 &&
                  ReadName(scene, NameQuery(model, MMS_SCENE_NAME_OBJECT)).text == Utf8(label) &&
                  ReadSourcePath(scene, model) == Utf8(L"Z:\\元数据窗口😀.pmx"),
                  "stable metadata window changed identities or could not read owned name/path");
            const auto bone = ReadName(scene, NameQuery(model, MMS_SCENE_NAME_BONE));
            const auto attachment = scene.Attachment(accessory);
            Check(!Empty(bone.info.element) && Same(attachment.parentObject, model) &&
                  Same(attachment.parentBone, bone.info.element) && attachment.parentBoneIndex == 0,
                  "stable metadata scope replaced the real source identities");
            auto wrongGeneration = model; ++wrongGeneration.generation;
            scene.RejectPath(wrongGeneration, MMS_E_STALE);
            scene.RejectName(NameQuery(wrongGeneration, MMS_SCENE_NAME_OBJECT), MMS_E_STALE);
            scene.RejectRead(list.revision + 1, MMS_OBJECT_MODEL, 0, 1, MMS_E_STALE);
            MmsSceneQueryV1 query{Header<MmsSceneQueryV1>()};
            query.stage = MMS_STAGE_BIND; query.flags = MMS_SCENE_CURRENT_TIME;
            auto snapshot = Sentinel<MmsSnapshotV1>(); const auto originalSnapshot = snapshot;
            Check(scene.api.acquire(scene.api.context, &query, &snapshot) == MMS_E_NOT_READY &&
                  BytesEqual(snapshot, originalSnapshot) && !scene.store->HasLeases(scene.client),
                  "metadata scope authorized a scene snapshot during full mutation");
            scene.app->sceneRecoveryPending = true; rejectAll();
            Check(SceneMetadataReadAllowed(*scene.app), "recovery unexpectedly altered the host declaration");
            scene.app->sceneRecoveryPending = false;
            scene.client.stopping = true; rejectAll(); scene.client.stopping = false;
            auto otherList = Sentinel<MmsSceneObjectListV1>(); const auto originalOther = otherList;
            Check(otherApi.describeLiveObjects(otherApi.context, &otherList) == MMS_E_NOT_READY &&
                  BytesEqual(otherList, originalOther), "outer app scope enabled unrelated blocked metadata");
            {
                ScopedSceneMetadataRead nested(*other);
                Check(!SceneMetadataReadAllowed(scene.app.get()) && SceneMetadataReadAllowed(*other),
                      "nested different-app permission did not replace the current app");
                rejectAll();
                Check(otherApi.describeLiveObjects(otherApi.context, &otherList) == MMS_OK &&
                      otherList.models == 0 && otherList.accessories == 0,
                      "nested second app could not prepare its stable empty metadata");
                unchangedFlags();
            }
            Check(SceneMetadataReadAllowed(*scene.app) && !SceneMetadataReadAllowed(other.get()) &&
                  ReadSourcePath(scene, model) == Utf8(L"Z:\\元数据窗口😀.pmx"),
                  "nested metadata scope failed to restore its outer app");
            otherList = originalOther;
            Check(otherApi.describeLiveObjects(otherApi.context, &otherList) == MMS_E_NOT_READY &&
                  BytesEqual(otherList, originalOther), "second app retained nested permission");
            struct ScopeException {};
            try { ScopedSceneMetadataRead nested(*other); throw ScopeException{}; }
            catch (const ScopeException&) {}
            Check(SceneMetadataReadAllowed(*scene.app) && !SceneMetadataReadAllowed(other.get()),
                  "exception did not restore the outer metadata declaration");
            bool inherited = true, restoredWorker = true;
            std::array<MmsResult, 3> results{};
            auto threadList = Sentinel<MmsSceneObjectListV1>(); const auto beforeList = threadList;
            auto threadName = Sentinel<MmsSceneNameInfoV1>(); const auto beforeName = threadName;
            auto threadPath = Sentinel<MmsSceneSourcePathInfoV1>(); const auto beforePath = threadPath;
            std::array<char, 128> nameBuffer, pathBuffer; nameBuffer.fill('@'); pathBuffer.fill('@');
            const auto beforeNameBuffer = nameBuffer, beforePathBuffer = pathBuffer;
            std::thread worker([&] {
                inherited = SceneMetadataReadAllowed(*scene.app);
                {
                    // Even a host declaration on a foreign thread cannot
                    // grant ownership of this scene service to that thread.
                    ScopedSceneMetadataRead workerDeclaration(*scene.app);
                    auto nameQuery = NameQuery(model, MMS_SCENE_NAME_OBJECT);
                    results[0] = scene.api.describeLiveObjects(scene.api.context, &threadList);
                    results[1] = scene.api.readName(scene.api.context, &nameQuery, &threadName, nameBuffer.data(), nameBuffer.size());
                    results[2] = scene.api.readSourcePath(scene.api.context, model, &threadPath, pathBuffer.data(), pathBuffer.size());
                }
                restoredWorker = SceneMetadataReadAllowed(*scene.app);
            });
            worker.join();
            Check(!inherited && !restoredWorker && SceneMetadataReadAllowed(*scene.app) &&
                  results[0] == MMS_E_THREAD && results[1] == MMS_E_THREAD && results[2] == MMS_E_THREAD &&
                  BytesEqual(threadList, beforeList) && BytesEqual(threadName, beforeName) && BytesEqual(threadPath, beforePath) &&
                  nameBuffer == beforeNameBuffer && pathBuffer == beforePathBuffer,
                  "metadata scope leaked across threads or bypassed owner-thread output protection");
            unchangedFlags();
            Check(!scene.store->HasLeases(scene.client), "stable metadata scope retained snapshot geometry");
        }
        Check(!SceneMetadataReadAllowed(*scene.app) && !SceneMetadataReadAllowed(*other), "metadata declaration survived its scope");
        unchangedFlags(); rejectAll();
        struct ScopeException {};
        try { ScopedSceneMetadataRead declaration(*scene.app); throw ScopeException{}; }
        catch (const ScopeException&) {}
        Check(!SceneMetadataReadAllowed(*scene.app), "exception retained full-mutation metadata permission");
        unchangedFlags(); rejectAll();
    }
    Check(!scene.app->SceneMutationInProgress() && scene.app->WindowLayoutReady() &&
          !SceneMetadataReadAllowed(*scene.app) && ReadSourcePath(scene, model) == Utf8(L"Z:\\元数据窗口😀.pmx"),
          "normal metadata readiness did not recover after the full mutation ended");
    otherClient.store.store(nullptr); otherStore.reset();
}

void BindProbe() {
    Scene scene;
    auto& api = scene.api;
    Check(api.queryRevisions != nullptr, "missing revision query");
    auto* model = scene.modelA.get();
    const auto object = SceneObjectIdentity(model);
    const auto sibling = SceneObjectIdentity(scene.modelB.get());
    const auto accessory = SceneObjectIdentity(&scene.accessoryA);
    mdl::PmdVertex vertices[3]{};
    uint16_t indices[6]{0, 0, 1, 0, 2, 0};
    mdl::ModelMaterialRecord material{};
    material.faceVertexCount = 3;
    model->vertexCount = 3; model->rawVertices = vertices;
    model->indexCount = 3; model->indices = indices;
    model->materialCount = 1; model->materials = &material;
    constexpr uint64_t channels = MMS_CHANNEL_MESH | MMS_CHANNEL_BINDING | MMS_CHANNEL_MATERIALS |
        MMS_CHANNEL_TEXTURES | MMS_CHANNEL_BONES | MMS_CHANNEL_DRAW_ORDER;
    const auto acquire = [&](MmsObjectRef selected, uint64_t mask, MmsResult expected = MMS_OK) {
        MmsSceneQueryV1 query{Header<MmsSceneQueryV1>()};
        query.flags = MMS_SCENE_CURRENT_TIME;
        query.channels = mask;
        query.objects = {&selected, 1, sizeof(selected), 1};
        MmsSnapshotV1 snapshot{};
        Check(api.acquire(api.context, &query, &snapshot) == expected, "unexpected probe baseline status");
        if (!expected) api.release(api.context, snapshot.handle);
    };
    const auto probe = [&](MmsObjectRef ref, uint32_t slot, MmsResult expected = MMS_OK,
                           uint32_t kind = MMS_OBJECT_MODEL) {
        auto value = Sentinel<MmsSceneRevisionsV1>();
        const auto before = value;
        MmsResult result;
        {
            AllocationFault noAllocation(0);
            result = api.queryRevisions(api.context, ref, kind, slot, &value);
        }
        Check(result == expected && (!result || BytesEqual(value, before)), "revision probe modified failure output or allocated");
        return value;
    };
    probe(object, 2, MMS_E_NOT_READY);
    acquire(object, MMS_CHANNEL_BONES);
    const auto metadata = probe(object, 2);
    Check(!(metadata.observedChannels & MMS_CHANNEL_MESH) && !metadata.vertexRevision &&
          !metadata.topologyRevision && !metadata.textureRevision, "unread geometry advertised as captured");
    acquire(object, channels);
    const auto initial = probe(object, 2);
    Check((initial.observedChannels & channels) == channels && !initial.dirtyChannels &&
          initial.vertexRevision && initial.topologyRevision && initial.bindingRevision && initial.textureRevision &&
          initial.meshRevision == metadata.meshRevision, "first geometry observation missed detail keys");
    const auto other = probe(sibling, 7);
    probe(object, 7, MMS_E_STALE);
    probe(accessory, 1, MMS_OK, MMS_OBJECT_ACCESSORY);
    scene.accessoryA.visible ^= 1;
    Check(probe(accessory, 1, MMS_OK, MMS_OBJECT_ACCESSORY).dirtyChannels == MMS_CHANNEL_DRAW_ORDER,
          "live accessory visibility did not invalidate metadata");
    scene.app->sceneRecoveryPending = true;
    probe(object, 2, MMS_E_NOT_READY);
    scene.app->sceneRecoveryPending = false;

    // The query must not walk independent model storage, even when a full capture would fail.
    scene.modelB->boneTable = nullptr;
    Check(BytesEqual(initial, probe(object, 2)), "unrelated broken bone table affected a single-slot probe");
    scene.modelB->boneTable = scene.bonesB.data();
    vertices[0].position[2] = 3;
    InvalidateSceneBind(model, MMS_CHANNEL_MESH);
    Check(probe(object, 2).dirtyChannels == MMS_CHANNEL_MESH && BytesEqual(other, probe(sibling, 7)),
          "source write did not isolate dirty mask");
    auto stale = object; ++stale.generation;
    acquire(stale, channels, MMS_E_STALE);
    acquire(sibling, MMS_CHANNEL_BONES);
    model->rawVertices = nullptr;
    acquire(object, channels, MMS_E_NOT_READY);
    model->rawVertices = vertices;
    Check(probe(object, 2).dirtyChannels == MMS_CHANNEL_MESH, "partial or rejected capture acknowledged a pending write");
    acquire(object, channels);
    const auto moved = probe(object, 2);
    Check(!moved.dirtyChannels && moved.vertexRevision > initial.vertexRevision &&
          moved.topologyRevision == initial.topologyRevision && moved.bindingRevision == initial.bindingRevision,
          "vertex change advanced topology or bindings");
    std::swap(indices[0], indices[2]);
    acquire(object, channels);
    const auto flipped = probe(object, 2);
    Check(flipped.topologyRevision > moved.topologyRevision && flipped.vertexRevision == moved.vertexRevision,
          "index-only edit did not isolate topology");
    vertices[0].weightPercent = 25;
    InvalidateSceneBind(model, MMS_CHANNEL_BINDING);
    acquire(object, MMS_CHANNEL_MESH);
    Check(probe(object, 2).dirtyChannels == MMS_CHANNEL_BINDING, "mesh-only refresh swallowed a weight edit");
    acquire(object, MMS_CHANNEL_BINDING);
    const auto bound = probe(object, 2);
    Check(!bound.dirtyChannels && bound.bindingRevision > flipped.bindingRevision && bound.meshRevision > flipped.meshRevision &&
          bound.topologyRevision == flipped.topologyRevision && bound.vertexRevision == flipped.vertexRevision,
          "binding-only edit confused mesh detail keys");
    InvalidateTextureLookup();
    Check(probe(object, 2).dirtyChannels == MMS_CHANNEL_TEXTURES, "texture generation not visible without acquire");
    acquire(object, MMS_CHANNEL_MATERIALS);
    Check(probe(object, 2).dirtyChannels == MMS_CHANNEL_TEXTURES, "material read swallowed a cache invalidation");
    acquire(object, MMS_CHANNEL_TEXTURES);
    Check(!probe(object, 2).dirtyChannels, "texture refresh left cache dirty");

    mdl::PmdVertex newVertices[3];
    std::copy_n(vertices, 3, newVertices);
    newVertices[0].weightPercent = 75;
    model->rawVertices = newVertices;
    acquire(object, MMS_CHANNEL_MESH);
    Check(probe(object, 2).dirtyChannels == MMS_CHANNEL_BINDING,
          "mesh refresh swallowed a binding change from a replaced vertex buffer");
    acquire(object, MMS_CHANNEL_BINDING);
    Check(probe(object, 2).bindingRevision > bound.bindingRevision && !probe(object, 2).dirtyChannels,
          "replacement weight was not observed");

    model->boneTable = scene.changedBones.data();
    acquire(object, MMS_CHANNEL_BONES);
    Check(probe(object, 2).dirtyChannels == MMS_CHANNEL_BINDING,
          "bone refresh swallowed a binding dependency on the previous bone table");
    acquire(object, MMS_CHANNEL_BINDING);
    mdl::ModelMaterialRecord newMaterial = material;
    model->materials = &newMaterial;
    acquire(object, MMS_CHANNEL_MATERIALS);
    Check(probe(object, 2).dirtyChannels == (MMS_CHANNEL_MESH | MMS_CHANNEL_TEXTURES),
          "material refresh swallowed triangle and texture dependencies");
    acquire(object, MMS_CHANNEL_MESH);
    Check(probe(object, 2).dirtyChannels == MMS_CHANNEL_TEXTURES, "triangle refresh cleared texture dependency");
    acquire(object, MMS_CHANNEL_TEXTURES);
    Check(!probe(object, 2).dirtyChannels, "refresh did not consume pending table changes");

    const auto before = probe(object, 2);
    { auto cancelled = PrepareObjectPresence(model, object.id, false); }
    Check(BytesEqual(before, probe(object, 2)), "cancelled deletion invalidated a published revision");
    PrepareObjectPresence(model, object.id, false)->Publish();
    probe(object, 2, MMS_E_STALE);
    PrepareObjectPresence(model, object.id, true)->Publish();
    probe(object, 2, MMS_E_STALE);
    const auto restored = SceneObjectIdentity(model);
    acquire(restored, channels);
    Check(probe(restored, 2).meshRevision > before.meshRevision, "restored generation reused retired stamps");
    scene.app->ModelSlot(2) = reinterpret_cast<unsigned char*>(scene.replacementModel.get());
    probe(restored, 2, MMS_E_STALE);
    scene.app->ModelSlot(2) = reinterpret_cast<unsigned char*>(model);
    ForgetSceneObject(model);
    probe(restored, 2, MMS_E_NOT_READY);
    const auto replacement = SceneObjectIdentity(model);
    acquire(replacement, channels);
    probe(restored, 2, MMS_E_STALE);
    scene.app->AdvanceSceneGeneration();
    probe(replacement, 2, MMS_E_NOT_READY);
    Check(!scene.store->HasLeases(scene.client), "probe retained a lease");
}

void SparseVertexIdentities() {
    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::PmdVertex input[5]{};
    model->boneCount = 1;
    model->vertexCount = uint32_t(std::size(input));
    model->rawVertices = input;
    SceneIdentity ids;
    const auto odd = ids.Element(model.get(), MMS_CHANNEL_MESH, 1);
    const auto last = ids.Element(model.get(), MMS_CHANNEL_MESH, 4);
    ids.Element(model.get(), MMS_CHANNEL_MATERIALS, 0);
    const auto capture = [&] {
        SceneData data;
        SceneData::Channels record;
        GeometryDigests digests;
        Check(CaptureBindGeometry(ids, data, record, model.get(), MMS_OBJECT_MODEL, MMS_CHANNEL_MESH, digests) == MMS_OK,
              "capture mesh with holes in its vertex identity table");
        const auto& span = record.values.at(MMS_CHANNEL_MESH);
        const auto& mesh = *static_cast<const MmsMeshV1*>(span.data);
        Check(mesh.vertices.count == std::size(input), "wrong sparse mesh size");
        const auto* vertices = static_cast<const MmsVertexV1*>(mesh.vertices.data);
        std::array<MmsId, std::size(input)> result{};
        for (uint32_t i = 0; i < result.size(); ++i) {
            result[i] = vertices[i].sourceVertex;
            Check(!Empty(result[i]) && Same(result[i], ids.Element(model.get(), MMS_CHANNEL_MESH, i)),
                  "sparse traversal returned an adjacent vertex ID");
        }
        return result;
    };
    const auto first = capture();
    Check(Same(odd, first[1]) && Same(last, first[4]) && BytesEqual(first, capture()),
          "filling missing vertex IDs replaced existing IDs");
}

void BindOrderAcrossKinds() {
    Scene scene;
    auto& api = scene.api;
    scene.modelA->comboSelIndex = 1;
    scene.modelB->comboSelIndex = 2;
    scene.modelB->boneTable = nullptr; // DRAW_ORDER must not need even selected bones.
    scene.accessoryA.order = 0;
    scene.accessoryB.order = 1;
    scene.app->AccessoryRenderSplitOrder() = 2;
    const auto a = SceneObjectIdentity(scene.modelA.get());
    const auto b = SceneObjectIdentity(scene.modelB.get());
    const auto x = SceneObjectIdentity(&scene.accessoryA);
    const auto capture = [&](const MmsObjectRef* filter = nullptr) {
        MmsSceneQueryV1 query{Header<MmsSceneQueryV1>()};
        query.flags = MMS_SCENE_CURRENT_TIME;
        query.channels = MMS_CHANNEL_DRAW_ORDER;
        if (filter) query.objects = {filter, 1, sizeof(*filter), 1};
        MmsSnapshotV1 snapshot{};
        Check(api.acquire(api.context, &query, &snapshot) == MMS_OK, "capture draw order without bones");
        return snapshot.handle;
    };
    const auto rank = [&](MmsHandle handle, MmsObjectRef object) {
        MmsSpan span{};
        Check(api.readChannel(api.context, handle, object, MMS_CHANNEL_DRAW_ORDER, &span) == MMS_OK &&
              span.count == 1 && span.stride == sizeof(MmsDrawOrderV1), "read draw order row");
        return static_cast<const MmsDrawOrderV1*>(span.data)->rank;
    };
    const auto probe = [&](MmsObjectRef object, uint32_t kind, uint32_t slot) {
        MmsSceneRevisionsV1 result{Header<MmsSceneRevisionsV1>()};
        Check(api.queryRevisions(api.context, object, kind, slot, &result) == MMS_OK &&
              result.observedChannels == MMS_CHANNEL_DRAW_ORDER, "draw-only query claimed other channels");
        return result;
    };
    const auto held = capture();
    const auto initial = probe(a, MMS_OBJECT_MODEL, 2);
    Check(rank(held, a) == 3 && rank(held, x) == 1 && !initial.dirtyChannels, "initial order");
    scene.app->AccessorySlot(9) = nullptr;
    RefreshSceneBindCounts(*scene.app);
    Check(probe(a, MMS_OBJECT_MODEL, 2).dirtyChannels == MMS_CHANNEL_DRAW_ORDER &&
          !probe(x, MMS_OBJECT_ACCESSORY, 1).dirtyChannels, "accessory removal missed model rank");
    api.release(api.context, capture(&b));
    Check(probe(a, MMS_OBJECT_MODEL, 2).dirtyChannels == MMS_CHANNEL_DRAW_ORDER,
          "sibling capture cleared a pending rank");
    auto handle = capture(&a);
    const auto current = probe(a, MMS_OBJECT_MODEL, 2);
    Check(rank(handle, a) == 2 && !current.dirtyChannels &&
          current.structureRevision > initial.structureRevision, "model rank was not refreshed");
    api.release(api.context, handle);

    scene.app->AccessoryRenderSplitOrder() = 0;
    handle = capture();
    Check(rank(handle, x) == 3, "accessory not ordered after both models");
    scene.app->ModelSlot(7) = nullptr;
    RefreshSceneBindCounts(*scene.app);
    Check(probe(x, MMS_OBJECT_ACCESSORY, 1).dirtyChannels == MMS_CHANNEL_DRAW_ORDER &&
          !probe(a, MMS_OBJECT_MODEL, 2).dirtyChannels, "model removal missed accessory rank");
    const auto updated = capture(&x);
    Check(rank(updated, x) == 2 && !probe(x, MMS_OBJECT_ACCESSORY, 1).dirtyChannels &&
          rank(handle, x) == 3 && rank(held, a) == 3 && rank(held, x) == 1, "cross-kind refresh changed a lease");
    api.release(api.context, updated);
    api.release(api.context, handle);
    api.release(api.context, held);
}

void FilteredBindSnapshots() {
    Scene scene;
    auto& api = scene.api;
    const auto a = SceneObjectIdentity(scene.modelA.get());
    const auto b = SceneObjectIdentity(scene.modelB.get());
    const auto accessory = SceneObjectIdentity(&scene.accessoryA);
    const MmsSpan onlyA{&a, 1, sizeof(a), 1};
    const auto acquire = [&](MmsSpan filter, uint64_t channels, MmsSnapshotV1& snapshot) {
        MmsSceneQueryV1 query{Header<MmsSceneQueryV1>()};
        query.flags = MMS_SCENE_CURRENT_TIME;
        query.channels = channels;
        query.objects = filter;
        return api.acquire(api.context, &query, &snapshot);
    };
    const auto probe = [&](MmsObjectRef object, uint32_t slot) {
        MmsSceneRevisionsV1 stamps{Header<MmsSceneRevisionsV1>()};
        Check(api.queryRevisions(api.context, object, MMS_OBJECT_MODEL, slot, &stamps) == MMS_OK,
              "filtered capture lost the published model baseline");
        return stamps;
    };
    const auto reject = [&](MmsObjectRef ref, MmsResult expected) {
        auto snapshot = Sentinel<MmsSnapshotV1>();
        const auto before = snapshot;
        Check(acquire({&ref, 1, sizeof(ref), 1}, MMS_CHANNEL_BONES, snapshot) == expected &&
              BytesEqual(snapshot, before), "rejected filtered capture changed the output or returned the wrong error");
    };
    // Saving normally registers every bone. Hide B's bone count only while
    // inspecting the persisted IDs so the inspection cannot populate B.
    const auto registered = [&] {
        const auto count = scene.modelB->boneCount;
        scene.modelB->boneCount = 0;
        pmm_extension::Document document;
        SaveSceneIdentity(*scene.app, document);
        scene.modelB->boneCount = count;
        Check(document.records.size() == 1, "missing identity record for filter check");
        return document.records.front().value;
    };
    const auto initialIds = registered();
    scene.modelB->boneTable = nullptr;
    std::memset(scene.accessoryA.name, 'x', sizeof(scene.accessoryA.name));
    MmsSnapshotV1 held{};
    Check(acquire(onlyA, MMS_CHANNEL_BONES | MMS_CHANNEL_DRAW_ORDER, held) == MMS_OK,
          "cold filter touched unavailable sibling bones or invalid accessory text");
    MmsSpan objects{}, bones{};
    Check(api.objects(api.context, held.handle, &objects) == MMS_OK && objects.count == 1 &&
          objects.stride == sizeof(MmsObjectV1) && Same(static_cast<const MmsObjectV1*>(objects.data)->object, a),
          "single-object filter exposed other rows");
    Check(api.readChannel(api.context, held.handle, a, MMS_CHANNEL_BONES, &bones) == MMS_OK &&
          bones.count == 1 && bones.stride == sizeof(MmsBoneV1), "missing selected bone in cold snapshot");
    const auto* original = static_cast<const MmsBoneV1*>(bones.data);
    const auto originalId = original->id;
    MmsSpan denied{};
    Check(api.readChannel(api.context, held.handle, b, MMS_CHANNEL_BONES, &denied) == MMS_E_NOT_FOUND &&
          api.readChannel(api.context, held.handle, accessory, MMS_CHANNEL_DRAW_ORDER, &denied) == MMS_E_NOT_FOUND,
          "filtered snapshot leaked an unselected channel");
    Check(registered() == initialIds, "filtered capture implicitly registered sibling bone identities");
    reject(b, MMS_E_NOT_READY);
    reject(accessory, MMS_E_NOT_READY);
    scene.modelB->boneTable = scene.bonesB.data();
    scene.accessoryA.name[0] = 0;

    struct Padded { MmsObjectRef object; uint64_t padding; };
    const Padded reverse[]{{b, UINT64_MAX}, {a, UINT64_MAX}};
    MmsSnapshotV1 pair{};
    Check(acquire({reverse, 2, sizeof(Padded), 1}, MMS_CHANNEL_BONES, pair) == MMS_OK &&
          api.objects(api.context, pair.handle, &objects) == MMS_OK && objects.count == 2 &&
          objects.stride == sizeof(MmsObjectV1), "padded object selection failed");
    const auto* rows = static_cast<const MmsObjectV1*>(objects.data);
    Check(Same(rows[0].object, a) && Same(rows[1].object, b), "filter order replaced native scene order");
    api.release(api.context, pair.handle);

    scene.bonesB[0].position[2] = 11.f;
    InvalidateSceneBind(scene.modelB.get(), MMS_CHANNEL_BONES);
    const auto pending = probe(b, 7);
    Check((pending.observedChannels & pending.dirtyChannels & MMS_CHANNEL_BONES) != 0,
          "sibling bone edit was not pending");
    scene.modelB->boneTable = nullptr;
    std::memset(scene.accessoryA.name, 'y', sizeof(scene.accessoryA.name));
    MmsSnapshotV1 warm{};
    Check(acquire(onlyA, MMS_CHANNEL_DRAW_ORDER, warm) == MMS_OK,
          "warm draw-order filter revisited invalid sibling metadata");
    api.release(api.context, warm.handle);
    scene.modelB->boneTable = scene.bonesB.data();
    scene.accessoryA.name[0] = 0;
    Check(BytesEqual(pending, probe(b, 7)), "unrelated filter consumed a pending sibling edit");

    const auto priorA = probe(a, 2);
    auto rejected = Sentinel<MmsSnapshotV1>();
    const auto before = rejected;
    scene.app->ModelSlot(4) = scene.app->ModelSlot(2);
    const auto duplicate = acquire(onlyA, MMS_CHANNEL_BONES, rejected);
    scene.app->ModelSlot(4) = nullptr;
    Check(duplicate != MMS_OK && BytesEqual(rejected, before) && BytesEqual(priorA, probe(a, 2)) &&
          BytesEqual(pending, probe(b, 7)), "duplicate native token published a partial baseline");
    scene.bonesA[0].position[0] = 17.f;
    Check(acquire({}, MMS_CHANNEL_BONES, warm) == MMS_OK, "full capture failed after duplicate removal");
    const auto refreshed = probe(b, 7);
    Check(!(refreshed.dirtyChannels & MMS_CHANNEL_BONES) && refreshed.structureRevision > pending.structureRevision &&
          probe(a, 2).structureRevision > priorA.structureRevision, "full capture missed deferred bone edits");
    Check(Same(original->id, originalId) && original->world[12] == 0.f, "filtered lease changed after full refresh");
    api.release(api.context, warm.handle);
    api.release(api.context, held.handle);
    Check(!scene.store->HasLeases(scene.client), "filtered capture retained a lease");
}

void BindChannelRevisions() {
    mdl::PmdVertex vertices[2]{};
    mdl::ModelMaterialRecord materials[2]{};
    Scene scene;
    scene.app->AccessorySlot(1) = scene.app->AccessorySlot(9) = nullptr;
    unsigned i = 0;
    for (auto* model : {scene.modelA.get(), scene.modelB.get()}) {
        model->vertexCount = model->materialCount = 1;
        model->indexCount = 0;
        model->loadComplete = 1;
        model->rawVertices = &vertices[i];
        model->materials = &materials[i++];
    }
    auto& api = scene.api;
    constexpr uint64_t channels = MMS_CHANNEL_MESH | MMS_CHANNEL_BINDING | MMS_CHANNEL_MATERIALS |
                                  MMS_CHANNEL_TEXTURES | MMS_CHANNEL_DRAW_ORDER;
    MmsSceneQueryV1 query{Header<MmsSceneQueryV1>()};
    query.stage = MMS_STAGE_BIND; query.flags = MMS_SCENE_CURRENT_TIME;
    const auto read = [&](MmsHandle handle, size_t count) {
        MmsSpan objects{};
        Check(api.objects(api.context, handle, &objects) == MMS_OK && objects.count == count &&
              objects.stride == sizeof(MmsObjectV1), "read bind revision rows");
        return static_cast<const MmsObjectV1*>(objects.data);
    };
    using Stamps = std::array<uint64_t, 4>;
    const auto stamps = [](const MmsObjectV1& row) -> Stamps {
        return {row.structureRevision, row.meshRevision, row.materialRevision, row.poseRevision};
    };
    const auto capture = [&](uint64_t mask, const MmsObjectRef* only = nullptr) {
        query.channels = mask;
        query.objects = only ? MmsSpan{only, 1, sizeof(*only), 1} : MmsSpan{};
        MmsSnapshotV1 snapshot{Header<MmsSnapshotV1>()};
        Check(api.acquire(api.context, &query, &snapshot) == MMS_OK, "acquire bind revision snapshot");
        const auto* rows = read(snapshot.handle, only ? 1 : 2);
        if (only) Check(Same(rows[0].object, *only), "filtered bind snapshot changed identity");
        std::array<Stamps, 2> result{stamps(rows[0]), only ? Stamps{} : stamps(rows[1])};
        api.release(api.context, snapshot.handle);
        return result;
    };

    query.channels = MMS_CHANNEL_BONES;
    MmsSnapshotV1 held{Header<MmsSnapshotV1>()};
    Check(api.acquire(api.context, &query, &held) == MMS_OK, "hold metadata-only bind snapshot");
    const auto* initial = read(held.handle, 2);
    const auto a = initial[0].object, b = initial[1].object;
    auto expected = capture(channels);
    Check(stamps(initial[0]) == expected[0] && stamps(initial[1]) == expected[1],
          "first observation of extra channels changed bind revisions");
    const auto changed = [&](size_t channel, const char* message) {
        const auto next = capture(channels);
        Check(next[0][channel] > expected[0][channel], message);
        expected[0][channel] = next[0][channel];
        Check(next == expected, message);
    };
    vertices[0].position[0] = 3.f;
    Check(capture(channels, &b)[0] == expected[1], "filtered sibling invalidated by an unobserved vertex");
    changed(1, "a vertex edit must advance only the edited model's mesh revision");
    materials[0].diffuse[0] = .75f;
    Check(capture(MMS_CHANNEL_MESH, &a)[0] == expected[0], "mesh query lost the material baseline");
    changed(2, "a material edit must advance only the edited model's material revision");
    strcpy_s(scene.modelA->name, "renamed");
    changed(0, "model rename changed unrelated revisions");
    scene.modelA->loadComplete = 0;
    changed(0, "visibility change altered unrelated revisions");
    scene.bonesA[0].position[1] = 2.f;
    changed(0, "bind bone change altered unrelated revisions");
    ++scene.modelA->comboSelIndex;
    changed(0, "draw order change altered unrelated revisions");

    // Reject B after A's candidate has already been captured, then revert A.
    vertices[0].position[0] = 9.f;
    scene.modelB->rawVertices = nullptr;
    auto rejected = Sentinel<MmsSnapshotV1>(); const auto before = rejected;
    Check(api.acquire(api.context, &query, &rejected) == MMS_E_NOT_READY && BytesEqual(rejected, before),
          "invalid sibling mesh published a partial snapshot");
    scene.modelB->rawVertices = &vertices[1];
    vertices[0].position[0] = 3.f;
    Check(capture(channels) == expected, "failed acquisition changed a channel baseline");

    // This rejection happens in the store after the host captured both rows.
    MmsObjectRef filter[] = {a, b};
    ++filter[1].generation;
    query.objects = {filter, 2, sizeof(MmsObjectRef), 1};
    materials[0].diffuse[0] = .25f;
    Check(api.acquire(api.context, &query, &rejected) == MMS_E_STALE && BytesEqual(rejected, before),
          "stale selection exposed a partial snapshot");
    materials[0].diffuse[0] = .75f;
    Check(capture(channels) == expected, "rejected selection committed a material baseline");

    ForgetSceneObject(scene.modelA.get());
    const auto replacement = SceneObjectIdentity(scene.modelA.get());
    const auto reused = capture(channels);
    Check(!Same(a, replacement) && reused[0][1] != expected[0][1] && reused[1] == expected[1],
          "a reused native address inherited revisions or invalidated its sibling");
    const auto* old = read(held.handle, 2);
    Check(Same(old[0].object, a) && old[0].meshRevision < expected[0][1] &&
          old[0].materialRevision < expected[0][2] && stamps(old[1]) == expected[1],
          "later captures rewrote a held bind snapshot");
    api.release(api.context, held.handle);
}

void NamesWithoutPriorLiveEnumeration() {
    NamePreferences preferences;
    {
        Scene scene;
        strcpy_s(scene.modelA->name, "snapshot-model");
        strcpy_s(scene.bonesA[0].name, "snapshot-bone");
        MmsSceneQueryV1 query{Header<MmsSceneQueryV1>()};
        query.stage = MMS_STAGE_BIND; query.flags = MMS_SCENE_CURRENT_TIME; query.channels = MMS_CHANNEL_BONES;
        MmsSnapshotV1 snapshot{Header<MmsSnapshotV1>()};
        Check(scene.api.acquire(scene.api.context, &query, &snapshot) == MMS_OK,
              "capture native reference before any live enumeration");
        MmsSpan objects{}, bones{};
        Check(scene.api.objects(scene.api.context, snapshot.handle, &objects) == MMS_OK &&
              objects.count && objects.stride == sizeof(MmsObjectV1), "read source snapshot objects");
        const auto object = static_cast<const MmsObjectV1*>(objects.data)[0].object;
        Check(scene.api.readChannel(scene.api.context, snapshot.handle, object, MMS_CHANNEL_BONES, &bones) == MMS_OK &&
              bones.count == 1 && bones.stride == sizeof(MmsBoneV1), "read source snapshot bone identity");
        const auto bone = static_cast<const MmsBoneV1*>(bones.data)[0].id;
        scene.api.release(scene.api.context, snapshot.handle);
        auto nameQuery = NameQuery(object, MMS_SCENE_NAME_BONE); nameQuery.expectedElement = bone;
        const auto name = ReadName(scene, nameQuery);
        Check(name.text == "snapshot-bone" && Same(name.info.element, bone) &&
              !scene.store->HasLeases(scene.client),
              "snapshot-native reference could not read a name without explicit live enumeration");
    }
    {
        Scene scene;
        strcpy_s(scene.modelA->name, "direct-native-model");
        const auto original = SceneObjectIdentity(scene.modelA.get());
        Check(ReadName(scene, NameQuery(original, MMS_SCENE_NAME_OBJECT)).text == "direct-native-model",
              "native identity requires a prior explicit live enumeration");
        // An unrelated incomplete record would make structural discovery fail.
        // A still-current cached object's name does not need that full scan.
        scene.modelB->boneTable = nullptr;
        Check(ReadName(scene, NameQuery(original, MMS_SCENE_NAME_OBJECT)).text == "direct-native-model",
              "valid name lookup unnecessarily rediscovered unrelated scene records");
        scene.modelB->boneTable = scene.bonesB.data();
        strcpy_s(scene.replacementModel->name, "new-import");
        scene.app->ModelSlot(2) = reinterpret_cast<unsigned char*>(scene.replacementModel.get());
        const auto imported = SceneObjectIdentity(scene.replacementModel.get());
        Check(ReadName(scene, NameQuery(imported, MMS_SCENE_NAME_OBJECT)).text == "new-import",
              "newly imported native reference could not prepare its own metadata");
        scene.RejectName(NameQuery(original, MMS_SCENE_NAME_OBJECT), MMS_E_NOT_FOUND);
        auto wrongGeneration = imported; ++wrongGeneration.generation;
        scene.RejectName(NameQuery(wrongGeneration, MMS_SCENE_NAME_OBJECT), MMS_E_STALE);
        scene.app->AdvanceSceneGeneration(); ResetSceneIdentity();
        const auto reopened = SceneObjectIdentity(scene.replacementModel.get());
        Check(!Same(reopened, imported) &&
              ReadName(scene, NameQuery(reopened, MMS_SCENE_NAME_OBJECT)).text == "new-import",
              "scene reload native reference required explicit enumeration or revived its old generation");
        scene.RejectName(NameQuery(imported, MMS_SCENE_NAME_OBJECT), MMS_E_NOT_FOUND);
        Check(!scene.store->HasLeases(scene.client), "standalone name lookup retained a scene snapshot");
    }
}
}

int main() {
    try {
        DiscoveryAndValidation();
        LiveDraftParentsAndAllocationFreeReads();
        ServiceGates();
        StructuralChangesAndRejections();
        IdentityRetirementAndSceneReplacement();
        PreparationAllocationFailures();
        LiveNamesAndStableSourceElements();
        NameFailuresPreserveAllOutputs();
        FullFixedNamesRemainBounded();
        SourcePathsUseNativeIdentityAndLiveMetadata();
        ScopedStableMetadataReadsDuringFullMutation();
        NamesWithoutPriorLiveEnumeration();
        BindChannelRevisions();
        BindProbe();
        SparseVertexIdentities();
        BindOrderAcrossKinds();
        FilteredBindSnapshots();
        std::cout << "scene live host tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        failAfter = -1;
        std::cerr << "scene live host tests failed: " << error.what() << '\n';
        return 1;
    }
}
