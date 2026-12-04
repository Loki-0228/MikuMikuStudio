#include "native_scene.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <map>
#include <utility>

namespace mikumikustudio::facade_native {
namespace {
constexpr std::size_t ImageBytes = 1216, ParentOffset = 0x240, BoneOffset = 0x244;
constexpr std::uint32_t Slots = 255, MaximumTokens = 16;
constexpr std::uint64_t MetadataLimit = 16u * 1024u * 1024u;
// Owner-thread use only. Tokens are never reused, including across client
// destruction/recreation while this module remains loaded.
MmsHandle nextToken = 1;
template<class T> MmsHeader Header() noexcept { return {sizeof(T), 1, 0}; }
template<class T> bool Valid(const T& value) noexcept {
    return value.h.size == sizeof(T) && value.h.major == 1 && value.h.minor == 0;
}
bool Same(MmsId a, MmsId b) noexcept { return a.lo == b.lo && a.hi == b.hi; }
bool Same(MmsObjectRef a, MmsObjectRef b) noexcept { return Same(a.id, b.id) && a.generation == b.generation; }
bool Empty(MmsId id) noexcept { return !id.lo && !id.hi; }
bool Less(MmsId a, MmsId b) noexcept { return a.hi < b.hi || (a.hi == b.hi && a.lo < b.lo); }
bool Same(const MmsSceneAttachmentV1& a, const MmsSceneAttachmentV1& b) noexcept {
    return Same(a.parentObject, b.parentObject) && Same(a.parentBone, b.parentBone) &&
        a.parentBoneIndex == b.parentBoneIndex && a.reserved == b.reserved;
}
std::int32_t Integer(const void* image, std::size_t offset) noexcept {
    std::int32_t value; std::memcpy(&value, static_cast<const unsigned char*>(image) + offset, sizeof(value));
    return value;
}
bool Slot(std::int32_t value) noexcept { return value >= 0 && std::uint32_t(value) < Slots; }
struct Model {
    std::int32_t slot = -1;
    MmsObjectRef object{};
    std::vector<MmsId> bones;
};
struct Accessory {
    std::int32_t slot = -1;
    MmsObjectRef object{};
    std::array<unsigned char, ImageBytes> before{};
    MmsSceneAttachmentV1 attachment{};
};
struct Projection {
    MmsHandle source = 0;
    bool active = false, cancelled = false, consumed = false;
    std::uint64_t bytes = sizeof(Projection) + 256;
    std::vector<Model> models;
    std::vector<Accessory> accessories;
};
const Model* FindModel(const Projection& p, std::int32_t slot) noexcept {
    for (const auto& model : p.models) if (model.slot == slot) return &model;
    return nullptr;
}
const Accessory* FindAccessory(const Projection& p, std::int32_t slot) noexcept {
    for (const auto& accessory : p.accessories) if (accessory.slot == slot) return &accessory;
    return nullptr;
}
MmsResult Live(const MmsSceneApiV1& scene, MmsSceneObjectListV1& list,
               std::vector<MmsSceneLiveObjectV1>& models, std::vector<MmsSceneLiveObjectV1>& accessories) {
    if (!scene.describeLiveObjects || !scene.readLiveObjects || !scene.readAccessoryAttachment)
        return MMS_E_UNSUPPORTED;
    list = {Header<MmsSceneObjectListV1>()};
    if (auto r = scene.describeLiveObjects(scene.context, &list)) return r;
    if (!Valid(list) || !list.revision) return MMS_E_FAILED;
    if (list.models > Slots || list.accessories > Slots) return MMS_E_MEMORY;
    models.resize(list.models); accessories.resize(list.accessories);
    if (auto r = scene.readLiveObjects(scene.context, list.revision, MMS_OBJECT_MODEL,
            0, list.models, models.data())) return r;
    if (auto r = scene.readLiveObjects(scene.context, list.revision, MMS_OBJECT_ACCESSORY,
            0, list.accessories, accessories.data())) return r;
    std::array<MmsId, 2 * Slots> ids{};
    std::size_t count = 0;
    const auto check = [&](const auto& rows, std::uint32_t kind) {
        for (const auto& row : rows) {
            if (!Valid(row) || row.kind != kind || Empty(row.object.id) || !row.object.generation ||
                (kind == MMS_OBJECT_ACCESSORY && row.boneCount)) return false;
            ids[count++] = row.object.id;
        }
        return true;
    };
    if (!check(models, MMS_OBJECT_MODEL) || !check(accessories, MMS_OBJECT_ACCESSORY)) return MMS_E_FAILED;
    std::sort(ids.begin(), ids.begin() + count, Less);
    for (std::size_t i = 1; i < count; ++i) if (Same(ids[i - 1], ids[i])) return MMS_E_CONFLICT;
    return MMS_OK;
}
MmsResult ReadAttachment(const MmsSceneApiV1& scene, MmsObjectRef object, MmsSceneAttachmentV1& out) {
    out = {Header<MmsSceneAttachmentV1>()};
    if (auto r = scene.readAccessoryAttachment(scene.context, object, &out)) return r;
    if (!Valid(out) || out.reserved) return MMS_E_FAILED;
    if (Empty(out.parentObject.id)) {
        if (out.parentObject.generation || !Empty(out.parentBone) || out.parentBoneIndex != UINT32_MAX)
            return MMS_E_FAILED;
    } else if (!out.parentObject.generation || Empty(out.parentBone) || out.parentBoneIndex == UINT32_MAX)
        return MMS_E_FAILED;
    return MMS_OK;
}
MmsResult Relation(const Projection& p, std::int32_t parentSlot, std::int32_t bone,
                   MmsAccessoryAttachmentEditV1& edit) noexcept {
    if (parentSlot == -1) return MMS_OK; // The old unbound bone integer is dormant.
    if (!Slot(parentSlot) || bone < 0) return MMS_E_ARGUMENT;
    const auto* model = FindModel(p, parentSlot);
    if (!model) return MMS_E_NOT_FOUND;
    if (std::uint32_t(bone) >= model->bones.size()) return MMS_E_NOT_FOUND;
    edit.parentObject = model->object; edit.parentBone = model->bones[std::uint32_t(bone)];
    return MMS_OK;
}
MmsResult Revalidate(const MmsSceneApiV1& scene, const Projection& p) {
    MmsSceneObjectListV1 list{};
    std::vector<MmsSceneLiveObjectV1> models, accessories;
    if (auto r = Live(scene, list, models, accessories)) return r;
    if (models.size() != p.models.size() || accessories.size() != p.accessories.size()) return MMS_E_STALE;
    for (std::size_t i = 0; i < models.size(); ++i)
        if (!Same(models[i].object, p.models[i].object) || models[i].boneCount != p.models[i].bones.size())
            return MMS_E_STALE;
    for (std::size_t i = 0; i < accessories.size(); ++i) {
        if (!Same(accessories[i].object, p.accessories[i].object)) return MMS_E_STALE;
        MmsSceneAttachmentV1 relation{};
        if (auto r = ReadAttachment(scene, accessories[i].object, relation)) return r;
        if (!Same(relation, p.accessories[i].attachment)) return MMS_E_STALE;
    }
    return MMS_OK;
}
struct Snapshot {
    const MmsSceneApiV1& scene;
    MmsSnapshotV1 value{};
    ~Snapshot() { if (value.handle) scene.release(scene.context, value.handle); }
};
}
struct ParentProjectionStore::Impl {
    std::map<MmsHandle, std::unique_ptr<Projection>> entries;
    std::uint64_t bytes = 0;
};
ParentProjectionStore::ParentProjectionStore() : impl_(std::make_unique<Impl>()) {}
ParentProjectionStore::~ParentProjectionStore() = default;
MmsResult ParentProjectionStore::Capture(const MmsSceneApiV1& scene, MmsHandle source,
                                        const ParentProjectionInput* input, MmsHandle* out) {
    if (!input || !out || !Valid(*input) || !source || input->modelCount > Slots || input->accessoryCount > Slots ||
        (input->modelCount && !input->models) || (input->accessoryCount && !input->accessories)) return MMS_E_ARGUMENT;
    if (!scene.acquire || !scene.release || !scene.readChannel) return MMS_E_UNSUPPORTED;
    if (impl_->entries.size() >= MaximumTokens || nextToken == (std::numeric_limits<MmsHandle>::max)()) return MMS_E_BUSY;
    auto p = std::make_unique<Projection>(); p->source = source;
    const auto charge = [&](std::uint64_t bytes) {
        if (impl_->bytes > MetadataLimit || p->bytes > MetadataLimit - impl_->bytes ||
            bytes > MetadataLimit - impl_->bytes - p->bytes) return false;
        p->bytes += bytes; return true;
    };
    p->models.reserve(input->modelCount); p->accessories.reserve(input->accessoryCount);
    if (!charge(p->models.capacity() * sizeof(Model) + p->accessories.capacity() * sizeof(Accessory))) return MMS_E_MEMORY;
    for (std::uint32_t i = 0; i < input->modelCount; ++i) {
        const auto row = input->models[i];
        if (!Slot(row.slot) || row.reserved) return MMS_E_ARGUMENT;
        Model model; model.slot = row.slot; p->models.push_back(std::move(model));
    }
    for (std::uint32_t i = 0; i < input->accessoryCount; ++i) {
        const auto row = input->accessories[i];
        if (!Slot(row.slot) || row.reserved || !row.image.data || row.image.bytes != ImageBytes) return MMS_E_ARGUMENT;
        Accessory accessory; accessory.slot = row.slot;
        std::memcpy(accessory.before.data(), row.image.data, ImageBytes);
        p->accessories.push_back(std::move(accessory));
    }
    const auto bySlot = [](const auto& a, const auto& b) { return a.slot < b.slot; };
    std::sort(p->models.begin(), p->models.end(), bySlot); std::sort(p->accessories.begin(), p->accessories.end(), bySlot);
    for (std::size_t i = 1; i < p->models.size(); ++i) if (p->models[i - 1].slot == p->models[i].slot) return MMS_E_CONFLICT;
    for (std::size_t i = 1; i < p->accessories.size(); ++i) if (p->accessories[i - 1].slot == p->accessories[i].slot) return MMS_E_CONFLICT;
    MmsSceneObjectListV1 list{};
    std::vector<MmsSceneLiveObjectV1> models, accessories;
    if (auto r = Live(scene, list, models, accessories)) return r;
    if (models.size() != p->models.size() || accessories.size() != p->accessories.size()) return MMS_E_STALE;
    std::uint64_t boneBytes = 0;
    for (const auto& model : models) {
        const auto bytes = std::uint64_t(model.boneCount) * sizeof(MmsId);
        if (bytes > MetadataLimit - impl_->bytes - p->bytes - boneBytes) return MMS_E_MEMORY;
        boneBytes += bytes;
    }
    {
        Snapshot snapshot{scene};
        const MmsSceneQueryV1 query{Header<MmsSceneQueryV1>(), MMS_STAGE_BIND, MMS_SCENE_CURRENT_TIME, MMS_CHANNEL_BONES};
        if (auto r = scene.acquire(scene.context, &query, &snapshot.value)) return r;
        if (!Valid(snapshot.value) || !snapshot.value.handle) return MMS_E_FAILED;
        for (std::size_t i = 0; i < models.size(); ++i) {
            auto& model = p->models[i]; model.object = models[i].object;
            MmsSpan bones{};
            if (auto r = scene.readChannel(scene.context, snapshot.value.handle, model.object, MMS_CHANNEL_BONES, &bones)) return r;
            if (bones.count != models[i].boneCount || bones.stride != sizeof(MmsBoneV1) || bones.recordVersion != 1 ||
                (bones.count && !bones.data)) return MMS_E_FAILED;
            if (bones.count > MetadataLimit / sizeof(MmsId)) return MMS_E_MEMORY;
            if (bones.count * sizeof(MmsId) > MetadataLimit - impl_->bytes - p->bytes) return MMS_E_MEMORY;
            model.bones.reserve(std::size_t(bones.count));
            if (!charge(model.bones.capacity() * sizeof(MmsId))) return MMS_E_MEMORY;
            for (std::size_t b = 0; b < bones.count; ++b) {
                MmsBoneV1 bone{};
                std::memcpy(&bone, static_cast<const unsigned char*>(bones.data) + b * bones.stride, sizeof(bone));
                if (!Valid(bone) || Empty(bone.id)) return MMS_E_FAILED;
                model.bones.push_back(bone.id);
            }
            // The bounded scratch exists only to reject duplicate bone IDs;
            // retained metadata preserves channel order for old bone indices.
            if (model.bones.size() * sizeof(MmsId) > MetadataLimit - impl_->bytes - p->bytes) return MMS_E_MEMORY;
            auto sorted = model.bones; std::sort(sorted.begin(), sorted.end(), Less);
            if (sorted.capacity() * sizeof(MmsId) > MetadataLimit - impl_->bytes - p->bytes) return MMS_E_MEMORY;
            for (std::size_t b = 1; b < sorted.size(); ++b) if (Same(sorted[b - 1], sorted[b])) return MMS_E_CONFLICT;
        }
    }
    for (std::size_t i = 0; i < accessories.size(); ++i) {
        auto& accessory = p->accessories[i]; accessory.object = accessories[i].object;
        if (auto r = ReadAttachment(scene, accessory.object, accessory.attachment)) return r;
        MmsAccessoryAttachmentEditV1 expected{Header<MmsAccessoryAttachmentEditV1>(), accessory.object};
        const auto parent = Integer(accessory.before.data(), ParentOffset), bone = Integer(accessory.before.data(), BoneOffset);
        if (auto r = Relation(*p, parent, bone, expected)) return r;
        if (!Same(expected.parentObject, accessory.attachment.parentObject) ||
            !Same(expected.parentBone, accessory.attachment.parentBone) ||
            (parent != -1 && accessory.attachment.parentBoneIndex != std::uint32_t(bone))) return MMS_E_STALE;
    }
    if (auto r = Revalidate(scene, *p)) return r;
    const auto token = nextToken++;
    const auto bytes = p->bytes;
    impl_->entries.emplace(token, std::move(p)); impl_->bytes += bytes;
    *out = token; return MMS_OK;
}
MmsResult ParentProjectionStore::Begin(MmsHandle token) {
    auto found = impl_->entries.find(token); if (found == impl_->entries.end()) return MMS_E_STALE;
    auto& p = *found->second;
    if (p.active) return MMS_E_BUSY;
    if (p.cancelled || p.consumed) return MMS_E_STALE;
    p.active = true; return MMS_OK;
}
void ParentProjectionStore::End(MmsHandle token) noexcept {
    auto found = impl_->entries.find(token); if (found != impl_->entries.end()) found->second->active = false;
}
MmsResult ParentProjectionStore::Source(MmsHandle token, MmsHandle& out) const noexcept {
    const auto found = impl_->entries.find(token); if (found == impl_->entries.end()) return MMS_E_STALE;
    if (found->second->cancelled || found->second->consumed) return MMS_E_STALE;
    out = found->second->source; return MMS_OK;
}
bool ParentProjectionStore::Cancelled(MmsHandle token) const noexcept {
    const auto found = impl_->entries.find(token);
    return found == impl_->entries.end() || found->second->cancelled || found->second->consumed;
}
MmsResult ParentProjectionStore::Prepare(const MmsSceneApiV1& scene, MmsHandle token,
        const ParentProjectionBlock* blocks, std::uint32_t count,
        std::vector<MmsAccessoryAttachmentEditV1>& out, bool& changed) {
    auto found = impl_->entries.find(token); if (found == impl_->entries.end()) return MMS_E_STALE;
    auto& p = *found->second;
    if (!p.active) return MMS_E_BUSY;
    if (p.cancelled || p.consumed) return MMS_E_STALE;
    if (count && !blocks) return MMS_E_ARGUMENT;
    if (count > 65536) return MMS_E_MEMORY;
    std::array<bool, Slots> slots{};
    std::vector<MmsAccessoryAttachmentEditV1> edits; edits.reserve((std::min)(count, Slots));
    bool different = false;
    // Validate every block before making any native mutation. Unknown storage,
    // pointer edits and mixed fields cannot turn into a partial parent batch.
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto& block = blocks[i];
        if (!Valid(block)) return MMS_E_ARGUMENT;
        if (block.kind != parentProjectionAccessoryBlock || block.before.bytes != ImageBytes ||
            block.after.bytes != ImageBytes) return MMS_E_UNSUPPORTED;
        if (!Slot(block.slot) || !block.before.data || !block.after.data) return MMS_E_ARGUMENT;
        if (slots[std::uint32_t(block.slot)]) return MMS_E_CONFLICT;
        slots[std::uint32_t(block.slot)] = true;
        const auto* accessory = FindAccessory(p, block.slot); if (!accessory) return MMS_E_STALE;
        const auto* before = static_cast<const unsigned char*>(block.before.data);
        const auto* after = static_cast<const unsigned char*>(block.after.data);
        // Capture and CaptureEdits use the same relocated owned projection.
        // Require the entire original image, including its pointer bytes.
        if (std::memcmp(before, accessory->before.data(), ImageBytes)) return MMS_E_STALE;
        if (std::memcmp(before, after, ParentOffset) ||
            std::memcmp(before + BoneOffset + sizeof(std::int32_t), after + BoneOffset + sizeof(std::int32_t),
                        ImageBytes - BoneOffset - sizeof(std::int32_t))) return MMS_E_UNSUPPORTED;
        const auto parent = Integer(after, ParentOffset), bone = Integer(after, BoneOffset);
        const auto oldParent = Integer(before, ParentOffset), oldBone = Integer(before, BoneOffset);
        if (parent == -1 && bone != oldBone) return MMS_E_UNSUPPORTED;
        MmsAccessoryAttachmentEditV1 edit{Header<MmsAccessoryAttachmentEditV1>(), accessory->object};
        if (auto r = Relation(p, parent, bone, edit)) return r;
        different = different || parent != oldParent || (parent != -1 && bone != oldBone);
        edits.push_back(edit);
    }
    if (auto r = Revalidate(scene, p)) return r;
    if (p.cancelled) return MMS_E_CANCELLED;
    out = std::move(edits); changed = different; return MMS_OK;
}
void ParentProjectionStore::Consume(MmsHandle token) noexcept {
    auto found = impl_->entries.find(token); if (found != impl_->entries.end()) found->second->consumed = true;
}
MmsResult ParentProjectionStore::Cancel(MmsHandle token) noexcept {
    auto found = impl_->entries.find(token); if (found == impl_->entries.end()) return MMS_E_STALE;
    found->second->cancelled = true; return MMS_OK;
}
MmsResult ParentProjectionStore::Release(MmsHandle token) noexcept {
    auto found = impl_->entries.find(token); if (found == impl_->entries.end()) return MMS_E_STALE;
    if (found->second->active) return MMS_E_BUSY;
    impl_->bytes -= found->second->bytes; impl_->entries.erase(found); return MMS_OK;
}
void ParentProjectionStore::CancelAll() noexcept { for (auto& entry : impl_->entries) entry.second->cancelled = true; }
void ParentProjectionStore::Clear() noexcept { impl_->entries.clear(); impl_->bytes = 0; }
}
