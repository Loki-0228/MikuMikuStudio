#pragma once
#include <d3dx9.h>
#include <memory>
#include <vector>

namespace mikumikustudio::plugins {
// CPU evidence for a mesh edit, independent of source COM buffers. Capture must
// run on the device/scene owner thread with foreign callbacks and writes drained.
// Scene views use this as immutable change evidence, not a history command.
struct LegacyMeshImage {
    DWORD faces = 0, vertices = 0, stride = 0, fvf = 0, options = 0;
    std::vector<D3DVERTEXELEMENT9> declaration;
    std::vector<unsigned char> vertexData, indexData;
    std::vector<DWORD> attributes;
    std::vector<D3DXATTRIBUTERANGE> attributeTable;
    static LegacyMeshImage Capture(ID3DXMesh&, size_t byteLimit = size_t(256) * 1024 * 1024);
    // Ignore storage-pool/share flags, but retain index width and every content
    // byte. Equality never treats a hash collision as proof of an unchanged mesh.
    bool SameContent(const LegacyMeshImage&) const noexcept;
    size_t Bytes() const noexcept;
};

// A real, independently writable D3DX mesh on the source device. Its device,
// buffers and implementation module stay alive through the last COM reference,
// including references and child meshes retained independently by a plugin.
// No shared vertex buffer is requested. The original is never modified.
// On ordinary D3D9, readable static default-pool buffers use managed storage
// in the private copy so a plugin-owned reference can survive a device reset.
// Publication, stable identity and scene retirement are managed by the
// in-process scene view. Controlled mesh commit/undo is not implemented yet.
std::shared_ptr<ID3DXMesh> CloneLegacyAccessoryMesh(ID3DXMesh&,
    size_t byteLimit = size_t(256) * 1024 * 1024);
using LegacyMeshCreate = HRESULT (WINAPI*)(DWORD, DWORD, DWORD,
    const D3DVERTEXELEMENT9*, IDirect3DDevice9*, ID3DXMesh**);
// Reconstruct a private mesh from frozen history data without consulting the
// source mesh or a plugin-held mutable copy. The caller selects its registered
// device/factory; both implementation mappings and COM resources are retained.
// Validate storage extents, declaration layout, topology, material IDs and range
// tables before calling native code. This is not scene publication or a complete
// host rendering policy (finite shader inputs/device/reset support are separate).
// Factory failures never change a live mesh. Returned storage is independent;
// vertex sharing is removed even when present in captured options. The same
// private storage policy as CloneLegacyAccessoryMesh applies.
std::shared_ptr<ID3DXMesh> RestoreLegacyAccessoryMesh(IDirect3DDevice9&,
    LegacyMeshCreate, const LegacyMeshImage&, DWORD materialCount,
    size_t byteLimit = size_t(256) * 1024 * 1024);
// Host-only identity lease; never publish this handle as the private mesh copy.
std::shared_ptr<ID3DXMesh> RetainLegacyAccessoryMesh(ID3DXMesh&);
// Exchange already-prepared backing objects without allocation or COM calls.
// The public mesh IUnknown identity remains stable. Existing VB/IB references
// continue owning the previous buffers; they are not rebound by this operation.
bool IsOwnedLegacyAccessoryMesh(const std::shared_ptr<ID3DXMesh>&) noexcept;
bool LegacyAccessoryMeshStorageIdle(const std::shared_ptr<ID3DXMesh>&) noexcept;
bool ExchangeLegacyAccessoryMeshStorage(const std::shared_ptr<ID3DXMesh>&,
    const std::shared_ptr<ID3DXMesh>&) noexcept;
}
