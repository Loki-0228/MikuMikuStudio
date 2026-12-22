#pragma once

#include "viewport_object_frame.hpp"
#include "mikumikustudio/d3d12_skinning.hpp"
#include <stdexcept>

namespace mikumikustudio::dx12_detail {

// A GPU borrow ends at submission. The host and skinning rings rotate
// independently, and keeping a COM reference would not freeze their contents.
struct ViewportMeshSource {
    std::uint64_t device, serial, scene, revision, geometry, topology, textures, allocation;
    unsigned slot;
    gpu::Ticket ticket;
    ID3D12Resource* vertices;
    ID3D12Resource* authoredIndices;
    std::size_t count;

    bool Valid() const noexcept {
        return device && serial && allocation && vertices && authoredIndices && ticket.count &&
            ticket.fence && ticket.fence != UINT64_MAX && count && count <= UINT32_MAX / sizeof(std::uint32_t);
    }
    bool Matches(const ViewportMeshSource& next) const noexcept {
        return device == next.device && serial == next.serial && slot == next.slot &&
            scene == next.scene && revision == next.revision && geometry == next.geometry &&
            topology == next.topology && textures == next.textures && allocation == next.allocation &&
            ticket.slot == next.ticket.slot && ticket.fence == next.ticket.fence &&
            ticket.count == next.ticket.count && vertices == next.vertices &&
            authoredIndices == next.authoredIndices && count == next.count;
    }
};

class ViewportMeshLease {
    ViewportMeshSource source_;
    ViewportObjectFrames::Lease objects_;
public:
    ViewportMeshLease(ViewportMeshSource source, ViewportObjectFrames::Lease objects)
        : source_(source), objects_(std::move(objects)) {
        if (!source_.Valid() || (objects_ && (objects_->time.scene != source_.scene ||
                                             objects_->time.revision != source_.revision)))
            throw std::runtime_error("Invalid viewport mesh source");
    }
    ViewportMeshLease(const ViewportMeshLease&) = delete;
    ViewportMeshLease& operator=(const ViewportMeshLease&) = delete;

    const ViewportMeshSource& Read(const ViewportMeshSource& current) const {
        if (!source_.Matches(current)) throw std::runtime_error("Expired viewport mesh");
        return source_;
    }
    const ViewportObjectFrame* Objects() const noexcept { return objects_.get(); }
};

// The order and index buffer belong to the camera. Only the original topology
// and the completed post-skin vertex stream may be shared between views.
struct ViewportDrawTable {
    std::vector<MmsDx12ViewportMaterialV1> materials;
    std::vector<MmsDx12ViewportMaterialStyleV1> styles;
    std::vector<MmsDx12ViewportMaterialShadowV1> shadows;
    std::vector<MmsDx12ViewportMaterialIdentityV1> identities;

    void Prepare(std::size_t count) {
        if (count > UINT32_MAX) throw std::length_error("Viewport material count");
        materials.clear(); styles.clear(); shadows.clear(); identities.clear();
        materials.reserve(count); styles.reserve(count); shadows.reserve(count); identities.reserve(count);
    }
    MmsSpan Styles() const noexcept { return {styles.data(), styles.size(), sizeof(styles.front()), 1}; }
    MmsSpan Shadows() const noexcept { return {shadows.data(), shadows.size(), sizeof(shadows.front()), 1}; }
};

class ViewportDrawFrame {
    ViewportDrawTable& spare_;
    ViewportDrawTable table_;
    ID3D12Resource* indices_;
public:
    ViewportDrawFrame(ViewportDrawTable& spare, ID3D12Resource* indices)
        : spare_(spare), table_(std::move(spare)), indices_(indices) {}
    ~ViewportDrawFrame() { spare_ = std::move(table_); }
    ViewportDrawFrame(const ViewportDrawFrame&) = delete;
    ViewportDrawFrame& operator=(const ViewportDrawFrame&) = delete;

    const ViewportDrawTable& Table() const noexcept { return table_; }
    void Describe(MmsDx12ViewportFrameV1& view, const ViewportMeshSource& mesh,
                  ID3D12Resource* currentIndices) const {
        if (!indices_ || currentIndices != indices_ || view.slot != mesh.slot || view.deviceGeneration != mesh.device ||
            table_.materials.size() != table_.styles.size() || table_.materials.size() != table_.shadows.size() ||
            table_.materials.size() != table_.identities.size())
            throw std::runtime_error("Invalid viewport draw frame");
        view.vertices = mesh.vertices;
        view.indices = indices_;
        view.vertexCount = mesh.ticket.count;
        view.vertexStride = sizeof(gpu::Output);
        view.normalOffset = offsetof(gpu::Output, normal);
        view.uvOffset = offsetof(gpu::Output, uv);
        view.indexCount = static_cast<std::uint32_t>(mesh.count);
        view.materials = table_.materials.data();
        view.materialCount = static_cast<std::uint32_t>(table_.materials.size());
        view.materialIdentities = table_.identities.data();
    }
};

} // namespace mikumikustudio::dx12_detail
