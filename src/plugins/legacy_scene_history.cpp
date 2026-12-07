#include "legacy_scene_history.hpp"
#include "history_runtime.hpp"
#include "native_pose_scope.hpp"
#include "native_object_commands.hpp"
#include "native_bone_registration.hpp"
#include "native_global_registration.hpp"
#include "native_signed_key_delete.hpp"
#include "../animation/negative_history.hpp"
#include "scene_object_history.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include <algorithm>
#include <array>
#include <map>
#include <optional>
#include "mikumikustudio/bone_key_pool.hpp"
#include <cmath>
#include <cstring>

namespace mikumikustudio::plugins {
namespace {
using Values = std::array<float, 7>;
// Independently checked against the external header by the contract tests.
constexpr std::array<size_t, 7> offsets{0x36C, 0x370, 0x374, 0x348, 0x34C, 0x350, 0xA1900};
constexpr size_t fovOffset = 0x9F0B4;
constexpr size_t projectionOffset = 0x354;
const size_t cameraParentModelOffset = offsetof(MMDAppState, cameraParentModel);
const size_t cameraParentBoneOffset = offsetof(MMDAppState, cameraParentBone);
constexpr std::array<size_t, 8> cameraPoseOffsets{
    offsets[0], offsets[1], offsets[2], offsets[3], offsets[4], offsets[5], offsets[6], fovOffset};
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
bool Ready(MMDApp& app, bool replay, void* allowedCapture = nullptr) noexcept {
    const bool authorized = replay && NativeObjectPublicationAuthorized(&app);
    const auto capture = GetCapture();
    const bool ownCapture = !replay && allowedCapture && capture == static_cast<HWND>(allowedCapture);
    return !app.sceneRecoveryPending && (!app.SceneMutationInProgress() || authorized) &&
        (!bake::UiLocked() || authorized) && (!NativeObjectOperationActive(&app) || authorized) &&
        !NativeObjectUiPending(&app) && !SceneSaveBlocksEdits() && (!capture || ownCapture) &&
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
size_t BoneKeyAtFrame(const mdl::ModelRecord& model, unsigned bone, int frame) noexcept {
    const auto capacity = mdl::BoneKeyCapacity(model);
    if (!model.boneKeys || bone >= capacity || frame < 0) return SIZE_MAX;
    const auto target = static_cast<uint32_t>(frame);
    for (size_t index = bone;;) {
        const auto& key = model.boneKeys[index];
        if (key.frame == target) return index;
        const auto next = key.next;
        if (key.frame > target || !next || next < model.boneCount || next >= capacity ||
            model.boneKeys[next].previous != index || model.boneKeys[next].frame <= key.frame) return SIZE_MAX;
        index = next;
    }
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
    struct Delta {
        unsigned index = 0, mask = 0;
        BonePose before, after;
        size_t keyIndex = SIZE_MAX;
        mdl::BoneKey keyBefore{}, keyAfter{};
    };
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
    const bool ordinary;
    std::vector<Model> models;
    std::weak_ptr<LegacySceneMemoryView> view;
    std::weak_ptr<const LegacySceneMemoryEdits> edits;
    uint64_t serial = 1;
    bool published = false, applied = false;
    BoneChange(MMDApp& a, SharedHistory& h, uint64_t journal,
        const std::shared_ptr<LegacySceneMemoryView>& v, const std::shared_ptr<const LegacySceneMemoryEdits>& e,
        bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), revision(a.SceneRevision()), binding(BoundNativePoseGeneration(&a)),
          journalRevision(journal), frame(a.CurrentFrame()), ordinary(normal), view(v), edits(e) {}
    bool Structure() const noexcept {
        if (thread != GetCurrentThreadId() ||
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) != &history ||
            app.SceneGeneration() != scene) return false;
        for (const auto& m : models) if (!m.Current(app)) return false;
        return true;
    }
    bool OrdinaryCurrent() const noexcept {
        if (!ordinary) return true;
        if (app.CameraMode() || app.CurrentFrame() != frame) return false;
        for (const auto& m : models) for (const auto& d : m.deltas) {
            const auto& model = *mdl::Mdl(m.raw);
            if (d.keyIndex == SIZE_MAX || BoneKeyAtFrame(model, d.index, frame) != d.keyIndex ||
                bone_curve::HasAuthoredTrack(m.raw, d.index)) return false;
            const auto& key = model.boneKeys[d.keyIndex];
            const auto& expectedKey = applied ? d.keyAfter : d.keyBefore;
            const auto& expectedPose = applied ? d.after : d.before;
            const auto pose = ReadBone(model, d.index);
            for (unsigned axis = 0; axis < 3; ++axis) if (d.mask & (1u << axis)) {
                if (std::memcmp(&key.position[axis], &expectedKey.position[axis], sizeof(float)) ||
                    std::memcmp(&pose.position[axis], &expectedPose.position[axis], sizeof(float))) return false;
            }
            if ((d.mask & 8) &&
                (std::memcmp(key.rotation, expectedKey.rotation, sizeof(key.rotation)) ||
                 std::memcmp(pose.rotation.data(), expectedPose.rotation.data(), sizeof(pose.rotation)))) return false;
        }
        return true;
    }
    bool InitialCurrent() const noexcept {
        uint64_t current = 0;
        if (!Structure() || app.SceneRevision() != revision || app.CurrentFrame() != frame ||
            BoundNativePoseGeneration(&app) != binding || history.Revision(current) != MMS_OK || current != journalRevision) return false;
        for (const auto& m : models) for (const auto& d : m.deltas)
            if (!SameBone(ReadBone(*mdl::Mdl(m.raw), d.index), d.before)) return false;
        return OrdinaryCurrent();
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
            if (source->published) return source->OrdinaryCurrent();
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
                if (source->ordinary) {
                    auto& key = mdl::Mdl(m.raw)->boneKeys[d.keyIndex];
                    const auto& target = forward ? d.keyAfter : d.keyBefore;
                    for (unsigned axis = 0; axis < 3; ++axis)
                        if (d.mask & (1u << axis)) key.position[axis] = target.position[axis];
                    if (d.mask & 8) std::memcpy(key.rotation, target.rotation, sizeof(key.rotation));
                }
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
// Compose participants that own disjoint fields or models. Validate each
// candidate before the first native store.
struct SceneChange final : HistoryChange, std::enable_shared_from_this<SceneChange> {
    struct OrdinaryScope {
        MMDApp& app;
        SharedHistory& history;
        uint64_t scene, revision;
        int frame;
        uint32_t maximumBefore, maximumAfter;
        std::weak_ptr<LegacySceneMemoryView> view;
        std::weak_ptr<const LegacySceneMemoryEdits> edits;
    };
    std::optional<OrdinaryScope> ordinary;
    std::vector<std::shared_ptr<HistoryChange>> children;
    bool published = false;
    bool Current() const noexcept {
        if (!ordinary) return true;
        const auto& scope = *ordinary;
        if (NativeHistory(&scope.app) != &scope.history || scope.app.SceneGeneration() != scope.scene ||
            scope.app.CameraMode() || !Ready(scope.app, published)) return false;
        if (published) return true;
        if (scope.app.SceneRevision() != scope.revision || scope.app.CurrentFrame() != scope.frame) return false;
        try {
            auto view = scope.view.lock();
            auto edits = scope.edits.lock();
            return view && edits && view->IsCurrent(*edits);
        } catch (...) { return false; }
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<SceneChange> source;
        std::vector<std::unique_ptr<PreparedHistoryChange>> children;
        uint64_t bytes = 0;
        bool forward = false, consumed = false;
        bool IsCurrent() const noexcept override {
            if (consumed || !source->Current()) return false;
            if (source->ordinary) {
                const auto& scope = *source->ordinary;
                if (scope.maximumBefore != scope.maximumAfter &&
                    scope.app.state.lastRegisteredFrame != (forward ? scope.maximumBefore : scope.maximumAfter))
                    return false;
            }
            for (const auto& child : children) if (!child->IsCurrent()) return false;
            return true;
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            for (const auto& child : children) child->Publish();
            if (source->ordinary) {
                const auto& scope = *source->ordinary;
                if (scope.maximumBefore != scope.maximumAfter)
                    scope.app.state.lastRegisteredFrame = forward ? scope.maximumAfter : scope.maximumBefore;
            }
            source->published = true;
            consumed = true;
        }
        bool TargetRetainedBytes(uint64_t& out) const noexcept override { out = bytes; return true; }
    };
    uint64_t OwnBytes() const noexcept { return sizeof(*this) + 4 * sizeof(void*) + children.capacity() * sizeof(children[0]); }
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset(); return Boundary([&]() -> MmsResult {
            if (!Current()) return MMS_E_STALE;
            auto next = std::make_unique<Candidate>(); next->source = shared_from_this(); next->bytes = OwnBytes();
            next->forward = forward;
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
bool IsBoneKeyBlock(const LegacySceneMemoryEdits::Block& block) noexcept {
    return block.storageType && *block.storageType == typeid(mdl::BoneKey);
}
MmsResult PlanOrdinaryBoneKeys(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view, const std::shared_ptr<const LegacySceneMemoryEdits>& edits,
        std::shared_ptr<HistoryChange>& out) {
    constexpr auto stride = sizeof(mdl::BoneKey);
    using Block = LegacySceneMemoryEdits::Block;
    struct Input { const Block* keys = nullptr; const Block* flags = nullptr; };
    std::map<unsigned, Input> models;
    for (const auto& block : edits->Blocks()) {
        const bool keyBlock = IsBoneKeyBlock(block);
        if (!block.allocationIndex || !block.changedPointers.empty() ||
            (!keyBlock && (!block.storageType || *block.storageType != typeid(mdl::ModelRecord))))
            return MMS_E_UNSUPPORTED;
        unsigned slot = kModelSlotCount;
        for (unsigned index = 0; index < kModelSlotCount; ++index) {
            const auto* model = mdl::Mdl(app.ModelSlot(index));
            if (!model || !model->boneKeys) continue;
            const auto source = keyBlock ? reinterpret_cast<uintptr_t>(model->boneKeys) : reinterpret_cast<uintptr_t>(model);
            if (source != block.sourceIdentity) continue;
            if (slot != kModelSlotCount) return MMS_E_STALE;
            slot = index;
        }
        if (slot == kModelSlotCount) return MMS_E_STALE;
        auto& input = models[slot];
        auto*& target = keyBlock ? input.keys : input.flags;
        if (target) return MMS_E_STALE;
        target = &block;
    }
    auto change = std::make_shared<SceneChange>();
    const auto maximum = app.state.lastRegisteredFrame;
    change->ordinary.emplace(SceneChange::OrdinaryScope{app, history, app.SceneGeneration(), app.SceneRevision(),
        app.CurrentFrame(), maximum, maximum, view, edits});
    for (const auto& [slot, input] : models) {
        if (!input.keys) return MMS_E_UNSUPPORTED;
        const auto& block = *input.keys;
        const auto& model = *mdl::Mdl(app.ModelSlot(slot));
        const auto capacity = mdl::BoneKeyCapacity(model.boneKeys);
        const auto bytes = capacity * stride;
        if (block.elementBytes != stride || block.snapshotCount > capacity || block.sourceCapacityBytes != bytes ||
            block.before.size() != bytes || block.after.size() != bytes ||
            !view->BoneSourceCurrent(slot, model, mdl::BoneKeyPoolIdentity(model.boneKeys))) return MMS_E_STALE;
        std::vector<BoneKeyPayloadEdit> payloads;
        for (const auto& span : block.changed) {
            if (!span.bytes || span.offset >= bytes || span.bytes > bytes - span.offset) return MMS_E_STALE;
            const auto last = (span.offset + span.bytes - 1) / stride;
            for (auto index = span.offset / stride; index <= last; ++index) {
                if (!payloads.empty() && payloads.back().slot == index) continue;
                payloads.push_back({static_cast<unsigned>(index), Load<mdl::BoneKey>(block.before, index * stride),
                    Load<mdl::BoneKey>(block.after, index * stride)});
            }
        }
        if (input.flags) {
            const auto& flags = *input.flags;
            const auto start = offsetof(mdl::ModelRecord, keyVisitMap);
            const auto end = start + sizeof(model.keyVisitMap);
            if (flags.elementBytes != sizeof(model) || flags.snapshotCount != 1 ||
                flags.sourceCapacityBytes != sizeof(model) || flags.before.size() != sizeof(model) ||
                flags.after.size() != sizeof(model)) return MMS_E_STALE;
            for (const auto& span : flags.changed) {
                if (span.offset < start || span.offset >= end || span.bytes > end - span.offset)
                    return MMS_E_UNSUPPORTED;
                for (size_t offset = span.offset; offset < span.offset + span.bytes; ++offset) {
                    const auto index = static_cast<unsigned>(offset - start);
                    const auto patch = std::lower_bound(payloads.begin(), payloads.end(), index,
                        [](const auto& edit, unsigned value) { return edit.slot < value; });
                    // The public occupancy map is derived from reachable keys.
                    // Accept matching claims without writing the native scratch map.
                    if (index < model.boneCount || patch == payloads.end() || patch->slot != index ||
                        flags.before[offset] != (patch->before.frame != 0) ||
                        flags.after[offset] != (patch->after.frame != 0))
                        return MMS_E_UNSUPPORTED;
                }
            }
        }
        std::shared_ptr<HistoryChange> child;
        uint32_t registeredMaximum = 0;
        if (auto result = PlanBoneKeyPayload(app, slot, payloads, child, registeredMaximum)) return result;
        auto& largest = change->ordinary->maximumAfter;
        largest = (std::max)(largest, registeredMaximum);
        if (child) change->children.push_back(std::move(child));
    }
    if (!change->children.empty()) out = std::move(change);
    return MMS_OK;
}
MmsResult PlanBoneBlocks(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view, const std::shared_ptr<const LegacySceneMemoryEdits>& edits,
        std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    using Block = LegacySceneMemoryEdits::Block;
    struct Inputs { const Block* bones = nullptr; const Block* dirty = nullptr; };
    std::map<unsigned, Inputs> inputs;
    for (const auto& block : edits->Blocks()) {
        if (!block.allocationIndex) {
            if (ordinary) return MMS_E_UNSUPPORTED;
            continue;
        }
        if (block.storageType && *block.storageType == typeid(mdl::MorphRecord)) continue;
        if (ordinary && (!block.storageType || *block.storageType != typeid(mdl::BoneRecord))) return MMS_E_UNSUPPORTED;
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
    auto change = std::make_shared<BoneChange>(app, history, revision, view, edits, ordinary);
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
            if (!delta.mask) continue;
            if (ordinary) {
                delta.keyIndex = BoneKeyAtFrame(m, index, app.CurrentFrame());
                if (delta.keyIndex == SIZE_MAX || bone_curve::HasAuthoredTrack(model.raw, index)) return MMS_E_UNSUPPORTED;
                delta.keyBefore = delta.keyAfter = m.boneKeys[delta.keyIndex];
                for (unsigned axis = 0; axis < 3; ++axis)
                    if (delta.mask & (1u << axis)) delta.keyAfter.position[axis] = delta.after.position[axis];
                if (delta.mask & 8) std::memcpy(delta.keyAfter.rotation, delta.after.rotation.data(), sizeof(delta.keyAfter.rotation));
            }
            model.deltas.push_back(delta);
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
        const std::shared_ptr<const LegacySceneMemoryEdits>& edits, bool ordinary = false) {
    if (auto result = history.CheckNativeEdit()) return result;
    if ((ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) != &history) return MMS_E_NOT_READY;
    if (!view || !edits) return MMS_E_ARGUMENT;
    if (!view->IsCurrent(*edits) || edits->SceneOwnerIdentity() != reinterpret_cast<uintptr_t>(&app.state) ||
        edits->SceneGeneration() != app.SceneGeneration() || edits->SceneRevision() != app.SceneRevision() ||
        edits->SceneFrame() != app.CurrentFrame()) return MMS_E_STALE;
    return Ready(app, false) ? MMS_OK : MMS_E_BUSY;
}

struct CameraKeyMark {
    uint32_t slot, frame, previous, next;
    uint8_t before, after;
    bool Matches(const mdl::CameraKey& key) const noexcept {
        return key.frame == frame && key.previous == previous && key.next == next;
    }
};

// Selection is an explicit per-slot edit. Apply it after any native payload
// participant, which is allowed to preserve independent timeline selection.
struct CameraKeyMarks final : HistoryChange, std::enable_shared_from_this<CameraKeyMarks> {
    MMDApp& app;
    SharedHistory& history;
    const uint64_t scene, epoch, cursor, poolIdentity;
    std::vector<CameraKeyMark> marks;
    std::shared_ptr<HistoryChange> payload;
    bool recorded = false;

    CameraKeyMarks(MMDApp& a, SharedHistory& h, std::vector<CameraKeyMark> changes,
                   std::shared_ptr<HistoryChange> edit)
        : app(a), history(h), scene(a.SceneGeneration()), epoch(h.NativeEpoch()),
          cursor(negative_frames::LegacyHistoryCursor(a)), poolIdentity(mdl::KeyPoolIdentity(a.CameraKeys())),
          marks(std::move(changes)), payload(std::move(edit)) {}

    bool Current() const noexcept {
        return NativeHistory(&app) == &history && app.SceneGeneration() == scene && history.NativeEpoch() == epoch &&
            app.CameraMode() && Ready(app, recorded) && negative_frames::LegacyHistoryCursor(app) == cursor &&
            poolIdentity && mdl::KeyPoolIdentity(app.CameraKeys()) == poolIdentity;
    }
    bool MatchesCurrentTimeline() const noexcept override {
        return app.CameraMode() && negative_frames::LegacyHistoryCursor(app) == cursor;
    }
    uint64_t OwnBytes() const noexcept { return sizeof(*this) + 4 * sizeof(void*) + marks.capacity() * sizeof(CameraKeyMark); }

    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<CameraKeyMarks> source;
        std::unique_ptr<PreparedHistoryChange> payload;
        std::vector<uint8_t> observed;
        uint64_t bytes = 0;
        bool forward = false, consumed = false;

        bool IsCurrent() const noexcept override {
            if (consumed || !source->Current() || (payload && !payload->IsCurrent())) return false;
            const auto* pool = source->app.CameraKeys();
            const auto count = mdl::KeyPoolCapacity(pool);
            for (size_t i = 0; i < source->marks.size(); ++i) {
                const auto& mark = source->marks[i];
                if (mark.slot >= count || !mark.Matches(pool[mark.slot]) || pool[mark.slot].selected != observed[i]) return false;
            }
            return true;
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            if (payload) payload->Publish();
            auto* pool = source->app.CameraKeys();
            for (const auto& mark : source->marks) pool[mark.slot].selected = forward ? mark.after : mark.before;
            source->recorded = true;
            consumed = true;
        }
        bool TargetRetainedBytes(uint64_t& out) const noexcept override { out = bytes; return true; }
    };

    MmsResult PrepareMarks(bool forward, bool initial, bool retain, std::unique_ptr<PreparedHistoryChange>& out) {
        out.reset();
        return Boundary([&]() -> MmsResult {
            if (negative_frames::LegacyHistoryCursor(app) != cursor) return MMS_E_CONFLICT;
            if (recorded == initial || !Current()) return MMS_E_STALE;
            auto candidate = std::make_unique<Candidate>();
            candidate->source = shared_from_this();
            candidate->forward = forward;
            candidate->bytes = OwnBytes();
            const auto* pool = app.CameraKeys();
            const auto count = mdl::KeyPoolCapacity(pool);
            candidate->observed.reserve(marks.size());
            for (const auto& mark : marks) {
                if (mark.slot >= count || !mark.Matches(pool[mark.slot]) ||
                    (initial && pool[mark.slot].selected != mark.before)) return MMS_E_STALE;
                candidate->observed.push_back(pool[mark.slot].selected);
            }
            if (payload) {
                const auto result = initial ? payload->PrepareInitial(history, retain, candidate->payload)
                                            : payload->Prepare(forward, candidate->payload);
                if (result) return result;
                if (!candidate->payload) return MMS_E_NOT_READY;
                auto bytes = payload->RetainedBytes();
                candidate->payload->TargetRetainedBytes(bytes);
                candidate->bytes = resource_budget::Collector::Sum(candidate->bytes, bytes);
            }
            if (!candidate->IsCurrent()) return MMS_E_STALE;
            out = std::move(candidate);
            return MMS_OK;
        });
    }
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareMarks(forward, false, false, out);
    }
    MmsResult PrepareInitial(SharedHistory& requested, bool retain, std::unique_ptr<PreparedHistoryChange>& out) override {
        if (&requested != &history) return MMS_E_ARGUMENT;
        return PrepareMarks(true, true, retain, out);
    }
    uint64_t RetainedBytes() const noexcept override {
        return resource_budget::Collector::Sum(OwnBytes(), payload ? payload->RetainedBytes() : 0);
    }
    bool RequiresPhysicsReset() const noexcept override { return payload && payload->RequiresPhysicsReset(); }
    HistoryEffects Effects() const noexcept override {
        return HistoryEffects::ProjectData | HistoryEffects::SceneReadout | (payload ? payload->Effects() : HistoryEffects::None);
    }
};

bool ValidCameraKeyPayload(const mdl::CameraKey& key) noexcept {
    const auto finite = [](float value) { return std::isfinite(value); };
    if (key.perspective > 1 || key.fov < 1 || key.fov > 179 || key.parentModel < -1 || !finite(key.distance) ||
        (key.perspective && (key.distance == 0.f || !finite(-2.f / key.distance))) ||
        !std::all_of(std::begin(key.eye), std::end(key.eye), finite) ||
        !std::all_of(std::begin(key.target), std::end(key.target), finite)) return false;
    for (const auto& column : key.interpolation)
        for (auto value : column) if (value > 127) return false;
    return true;
}

bool SameCameraKeyReserved(const mdl::CameraKey& left, const mdl::CameraKey& right) noexcept {
    return !std::memcmp(left.reserved1, right.reserved1, sizeof(left.reserved1)) &&
        !std::memcmp(left.reserved2, right.reserved2, sizeof(left.reserved2));
}

MmsResult PlanLegacyCameraStructure(MMDApp& app, SharedHistory& history,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out) {
    using Key = mdl::CameraKey;
    const auto* live = app.CameraKeys();
    const auto capacity = mdl::KeyPoolCapacity(live);
    std::vector<LegacyCameraKeySlot> changes;
    for (size_t slot = 0; slot < capacity; ++slot) {
        const auto before = Load<Key>(block.before, slot * sizeof(Key));
        const bool occupied = !slot || live[slot].frame;
        if (occupied && (slot >= block.snapshotCount || std::memcmp(&live[slot], &before, sizeof(Key))))
            return MMS_E_STALE;
        const auto after = Load<Key>(block.after, slot * sizeof(Key));
        if (!std::memcmp(&before, &after, sizeof(Key))) continue;
        if (slot && !after.frame) {
            if (!occupied) return MMS_E_UNSUPPORTED;
            changes.push_back({uint32_t(slot), {}});
            continue;
        }
        if ((!slot && (after.frame || after.previous)) || after.frame > frame_limits::maximum ||
            after.selected > 1 || !ValidCameraKeyPayload(after)) return MMS_E_ARGUMENT;
        if (!SameCameraKeyReserved(before, after)) return MMS_E_UNSUPPORTED;
        changes.push_back({uint32_t(slot), after});
    }
    return PlanLegacyCameraSlots(app, history, changes, out);
}

MmsResult PlanOrdinaryCameraKeys(MMDApp& app, SharedHistory& history,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out) {
    using Key = mdl::CameraKey;
    const auto* live = app.CameraKeys();
    const auto capacity = mdl::KeyPoolCapacity(live);
    const auto bytes = capacity * sizeof(Key);
    if (!mdl::KeyPoolIdentity(live) || block.sourceIdentity != reinterpret_cast<uintptr_t>(live) ||
        block.elementBytes != sizeof(Key) || block.sourceCapacityBytes != bytes || !block.snapshotCount ||
        block.snapshotCount > capacity || block.before.size() != bytes || block.after.size() != bytes)
        return MMS_E_STALE;
    const auto editsLinks = [](const auto& span) {
        const auto offset = span.offset % sizeof(Key);
        return offset < offsetof(Key, distance) || span.bytes > sizeof(Key) - offset;
    };
    if (std::any_of(block.changed.begin(), block.changed.end(), editsLinks))
        return PlanLegacyCameraStructure(app, history, block, out);

    std::vector<bool> reachable(block.snapshotCount);
    std::vector<CameraMotionRangeKey> rows;
    std::vector<CameraKeyMark> marks;
    int first = frame_limits::maximum, last = -1;
    uint32_t previous = 0;
    for (uint32_t slot = 0;;) {
        if (slot >= reachable.size() || reachable[slot]) return MMS_E_STALE;
        reachable[slot] = true;
        const auto offset = slot * sizeof(Key);
        const auto before = Load<Key>(block.before, offset);
        auto after = Load<Key>(block.after, offset);
        if (std::memcmp(&live[slot], &before, sizeof(Key)) || before.frame > frame_limits::maximum ||
            (slot ? before.previous != previous || before.frame <= live[previous].frame : before.frame != 0))
            return MMS_E_STALE;

        CameraMotionRangeKey row{int(before.frame), {after.eye[0], after.eye[1], after.eye[2],
            after.target[0], after.target[1], after.target[2], after.distance, double(after.fov),
            double(after.perspective), double(after.parentModel), double(after.parentBone)}, true, {}};
        std::memcpy(row.controls.data(), after.interpolation, sizeof(after.interpolation));
        if (after.selected != before.selected) {
            if (after.selected > 1) return MMS_E_ARGUMENT;
            marks.push_back({slot, before.frame, before.previous, before.next, before.selected, after.selected});
            after.selected = before.selected;
        }
        if (std::memcmp(&before, &after, sizeof(Key))) {
            if (!SameCameraKeyReserved(before, after) ||
                (after.parentModel == -1 && after.parentBone != before.parentBone)) return MMS_E_UNSUPPORTED;
            if (!ValidCameraKeyPayload(after)) return MMS_E_ARGUMENT;
            first = (std::min)(first, row.frame);
            last = row.frame;
        }
        rows.push_back(row);
        if (!before.next) break;
        previous = slot;
        slot = before.next;
    }
    for (const auto& span : block.changed) {
        const auto firstSlot = span.offset / sizeof(Key);
        const auto lastSlot = (span.offset + span.bytes - 1) / sizeof(Key);
        for (auto slot = firstSlot; slot <= lastSlot; ++slot)
            if (slot >= reachable.size() || !reachable[slot]) return MMS_E_UNSUPPORTED;
    }
    std::shared_ptr<HistoryChange> payload;
    if (last >= 0) {
        rows.erase(std::remove_if(rows.begin(), rows.end(), [=](const auto& row) {
            return row.frame < first || row.frame > last;
        }), rows.end());
        if (auto result = PlanSignedCameraMotionRange(app, history, first, last, rows, payload)) return result;
    }
    if (marks.empty()) out = std::move(payload);
    else out = std::make_shared<CameraKeyMarks>(app, history, std::move(marks), std::move(payload));
    return MMS_OK;
}
}
bool OrdinaryPluginSceneEditReady(MMDApp& app, bool replay, void* allowedCapture) noexcept {
    return Ready(app, replay, allowedCapture);
}
MmsResult PlanLegacyOrdinaryBoneEdit(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const std::shared_ptr<const LegacySceneMemoryEdits>& edits, std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset(); return Boundary([&]() -> MmsResult {
        if (auto result = Admission(app, history, view, edits, true)) return result;
        if (app.CameraMode() || !edits->Meshes().empty()) return MMS_E_UNSUPPORTED;
        if (std::any_of(edits->Blocks().begin(), edits->Blocks().end(), IsBoneKeyBlock))
            return PlanOrdinaryBoneKeys(app, history, view, edits, out);
        auto all = std::make_shared<SceneChange>();
        std::shared_ptr<HistoryChange> bones;
        if (auto result = PlanBoneBlocks(app, history, view, edits, bones, true)) return result;
        if (bones) all->children.push_back(std::move(bones));
        std::shared_ptr<HistoryChange> morphs;
        if (auto result = PlanMorphBlocks(app, history, view, edits, morphs, true)) return result;
        if (morphs) all->children.push_back(std::move(morphs));
        if (all->children.size() == 1) out = all->children.front();
        else if (!all->children.empty()) out = std::move(all);
        return MMS_OK;
    });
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
MmsResult PlanLegacyOrdinaryCameraModeEdit(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const std::shared_ptr<const LegacySceneMemoryEdits>& edits, std::shared_ptr<HistoryChange>& out,
        LegacyCameraModeEdit& kind) noexcept {
    kind = LegacyCameraModeEdit::Light;
    out.reset(); return Boundary([&]() -> MmsResult {
        if (auto result = Admission(app, history, view, edits, true)) return result;
        if (!app.CameraMode()) return MMS_E_NOT_READY;
        if (!edits->Meshes().empty()) return MMS_E_UNSUPPORTED;
        if (edits->Blocks().empty()) return MMS_OK;
        if (edits->Blocks().size() != 1) return MMS_E_UNSUPPORTED;
        const auto& block = edits->Blocks().front();
        if (block.allocationIndex && block.storageType && *block.storageType == typeid(mdl::CameraKey) &&
            block.changedPointers.empty()) {
            kind = LegacyCameraModeEdit::Keys;
            return PlanOrdinaryCameraKeys(app, history, block, out);
        }
        if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
        if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
            *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
            block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
            block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState)) return MMS_E_STALE;
        uint32_t cameraMask = 0;
        bool lighting = false;
        bool parentChanged = false;
        for (const auto& span : block.changed) for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            if (LightByte(byte)) {
                const auto word = (byte - lightOffset) / sizeof(uint32_t);
                if (word >= 3 && (word < ambientWord || word >= ambientWord + 3)) {
                    runtime_log::Trace("LEGACY_MMD camera-mode write rejected at root offset 0x%zX", byte);
                    return MMS_E_UNSUPPORTED;
                }
                lighting = true;
                continue;
            }
            if (byte == projectionOffset) { cameraMask |= 1u << 8; continue; }
            if ((byte >= cameraParentModelOffset && byte - cameraParentModelOffset < sizeof(int32_t)) ||
                (byte >= cameraParentBoneOffset && byte - cameraParentBoneOffset < sizeof(int32_t))) {
                parentChanged = true;
                continue;
            }
            unsigned field = 0;
            for (; field < cameraPoseOffsets.size(); ++field)
                if (byte >= cameraPoseOffsets[field] && byte - cameraPoseOffsets[field] < sizeof(float)) break;
            if (field == cameraPoseOffsets.size()) {
                runtime_log::Trace("LEGACY_MMD camera-mode write rejected at root offset 0x%zX", byte);
                return MMS_E_UNSUPPORTED;
            }
            cameraMask |= 1u << field;
        }
        if (!cameraMask && !parentChanged) return PlanLightBlock(app, history, view, edits, block, out, true);
        if (lighting) return MMS_E_UNSUPPORTED;
        if (app.CameraParentModel() != Load<int32_t>(block.before, cameraParentModelOffset) ||
            app.CameraParentBone() != Load<int32_t>(block.before, cameraParentBoneOffset) ||
            app.state.cameraReferenceMode != Load<unsigned char>(block.before, 0x378)) return MMS_E_STALE;
        const CameraPoseParent parent{Load<int32_t>(block.after, cameraParentModelOffset),
            Load<int32_t>(block.after, cameraParentBoneOffset)};
        if (parentChanged && app.state.followCameraEnabled) return MMS_E_UNSUPPORTED;
        if (parentChanged && parent.model == -1 && app.CameraParentModel() == -1) return MMS_E_ARGUMENT;
        const auto projection = Load<uint8_t>(block.after, projectionOffset);
        if (projection > 1) return MMS_E_ARGUMENT;
        if (app.CameraPerspective() != Load<uint8_t>(block.before, projectionOffset)) return MMS_E_STALE;
        const auto current = Read(app);
        std::array<float, 8> target{};
        for (unsigned i = 0; i < target.size(); ++i) {
            const auto source = i < current.size() ? current[i] : app.CameraFov();
            const auto before = Load<float>(block.before, cameraPoseOffsets[i]);
            if (std::memcmp(&source, &before, sizeof(source))) return MMS_E_STALE;
            target[i] = Load<float>(block.after, cameraPoseOffsets[i]);
            if (!std::isfinite(target[i]) || std::abs(target[i]) > 1.e7f) return MMS_E_ARGUMENT;
        }
        if (app.CurrentFrame() < 0) {
            std::array<double, 11> pose{};
            std::copy(target.begin(), target.end(), pose.begin());
            pose[8] = projection;
            pose[9] = parent.model;
            pose[10] = parent.bone;
            if (parentChanged) cameraMask |= (1u << 9) | (1u << 10);
            kind = LegacyCameraModeEdit::Keys;
            return PlanNegativeCameraPoseRegistration(app, history, pose, cameraMask, out);
        }
        kind = LegacyCameraModeEdit::Pose;
        return PlanCameraPoseRegistration(app, target, projection != 0, cameraMask, parentChanged ? &parent : nullptr, out);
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
