#include "legacy_scene_history.hpp"
#include "native_pose_scope.hpp"
#include "native_object_commands.hpp"
#include "scene_object_history.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include <algorithm>
#include <array>
#include <map>
#include "mikumikustudio/bone_key_pool.hpp"
#include <cmath>
#include <cstring>

namespace mikumikustudio::plugins {
namespace {
using Values = std::array<float, 7>;
// Independently checked against the external header by the contract tests.
constexpr std::array<size_t, 7> offsets{0x36C, 0x370, 0x374, 0x348, 0x34C, 0x350, 0xA1900};
Values Read(MMDApp& app) noexcept {
    return {app.CameraPositionX(), app.CameraPositionY(), app.CameraPositionZ(),
        app.CameraPitch(), app.CameraYaw(), app.CameraRoll(), app.CameraDistance()};
}
template<class T> T Load(const std::vector<unsigned char>& bytes, size_t offset) {
    T value; std::memcpy(&value, bytes.data() + offset, sizeof(value)); return value;
}
bool Equal(const Values& a, const Values& b) noexcept { return !std::memcmp(a.data(), b.data(), sizeof(a)); }
bool Finite(const Values& values) noexcept {
    for (const auto value : values) if (!std::isfinite(value) || std::abs(value) > 1.e7f) return false;
    return true;
}
void Write(MMDApp& app, const Values& value, unsigned mask) noexcept {
    for (unsigned i = 0; i < 3; ++i) {
        if (mask & (1u << i)) app.CameraPositionAxis(i) = value[i];
        if (mask & (1u << (i + 3))) app.CameraRotation()[i] = value[i + 3];
    }
    if (mask & 64) app.CameraDistance() = value[6];
}
bool Ready(MMDApp& app, bool replay) noexcept {
    const bool authorized = replay && NativeObjectPublicationAuthorized(&app);
    return !app.sceneRecoveryPending && (!app.SceneMutationInProgress() || authorized) &&
        (!bake::UiLocked() || authorized) && (!NativeObjectOperationActive(&app) || authorized) &&
        !NativeObjectUiPending(&app) && !SceneSaveBlocksEdits() && !GetCapture() &&
        !app.PlaybackActive() && !app.FrameStepPlayback() && !app.state.recordPlaybackStartPending &&
        !app.FrameRangeDialog() && !app.state.frameCopyDialog && !app.RecordingWindow() &&
        !app.GravitySettingDialog() && !app.GroundShadowColorDialog() && !app.AccessoryOrderArray() &&
        !app.state.accessoryEditDialogOpen && !NativeModelOutlineDialogBlocks(app);
}
struct Change final : HistoryChange, std::enable_shared_from_this<Change> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene, revision, pool, binding, journalRevision;
    const int frame, parentModel, parentBone;
    const unsigned char watchMode;
    const Values before, after;
    const unsigned mask;
    std::weak_ptr<LegacySceneMemoryView> view;
    std::weak_ptr<const LegacySceneMemoryEdits> edits;
    std::shared_ptr<RetainedSceneObject> parent;
    unsigned char* parentPointer = nullptr;
    mdl::BoneRecord* bones = nullptr;
    uint32_t boneCount = 0;
    uint64_t serial = 1;
    bool published = false, applied = false;
    Change(MMDApp& a, SharedHistory& h, uint64_t journal, Values oldValues, Values newValues, unsigned changed,
           const std::shared_ptr<LegacySceneMemoryView>& v, const std::shared_ptr<const LegacySceneMemoryEdits>& e)
        : app(a), history(h), scene(a.SceneGeneration()), revision(a.SceneRevision()),
          pool(mdl::KeyPoolIdentity(a.CameraKeys())), binding(BoundNativePoseGeneration(&a)), journalRevision(journal),
          frame(a.CurrentFrame()), parentModel(a.CameraParentModel()), parentBone(a.CameraParentBone()),
          watchMode(a.state.cameraReferenceMode), before(oldValues), after(newValues), mask(changed), view(v), edits(e) {
        if (parentModel == -1) return;
        if (parentModel < 0 || unsigned(parentModel) >= kModelSlotCount || !a.ModelSlot(parentModel))
            throw std::invalid_argument("legacy camera parent model");
        parentPointer = a.ModelSlot(parentModel);
        const auto* record = mdl::Mdl(parentPointer);
        bones = record->boneTable; boneCount = record->boneCount;
        if (!bones || parentBone < 0 || unsigned(parentBone) >= boneCount)
            throw std::invalid_argument("legacy camera parent bone");
        parent = RetainSceneObject(a, MMS_OBJECT_MODEL, unsigned(parentModel));
    }
    bool Structure() const noexcept {
        if (thread != GetCurrentThreadId() || BoundNativePoseHistory(&app) != &history ||
            app.SceneGeneration() != scene || !pool || mdl::KeyPoolIdentity(app.CameraKeys()) != pool ||
            app.CameraParentModel() != parentModel || app.CameraParentBone() != parentBone ||
            app.state.cameraReferenceMode != watchMode) return false;
        if (!parent) return true;
        return parent->Present() && app.ModelSlot(parentModel) == parentPointer &&
            SceneObjectPresent(parentPointer, parent->Id()) && mdl::Mdl(parentPointer)->boneTable == bones &&
            mdl::Mdl(parentPointer)->boneCount == boneCount;
    }
    bool InitialCurrent() const noexcept {
        uint64_t currentRevision = 0;
        return Structure() && app.SceneRevision() == revision && app.CurrentFrame() == frame && app.CameraMode() &&
            !app.state.followCameraEnabled && BoundNativePoseGeneration(&app) == binding &&
            history.Revision(currentRevision) == MMS_OK && currentRevision == journalRevision && Equal(Read(app), before);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<Change> source;
        std::shared_ptr<LegacySceneMemoryView> view;
        std::shared_ptr<const LegacySceneMemoryEdits> edits;
        const bool forward;
        const uint64_t serial, binding;
        const int frame;
        const Values expected;
        bool consumed = false;
        Candidate(std::shared_ptr<Change> s, bool direction) : source(std::move(s)), forward(direction),
            serial(source->serial), binding(BoundNativePoseGeneration(&source->app)),
            frame(source->app.CurrentFrame()), expected(Read(source->app)) {
            if (!source->published) { view = source->view.lock(); edits = source->edits.lock(); }
        }
        bool IsCurrent() const noexcept override {
            if (consumed || source->serial != serial || forward == source->applied || !source->Structure() ||
                !Ready(source->app, source->published) || BoundNativePoseGeneration(&source->app) != binding ||
                source->app.CurrentFrame() != frame || !Equal(Read(source->app), expected)) return false;
            if (source->published) return true;
            try { return source->InitialCurrent() && view && edits && view->IsCurrent(*edits); }
            catch (...) { return false; }
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            Write(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward; source->published = true; ++source->serial; consumed = true;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset(); return Boundary([&]() -> MmsResult {
            if (!Structure() || forward == applied || (!published && !InitialCurrent())) return MMS_E_STALE;
            if (!Ready(app, published)) return MMS_E_BUSY;
            if (serial == UINT64_MAX) return MMS_E_NOT_READY;
            if (!Finite(Read(app))) return MMS_E_ARGUMENT;
            auto candidate = std::make_unique<Candidate>(shared_from_this(), forward);
            if (!candidate->IsCurrent()) return MMS_E_STALE;
            out = std::move(candidate); return MMS_OK;
        });
    }
    uint64_t RetainedBytes() const noexcept override {
        // Expired weak references can retain make_shared's inline object
        // storage. Their image vectors/scene blocks are already destroyed.
        return sizeof(*this) + sizeof(LegacySceneMemoryView) + sizeof(LegacySceneMemoryEdits) + 12 * sizeof(void*);
    }
    bool RequiresPhysicsReset() const noexcept override { return false; }
};
struct BonePose {
    std::array<float, 3> position{};
    std::array<float, 4> rotation{};
    unsigned char dirty = 0;
};
BonePose ReadBone(const mdl::ModelRecord& model, unsigned index) noexcept {
    BonePose result;
    std::memcpy(result.position.data(), model.boneTable[index].trans, sizeof(result.position));
    std::memcpy(result.rotation.data(), model.boneTable[index].rotQuat, sizeof(result.rotation));
    if (model.bonePhysicsState) result.dirty = model.bonePhysicsState[index];
    return result;
}
bool SameBone(const BonePose& a, const BonePose& b) noexcept {
    return a.dirty == b.dirty && !std::memcmp(a.position.data(), b.position.data(), sizeof(a.position)) &&
        !std::memcmp(a.rotation.data(), b.rotation.data(), sizeof(a.rotation));
}
bool FiniteBone(const BonePose& value) noexcept {
    for (float v : value.position) if (!std::isfinite(v)) return false;
    for (float v : value.rotation) if (!std::isfinite(v)) return false;
    return true;
}
// Exact structural bytes, without evaluated matrices, screen coordinates or
// pose authoring. This is replay validation, not an inferred hash identity.
template<class Visit> void BoneStructure(const mdl::ModelRecord& model, Visit visit) {
#define FIELD(object, field) visit(&(object).field, sizeof((object).field))
    FIELD(model, physicsMode); FIELD(model, ikChainCount); FIELD(model, boneOrderCount);
    FIELD(model, ikChains); FIELD(model, boneOrderTable);
    for (unsigned i = 0; i < model.boneCount; ++i) {
        const auto& b = model.boneTable[i];
        FIELD(b, name); FIELD(b, nameEn); FIELD(b, jpText); FIELD(b, enText);
        FIELD(b, parent); FIELD(b, position); FIELD(b, type); FIELD(b, flags);
        FIELD(b, tailBone); FIELD(b, tailOffset); FIELD(b, tailIdx); FIELD(b, layer);
        FIELD(b, inheritRatio); FIELD(b, axis); FIELD(b, localAxes); FIELD(b, extParent);
        FIELD(b, hasRigidBody); FIELD(b, physicsDisabled); FIELD(b, rigidIdx);
        FIELD(b, ikTarget); FIELD(b, ikLoop); FIELD(b, ikAngle); FIELD(b, ikLinkCount); FIELD(b, ikLinks);
        FIELD(b, twistEnable); FIELD(b, ikLimitMin); FIELD(b, ikLimitMax);
    }
#undef FIELD
}
struct BoneChange final : HistoryChange, std::enable_shared_from_this<BoneChange> {
    struct Delta { unsigned index = 0, mask = 0; BonePose before, after; };
    struct Model {
        unsigned slot;
        unsigned char* raw;
        mdl::BoneRecord* bones;
        unsigned char* dirty;
        unsigned count;
        uint64_t keys;
        std::shared_ptr<RetainedSceneObject> owner;
        std::vector<unsigned char> metadata;
        std::vector<Delta> deltas;
        explicit Model(MMDApp& app, unsigned index) : slot(index), raw(app.ModelSlot(index)),
            bones(mdl::Mdl(raw)->boneTable), dirty(mdl::Mdl(raw)->bonePhysicsState), count(mdl::Mdl(raw)->boneCount),
            keys(mdl::BoneKeyPoolIdentity(mdl::Mdl(raw)->boneKeys)), owner(RetainSceneObject(app, MMS_OBJECT_MODEL, index)) {
            BoneStructure(*mdl::Mdl(raw), [&](const void* value, size_t bytes) {
                const auto* first = static_cast<const unsigned char*>(value); metadata.insert(metadata.end(), first, first + bytes);
            });
        }
        bool Current(MMDApp& app) const noexcept {
            if (app.ModelSlot(slot) != raw || !owner || !owner->Present() || !SceneObjectPresent(raw, owner->Id())) return false;
            const auto& m = *mdl::Mdl(raw);
            if (m.boneTable != bones || m.bonePhysicsState != dirty || m.boneCount != count ||
                !keys || mdl::BoneKeyPoolIdentity(m.boneKeys) != keys) return false;
            size_t offset = 0; bool equal = true;
            BoneStructure(m, [&](const void* value, size_t bytes) {
                if (offset > metadata.size() || bytes > metadata.size() - offset || std::memcmp(metadata.data() + offset, value, bytes)) equal = false;
                offset += bytes;
            });
            return equal && offset == metadata.size();
        }
    };
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene, revision, binding, journalRevision;
    const int frame;
    std::vector<Model> models;
    std::weak_ptr<LegacySceneMemoryView> view;
    std::weak_ptr<const LegacySceneMemoryEdits> edits;
    uint64_t serial = 1;
    bool published = false, applied = false;
    BoneChange(MMDApp& a, SharedHistory& h, uint64_t journal,
        const std::shared_ptr<LegacySceneMemoryView>& v, const std::shared_ptr<const LegacySceneMemoryEdits>& e)
        : app(a), history(h), scene(a.SceneGeneration()), revision(a.SceneRevision()), binding(BoundNativePoseGeneration(&a)),
          journalRevision(journal), frame(a.CurrentFrame()), view(v), edits(e) {}
    bool Structure() const noexcept {
        if (thread != GetCurrentThreadId() || BoundNativePoseHistory(&app) != &history || app.SceneGeneration() != scene) return false;
        for (const auto& m : models) if (!m.Current(app)) return false;
        return true;
    }
    bool InitialCurrent() const noexcept {
        uint64_t current = 0;
        if (!Structure() || app.SceneRevision() != revision || app.CurrentFrame() != frame ||
            BoundNativePoseGeneration(&app) != binding || history.Revision(current) != MMS_OK || current != journalRevision) return false;
        for (const auto& m : models) for (const auto& d : m.deltas)
            if (!SameBone(ReadBone(*mdl::Mdl(m.raw), d.index), d.before)) return false;
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<BoneChange> source;
        std::shared_ptr<LegacySceneMemoryView> view;
        std::shared_ptr<const LegacySceneMemoryEdits> edits;
        const bool forward;
        const uint64_t serial, binding;
        const int frame;
        std::vector<BonePose> expected;
        mutable resource_budget::Collector resources;
        uint64_t bytes = 0;
        bool consumed = false;
        Candidate(std::shared_ptr<BoneChange> s, bool f) : source(std::move(s)), forward(f), serial(source->serial),
            binding(BoundNativePoseGeneration(&source->app)), frame(source->app.CurrentFrame()) {
            if (!source->published) { view = source->view.lock(); edits = source->edits.lock(); }
            for (const auto& m : source->models) for (const auto& d : m.deltas) expected.push_back(ReadBone(*mdl::Mdl(m.raw), d.index));
        }
        bool IsCurrent() const noexcept override {
            if (consumed || source->serial != serial || source->applied == forward || !source->Structure() ||
                !Ready(source->app, source->published) || BoundNativePoseGeneration(&source->app) != binding ||
                source->app.CurrentFrame() != frame) return false;
            size_t index = 0;
            for (const auto& m : source->models) {
                if (!m.owner->CoversBookkeeping(resources)) return false;
                for (const auto& d : m.deltas) if (!SameBone(ReadBone(*mdl::Mdl(m.raw), d.index), expected[index++])) return false;
            }
            if (source->published) return true;
            try {
                if (!source->InitialCurrent() || !view || !edits || !view->IsCurrent(*edits)) return false;
                for (const auto& m : source->models) if (!view->BoneSourceCurrent(m.slot, *mdl::Mdl(m.raw), m.keys)) return false;
                return true;
            } catch (...) { return false; }
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            for (const auto& m : source->models) for (const auto& d : m.deltas) {
                const auto& value = forward ? d.after : d.before;
                for (unsigned axis = 0; axis < 3; ++axis) if (d.mask & (1u << axis)) m.bones[d.index].trans[axis] = value.position[axis];
                if (d.mask & 8) std::memcpy(m.bones[d.index].rotQuat, value.rotation.data(), sizeof(value.rotation));
                if (d.mask & 16) m.dirty[d.index] = value.dirty;
            }
            source->applied = forward; source->published = true; ++source->serial; consumed = true;
        }
        bool TargetRetainedBytes(uint64_t& out) const noexcept override { out = bytes; return true; }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset(); return Boundary([&]() -> MmsResult {
            if (!Structure() || forward == applied || (!published && !InitialCurrent())) return MMS_E_STALE;
            if (!Ready(app, published)) return MMS_E_BUSY;
            if (serial == UINT64_MAX) return MMS_E_NOT_READY;
            auto next = std::make_unique<Candidate>(shared_from_this(), forward);
            for (const auto& pose : next->expected) if (!FiniteBone(pose)) return MMS_E_ARGUMENT;
            for (const auto& m : models) if (auto result = m.owner->MeasureBookkeeping(next->resources)) return result;
            if (!next->resources.Result().Complete()) return MMS_E_NOT_READY;
            next->bytes = resource_budget::Collector::Sum(RetainedBytes(), next->resources.Result().totalBytes);
            if (!next->IsCurrent()) return MMS_E_STALE;
            out = std::move(next); return MMS_OK;
        });
    }
    uint64_t RetainedBytes() const noexcept override {
        uint64_t bytes = sizeof(*this) + sizeof(LegacySceneMemoryView) + sizeof(LegacySceneMemoryEdits) + 12 * sizeof(void*);
        const auto add = [&](uint64_t n) { bytes = n > UINT64_MAX - bytes ? UINT64_MAX : bytes + n; };
        add(models.capacity() * sizeof(Model));
        for (const auto& m : models) { add(m.metadata.capacity()); add(m.deltas.capacity() * sizeof(Delta)); }
        return bytes;
    }
};
#include "legacy_morph_history.inc"
#include "legacy_light_history.inc"
// Only disjoint camera, light, bone and morph participants are composed here.
// All candidates are prepared and checked before the first native store;
// neither participant calls out or changes the other's validation domain.
struct SceneChange final : HistoryChange {
    std::vector<std::shared_ptr<HistoryChange>> children;
    struct Candidate final : PreparedHistoryChange {
        std::vector<std::unique_ptr<PreparedHistoryChange>> children;
        uint64_t bytes = 0;
        bool consumed = false;
        bool IsCurrent() const noexcept override {
            if (consumed) return false;
            for (const auto& child : children) if (!child->IsCurrent()) return false;
            return true;
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            for (const auto& child : children) child->Publish();
            consumed = true;
        }
        bool TargetRetainedBytes(uint64_t& out) const noexcept override { out = bytes; return true; }
    };
    uint64_t OwnBytes() const noexcept { return sizeof(*this) + 4 * sizeof(void*) + children.capacity() * sizeof(children[0]); }
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset(); return Boundary([&]() -> MmsResult {
            auto next = std::make_unique<Candidate>(); next->bytes = OwnBytes();
            for (const auto& child : children) {
                std::unique_ptr<PreparedHistoryChange> candidate;
                if (auto result = child->Prepare(forward, candidate)) return result;
                if (!candidate) return MMS_E_NOT_READY;
                uint64_t bytes = child->RetainedBytes(); candidate->TargetRetainedBytes(bytes);
                next->bytes = resource_budget::Collector::Sum(next->bytes, bytes);
                next->children.push_back(std::move(candidate));
            }
            if (!next->IsCurrent()) return MMS_E_STALE;
            out = std::move(next); return MMS_OK;
        });
    }
    uint64_t RetainedBytes() const noexcept override {
        uint64_t bytes = OwnBytes();
        for (const auto& child : children) { const auto n = child->RetainedBytes(); bytes = n > UINT64_MAX - bytes ? UINT64_MAX : bytes + n; }
        return bytes;
    }
    bool RequiresPhysicsReset() const noexcept override {
        for (const auto& child : children) if (child->RequiresPhysicsReset()) return true;
        return false;
    }
};
MmsResult PlanBoneBlocks(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view, const std::shared_ptr<const LegacySceneMemoryEdits>& edits,
        std::shared_ptr<HistoryChange>& out) {
    using Block = LegacySceneMemoryEdits::Block;
    struct Inputs { const Block* bones = nullptr; const Block* dirty = nullptr; };
    std::map<unsigned, Inputs> inputs;
    for (const auto& block : edits->Blocks()) {
        if (!block.allocationIndex) continue;
        if (block.storageType && *block.storageType == typeid(mdl::MorphRecord)) continue;
        if (!block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
        unsigned found = kModelSlotCount; bool dirty = false;
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot) if (const auto* m = mdl::Mdl(app.ModelSlot(slot))) {
            const bool boneMatch = block.sourceIdentity == reinterpret_cast<uintptr_t>(m->boneTable) &&
                block.storageType && *block.storageType == typeid(mdl::BoneRecord);
            const bool dirtyMatch = block.sourceIdentity == reinterpret_cast<uintptr_t>(m->bonePhysicsState) &&
                block.storageType && *block.storageType == typeid(unsigned char);
            if (!boneMatch && !dirtyMatch) continue;
            if (found != kModelSlotCount) return MMS_E_UNSUPPORTED;
            found = slot; dirty = dirtyMatch;
        }
        if (found == kModelSlotCount) return MMS_E_UNSUPPORTED;
        auto& input = inputs[found]; auto*& target = dirty ? input.dirty : input.bones;
        if (target) return MMS_E_UNSUPPORTED;
        target = &block;
        const auto& m = *mdl::Mdl(app.ModelSlot(found));
        const auto stride = dirty ? size_t(1) : sizeof(mdl::BoneRecord);
        const auto bytes = m.boneCount * stride;
        if (!m.boneCount || block.elementBytes != stride || block.snapshotCount != m.boneCount ||
            block.sourceCapacityBytes != bytes || block.before.size() != bytes || block.after.size() != bytes) return MMS_E_STALE;
        for (const auto& span : block.changed) for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            const auto offset = byte % stride;
            if (!dirty && (offset < 0x148 || offset >= 0x164)) return MMS_E_UNSUPPORTED;
        }
    }
    if (inputs.empty()) return MMS_OK;
    uint64_t revision = 0; if (auto result = history.Revision(revision)) return result;
    auto change = std::make_shared<BoneChange>(app, history, revision, view, edits);
    for (const auto& [slot, input] : inputs) {
        const auto& m = *mdl::Mdl(app.ModelSlot(slot));
        if (!view->BoneSourceCurrent(slot, m, mdl::BoneKeyPoolIdentity(m.boneKeys))) return MMS_E_STALE;
        change->models.emplace_back(app, slot);
        auto& model = change->models.back();
        for (unsigned index = 0; index < m.boneCount; ++index) {
            BoneChange::Delta delta; delta.index = index; delta.before = delta.after = ReadBone(m, index);
            if (input.bones) {
                const auto base = index * sizeof(mdl::BoneRecord);
                for (unsigned axis = 0; axis < 3; ++axis) {
                    delta.after.position[axis] = Load<float>(input.bones->after, base + 0x148 + axis * sizeof(float));
                    if (std::memcmp(&delta.before.position[axis], &delta.after.position[axis], sizeof(float))) delta.mask |= 1u << axis;
                }
                std::memcpy(delta.after.rotation.data(), input.bones->after.data() + base + 0x154, sizeof(delta.after.rotation));
                if (std::memcmp(delta.before.rotation.data(), delta.after.rotation.data(), sizeof(delta.after.rotation))) delta.mask |= 8;
            }
            if (input.dirty) { delta.after.dirty = input.dirty->after[index]; if (delta.before.dirty != delta.after.dirty) delta.mask |= 16; }
            if (!FiniteBone(delta.before) || !FiniteBone(delta.after)) return MMS_E_ARGUMENT;
            if (delta.mask) model.deltas.push_back(delta);
        }
    }
    if (!change->InitialCurrent()) return MMS_E_STALE;
    out = std::move(change); return MMS_OK;
}
MmsResult PlanCameraBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const std::shared_ptr<const LegacySceneMemoryEdits>& edits,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool allowLight = false) {
        if (block.allocationIndex) return MMS_E_UNSUPPORTED;
        if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) ||
            !block.storageType || *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
            block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
            block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState)) return MMS_E_STALE;
        if (!block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
        unsigned mask = 0;
        for (const auto& span : block.changed) for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            bool allowed = false;
            for (unsigned i = 0; i < offsets.size(); ++i) if (byte >= offsets[i] && byte - offsets[i] < sizeof(float)) {
                allowed = true; mask |= 1u << i; break;
            }
            if (!allowed && !(allowLight && LightByte(byte))) return MMS_E_UNSUPPORTED;
        }
        if (!mask) return MMS_OK;
        Values before, after;
        for (unsigned i = 0; i < offsets.size(); ++i) {
            before[i] = Load<float>(block.before, offsets[i]); after[i] = Load<float>(block.after, offsets[i]);
        }
        if (!Finite(before) || !Finite(after)) return MMS_E_ARGUMENT;
        if (!Equal(Read(app), before) || app.CurrentFrame() != Load<int>(block.before, offsetof(MMDAppState, currentFrame)) ||
            app.CameraParentModel() != Load<int>(block.before, offsetof(MMDAppState, cameraParentModel)) ||
            app.CameraParentBone() != Load<int>(block.before, offsetof(MMDAppState, cameraParentBone)) ||
            app.state.cameraReferenceMode != Load<unsigned char>(block.before, 0x378) ||
            !app.CameraMode() || !Load<unsigned char>(block.before, 0x328) || app.state.followCameraEnabled) return MMS_E_STALE;
        if (!mask) return MMS_OK;
        if (!mdl::KeyPoolIdentity(app.CameraKeys())) return MMS_E_NOT_READY;
        uint64_t revision = 0; if (auto result = history.Revision(revision)) return result;
        auto change = std::make_shared<Change>(app, history, revision, before, after, mask, view, edits);
        if (!change->InitialCurrent()) return MMS_E_STALE;
        out = std::move(change); return MMS_OK;
}
MmsResult Admission(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const std::shared_ptr<const LegacySceneMemoryEdits>& edits) {
    if (auto result = history.CheckNativeEdit()) return result;
    if (BoundNativePoseHistory(&app) != &history) return MMS_E_NOT_READY;
    if (!view || !edits) return MMS_E_ARGUMENT;
    if (!view->IsCurrent(*edits) || edits->SceneOwnerIdentity() != reinterpret_cast<uintptr_t>(&app.state) ||
        edits->SceneGeneration() != app.SceneGeneration() || edits->SceneRevision() != app.SceneRevision() ||
        edits->SceneFrame() != app.CurrentFrame()) return MMS_E_STALE;
    return Ready(app, false) ? MMS_OK : MMS_E_BUSY;
}
}
MmsResult PlanLegacySceneCameraEdit(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const std::shared_ptr<const LegacySceneMemoryEdits>& edits, std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset(); return Boundary([&]() -> MmsResult {
        if (auto result = Admission(app, history, view, edits)) return result;
        if (!edits->Meshes().empty()) return MMS_E_UNSUPPORTED;
        if (edits->Blocks().empty()) return MMS_OK;
        if (edits->Blocks().size() != 1) return MMS_E_UNSUPPORTED;
        return PlanCameraBlock(app, history, view, edits, edits->Blocks().front(), out);
    });
}
MmsResult PlanLegacySceneEdit(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const std::shared_ptr<const LegacySceneMemoryEdits>& edits, std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset(); return Boundary([&]() -> MmsResult {
        if (auto result = Admission(app, history, view, edits)) return result;
        if (!edits->Meshes().empty()) return MMS_E_UNSUPPORTED;
        if (edits->Blocks().empty()) return MMS_OK;
        auto all = std::make_shared<SceneChange>();
        for (const auto& block : edits->Blocks()) if (!block.allocationIndex) {
            std::shared_ptr<HistoryChange> camera;
            if (auto result = PlanCameraBlock(app, history, view, edits, block, camera, true)) return result;
            if (camera) all->children.push_back(std::move(camera));
            std::shared_ptr<HistoryChange> light;
            if (auto result = PlanLightBlock(app, history, view, edits, block, light)) return result;
            if (light) all->children.push_back(std::move(light));
        }
        std::shared_ptr<HistoryChange> bones;
        if (auto result = PlanBoneBlocks(app, history, view, edits, bones)) return result;
        if (bones) all->children.push_back(std::move(bones));
        std::shared_ptr<HistoryChange> morphs;
        if (auto result = PlanMorphBlocks(app, history, view, edits, morphs)) return result;
        if (morphs) all->children.push_back(std::move(morphs));
        if (all->children.size() == 1) out = all->children.front();
        else if (!all->children.empty()) out = std::move(all);
        return MMS_OK;
    });
}

}
