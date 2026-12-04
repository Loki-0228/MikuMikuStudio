#pragma once
#include "mikumikustudio/app_layout.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include <mms/legacy_memory.h>
#include <mms/plugin.h>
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
    struct Model { size_t bones{}, morphs{}, display{}; uint64_t boneIdentity{}, morphIdentity{}; };
    std::array<Model, 255> models{};
    size_t camera{}, light{}, shadow{}, gravity{};
    uint64_t lightIdentity{};
    std::array<size_t, 255> accessories{};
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
                      EditorFlagsProjector editorFlags = nullptr);
    const MmsLegacyMemorySnapshotV1& Descriptor() const { return descriptor_; }
    // ABI-shaped storage: only fields with verified native offsets may be read
    // through this type. Camera scalars, for example, use reference offsets.
    const MMDAppState& Root() const { return *root_; }
    size_t Bytes() const { return bytes_; }
    // A worker owns both its private baseline and a writable projection with
    // the full declared pool capacities. CPU-only frozen snapshots are eligible.
    size_t WorkerViewBytes() const;
    std::unique_ptr<LegacySceneMemory> CloneDetached() const;
private:
    friend class LegacySceneMemoryView;
    LegacySceneMemory() = default;
    struct MeshResource;
    std::vector<std::shared_ptr<MeshResource>> meshes_;
    struct BoneSource {
        const mdl::ModelRecord* model = nullptr;
        const mdl::BoneRecord* bones = nullptr;
        const unsigned char* dirty = nullptr;
        uint64_t keyIdentity = 0;
        uint32_t count = 0;
        unsigned char physicsMode = 0;
    };
    std::array<BoneSource, 255> boneSources_{};
    struct MorphSource {
        const mdl::ModelRecord* model = nullptr;
        const mdl::MorphRecord* morphs = nullptr;
        uint64_t keyIdentity = 0;
        uint32_t count = 0;
    };
    std::array<MorphSource, 255> morphSources_{};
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
    };
    std::vector<Allocation> allocations_;
    void CollectPointers();
    void RelocatePointers(const std::map<uint64_t, uint64_t>& addresses);
    template<class T> T* Allocate(size_t count, const void* source, size_t capacity = 0);
    template<class T> T* Copy(const T*, size_t count);
    template<class T> T* Keys(const T*, size_t capacity, size_t heads, size_t& count);
    wchar_t* Text(const wchar_t*);
    void Geometry(mdl::ModelRecord&, const mdl::ModelRecord&);
    void Morphs(mdl::ModelRecord&, const mdl::ModelRecord&);
    mdl::AccessoryRecord* Accessory(const mdl::AccessoryRecord&);
    mdl::ModelRecord* Model(const mdl::ModelRecord&, const LegacyMemoryCapacities::Model&);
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
private:
    friend class LegacySceneMemoryView;
    std::shared_ptr<const unsigned char> owner_;
    uint64_t epoch_ = 0, generation_ = 0, revision_ = 0;
    uintptr_t source_ = 0;
    int32_t frame_ = 0;
    std::vector<Block> blocks_;
    std::vector<Mesh> meshes_;
};

// Owner-thread mirror for native getter integration. Refresh consumes a private
// snapshot and publishes only after all allocations and relocations succeed.
// Existing source allocations keep their addresses; key pools reserve their
// declared capacity so new reachable slots do not move a cached pool pointer.
// The caller must drain foreign callbacks before refresh/retirement. Removed
// sources and a changed scene generation invalidate their old nested pointers.
// Writes stay private and block refresh until explicitly reconciled/discarded;
// this class does not implement host writeback or history transactions.
class LegacySceneMemoryView {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    LegacySceneMemoryView();
    ~LegacySceneMemoryView();
    LegacySceneMemoryView(const LegacySceneMemoryView&) = delete;
    LegacySceneMemoryView& operator=(const LegacySceneMemoryView&) = delete;
    void Refresh(std::unique_ptr<LegacySceneMemory>);
    void* Root() const;
    const MmsLegacyMemorySnapshotV1& Descriptor() const;
    bool HasChanges() const;
    // Host-only initial writeback validation against immutable snapshot bytes.
    // Never follows pointers in the mutable plugin projection.
    bool BoneSourceCurrent(unsigned slot, const mdl::ModelRecord&, uint64_t keyIdentity) const;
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
    // Recover only an immutable old-layout slot. This does not resolve a live
    // native object and never follows pointers supplied by a plugin.
    bool AccessoryProjectionSlot(const LegacySceneMemoryEdits::Block&, unsigned& slot) const noexcept;
};
}
