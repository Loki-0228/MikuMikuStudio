#include "legacy_scene_history.hpp"
#include "local_pose_host.hpp"
#include "local_bone_sample.hpp"
#include "native_history_commands.hpp"
#include "scene_edit_source.hpp"
#include "history_runtime.hpp"
#include "native_pose_scope.hpp"
#include "native_object_commands.hpp"
#include "native_bone_registration.hpp"
#include "native_morph_keys.hpp"
#include "native_display_keys.hpp"
#include <type_traits>
#include "native_global_registration.hpp"
#include "native_signed_key_delete.hpp"
#include "../animation/negative_history.hpp"
#include "scene_object_history.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/bone_scale.hpp"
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
constexpr std::array<size_t, 7> CameraOffsets(LegacyMmdLayout layout) noexcept {
    return {0x36C, 0x370, 0x374, 0x348, 0x34C, 0x350, layout.Offset(0xA1900)};
}
constexpr size_t fovOffset = 0x9F0B4;
constexpr size_t projectionOffset = 0x354;
const size_t cameraParentModelOffset = offsetof(MMDAppState, cameraParentModel);
const size_t cameraParentBoneOffset = offsetof(MMDAppState, cameraParentBone);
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
    const bool input;
    const bool mouse;
    Change(MMDApp& a, SharedHistory& h, uint64_t journal, Values oldValues, Values newValues, unsigned changed,
           const std::shared_ptr<LegacySceneMemoryView>& v, const std::shared_ptr<const LegacySceneMemoryEdits>& e,
           bool fromInput = false, bool fromMouse = false)
        : app(a), history(h), scene(a.SceneGeneration()), revision(a.SceneRevision()),
          pool(mdl::KeyPoolIdentity(a.CameraKeys())), binding(BoundNativePoseGeneration(&a)), journalRevision(journal),
          frame(a.CurrentFrame()), parentModel(a.CameraParentModel()), parentBone(a.CameraParentBone()),
          watchMode(a.state.cameraReferenceMode), before(oldValues), after(newValues), mask(changed), view(v), edits(e),
          input(fromInput), mouse(fromMouse) {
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
        if (thread != GetCurrentThreadId() || (input ? NativeHistory(&app) : BoundNativePoseHistory(&app)) != &history ||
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
                !Ready(source->app, source->published, source->mouse && !source->published ? source->app.MainWindow() : nullptr) ||
                BoundNativePoseGeneration(&source->app) != binding ||
                source->app.CurrentFrame() != frame || !Equal(Read(source->app), expected)) return false;
            if (source->published) return true;
            // Input owns its values. The projection has already been restored.
            if (source->input) return source->InitialCurrent();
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
            if (!Ready(app, published, mouse && !published ? app.MainWindow() : nullptr)) return MMS_E_BUSY;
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
        const auto next = key.next;
        if (next && (next < model.boneCount || next >= capacity || model.boneKeys[next].previous != index ||
                     model.boneKeys[next].frame <= key.frame)) return SIZE_MAX;
        if (key.frame == target) return index;
        if (key.frame > target || !next) return SIZE_MAX;
        index = next;
    }
}
bool SameAuthoredKey(const mdl::BoneKey& a, const mdl::BoneKey& b) noexcept {
    // Timeline selection is independent of the stored motion.
    return a.frame == b.frame && a.previous == b.previous && a.next == b.next &&
        a.physicsDisabled == b.physicsDisabled &&
        !std::memcmp(a.interpolation,b.interpolation,sizeof(a.interpolation)) &&
        !std::memcmp(a.position,b.position,sizeof(a.position)) && !std::memcmp(a.rotation,b.rotation,sizeof(a.rotation));
}
bool BoneOwnerCurrent(MMDApp& app, unsigned slot, MmsObjectRef expected) noexcept {
    const auto* raw = slot < kModelSlotCount ? app.ModelSlot(slot) : nullptr;
    MmsObjectRef current{};
    return raw && FindSceneObjectIdentity(raw,current) && current.id.lo == expected.id.lo &&
        current.id.hi == expected.id.hi && current.generation == expected.generation;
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
// Dirty flags may never overlap any selection or another model's flags.
// Recheck from live slots when committing and replaying a prepared change.
MmsResult CheckBoneStorage(MMDApp& app, unsigned slot, const mdl::ModelRecord& model) noexcept {
    if (!model.boneCount) return MMS_OK;
    const auto dirty = reinterpret_cast<uintptr_t>(model.bonePhysicsState);
    for (int i = 0; i < kModelSlotCount; ++i) {
        const auto* other = mdl::Mdl(app.ModelSlot(i));
        if (!other || !other->boneCount) continue;
        if (unsigned(i) != slot && (model.boneTable == other->boneTable || model.boneKeys == other->boneKeys))
            return MMS_E_UNSUPPORTED;
        if (!dirty) continue;
        const auto overlaps = [&](const void* start) {
            if (!start) return false;
            const auto address = reinterpret_cast<uintptr_t>(start);
            return dirty <= address ? address - dirty < model.boneCount : dirty - address < other->boneCount;
        };
        if (overlaps(other->boneSelection) ||
            (unsigned(i) != slot && overlaps(other->bonePhysicsState))) return MMS_E_STALE;
    }
    return MMS_OK;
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
        uint64_t keys, sourceGeneration;
        std::shared_ptr<RetainedSceneObject> owner;
        std::vector<unsigned char> metadata;
        std::vector<Delta> deltas;
        // The mark is shared by all pose channels, including scale. Do not
        // let a later replay discard an intervening unregistered edit.
        std::vector<std::pair<unsigned,bone_scale::Matrix>> flagScales;
        Model(MMDApp& app, unsigned index, uint64_t generation) : slot(index), raw(app.ModelSlot(index)),
            bones(mdl::Mdl(raw)->boneTable), dirty(mdl::Mdl(raw)->bonePhysicsState), count(mdl::Mdl(raw)->boneCount),
            keys(mdl::BoneKeyPoolIdentity(mdl::Mdl(raw)->boneKeys)), sourceGeneration(generation),
            owner(RetainSceneObject(app, MMS_OBJECT_MODEL, index)) {
            BoneStructure(*mdl::Mdl(raw), [&](const void* value, size_t bytes) {
                const auto* first = static_cast<const unsigned char*>(value); metadata.insert(metadata.end(), first, first + bytes);
            });
        }
        bool Current(MMDApp& app) const noexcept {
            if (app.ModelSlot(slot) != raw || !owner || !owner->Present() || !SceneObjectPresent(raw, owner->Id())) return false;
            const auto& m = *mdl::Mdl(raw);
            if (m.boneTable != bones || m.bonePhysicsState != dirty || m.boneCount != count ||
                !keys || mdl::BoneKeyPoolIdentity(m.boneKeys) != keys || CheckBoneStorage(app,slot,m) ||
                (!flagScales.empty() && !LocalPoseStorageIsolated(app,slot))) return false;
            for (const auto& [index,scale] : flagScales)
                if (bone_scale::Pose(raw,int(index)) != scale) return false;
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
            const auto& expectedPose = applied ? d.after : d.before;
            const auto pose = ReadBone(model, d.index);
            if ((d.mask & 16) && !SameBone(pose,expectedPose)) return false;
            if (!(d.mask & 15)) continue;
            if (d.keyIndex == SIZE_MAX || BoneKeyAtFrame(model, d.index, frame) != d.keyIndex ||
                bone_curve::HasAuthoredTrack(m.raw, d.index)) return false;
            const auto& key = model.boneKeys[d.keyIndex];
            const auto& expectedKey = applied ? d.keyAfter : d.keyBefore;
            if (!published && !SameAuthoredKey(key,expectedKey)) return false;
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
        // Reopening a retained object renews its generation. Only a published
        // history entry may follow it across that transition.
        for (const auto& m : models) {
            if (!BoneOwnerCurrent(app, m.slot, {m.owner->Id(), m.sourceGeneration})) return false;
            for (const auto& d : m.deltas)
                if (!SameBone(ReadBone(*mdl::Mdl(m.raw), d.index), d.before)) return false;
        }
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
        int32_t mode;
        std::vector<std::array<float,7>> backups;
        mutable resource_budget::Collector resources;
        uint64_t bytes = 0;
        bool consumed = false;
        Candidate(std::shared_ptr<BoneChange> s, bool f) : source(std::move(s)), forward(f), serial(source->serial),
            binding(BoundNativePoseGeneration(&source->app)), frame(source->app.CurrentFrame()),
            mode(source->app.PlaybackPhysicsMode()) {
            if (!source->published) { view = source->view.lock(); edits = source->edits.lock(); }
            for (const auto& m : source->models) for (const auto& d : m.deltas) {
                expected.push_back(ReadBone(*mdl::Mdl(m.raw), d.index));
                if (!m.flagScales.empty() && (d.mask & 16)) {
                    auto& backup = backups.emplace_back();
                    std::memcpy(backup.data(),m.bones[d.index].ikBackup,sizeof(backup));
                }
            }
        }
        bool IsCurrent() const noexcept override {
            if (consumed || source->serial != serial || source->applied == forward || !source->Structure() ||
                !Ready(source->app, source->published) || BoundNativePoseGeneration(&source->app) != binding ||
                source->app.CurrentFrame() != frame) return false;
            if (!backups.empty() && source->app.PlaybackPhysicsMode() != mode) return false;
            size_t index = 0, flag = 0;
            for (const auto& m : source->models) {
                if (!m.owner->CoversBookkeeping(resources)) return false;
                for (const auto& d : m.deltas) {
                    if (!SameBone(ReadBone(*mdl::Mdl(m.raw), d.index), expected[index++])) return false;
                    if (!m.flagScales.empty() && (d.mask & 16) &&
                        std::memcmp(backups[flag++].data(),m.bones[d.index].ikBackup,sizeof(backups[0]))) return false;
                }
            }
            if (source->published) return source->OrdinaryCurrent();
            if (source->ordinary) return source->InitialCurrent();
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
                if (source->ordinary && (d.mask & 15)) {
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
        for (const auto& m : models) {
            add(m.metadata.capacity());
            add(m.deltas.capacity() * sizeof(Delta));
            add(m.flagScales.capacity() * sizeof(m.flagScales[0]));
        }
        return bytes;
    }
};
#include "legacy_morph_history.inc"
#include "legacy_light_history.inc"
#include "legacy_global_key_history.inc"
#include "legacy_editor_state_history.inc"
// Compose participants that own disjoint fields or models. Validate each
// candidate before the first native store.
struct SceneChange final : HistoryChange, std::enable_shared_from_this<SceneChange> {
    struct OrdinaryScope {
        MMDApp& app;
        SharedHistory& history;
        uint64_t scene, revision;
        int frame;
        uint32_t maximumBefore, maximumAfter;
        std::vector<MmsBoneKeySetV1> samples;
        std::vector<MmsMorphKeySetV1> morphSamples;
        std::vector<MmsDisplayKeySetV1> displaySamples;
    };
    std::optional<OrdinaryScope> ordinary;
    MmsHandle sourceId = 0;
    std::shared_ptr<SceneEditSourceProof> proof;
    MmsResult CheckSource() const noexcept {
        if (published || !sourceId) return MMS_OK;
        if (!proof) return MMS_E_STALE;
        MmsSceneEditSourceV1 info{{sizeof(info),1,0}};
        if (auto r = proof->Query(info)) return r;
        if (info.h.size != sizeof(info) || info.h.major != 1 || info.h.minor != 0 ||
            info.source != sourceId || info.kind != MMS_SCENE_EDIT_SOURCE_HOST_COMMAND) return MMS_E_STALE;
        constexpr auto required = MMS_SCENE_EDIT_SOURCE_READABLE | MMS_SCENE_EDIT_SOURCE_WRITABLE;
        return info.flags == required ? MMS_OK : MMS_E_BUSY;
    }
    std::vector<std::shared_ptr<HistoryChange>> children;
    bool published = false;
    bool Current() const noexcept {
        if (CheckSource() != MMS_OK) return false;
        if (!ordinary) return true;
        const auto& scope = *ordinary;
        if (NativeHistory(&scope.app) != &scope.history || scope.app.SceneGeneration() != scope.scene ||
            scope.app.CameraMode() || !Ready(scope.app, published)) return false;
        if (published) return true;
        if (scope.app.SceneRevision() != scope.revision || scope.app.CurrentFrame() != scope.frame) return false;
        for (const auto& h : scope.samples) {
            if (!BoneOwnerCurrent(scope.app,h.modelSlot,h.object)) return false;
            const auto& model = *mdl::Mdl(scope.app.ModelSlot(h.modelSlot));
            if (!model.boneKeys || model.boneCount != h.boneCount ||
                mdl::BoneKeyPoolIdentity(model.boneKeys) != h.poolGeneration ||
                mdl::BoneKeyCapacity(model.boneKeys) != h.capacity ||
                CheckBoneStorage(scope.app,h.modelSlot,model)) return false;
        }
        for (const auto& h : scope.morphSamples) {
            if (!BoneOwnerCurrent(scope.app,h.modelSlot,h.object)) return false;
            const auto& model = *mdl::Mdl(scope.app.ModelSlot(h.modelSlot));
            if (!model.morphKeys || model.morphCount != h.morphCount ||
                mdl::MorphKeyPoolIdentity(model.morphKeys) != h.poolGeneration ||
                mdl::MorphKeyCapacity(model.morphKeys) != h.capacity ||
                CheckMorphStorage(scope.app,h.modelSlot,model)) return false;
        }
        for (const auto& h : scope.displaySamples) {
            if (!BoneOwnerCurrent(scope.app,h.modelSlot,h.object)) return false;
            const auto& model = *mdl::Mdl(scope.app.ModelSlot(h.modelSlot));
            if (!model.displayKeys || model.ikChainCount != h.ikCount || model.boneOrderCount != h.parentCount ||
                mdl::KeyPoolIdentity(model.displayKeys) != h.poolGeneration ||
                mdl::KeyPoolCapacity(model.displayKeys) != h.capacity) return false;
        }
        return true;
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
            source->proof.reset();
            consumed = true;
        }
        bool TargetRetainedBytes(uint64_t& out) const noexcept override { out = bytes; return true; }
    };
    uint64_t OwnBytes() const noexcept {
        return sizeof(*this) + 4 * sizeof(void*) + children.capacity() * sizeof(children[0]) +
            (ordinary ? ordinary->samples.capacity() * sizeof(MmsBoneKeySetV1) +
                        ordinary->morphSamples.capacity() * sizeof(MmsMorphKeySetV1) +
                        ordinary->displaySamples.capacity() * sizeof(MmsDisplayKeySetV1) : 0);
    }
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
    HistoryEffects Effects() const noexcept override {
        if (!ordinary || ordinary->morphSamples.empty()) return HistoryEffects::All;
        auto effects = HistoryEffects::None;
        for (const auto& child : children) effects = effects | child->Effects();
        return effects;
    }
};
bool IsBoneKeyBlock(const LegacySceneMemoryEdits::Block& block) noexcept {
    return block.storageType && *block.storageType == typeid(mdl::BoneKey);
}
MmsResult PlanBoneBlocks(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view, const std::shared_ptr<const LegacySceneMemoryEdits>& edits,
        std::shared_ptr<HistoryChange>& out) {
    using Block = LegacySceneMemoryEdits::Block;
    struct Inputs { const Block* bones = nullptr; const Block* dirty = nullptr; uint64_t generation = 0; };
    std::map<unsigned, Inputs> inputs;
    for (const auto& block : edits->Blocks()) {
        if (!block.allocationIndex) continue;
        if (block.storageType && (*block.storageType == typeid(mdl::MorphRecord) ||
            *block.storageType == typeid(mdl::LightKey) ||
            *block.storageType == typeid(mdl::SelfShadowKey) ||
            *block.storageType == typeid(mdl::GravityKey) ||
            *block.storageType == typeid(mdl::AccessoryKey) ||
            *block.storageType == typeid(mdl::AccessoryRecord) ||
            *block.storageType == typeid(mdl::ModelRecord) ||
            *block.storageType == typeid(mdl::ModelMaterialRecord) ||
            *block.storageType == typeid(mdl::RigidRecord) ||
            *block.storageType == typeid(mdl::JointRecord))) continue;
        if (IsBoneKeyBlock(block)) return MMS_E_UNSUPPORTED;
        if (!block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
        unsigned found = kModelSlotCount;
        MmsObjectRef object{};
        if (!view->BoneBlockOwner(block,found,object)) return MMS_E_UNSUPPORTED;
        if (!BoneOwnerCurrent(app,found,object)) return MMS_E_STALE;
        const bool dirty = *block.storageType != typeid(mdl::BoneRecord);
        auto& input = inputs[found]; auto*& target = dirty ? input.dirty : input.bones;
        if (target) return MMS_E_UNSUPPORTED;
        input.generation = object.generation;
        target = &block;
        const auto& m = *mdl::Mdl(app.ModelSlot(found));
        const auto stride = dirty ? size_t(1) : sizeof(mdl::BoneRecord);
        const auto bytes = m.boneCount * stride;
        if (!m.boneCount || block.elementBytes != stride || block.snapshotCount != m.boneCount ||
            block.sourceCapacityBytes != bytes || block.before.size() != bytes || block.after.size() != bytes) return MMS_E_STALE;
        for (const auto& span : block.changed) for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            const auto offset = byte % stride;
            if (dirty && block.after[byte] > 1) return MMS_E_ARGUMENT;
            if (!dirty && (offset < offsetof(mdl::BoneRecord,trans) ||
                offset >= offsetof(mdl::BoneRecord,rotQuat) + sizeof(mdl::BoneRecord::rotQuat))) return MMS_E_UNSUPPORTED;
        }
    }
    if (inputs.empty()) return MMS_OK;
    uint64_t revision = 0; if (auto result = history.Revision(revision)) return result;
    auto change = std::make_shared<BoneChange>(app, history, revision, view, edits, false);
    for (const auto& [slot, input] : inputs) {
        const auto& m = *mdl::Mdl(app.ModelSlot(slot));
        if (auto r = CheckBoneStorage(app,slot,m)) return r;
        if (!view->BoneSourceCurrent(slot, m, mdl::BoneKeyPoolIdentity(m.boneKeys)))
            return MMS_E_STALE;
        change->models.emplace_back(app, slot, input.generation);
        auto& model = change->models.back();
        for (unsigned index = 0; index < m.boneCount; ++index) {
            BoneChange::Delta delta; delta.index = index; delta.before = delta.after = ReadBone(m, index);
            if (input.bones) {
                const auto base = index * sizeof(mdl::BoneRecord);
                for (unsigned axis = 0; axis < 3; ++axis) {
                    delta.after.position[axis] = Load<float>(input.bones->after, base + offsetof(mdl::BoneRecord,trans) + axis * sizeof(float));
                    if (std::memcmp(&delta.before.position[axis], &delta.after.position[axis], sizeof(float))) delta.mask |= 1u << axis;
                }
                std::memcpy(delta.after.rotation.data(), input.bones->after.data() + base + offsetof(mdl::BoneRecord,rotQuat), sizeof(delta.after.rotation));
                if (std::memcmp(delta.before.rotation.data(), delta.after.rotation.data(), sizeof(delta.after.rotation))) delta.mask |= 8;
            }
            if (input.dirty) { delta.after.dirty = input.dirty->after[index]; if (delta.before.dirty != delta.after.dirty) delta.mask |= 16; }
            if (!FiniteBone(delta.before) || !FiniteBone(delta.after)) return MMS_E_ARGUMENT;
            if (!delta.mask) continue;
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
        const auto offsets = CameraOffsets(view->Layout());
        unsigned mask = 0;
        for (const auto& span : block.changed) for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            bool allowed = false;
            for (unsigned i = 0; i < offsets.size(); ++i) if (byte >= offsets[i] && byte - offsets[i] < sizeof(float)) {
                allowed = true; mask |= 1u << i; break;
            }
            if (!allowed && !(allowLight && (LightByte(byte) || EnvScalarByte(byte, view->Layout()) || ViewToggleByte(byte, view->Layout()) || SessionParamByte(byte, view->Layout()) || WorkspaceParamByte(byte, view->Layout()) || EditorStateByte(byte, view->Layout()) || PathBlockByte(byte, view->Layout()) || WindowUiStateByte(byte, view->Layout()) || RootArrayMirrorByte(byte, view->Layout()) || RuntimeMiscByte(byte, view->Layout()) || RootMirror2Byte(byte, view->Layout()) || KeyStateByte(byte, view->Layout()) || UiLatchByte(byte, view->Layout())))) return MMS_E_UNSUPPORTED;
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
    // Drag-time key frames are display values, not a writable scene baseline.
    if (edits->ContainsPreviewKeys()) return MMS_E_BUSY;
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
#include "bone_key_batch_host.inc"
#include "pose_batch_host.inc"
bool OrdinaryPluginSceneEditReady(MMDApp& app, bool replay, void* allowedCapture) noexcept {
    return Ready(app, replay, allowedCapture);
}
void LegacyCameraInput::Begin(MMDApp& app, void* root, LegacyMmdLayout selected, bool allow, bool fromMouse, bool release) noexcept {
    layout = selected;
    mouse = fromMouse;
    before = Read(app);
    parentModel = app.CameraParentModel();
    parentBone = app.CameraParentBone();
    watchMode = app.state.cameraReferenceMode;
    pool = mdl::KeyPoolIdentity(app.CameraKeys());
    allowed = allow && pool && app.CameraMode() && !app.state.followCameraEnabled && Finite(before) &&
        Ready(app, false, mouse ? app.MainWindow() : nullptr);
    projectedMode = (release || ((!mouse || allowed) && app.CameraMode())) ? 1 : 0;
    after = before;
    Project(root);
}
void LegacyCameraInput::Project(void* root) noexcept {
    auto* bytes = static_cast<unsigned char*>(root);
    mode = bytes[0x328];
    bytes[0x328] = projectedMode;
    const auto offsets = CameraOffsets(layout);
    for (size_t i = 0; i < offsets.size(); ++i) {
        auto* field = bytes + offsets[i];
        std::memcpy(&saved[i], field, sizeof(float));
        std::memcpy(field, &after[i], sizeof(float));
    }
    active = true;
}

bool LegacyCameraInput::Restore(void* root) noexcept {
    auto* bytes = static_cast<unsigned char*>(root);
    allowed = allowed && bytes[0x328] == projectedMode;
    bytes[0x328] = mode;
    after = before;
    const auto offsets = CameraOffsets(layout);
    for (size_t i = 0; i < offsets.size(); ++i) {
        auto* field = bytes + offsets[i];
        std::memcpy(&after[i], field, sizeof(float));
        std::memcpy(field, &saved[i], sizeof(float));
    }
    active = false;
    return allowed && !Equal(before, after);
}

bool LegacyCameraInput::Current(MMDApp& app) const noexcept {
    return pool == mdl::KeyPoolIdentity(app.CameraKeys()) && app.CameraParentModel() == parentModel &&
        app.CameraParentBone() == parentBone && app.state.cameraReferenceMode == watchMode && Equal(Read(app), after);
}

bool LegacyCameraInput::Preview(MMDApp& app, const LegacyCameraInput& sample) noexcept {
    if (!Current(app) || sample.layout.version != layout.version || !sample.allowed || !Equal(sample.before, after) ||
        !Finite(sample.after) || !app.CameraMode() || app.state.followCameraEnabled ||
        !Ready(app, false, app.MainWindow()) || (app.CameraPerspective() &&
        (!sample.after[6] || !std::isfinite(-2.f / sample.after[6])))) return false;
    after = sample.after;
    Write(app, after, 127);
    return true;
}

void LegacyCameraInput::Rollback(MMDApp& app) const noexcept {
    if (Current(app)) Write(app, before, 127);
}

MmsResult LegacyCameraInput::Plan(MMDApp& app, SharedHistory& history, uint64_t journal,
                                  std::shared_ptr<HistoryChange>& out) const {
    if (!Finite(before) || !Finite(after)) return MMS_E_ARGUMENT;
    if (app.CameraPerspective() && (!after[6] || !std::isfinite(-2.f / after[6]))) return MMS_E_ARGUMENT;
    if (!Ready(app, false, mouse ? app.MainWindow() : nullptr) || NativeHistory(&app) != &history || BoundNativePoseHistory(&app) ||
        pool != mdl::KeyPoolIdentity(app.CameraKeys()) || app.CameraParentModel() != parentModel ||
        app.CameraParentBone() != parentBone || app.state.cameraReferenceMode != watchMode) return MMS_E_STALE;
    unsigned mask = 0;
    for (unsigned i = 0; i < saved.size(); ++i)
        if (before[i] != after[i]) mask |= 1u << i;
    if (!mask) return MMS_OK;
    auto change = std::make_shared<Change>(app, history, journal, before, after, mask, nullptr, nullptr, true, mouse);
    if (!change->InitialCurrent()) return MMS_E_STALE;
    out = std::move(change);
    return MMS_OK;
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
        if (block.allocationIndex && block.storageType && block.changedPointers.empty()) {
            if (*block.storageType == typeid(mdl::CameraKey)) {
                kind = LegacyCameraModeEdit::Keys;
                return PlanOrdinaryCameraKeys(app, history, block, out);
            }
            if (*block.storageType == typeid(mdl::LightKey)) {
                kind = LegacyCameraModeEdit::Keys;
                return PlanOrdinaryGlobalKeys<mdl::LightKey>(app, history, block, out);
            }
            if (*block.storageType == typeid(mdl::SelfShadowKey)) {
                kind = LegacyCameraModeEdit::Keys;
                return PlanOrdinaryGlobalKeys<mdl::SelfShadowKey>(app, history, block, out);
            }
            if (*block.storageType == typeid(mdl::GravityKey)) {
                kind = LegacyCameraModeEdit::Keys;
                return PlanOrdinaryGlobalKeys<mdl::GravityKey>(app, history, block, out);
            }
            if (*block.storageType == typeid(mdl::AccessoryKey)) {
                kind = LegacyCameraModeEdit::Keys;
                return PlanOrdinaryAccessoryKeys(app, history, block, out);
            }
            if (*block.storageType == typeid(mdl::AccessoryRecord)) {
                kind = LegacyCameraModeEdit::Pose;
                return PlanOrdinaryAccessoryRecord(app, history, block, out);
            }
            if (*block.storageType == typeid(mdl::ModelRecord)) {
                kind = LegacyCameraModeEdit::Pose;
                return PlanOrdinaryModelRecord(app, history, block, out);
            }
            if (*block.storageType == typeid(mdl::ModelMaterialRecord)) {
                kind = LegacyCameraModeEdit::Pose;
                return PlanOrdinaryMaterialRecords(app, history, block, out);
            }
            if (*block.storageType == typeid(mdl::RigidRecord)) {
                kind = LegacyCameraModeEdit::Pose;
                return PlanOrdinaryRigidRecords(app, history, block, out);
            }
            if (*block.storageType == typeid(mdl::JointRecord)) {
                kind = LegacyCameraModeEdit::Pose;
                return PlanOrdinaryJointRecords(app, history, block, out);
            }
        }
        if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
        if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
            *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
            block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
            block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState)) return MMS_E_STALE;
        const auto offsets = CameraOffsets(view->Layout());
        const std::array<size_t, 8> cameraPoseOffsets{
            offsets[0], offsets[1], offsets[2], offsets[3], offsets[4], offsets[5], offsets[6], fovOffset};
        uint32_t cameraMask = 0;
        bool lighting = false;
        bool envScalar = false;
        bool viewToggle = false;
        bool sessionParam = false;
        bool workspaceParam = false;
        bool editorState = false;
        bool pathBlock = false;
        bool windowUiState = false;
        bool rootArrayMirror = false;
        bool runtimeMisc = false;
        bool rootMirror2 = false;
        bool keyState = false;
        bool uiLatch = false;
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
            if (EnvScalarByte(byte, view->Layout())) { envScalar = true; continue; }
            if (ViewToggleByte(byte, view->Layout())) { viewToggle = true; continue; }
            if (SessionParamByte(byte, view->Layout())) { sessionParam = true; continue; }
            if (WorkspaceParamByte(byte, view->Layout())) { workspaceParam = true; continue; }
            if (EditorStateByte(byte, view->Layout())) { editorState = true; continue; }
            if (PathBlockByte(byte, view->Layout())) { pathBlock = true; continue; }
            if (WindowUiStateByte(byte, view->Layout())) { windowUiState = true; continue; }
            if (RootArrayMirrorByte(byte, view->Layout())) { rootArrayMirror = true; continue; }
            if (RuntimeMiscByte(byte, view->Layout())) { runtimeMisc = true; continue; }
            if (RootMirror2Byte(byte, view->Layout())) { rootMirror2 = true; continue; }
            if (KeyStateByte(byte, view->Layout())) { keyState = true; continue; }
            if (UiLatchByte(byte, view->Layout())) { uiLatch = true; continue; }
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
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && !sessionParam && !workspaceParam && !editorState && !pathBlock && !windowUiState && !rootArrayMirror && !runtimeMisc && !rootMirror2 && !keyState && uiLatch) {
            kind = LegacyCameraModeEdit::Light;
            return PlanUiLatchBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && !sessionParam && !workspaceParam && !editorState && !pathBlock && !windowUiState && !rootArrayMirror && !runtimeMisc && !rootMirror2 && keyState) {
            if (uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanKeyStateBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && !sessionParam && !workspaceParam && !editorState && !pathBlock && !windowUiState && !rootArrayMirror && !runtimeMisc && rootMirror2) {
            if (keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanRootMirror2Block(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && !sessionParam && !workspaceParam && !editorState && !pathBlock && !windowUiState && !rootArrayMirror && runtimeMisc) {
            if (rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanRuntimeMiscBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && !sessionParam && !workspaceParam && !editorState && !pathBlock && !windowUiState && rootArrayMirror) {
            if (runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanRootArrayMirrorBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && !sessionParam && !workspaceParam && !editorState && !pathBlock && windowUiState) {
            if (rootArrayMirror || runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanWindowUiStateBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && !sessionParam && !workspaceParam && !editorState && pathBlock) {
            if (windowUiState || rootArrayMirror || runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanPathBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && !sessionParam && !workspaceParam && editorState) {
            if (pathBlock || windowUiState || rootArrayMirror || runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanEditorStateBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && !sessionParam && workspaceParam) {
            if (editorState || pathBlock || windowUiState || rootArrayMirror || runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanWorkspaceParamBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && !viewToggle && sessionParam) {
            if (workspaceParam || editorState || pathBlock || windowUiState || rootArrayMirror || runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanSessionParamBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && !envScalar && viewToggle) {
            if (sessionParam || workspaceParam || editorState || pathBlock || windowUiState || rootArrayMirror || runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanViewToggleBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged && !lighting && envScalar) {
            if (viewToggle || sessionParam || workspaceParam || editorState || pathBlock || windowUiState || rootArrayMirror || runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            kind = LegacyCameraModeEdit::Light;
            return PlanEnvScalarBlock(app, history, view, block, out, true);
        }
        if (!cameraMask && !parentChanged) {
            if (envScalar || viewToggle || sessionParam || workspaceParam || editorState || pathBlock || windowUiState || rootArrayMirror || runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
            return PlanLightBlock(app, history, view, edits, block, out, true);
        }
        if (lighting || envScalar || viewToggle || sessionParam || workspaceParam || editorState || pathBlock || windowUiState || rootArrayMirror || runtimeMisc || rootMirror2 || keyState || uiLatch) return MMS_E_UNSUPPORTED;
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
            std::shared_ptr<HistoryChange> envScalar;
            if (auto result = PlanEnvScalarBlock(app, history, view, block, envScalar, false)) return result;
            if (envScalar) all->children.push_back(std::move(envScalar));
            std::shared_ptr<HistoryChange> viewToggle;
            if (auto result = PlanViewToggleBlock(app, history, view, block, viewToggle, false)) return result;
            if (viewToggle) all->children.push_back(std::move(viewToggle));
            std::shared_ptr<HistoryChange> sessionParam;
            if (auto result = PlanSessionParamBlock(app, history, view, block, sessionParam, false)) return result;
            if (sessionParam) all->children.push_back(std::move(sessionParam));
            std::shared_ptr<HistoryChange> workspaceParam;
            if (auto result = PlanWorkspaceParamBlock(app, history, view, block, workspaceParam, false)) return result;
            if (workspaceParam) all->children.push_back(std::move(workspaceParam));
            std::shared_ptr<HistoryChange> editorState;
            if (auto result = PlanEditorStateBlock(app, history, view, block, editorState, false)) return result;
            if (editorState) all->children.push_back(std::move(editorState));
            std::shared_ptr<HistoryChange> pathBlock;
            if (auto result = PlanPathBlock(app, history, view, block, pathBlock, false)) return result;
            if (pathBlock) all->children.push_back(std::move(pathBlock));
            std::shared_ptr<HistoryChange> windowUiState;
            if (auto result = PlanWindowUiStateBlock(app, history, view, block, windowUiState, false)) return result;
            if (windowUiState) all->children.push_back(std::move(windowUiState));
            std::shared_ptr<HistoryChange> rootArrayMirror;
            if (auto result = PlanRootArrayMirrorBlock(app, history, view, block, rootArrayMirror, false)) return result;
            if (rootArrayMirror) all->children.push_back(std::move(rootArrayMirror));
            std::shared_ptr<HistoryChange> runtimeMisc;
            if (auto result = PlanRuntimeMiscBlock(app, history, view, block, runtimeMisc, false)) return result;
            if (runtimeMisc) all->children.push_back(std::move(runtimeMisc));
            std::shared_ptr<HistoryChange> rootMirror2;
            if (auto result = PlanRootMirror2Block(app, history, view, block, rootMirror2, false)) return result;
            if (rootMirror2) all->children.push_back(std::move(rootMirror2));
            std::shared_ptr<HistoryChange> keyState;
            if (auto result = PlanKeyStateBlock(app, history, view, block, keyState, false)) return result;
            if (keyState) all->children.push_back(std::move(keyState));
            std::shared_ptr<HistoryChange> uiLatch;
            if (auto result = PlanUiLatchBlock(app, history, view, block, uiLatch, false)) return result;
            if (uiLatch) all->children.push_back(std::move(uiLatch));
        }
        for (const auto& block : edits->Blocks()) if (block.allocationIndex && block.storageType && block.changedPointers.empty()) {
            std::shared_ptr<HistoryChange> globalKey;
            if (*block.storageType == typeid(mdl::LightKey)) {
                if (auto result = PlanOrdinaryGlobalKeys<mdl::LightKey>(app, history, block, globalKey, false)) return result;
            } else if (*block.storageType == typeid(mdl::SelfShadowKey)) {
                if (auto result = PlanOrdinaryGlobalKeys<mdl::SelfShadowKey>(app, history, block, globalKey, false)) return result;
            } else if (*block.storageType == typeid(mdl::GravityKey)) {
                if (auto result = PlanOrdinaryGlobalKeys<mdl::GravityKey>(app, history, block, globalKey, false)) return result;
            } else if (*block.storageType == typeid(mdl::AccessoryKey)) {
                if (auto result = PlanOrdinaryAccessoryKeys(app, history, block, globalKey, false)) return result;
            } else if (*block.storageType == typeid(mdl::AccessoryRecord)) {
                if (auto result = PlanOrdinaryAccessoryRecord(app, history, block, globalKey, false)) return result;
            } else if (*block.storageType == typeid(mdl::ModelRecord)) {
                if (auto result = PlanOrdinaryModelRecord(app, history, block, globalKey, false)) return result;
            } else if (*block.storageType == typeid(mdl::ModelMaterialRecord)) {
                if (auto result = PlanOrdinaryMaterialRecords(app, history, block, globalKey, false)) return result;
            } else if (*block.storageType == typeid(mdl::RigidRecord)) {
                if (auto result = PlanOrdinaryRigidRecords(app, history, block, globalKey, false)) return result;
            } else if (*block.storageType == typeid(mdl::JointRecord)) {
                if (auto result = PlanOrdinaryJointRecords(app, history, block, globalKey, false)) return result;
            }
            if (globalKey) all->children.push_back(std::move(globalKey));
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
