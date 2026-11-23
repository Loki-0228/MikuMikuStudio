#include <Windows.h>
#include <initguid.h>
#include "legacy_accessory_mesh.hpp"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <stdexcept>
#include <utility>

namespace mikumikustudio::plugins {
namespace {
void Require(bool valid, const char* message) {
    if (!valid) throw std::runtime_error(message);
}
struct Budget {
    size_t left;
    size_t Take(size_t count, size_t width) {
        Require(width && count <= left / width, "legacy mesh: capture budget exceeded");
        const auto bytes = count * width; left -= bytes; return bytes;
    }
};
template<class T> bool Equal(const std::vector<T>& a, const std::vector<T>& b) {
    return a.size() == b.size() && (a.empty() || !std::memcmp(a.data(), b.data(), a.size() * sizeof(T)));
}
enum class Buffer { Vertex, Index, Attribute };
struct Lock {
    ID3DXMesh& mesh;
    Buffer kind;
    void* data = nullptr;
    bool locked = false;
    Lock(ID3DXMesh& value, Buffer buffer, DWORD flags = D3DLOCK_READONLY) : mesh(value), kind(buffer) {
        HRESULT result = E_FAIL;
        if (kind == Buffer::Vertex) result = mesh.LockVertexBuffer(flags, &data);
        else if (kind == Buffer::Index) result = mesh.LockIndexBuffer(flags, &data);
        else result = mesh.LockAttributeBuffer(flags, reinterpret_cast<DWORD**>(&data));
        Require(SUCCEEDED(result), "legacy mesh: read lock failed");
        locked = true;
        // The destructor cannot run if this constructor throws. A successful
        // lock with no pointer must still be balanced before reporting failure.
        if (!data) { Unlock(); throw std::runtime_error("legacy mesh: null locked buffer"); }
    }
    HRESULT Unlock() noexcept {
        if (!locked) return S_OK;
        locked = false;
        if (kind == Buffer::Vertex) return mesh.UnlockVertexBuffer();
        if (kind == Buffer::Index) return mesh.UnlockIndexBuffer();
        return mesh.UnlockAttributeBuffer();
    }
    ~Lock() { Unlock(); }
};
template<class T> void Read(ID3DXMesh& mesh, Buffer kind, std::vector<T>& destination) {
    if (destination.empty()) return;
    Lock lock(mesh, kind);
    std::memcpy(destination.data(), lock.data, destination.size() * sizeof(T));
    Require(SUCCEEDED(lock.Unlock()), "legacy mesh: read unlock failed");
}
struct Module {
    HMODULE value = nullptr;
    explicit Module(const void* address) {
        Require(GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
            reinterpret_cast<LPCWSTR>(address), &value) != FALSE, "legacy mesh: unmapped implementation");
    }
    ~Module() { if (value) FreeLibrary(value); }
};
struct MeshOwner {
    // Destroy the COM object before releasing its implementation module.
    std::shared_ptr<Module> code;
    ID3DXMesh* mesh = nullptr;
    ~MeshOwner() { if (mesh) mesh->Release(); }
};
struct DeviceOwner {
    IDirect3DDevice9* value = nullptr;
    ~DeviceOwner() { if (value) value->Release(); }
};
DWORD PrivateMeshOptions(IDirect3DDevice9& device, DWORD source) noexcept {
    const DWORD independent = source & ~D3DXMESH_VB_SHARE;
    DWORD managed = 0;
    if (!(source & (D3DXMESH_VB_MANAGED | D3DXMESH_VB_SYSTEMMEM | D3DXMESH_VB_DYNAMIC | D3DXMESH_VB_WRITEONLY)))
        managed |= D3DXMESH_VB_MANAGED;
    if (!(source & (D3DXMESH_IB_MANAGED | D3DXMESH_IB_SYSTEMMEM | D3DXMESH_IB_DYNAMIC | D3DXMESH_IB_WRITEONLY)))
        managed |= D3DXMESH_IB_MANAGED;
    if (!managed) return independent;

    IDirect3DDevice9Ex* ex = nullptr;
    const auto result = device.QueryInterface(__uuidof(IDirect3DDevice9Ex), reinterpret_cast<void**>(&ex));
    if (ex) ex->Release();
    // Static private copies may outlive the scene and retain their native
    // buffers across Reset. D3D9Ex uses persistent resources and no managed pool.
    return result == E_NOINTERFACE ? independent | managed : independent;
}
HRESULT OwnedResult(HRESULT, ID3DXMesh*, ID3DXMesh**) noexcept;
HRESULT OwnedBufferResult(HRESULT, ID3DXBuffer*, ID3DXBuffer**) noexcept;
class OwnedBuffer final : public ID3DXBuffer {
    std::atomic<ULONG> references_{1};
    std::shared_ptr<Module> code_;
    ID3DXBuffer* buffer_;
public:
    explicit OwnedBuffer(ID3DXBuffer* buffer)
        : code_(std::make_shared<Module>((*reinterpret_cast<void***>(buffer))[0])), buffer_(buffer) {}
    ~OwnedBuffer() { buffer_->Release(); }
    HRESULT WINAPI QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_ID3DXBuffer) return E_NOINTERFACE;
        *out = static_cast<ID3DXBuffer*>(this); AddRef(); return S_OK;
    }
    ULONG WINAPI AddRef() override { return ++references_; }
    ULONG WINAPI Release() override {
        const auto remaining = --references_; if (!remaining) delete this; return remaining;
    }
    void* WINAPI GetBufferPointer() override { return buffer_->GetBufferPointer(); }
    DWORD WINAPI GetBufferSize() override { return buffer_->GetBufferSize(); }
};
// COM references can outlive the host's shared handle. Keep the implementation
// mapping in the COM object itself, and wrap mesh-producing methods too.
class OwnedMesh final : public ID3DXMesh {
    std::atomic<ULONG> references_{1};
    std::shared_ptr<Module> code_;
    ID3DXMesh* mesh_;
    std::atomic<unsigned> locks_[3]{};
public:
    explicit OwnedMesh(ID3DXMesh* mesh)
        : code_(std::make_shared<Module>((*reinterpret_cast<void***>(mesh))[0])), mesh_(mesh) {}
    ~OwnedMesh() { mesh_->Release(); }
    void Exchange(OwnedMesh& other) noexcept { code_.swap(other.code_); std::swap(mesh_, other.mesh_); }
    bool Idle() const noexcept { return !locks_[0] && !locks_[1] && !locks_[2]; }
    HRESULT WINAPI QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != IID_ID3DXBaseMesh && iid != IID_ID3DXMesh) return E_NOINTERFACE;
        *out = static_cast<ID3DXMesh*>(this); AddRef(); return S_OK;
    }
    ULONG WINAPI AddRef() override { return ++references_; }
    ULONG WINAPI Release() override {
        const auto remaining = --references_;
        if (!remaining) delete this;
        return remaining;
    }
#define FORWARD(result, name, parameters, arguments) result WINAPI name parameters override { return mesh_->name arguments; }
    FORWARD(HRESULT, DrawSubset, (DWORD id), (id))
    FORWARD(DWORD, GetNumFaces, (), ())
    FORWARD(DWORD, GetNumVertices, (), ())
    FORWARD(DWORD, GetFVF, (), ())
    FORWARD(HRESULT, GetDeclaration, (D3DVERTEXELEMENT9* declaration), (declaration))
    FORWARD(DWORD, GetNumBytesPerVertex, (), ())
    FORWARD(DWORD, GetOptions, (), ())
    FORWARD(HRESULT, GetDevice, (IDirect3DDevice9** device), (device))
    FORWARD(HRESULT, GetVertexBuffer, (IDirect3DVertexBuffer9** buffer), (buffer))
    FORWARD(HRESULT, GetIndexBuffer, (IDirect3DIndexBuffer9** buffer), (buffer))
    FORWARD(HRESULT, GetAttributeTable, (D3DXATTRIBUTERANGE* table, DWORD* count), (table, count))
    FORWARD(HRESULT, ConvertPointRepsToAdjacency, (const DWORD* reps, DWORD* adjacency), (reps, adjacency))
    FORWARD(HRESULT, ConvertAdjacencyToPointReps, (const DWORD* adjacency, DWORD* reps), (adjacency, reps))
    FORWARD(HRESULT, GenerateAdjacency, (FLOAT epsilon, DWORD* adjacency), (epsilon, adjacency))
    FORWARD(HRESULT, UpdateSemantics, (D3DVERTEXELEMENT9* declaration), (declaration))
    FORWARD(HRESULT, SetAttributeTable, (const D3DXATTRIBUTERANGE* table, DWORD count), (table, count))
#undef FORWARD
    HRESULT WINAPI LockVertexBuffer(DWORD flags, void** data) override {
        const auto result = mesh_->LockVertexBuffer(flags, data); if (SUCCEEDED(result)) ++locks_[0]; return result;
    }
    HRESULT WINAPI UnlockVertexBuffer() override {
        const auto result = mesh_->UnlockVertexBuffer(); if (SUCCEEDED(result) && locks_[0]) --locks_[0]; return result;
    }
    HRESULT WINAPI LockIndexBuffer(DWORD flags, void** data) override {
        const auto result = mesh_->LockIndexBuffer(flags, data); if (SUCCEEDED(result)) ++locks_[1]; return result;
    }
    HRESULT WINAPI UnlockIndexBuffer() override {
        const auto result = mesh_->UnlockIndexBuffer(); if (SUCCEEDED(result) && locks_[1]) --locks_[1]; return result;
    }
    HRESULT WINAPI LockAttributeBuffer(DWORD flags, DWORD** data) override {
        const auto result = mesh_->LockAttributeBuffer(flags, data); if (SUCCEEDED(result)) ++locks_[2]; return result;
    }
    HRESULT WINAPI UnlockAttributeBuffer() override {
        const auto result = mesh_->UnlockAttributeBuffer(); if (SUCCEEDED(result) && locks_[2]) --locks_[2]; return result;
    }
    HRESULT WINAPI CloneMeshFVF(DWORD options, DWORD fvf, IDirect3DDevice9* device, ID3DXMesh** out) override {
        if (!out) return D3DERR_INVALIDCALL;
        *out = nullptr; ID3DXMesh* raw = nullptr;
        const auto result = mesh_->CloneMeshFVF(options, fvf, device, &raw);
        return OwnedResult(result, raw, out);
    }
    HRESULT WINAPI CloneMesh(DWORD options, const D3DVERTEXELEMENT9* declaration, IDirect3DDevice9* device, ID3DXMesh** out) override {
        if (!out) return D3DERR_INVALIDCALL;
        *out = nullptr; ID3DXMesh* raw = nullptr;
        const auto result = mesh_->CloneMesh(options, declaration, device, &raw);
        return OwnedResult(result, raw, out);
    }
    HRESULT WINAPI Optimize(DWORD flags, const DWORD* in, DWORD* out, DWORD* faces, ID3DXBuffer** vertices, ID3DXMesh** mesh) override {
        if (!mesh) return D3DERR_INVALIDCALL;
        *mesh = nullptr; if (vertices) *vertices = nullptr;
        ID3DXMesh* raw = nullptr; ID3DXBuffer* remap = nullptr;
        const auto result = mesh_->Optimize(flags, in, out, faces, vertices ? &remap : nullptr, &raw);
        const auto wrapped = OwnedResult(result, raw, mesh);
        if (FAILED(wrapped)) { if (remap) remap->Release(); return wrapped; }
        if (vertices && remap) {
            const auto bufferResult = OwnedBufferResult(result, remap, vertices);
            if (FAILED(bufferResult)) { (*mesh)->Release(); *mesh = nullptr; return bufferResult; }
        }
        return result;
    }
    HRESULT WINAPI OptimizeInplace(DWORD flags, const DWORD* in, DWORD* out, DWORD* faces, ID3DXBuffer** vertices) override {
        if (!vertices) return mesh_->OptimizeInplace(flags, in, out, faces, nullptr);
        *vertices = nullptr; ID3DXBuffer* remap = nullptr;
        const auto result = mesh_->OptimizeInplace(flags, in, out, faces, &remap);
        if (!remap) return result;
        return OwnedBufferResult(result, remap, vertices);
    }
};
template<class Interface, class Wrapper> HRESULT WrapResult(HRESULT result, Interface* object, Interface** output) noexcept {
    struct Pending { Interface* object; ~Pending() { if (object) object->Release(); } } pending{object};
    *output = nullptr;
    if (FAILED(result)) return result;
    if (!object) return E_FAIL;
    try {
        *output = new Wrapper(object); pending.object = nullptr; return result;
    } catch (const std::bad_alloc&) { return E_OUTOFMEMORY; }
    catch (...) { return E_FAIL; }
}
HRESULT OwnedResult(HRESULT result, ID3DXMesh* mesh, ID3DXMesh** output) noexcept {
    return WrapResult<ID3DXMesh, OwnedMesh>(result, mesh, output);
}
HRESULT OwnedBufferResult(HRESULT result, ID3DXBuffer* buffer, ID3DXBuffer** output) noexcept {
    return WrapResult<ID3DXBuffer, OwnedBuffer>(result, buffer, output);
}
struct MeshHandleRelease {
    ID3DXMesh* identity;
    void operator()(ID3DXMesh* mesh) const noexcept { mesh->Release(); }
};
std::shared_ptr<ID3DXMesh> Handle(ID3DXMesh* owned) {
    return std::shared_ptr<ID3DXMesh>(owned, MeshHandleRelease{owned});
}
}

LegacyMeshImage LegacyMeshImage::Capture(ID3DXMesh& mesh, size_t byteLimit) {
    LegacyMeshImage image;
    Budget budget{byteLimit};
    image.faces = mesh.GetNumFaces(); image.vertices = mesh.GetNumVertices();
    image.stride = mesh.GetNumBytesPerVertex(); image.fvf = mesh.GetFVF(); image.options = mesh.GetOptions();
    Require(!image.vertices || image.stride, "legacy mesh: invalid vertex stride");
    D3DVERTEXELEMENT9 declaration[MAX_FVF_DECL_SIZE]{};
    Require(SUCCEEDED(mesh.GetDeclaration(declaration)), "legacy mesh: declaration unavailable");
    const auto end = std::find_if(std::begin(declaration), std::end(declaration),
        [](const auto& element) { return element.Stream == 0xff && element.Type == D3DDECLTYPE_UNUSED; });
    Require(end != std::end(declaration), "legacy mesh: unterminated declaration");
    const size_t elements = size_t(end - declaration) + 1;
    budget.Take(elements, sizeof(D3DVERTEXELEMENT9));
    image.declaration.assign(declaration, declaration + elements);
    image.vertexData.resize(budget.Take(image.vertices, image.stride ? image.stride : 1));
    const size_t indexWidth = image.options & D3DXMESH_32BIT ? sizeof(DWORD) : sizeof(WORD);
    image.indexData.resize(budget.Take(image.faces, 3 * indexWidth));
    budget.Take(image.faces, sizeof(DWORD)); image.attributes.resize(image.faces);
    DWORD ranges = 0;
    Require(SUCCEEDED(mesh.GetAttributeTable(nullptr, &ranges)), "legacy mesh: attribute table unavailable");
    budget.Take(ranges, sizeof(D3DXATTRIBUTERANGE)); image.attributeTable.resize(ranges);
    if (ranges) {
        const DWORD capacity = ranges;
        Require(SUCCEEDED(mesh.GetAttributeTable(image.attributeTable.data(), &ranges)) && ranges == capacity,
            "legacy mesh: attribute table changed during capture");
    }
    Read(mesh, Buffer::Vertex, image.vertexData);
    Read(mesh, Buffer::Index, image.indexData);
    Read(mesh, Buffer::Attribute, image.attributes);
    // These are evidence bytes, not permission to draw or commit an edited
    // topology. Preserve malformed/sentinel indices too, without following them;
    // the future writeback policy must validate the proposed geometry separately.
    return image;
}
size_t LegacyMeshImage::Bytes() const noexcept {
    return declaration.size() * sizeof(D3DVERTEXELEMENT9) + vertexData.size() + indexData.size() +
        attributes.size() * sizeof(DWORD) + attributeTable.size() * sizeof(D3DXATTRIBUTERANGE);
}
bool LegacyMeshImage::SameContent(const LegacyMeshImage& other) const noexcept {
    return faces == other.faces && vertices == other.vertices && stride == other.stride && fvf == other.fvf &&
        (options & D3DXMESH_32BIT) == (other.options & D3DXMESH_32BIT) && Equal(declaration, other.declaration) &&
        Equal(vertexData, other.vertexData) && Equal(indexData, other.indexData) && Equal(attributes, other.attributes) &&
        Equal(attributeTable, other.attributeTable);
}
std::shared_ptr<ID3DXMesh> CloneLegacyAccessoryMesh(ID3DXMesh& source, size_t byteLimit) {
    auto implementation = std::make_shared<Module>((*reinterpret_cast<void***>(&source))[0]);
    const auto before = LegacyMeshImage::Capture(source, byteLimit);
    DeviceOwner device;
    Require(SUCCEEDED(source.GetDevice(&device.value)) && device.value, "legacy mesh: source device unavailable");
    auto owner = std::make_shared<MeshOwner>();
    owner->code = implementation;
    const DWORD options = PrivateMeshOptions(*device.value, before.options);
    Require(SUCCEEDED(source.CloneMesh(options, before.declaration.data(), device.value, &owner->mesh)) && owner->mesh,
        "legacy mesh: independent clone failed");
    // A COM implementation may return a different mesh implementation.
    owner->code = std::make_shared<Module>((*reinterpret_cast<void***>(owner->mesh))[0]);
    Require(owner->mesh != &source, "legacy mesh: clone returned source identity");
    Require(SUCCEEDED(owner->mesh->SetAttributeTable(before.attributeTable.empty() ? nullptr : before.attributeTable.data(),
        static_cast<DWORD>(before.attributeTable.size()))), "legacy mesh: cannot preserve attribute table");
    Require(before.SameContent(LegacyMeshImage::Capture(*owner->mesh, byteLimit)), "legacy mesh: clone content mismatch");
    ID3DXMesh* owned = nullptr;
    Require(SUCCEEDED(OwnedResult(S_OK, std::exchange(owner->mesh, nullptr), &owned)), "legacy mesh: COM ownership bridge failed");
    return Handle(owned);
}
std::shared_ptr<ID3DXMesh> RestoreLegacyAccessoryMesh(IDirect3DDevice9& device,
        LegacyMeshCreate create, const LegacyMeshImage& image, DWORD materialCount, size_t byteLimit) {
    Require(create != nullptr, "legacy mesh: creation factory missing");
    Budget budget{byteLimit};
    const auto vertexBytes = budget.Take(image.vertices, image.stride ? image.stride : 1);
    Require(!image.vertices || image.stride, "legacy mesh: invalid restored vertex stride");
    Require(image.vertexData.size() == vertexBytes, "legacy mesh: restored vertex extent mismatch");
    const size_t indexWidth = image.options & D3DXMESH_32BIT ? sizeof(DWORD) : sizeof(WORD);
    Require(image.indexData.size() == budget.Take(image.faces, 3 * indexWidth),
        "legacy mesh: restored index extent mismatch");
    Require(image.attributes.size() == image.faces, "legacy mesh: restored attribute extent mismatch");
    budget.Take(image.attributes.size(), sizeof(DWORD));
    budget.Take(image.declaration.size(), sizeof(D3DVERTEXELEMENT9));
    budget.Take(image.attributeTable.size(), sizeof(D3DXATTRIBUTERANGE));
    Require(!image.declaration.empty() && image.declaration.size() <= MAX_FVF_DECL_SIZE,
        "legacy mesh: restored declaration extent invalid");
    const D3DVERTEXELEMENT9 terminator = D3DDECL_END();
    Require(!std::memcmp(&image.declaration.back(), &terminator, sizeof(terminator)),
        "legacy mesh: restored declaration has no final terminator");
    // D3DX meshes have one interleaved stream. Do not pass malformed declaration
    // storage to a factory or infer element sizes from an unchecked type value.
    constexpr unsigned widths[]{4, 8, 12, 16, 4, 4, 4, 8, 4, 4, 8, 4, 8, 4, 4, 4, 8};
    for (size_t i = 0; i + 1 < image.declaration.size(); ++i) {
        const auto& element = image.declaration[i];
        Require(!element.Stream && element.Type < std::size(widths) && element.Offset <= image.stride &&
            widths[element.Type] <= image.stride - element.Offset, "legacy mesh: restored declaration outside vertex");
    }
    for (size_t i = 0; i < image.indexData.size(); i += indexWidth) {
        DWORD index = 0; std::memcpy(&index, image.indexData.data() + i, indexWidth);
        Require(index < image.vertices, "legacy mesh: restored index outside vertex array");
    }
    for (const auto attribute : image.attributes)
        Require(attribute < materialCount, "legacy mesh: restored face material unavailable");
    Require(image.attributeTable.size() <= MAXDWORD, "legacy mesh: restored attribute table too large");
    for (const auto& range : image.attributeTable) {
        Require(range.AttribId < materialCount && range.FaceStart <= image.faces &&
            range.FaceCount <= image.faces - range.FaceStart && range.VertexStart <= image.vertices &&
            range.VertexCount <= image.vertices - range.VertexStart, "legacy mesh: restored attribute range invalid");
    }
    // Keep the factory mapped while it executes; the returned mesh wrapper
    // independently pins the actual COM implementation, which may differ.
    Module factory(reinterpret_cast<const void*>(create));
    auto owner = std::make_shared<MeshOwner>();
    owner->code = std::make_shared<Module>(reinterpret_cast<const void*>(create));
    const DWORD options = PrivateMeshOptions(device, image.options);
    const auto result = create(image.faces, image.vertices, options, image.declaration.data(), &device, &owner->mesh);
    Require(SUCCEEDED(result) && owner->mesh, "legacy mesh: restored mesh creation failed");
    owner->code = std::make_shared<Module>((*reinterpret_cast<void***>(owner->mesh))[0]);
    Require(owner->mesh->GetNumFaces() == image.faces && owner->mesh->GetNumVertices() == image.vertices &&
        owner->mesh->GetNumBytesPerVertex() == image.stride &&
        (owner->mesh->GetOptions() & (D3DXMESH_32BIT | D3DXMESH_VB_SHARE)) == (options & D3DXMESH_32BIT),
        "legacy mesh: restored allocation shape mismatch");
    DeviceOwner actualDevice;
    Require(SUCCEEDED(owner->mesh->GetDevice(&actualDevice.value)) && actualDevice.value == &device,
        "legacy mesh: restored allocation uses a different device");
    const auto write = [&](Buffer kind, const void* data, size_t bytes) {
        if (!bytes) return;
        Lock lock(*owner->mesh, kind, 0);
        std::memcpy(lock.data, data, bytes);
        Require(SUCCEEDED(lock.Unlock()), "legacy mesh: restored write unlock failed");
    };
    write(Buffer::Vertex, image.vertexData.data(), image.vertexData.size());
    write(Buffer::Index, image.indexData.data(), image.indexData.size());
    write(Buffer::Attribute, image.attributes.data(), image.attributes.size() * sizeof(DWORD));
    // Set the table last: writing attributes invalidates D3DX's cached table.
    Require(SUCCEEDED(owner->mesh->SetAttributeTable(image.attributeTable.empty() ? nullptr : image.attributeTable.data(),
        static_cast<DWORD>(image.attributeTable.size()))), "legacy mesh: restored attribute table failed");
    Require(image.SameContent(LegacyMeshImage::Capture(*owner->mesh, byteLimit)), "legacy mesh: restored content mismatch");
    ID3DXMesh* owned = nullptr;
    Require(SUCCEEDED(OwnedResult(S_OK, std::exchange(owner->mesh, nullptr), &owned)), "legacy mesh: restored ownership bridge failed");
    return Handle(owned);
}
std::shared_ptr<ID3DXMesh> RetainLegacyAccessoryMesh(ID3DXMesh& source) {
    source.AddRef();
    ID3DXMesh* owned = nullptr;
    Require(SUCCEEDED(OwnedResult(S_OK, &source, &owned)), "legacy mesh: source ownership bridge failed");
    return Handle(owned);
}
bool IsOwnedLegacyAccessoryMesh(const std::shared_ptr<ID3DXMesh>& mesh) noexcept {
    const auto* release = std::get_deleter<MeshHandleRelease>(mesh);
    return mesh && release && release->identity == mesh.get();
}
bool LegacyAccessoryMeshStorageIdle(const std::shared_ptr<ID3DXMesh>& mesh) noexcept {
    return IsOwnedLegacyAccessoryMesh(mesh) && static_cast<OwnedMesh*>(mesh.get())->Idle();
}
bool ExchangeLegacyAccessoryMeshStorage(const std::shared_ptr<ID3DXMesh>& first,
        const std::shared_ptr<ID3DXMesh>& second) noexcept {
    if (!LegacyAccessoryMeshStorageIdle(first) || !LegacyAccessoryMeshStorageIdle(second)) return false;
    static_cast<OwnedMesh*>(first.get())->Exchange(*static_cast<OwnedMesh*>(second.get()));
    return true;
}
}
