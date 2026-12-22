#pragma once
#include "legacy_conflict_arbiter.hpp"
#include "legacy_mmd_layout.hpp"
#include "mikumikustudio/app_layout.hpp"
#include "mikumikustudio/path_workspace.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include <mms/legacy_memory.h>
#include <mms/plugin.h>
#include <mms/pose.h>
#include <mms/timeline.h>
#include <mms/selection.h>
#include <mms/ui_curve.h>
#include <mms/ui_pointer.h>
#include <d3d9.h>
#include <array>
#include <map>
#include <memory>
#include <typeinfo>
#include <vector>

namespace mikumikustudio::plugins {
class LegacySceneMemoryView;
class LegacySceneMemoryEdits;
struct LegacyMeshImage;
struct LegacyMemoryCapacities {
    struct Model {
        // Pool sizes and identities are inputs to synthetic providers only.
        // Production snapshots obtain them from the corresponding services.
        size_t bones{}, morphs{}, display{};
        uint64_t boneIdentity{}, morphIdentity{};
        MmsObjectRef object{};
        uint64_t displayIdentity{};
    };
    std::array<Model, 255> models{};
    size_t camera{}, light{}, shadow{}, gravity{};
    uint64_t lightIdentity{};
    std::array<size_t, 255> accessories{};
    struct Clipboard {
        const void* bonePose = nullptr;
        const mdl::BoneClipboardRecord* bones = nullptr;
        const mdl::MorphClipboardRecord* morphs = nullptr;
        const mdl::DisplayClipboardRecord* displays = nullptr;
        const mdl::CameraClipboardRecord* cameras = nullptr;
        const mdl::LightClipboardRecord* lights = nullptr;
        const mdl::ShadowClipboardRecord* shadows = nullptr;
        const mdl::GravityClipboardRecord* gravity = nullptr;
        const mdl::AccessoryClipboardKey* accessories = nullptr;
    } clipboard{};
    struct RootMirrors {
        HINSTANCE mainModule = nullptr;
        const wchar_t* aviOutputPath = nullptr;
        const wchar_t* captureSavePath = nullptr;
        const PathResolutionWorkspace* pathWorkspace = nullptr;
        const D3DMATRIX* lightViewProjection = nullptr;
        const D3DMATRIX* worldViewProjection = nullptr;
        const WINDOWPLACEMENT* savedPlacement = nullptr;
        const D3DMATRIX* viewRotationTransform = nullptr;
        std::int32_t timelineRange[4]{};
        unsigned char accessoryApplyGate = 0;
        std::int32_t frameRangeStartFrame = 0;
        std::int32_t morphFrameShift = 0;
        std::int32_t blinkStartFrame = 0;
        std::int32_t blinkEndFrame = 0;
        float rotationDialogTemp[7]{};
        std::int32_t modelEdgeComboCursor[3]{};
        std::int32_t aviCodecSelection = 0;
    } mirrors{};
    // Required for every populated model. Borrowed only while the scene
    // owner builds the candidate, never retained by a worker or a lease.
    void* marksContext = nullptr;
    decltype(MmsUiCurveApiV1::readRateState) readRateState = nullptr;
    decltype(MmsUiPointerApiV1::readState) readPointerState = nullptr;
    decltype(MmsSelectionApiV1::readModelMarks) readModelMarks = nullptr;
    decltype(MmsSelectionApiV1::readBoneEdits) readBoneEdits = nullptr;
    decltype(MmsPoseApiV1::readBoneKeys) readBoneKeys = nullptr;
    decltype(MmsPoseApiV1::readMorphKeys) readMorphKeys = nullptr;
    decltype(MmsPoseApiV1::readLocalMorphs) readLocalMorphs = nullptr;
    decltype(MmsPoseApiV1::readTrackStates) readTrackStates = nullptr;
    decltype(MmsPoseApiV1::readDisplayKeys) readDisplayKeys = nullptr;
    // With no models, read the frame and playback physics mode once using
    // the context-only form. No array or model identity is borrowed.
    MmsResult (MMS_CALL *readLocalBones)(void*, MmsLocalPoseViewV1*, MmsLocalBonePoseV1*, uint32_t) = nullptr;
    // Only an ordinary writable command asks for the frozen parent bone IDs.
    MmsResult (MMS_CALL *readLocalBonesWithIds)(void*, MmsLocalPoseViewV1*, MmsLocalBonePoseV1*,
                                              uint32_t, MmsId*) = nullptr;
};

// Construct only while the scene owner excludes mutations. The completed view
// owns every published pointer and survives source edits, growth and reloads.
// Optional CPU geometry, materials and registered text are copied by value.
// accessoryMeshes is for the in-process callback view only: it owns independent
// COM mesh copies; readable ranges still describe CPU data, never COM memory.
// External snapshots leave it false. Other renderer/UI pointers remain null.
class LegacySceneMemory {
public:
    using EditorFlagsProjector = MmsResult (MMS_CALL*)(void*, uint64_t);
    // A supplied projector is mandatory for that capture: failure rejects the
    // candidate. Null is retained for source-layout fixtures; production scene
    // and external snapshot captures supply the native Facade projector.
    LegacySceneMemory(const MMDAppState&, const LegacyMemoryCapacities&,
                      uint64_t generation, uint64_t revision, bool geometry = false,
                      const D3DLIGHT9* sceneLight = nullptr, bool accessoryMeshes = false,
                      EditorFlagsProjector editorFlags = nullptr, LegacyMmdLayout layout = {},
                      MmsTimelineApiV1 timeline = {});
    const MmsLegacyMemorySnapshotV1& Descriptor() const { return descriptor_; }
    // ABI-shaped storage: only fields with verified native offsets may be read
    // through this type. Camera scalars, for example, use reference offsets.
    const MMDAppState& Root() const { return *root_; }
    const MmsTimelineViewV1& TimelineView() const noexcept { return timeline_; }
    bool ProjectsPhysicsMode() const noexcept { return true; }
    size_t Bytes() const { return bytes_; }
    // A worker owns both its private baseline and a writable projection with
    // the full declared pool capacities. CPU-only frozen snapshots are eligible.
    size_t WorkerViewBytes() const;
    std::unique_ptr<LegacySceneMemory> CloneDetached() const;
private:
    friend class LegacySceneMemoryView;
    LegacyMmdLayout layout_;
    LegacySceneMemory() = default;
    struct MeshResource;
    std::vector<std::shared_ptr<MeshResource>> meshes_;
    struct BoneSource {
        const mdl::ModelRecord* model = nullptr;
        const mdl::BoneRecord* bones = nullptr;
        const unsigned char* dirty = nullptr;
        unsigned char physicsMode = 0;
        size_t editAllocation = SIZE_MAX;
        MmsBoneKeySetV1 keys{};
        size_t poseAllocation = SIZE_MAX, keyAllocation = SIZE_MAX, modelAllocation = SIZE_MAX;
        int32_t playbackMode = 0;
    };
    std::array<BoneSource, 255> boneSources_{};
    struct MorphSource {
        const mdl::ModelRecord* model = nullptr;
        const mdl::MorphRecord* morphs = nullptr;
        size_t allocation = SIZE_MAX;
        MmsLocalMorphViewV1 view{};
        MmsMorphKeySetV1 keys{};
        size_t keyAllocation = SIZE_MAX;
    };
    std::array<MorphSource, 255> morphSources_{};
    struct DisplaySource {
        MmsDisplayKeySetV1 keys{};
        size_t first = 0, end = 0;
        std::vector<MmsId> bones;
    };
    // Ordinary baselines only. Neither the identity table nor the binding
    // between column allocations and display keys is published to plugins.
    std::vector<DisplaySource> displaySources_;
    size_t displayIdBytes_ = 0;
    const DisplaySource* DisplayOwner(unsigned slot) const noexcept;
    const D3DLIGHT9* lightSource_ = nullptr;
    uint64_t lightIdentity_ = 0;
    std::array<float, 3> lightColor_{};
    struct Allocation {
        const void* source;
        const void* type;
        const std::type_info* storageType;
        size_t count, elementBytes, capacityBytes;
        void (*enumerate)(void*, size_t, void*, void (*)(void*, void*));
        std::vector<size_t> pointers;
        // Each optional display column belongs to an authored slot. Its
        // position in the chain may change when another key is removed.
        uint32_t displaySlot = UINT32_MAX;
    };
    std::vector<Allocation> allocations_;
    // Contiguous model allocations share the sampled ABI owner. Detached
    // snapshots retain this identity without carrying writeback evidence.
    struct ModelOwner {
        size_t first, end, slot;
        MmsObjectRef object;
        uint64_t projectEpoch, bonePool, morphPool, displayPool;
        uint32_t displayCapacity;
        bool Matches(const ModelOwner& other, const Allocation&) const noexcept;
    };
    std::vector<ModelOwner> modelOwners_;
    struct TimelineLimits {
        size_t tracks[8]{}, accessories[255]{};
        MmsObjectRef activeModel{};
    };
    MmsTimelineViewV1 timeline_{};
    void ProjectTimeline(const MmsTimelineApiV1&, const TimelineLimits&, const MMDAppState& identities);
    void ProjectDragLists(const MMDAppState& source, const MmsTimelineKeyV1* rows = nullptr);
    void CollectPointers();
    void RelocatePointers(const std::map<uint64_t, uint64_t>& addresses);
    enum class Init { Clear, Copy };
    template<class T, Init init = Init::Clear> T* Allocate(size_t count, const void* source, size_t capacity = 0);
    template<class T> T* Adopt(size_t count, const void* source, size_t capacity, std::unique_ptr<unsigned char[]>);
    template<class T> T* Copy(const T*, size_t count);
    template<class T> T* Keys(const T*, size_t capacity, size_t heads, size_t& count);
    wchar_t* Text(const wchar_t*);
    void Geometry(mdl::ModelRecord&, const mdl::ModelRecord&);
    void Bones(mdl::ModelRecord&, const mdl::ModelRecord&, const MmsLocalBonePoseV1*, int32_t physicsMode);
    template<class Row>
    uint64_t RegisteredKeys(mdl::ModelRecord&, const mdl::ModelRecord&, const MmsLocalPoseViewV1&,
                            const LegacyMemoryCapacities&, std::vector<Row>&, TimelineLimits*);
    struct DisplayScratch;
    MmsDisplayKeySetV1 RegisteredDisplayKeys(mdl::ModelRecord&, const MmsLocalPoseViewV1&,
                                            const LegacyMemoryCapacities&, DisplayScratch&, TimelineLimits*);
    void ProjectTrackStates(mdl::ModelRecord&, const MmsLocalPoseViewV1&,
                            const LegacyMemoryCapacities&, std::vector<MmsPoseTrackStateV1>&, uint64_t displayPoolGeneration);
    void Morphs(mdl::ModelRecord&, const mdl::ModelRecord&, const float* weights);
    mdl::AccessoryRecord* Accessory(const mdl::AccessoryRecord&);
    mdl::ModelRecord* Model(const mdl::ModelRecord&, const MmsModelMarksV1&, TimelineLimits*, bool);
    std::vector<std::unique_ptr<unsigned char[]>> blocks_;
    std::vector<MmsLegacyMemoryRangeV1> ranges_;
    size_t bytes_ = 0;
    size_t byteLimit_ = 0;
    bool geometry_ = false;
    bool accessoryMeshes_ = false;
    MMDAppState* root_ = nullptr;
    MmsLegacyMemorySnapshotV1 descriptor_{};
};

// Frozen input for the host's field-specific transaction preparation. Source
// addresses are identities only: ABI bytes may have different native offsets,
// widths or ownership. No record authorizes memcpy back into native storage.
// Changed blocks own both images; unchanged storage is checked by IsCurrent.
// Mesh edits carry frozen CPU resource evidence separately from record bytes;
// omission of those edits must never turn a mixed edit into a partial commit.
class LegacySceneMemoryEdits {
public:
    struct Mesh {
        size_t resourceIndex;
        uintptr_t sourceMeshIdentity;
        std::shared_ptr<const LegacyMeshImage> before, after;
    };
    struct Span { size_t offset, bytes; };
    struct Block {
        uintptr_t sourceIdentity;
        // Type and extent of the ABI projection, not proof of native layout.
        const std::type_info* storageType;
        size_t allocationIndex, elementBytes, snapshotCount, sourceCapacityBytes;
        std::vector<unsigned char> before, after;
        std::vector<Span> changed;
        // Catalogued pointer slots, including null and free key-pool slots.
        // Other unsupported fields still require explicit field-policy checks.
        std::vector<size_t> changedPointers;
    };
    const std::vector<Block>& Blocks() const { return blocks_; }
    const std::vector<Mesh>& Meshes() const { return meshes_; }
    uint64_t SceneGeneration() const { return generation_; }
    uint64_t SceneRevision() const { return revision_; }
    uintptr_t SceneOwnerIdentity() const { return source_; }
    int32_t SceneFrame() const { return frame_; }
    bool ContainsPreviewKeys() const noexcept { return previewKeys_; }
private:
    friend class LegacySceneMemoryView;
    std::shared_ptr<const unsigned char> owner_;
    uint64_t epoch_ = 0, generation_ = 0, revision_ = 0;
    uintptr_t source_ = 0;
    int32_t frame_ = 0;
    bool previewKeys_ = false;
    std::vector<Block> blocks_;
    std::vector<Mesh> meshes_;
};

// Owner-thread mirror for native getter integration. Refresh consumes a private
// snapshot and publishes only after all allocations and relocations succeed.
// Bone and morph pools keep private addresses through growth within the
// reserved reference extent. Shrink, growth beyond it or a different model
// or pool identity retires the corresponding pointers. Reacquire after refresh.
// The caller must drain foreign callbacks before refresh/retirement. Removed
// sources and a changed scene generation invalidate their old nested pointers.
// Writes stay private and block refresh until explicitly reconciled/discarded;
// this class does not implement host writeback or history transactions.
class LegacySceneMemoryView {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    explicit LegacySceneMemoryView(bool watchInput = false);
    ~LegacySceneMemoryView();
    LegacySceneMemoryView(const LegacySceneMemoryView&) = delete;
    LegacySceneMemoryView& operator=(const LegacySceneMemoryView&) = delete;
    void Refresh(std::unique_ptr<LegacySceneMemory>);
    void* Root() const;
    LegacyMmdLayout Layout() const noexcept;
    const MmsLegacyMemorySnapshotV1& Descriptor() const;
    bool HasChanges(bool input = false) const;
    // Host-only initial writeback validation against immutable snapshot bytes.
    // Never follows pointers in the mutable plugin projection.
    bool BoneSourceCurrent(unsigned slot, const mdl::ModelRecord&, uint64_t keyIdentity) const;
    bool BoneBlockOwner(const LegacySceneMemoryEdits::Block&, unsigned& slot, MmsObjectRef& object) const;
    bool BonePoseBlockOwner(const LegacySceneMemoryEdits::Block&, MmsBoneKeySetV1&) const;
    bool BoneEditBlockOwner(const LegacySceneMemoryEdits::Block&, MmsBoneKeySetV1&, int32_t& mode) const;
    bool CapturedBonePose(unsigned slot, unsigned bone, MmsLocalBonePoseV1&) const;
    bool BoneKeyBlockOwner(const LegacySceneMemoryEdits::Block&, MmsBoneKeySetV1&) const;
    bool MorphKeyBlockOwner(const LegacySceneMemoryEdits::Block&, MmsMorphKeySetV1&) const;
    bool DisplayKeyBlockOwner(const LegacySceneMemoryEdits::Block&, MmsDisplayKeySetV1&, uint32_t& key) const;
    bool CapturedDisplayKey(unsigned slot, uint32_t key, MmsRegisteredDisplayKeyV1&) const;
    bool CapturedDisplayParent(const MmsDisplayKeySetV1&, const MmsDisplayParentV1&, MmsObjectRef&, MmsId&) const;
    bool OwnsEdits(const LegacySceneMemoryEdits&) const;
    bool MorphBlockOwner(const LegacySceneMemoryEdits::Block&, MmsLocalMorphViewV1&) const;
    bool CapturedBoneKey(unsigned slot, unsigned bone, int frame, size_t& index, mdl::BoneKey& key) const;
    bool MorphSourceCurrent(unsigned slot, const mdl::ModelRecord&, uint64_t keyIdentity) const;
    bool LightSourceCurrent(const MMDAppState&, const D3DLIGHT9&, uint64_t keyIdentity) const;
    void DiscardChanges();
    // Capture never follows plugin-modified pointers or changes the source,
    // baseline or view. Different bytes anywhere invalidate IsCurrent. Refresh
    // and explicit discard invalidate it even when the bytes remain identical.
    // The owner must exclude foreign callbacks between validation/publication;
    // raw stores that change and restore a byte cannot be observed afterward.
    // This is preparation evidence, not native writeback or history publication.
    // Payload budget includes images, spans and pointer classifications;
    // allocator bookkeeping is not included. Hosts may request a lower limit.
    LegacySceneMemoryEdits CaptureEdits(size_t byteLimit = size_t(512) * 1024 * 1024) const;
    // Validates the private image only. The host must independently revalidate
    // live scene identity/revision, allocation ownership and expected values.
    bool IsCurrent(const LegacySceneMemoryEdits&) const;
    // Three-way byte-span conflict check against the immutable baseline for the
    // owning view's current epoch: returns true when every changed span in
    // edits is disjoint from bytes modified in the live view (or matches
    // edits.after identically). Rejects mixed mesh edits and stale epochs.
    // Populates conflicts with exact (allocationIndex, offset, bytes) spans
    // when overlapping writes diverge. Does not modify memory.
    bool CheckDisjointRebase(const LegacySceneMemoryEdits&,
                             std::vector<LegacySceneByteConflict>* conflicts = nullptr) const;
    // Applies only edits.blocks_[k].changed byte spans when CheckDisjointRebase
    // succeeds, preserving non-overlapping writes already present in the view.
    bool ApplyDisjointRebase(const LegacySceneMemoryEdits&,
                             std::vector<LegacySceneByteConflict>* conflicts = nullptr);
    // Recover only an immutable old-layout slot. This does not resolve a live
    // native object and never follows pointers supplied by a plugin.
    bool AccessoryProjectionSlot(const LegacySceneMemoryEdits::Block&, unsigned& slot) const noexcept;
};
}
