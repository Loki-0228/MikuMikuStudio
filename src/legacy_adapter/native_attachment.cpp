#include "native_attachment.hpp"
#include <algorithm>
#include <limits>
#include <unordered_set>
#include <vector>

namespace mikumikustudio::facade_native {
namespace {
bool Same(MmsId a, MmsId b) noexcept { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) noexcept { return Same(a.id, b.id) && a.generation == b.generation; }
bool Empty(MmsId id) noexcept { return !id.lo && !id.hi; }
bool Same(const MmsSceneObjectListV1& a, const MmsSceneObjectListV1& b) noexcept {
    return a.revision == b.revision && a.models == b.models && a.accessories == b.accessories;
}
constexpr uint64_t MaximumObjects = (16u * 1024u * 1024u) / 256u;
template<class T> bool Valid(const T& value) noexcept {
    return value.h.size == sizeof(T) && value.h.major == 1 && value.h.minor == 0;
}
MmsResult Describe(const MmsSceneApiV1& scene, MmsSceneObjectListV1& out) {
    MmsSceneObjectListV1 value{{sizeof(value), 1, 0}};
    if (const auto result = scene.describeLiveObjects(scene.context, &value)) return result;
    if (!Valid(value) || !value.revision) return MMS_E_FAILED;
    if (uint64_t(value.models) + value.accessories > MaximumObjects) return MMS_E_MEMORY;
    out = value; return MMS_OK;
}
bool Counts(const LegacyObjectAliases& aliases, const MmsSceneObjectListV1& list) {
    return aliases.modelCount() == int64_t(list.models) && aliases.accessoryCount() == int64_t(list.accessories);
}
}
size_t AttachmentProjection::IdHash::operator()(MmsId value) const noexcept {
    return size_t(value.lo ^ (value.hi + UINT64_C(0x9e3779b97f4a7c15) + (value.lo << 6) + (value.lo >> 2)));
}
bool AttachmentProjection::IdEqual::operator()(MmsId a, MmsId b) const noexcept { return Same(a, b); }
MmsResult AttachmentProjection::Observe(const MmsSceneApiV1& scene, const LegacyObjectAliases& aliases,
                                        MmsSceneObjectListV1& list) {
    if (const auto result = Describe(scene, list)) return result;
    if (!Counts(aliases, list)) return MMS_E_STALE;
    const auto size = size_t(list.models) + list.accessories;
    // Reuse both buffers after preparation. Sorting fixed-width aliases needs
    // no heap storage, unlike rebuilding a node set on each live read.
    observedAliases_.resize(size); sortedAliases_.resize(size);
    for (uint32_t i = 0; i < list.models; ++i) observedAliases_[i] = aliases.modelId(int(i));
    for (uint32_t i = 0; i < list.accessories; ++i)
        observedAliases_[size_t(list.models) + i] = aliases.accessoryId(int(i));
    std::copy(observedAliases_.begin(), observedAliases_.end(), sortedAliases_.begin());
    std::sort(sortedAliases_.begin(), sortedAliases_.end());
    if ((!sortedAliases_.empty() && !sortedAliases_.front()) ||
        std::adjacent_find(sortedAliases_.begin(), sortedAliases_.end()) != sortedAliases_.end()) return MMS_E_CONFLICT;
    if (!Counts(aliases, list)) return MMS_E_STALE;
    MmsSceneObjectListV1 checked{};
    if (const auto result = Describe(scene, checked)) return result;
    return Same(list, checked) ? MMS_OK : MMS_E_STALE;
}
MmsResult AttachmentProjection::Verify(const MmsSceneApiV1& scene, const LegacyObjectAliases& aliases,
    const MmsSceneObjectListV1& list, const std::vector<uint32_t>& expected) const {
    MmsSceneObjectListV1 checked{};
    if (const auto result = Describe(scene, checked)) return result;
    if (!Same(list, checked) || expected.size() != size_t(list.models) + list.accessories || !Counts(aliases, list))
        return MMS_E_STALE;
    for (uint32_t i = 0; i < list.models; ++i)
        if (aliases.modelId(int(i)) != expected[i]) return MMS_E_STALE;
    for (uint32_t i = 0; i < list.accessories; ++i)
        if (aliases.accessoryId(int(i)) != expected[size_t(list.models) + i]) return MMS_E_STALE;
    if (!Counts(aliases, list)) return MMS_E_STALE;
    if (const auto result = Describe(scene, checked)) return result;
    return Same(list, checked) ? MMS_OK : MMS_E_STALE;
}
MmsResult AttachmentProjection::Refresh(const MmsSceneApiV1& scene, const LegacyObjectAliases& aliases,
                                       const MmsSceneObjectListV1& list) {
    std::vector<MmsSceneLiveObjectV1> models(list.models), accessories(list.accessories);
    if (const auto result = scene.readLiveObjects(scene.context, list.revision, MMS_OBJECT_MODEL,
            0, list.models, models.data())) return result;
    if (const auto result = scene.readLiveObjects(scene.context, list.revision, MMS_OBJECT_ACCESSORY,
            0, list.accessories, accessories.data())) return result;
    decltype(models_) nextModels;
    decltype(accessories_) nextAccessories;
    auto nextAliases = observedAliases_;
    std::unordered_set<MmsId, IdHash, IdEqual> allObjects;
    const auto validate = [&](const MmsSceneLiveObjectV1& object, uint32_t kind, uint32_t alias) {
        return Valid(object) && object.kind == kind && !Empty(object.object.id) && object.object.generation &&
            alias && allObjects.insert(object.object.id).second;
    };
    for (uint32_t i = 0; i < list.models; ++i) {
        const auto alias = nextAliases[i];
        if (!validate(models[i], MMS_OBJECT_MODEL, alias)) return MMS_E_CONFLICT;
        nextModels.emplace(models[i].object.id, ModelAlias{models[i].object, alias, models[i].boneCount, i});
    }
    for (uint32_t i = 0; i < list.accessories; ++i) {
        const auto alias = nextAliases[size_t(list.models) + i];
        if (!validate(accessories[i], MMS_OBJECT_ACCESSORY, alias) || accessories[i].boneCount)
            return MMS_E_CONFLICT;
        nextAccessories.emplace(alias, AccessoryAlias{accessories[i].object, i});
    }
    if (const auto result = Verify(scene, aliases, list, nextAliases)) return result;
    // Publish both directions together. A failed refresh cannot partially
    // replace aliases still needed by a caller's retained legacy identity.
    models_.swap(nextModels); accessories_.swap(nextAccessories); aliases_.swap(nextAliases);
    list_ = list; ready_ = true;
    return MMS_OK;
}
MmsResult AttachmentProjection::Resolve(const MmsSceneApiV1& scene, const LegacyObjectAliases& aliases,
    uint64_t legacyObject, MmsObjectRef& object, uint32_t& kind) {
    if (!Valid(scene)) return MMS_E_VERSION;
    if (!legacyObject || legacyObject > UINT32_MAX) return MMS_E_ARGUMENT;
    if (!scene.describeLiveObjects || !scene.readLiveObjects || !aliases.modelCount ||
        !aliases.accessoryCount || !aliases.accessoryId || !aliases.modelId) return MMS_E_UNSUPPORTED;
    if (reading_) return MMS_E_BUSY;
    reading_ = true;
    struct Guard { bool& busy; ~Guard() { busy = false; } } guard{reading_};
    const auto api = scene;
    const auto legacy = aliases;
    for (unsigned attempt = 0; attempt != 2; ++attempt) {
        MmsSceneObjectListV1 list{};
        auto status = Observe(api, legacy, list);
        if (status == MMS_E_STALE) continue;
        if (status != MMS_OK) return status;
        if (!ready_ || !Same(list_, list) || aliases_ != observedAliases_) {
            status = Refresh(api, legacy, list);
            if (status == MMS_E_STALE) continue;
            if (status != MMS_OK) return status;
        }
        MmsObjectRef selected{};
        uint32_t selectedKind = MMS_OBJECT_ACCESSORY;
        const auto accessory = accessories_.find(uint32_t(legacyObject));
        if (accessory != accessories_.end()) selected = accessory->second.object;
        else {
            selectedKind = MMS_OBJECT_MODEL;
            for (const auto& model : models_) {
                if (model.second.alias == legacyObject) { selected = model.second.object; break; }
            }
        }
        if (Empty(selected.id)) return MMS_E_NOT_FOUND;
        status = Verify(api, legacy, list_, aliases_);
        if (status == MMS_E_STALE) continue;
        if (status != MMS_OK) return status;
        object = selected; kind = selectedKind; return MMS_OK;
    }
    return MMS_E_STALE;
}
MmsResult AttachmentProjection::Read(const MmsSceneApiV1& scene, const LegacyObjectAliases& aliases,
                                    uint64_t legacyAccessory, uint64_t& legacyModel, int32_t& bone) {
    if (!Valid(scene)) return MMS_E_VERSION;
    if (!legacyAccessory || legacyAccessory > UINT32_MAX) return MMS_E_ARGUMENT;
    if (!scene.describeLiveObjects || !scene.readLiveObjects || !scene.readAccessoryAttachment ||
        !aliases.modelCount || !aliases.accessoryCount || !aliases.accessoryId || !aliases.modelId) return MMS_E_UNSUPPORTED;
    if (reading_) return MMS_E_BUSY;
    reading_ = true;
    struct Guard { bool& busy; ~Guard() { busy = false; } } guard{reading_};
    // Own the callback tables across revalidation. A nested read cannot reuse
    // or resize this query's scratch, even from a trusted provider callback.
    const auto api = scene;
    const auto legacy = aliases;
    for (unsigned attempt = 0; attempt != 2; ++attempt) {
        MmsSceneObjectListV1 list{};
        auto status = Observe(api, legacy, list);
        if (status == MMS_E_STALE) continue;
        if (status != MMS_OK) return status;
        if (!ready_ || !Same(list_, list) || aliases_ != observedAliases_) {
            status = Refresh(api, legacy, list);
            if (status == MMS_E_STALE) continue;
            if (status != MMS_OK) return status;
        }
        auto found = accessories_.find(uint32_t(legacyAccessory));
        if (found == accessories_.end()) return MMS_E_NOT_FOUND;
        MmsSceneAttachmentV1 attachment{{sizeof(attachment), 1, 0}};
        const auto result = api.readAccessoryAttachment(api.context, found->second.object, &attachment);
        if (result == MMS_E_STALE || result == MMS_E_NOT_READY || result == MMS_E_NOT_FOUND) continue;
        if (result != MMS_OK) return result;
        if (!Valid(attachment) || attachment.reserved) return MMS_E_FAILED;
        uint64_t model = 0; int32_t index = -1;
        if (Empty(attachment.parentObject.id)) {
            if (attachment.parentObject.generation || !Empty(attachment.parentBone) ||
                attachment.parentBoneIndex != UINT32_MAX) return MMS_E_FAILED;
        } else {
            const auto parent = models_.find(attachment.parentObject.id);
            if (parent == models_.end() || !Same(parent->second.object, attachment.parentObject)) continue;
            if (Empty(attachment.parentBone) || attachment.parentBoneIndex >= parent->second.boneCount ||
                attachment.parentBoneIndex > uint32_t(INT32_MAX)) return MMS_E_FAILED;
            model = parent->second.alias; index = int32_t(attachment.parentBoneIndex);
        }
        // A same-count replacement outside the requested endpoints must also
        // invalidate the result. Describe discovers the whole native table;
        // aliases are separately checked because render proxies can change
        // their IDs without changing the native live-list revision.
        status = Verify(api, legacy, list_, aliases_);
        if (status == MMS_E_STALE) continue;
        if (status != MMS_OK) return status;
        legacyModel = model; bone = index; return MMS_OK;
    }
    return MMS_E_STALE;
}
}
