#include "legacy_accessory_mesh.hpp"
#include "legacy_scene_memory.hpp"
#include <d3d9on12.h>
#include <d3d12.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

using namespace mikumikustudio::plugins;
using namespace mikumikustudio;
namespace {
unsigned checks = 0;
void Check(bool value, const char* message) { ++checks; if (!value) throw std::runtime_error(message); }
template<class T> struct Com {
    T* value = nullptr;
    ~Com() { if (value) value->Release(); }
    T* operator->() const { return value; }
};
struct Window {
    HWND value = CreateWindowExW(0, L"STATIC", L"mesh-probe", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    ~Window() { if (value) DestroyWindow(value); }
};
struct Module {
    HMODULE value;
    ~Module() { if (value) FreeLibrary(value); }
};
HRESULT WINAPI FailReadLock(ID3DXMesh*, DWORD, void** output) {
    if (output) *output = nullptr;
    return D3DERR_INVALIDCALL;
}
struct FailedLock {
    void*** object;
    void** original;
    std::array<void*, 29> table;
    FailedLock(ID3DXMesh& mesh, unsigned slot) : object(reinterpret_cast<void***>(&mesh)), original(*object) {
        // Isolated, single-threaded real mesh. Only the selected lock method
        // fails; every preceding lock/unlock still reaches the real D3DX body.
        std::copy_n(original, table.size(), table.data());
        table[slot] = reinterpret_cast<void*>(&FailReadLock); *object = table.data();
    }
    ~FailedLock() { *object = original; }
};
void Fill(ID3DXMesh& mesh) {
    void* data = nullptr;
    Check(SUCCEEDED(mesh.LockVertexBuffer(0, &data)), "write vertices");
    auto* bytes = static_cast<unsigned char*>(data);
    for (size_t i = 0; i < size_t(mesh.GetNumVertices()) * mesh.GetNumBytesPerVertex(); ++i)
        bytes[i] = static_cast<unsigned char>(i * 7 + 3);
    Check(SUCCEEDED(mesh.UnlockVertexBuffer()), "unlock vertices");
    Check(SUCCEEDED(mesh.LockIndexBuffer(0, &data)), "write indices");
    const DWORD indices[]{0, 1, 2, 2, 1, 3};
    if (mesh.GetOptions() & D3DXMESH_32BIT) std::memcpy(data, indices, sizeof(indices));
    else for (size_t i = 0; i < 6; ++i) static_cast<WORD*>(data)[i] = WORD(indices[i]);
    Check(SUCCEEDED(mesh.UnlockIndexBuffer()), "unlock indices");
    DWORD* attributes = nullptr;
    Check(SUCCEEDED(mesh.LockAttributeBuffer(0, &attributes)), "write attributes");
    attributes[0] = 3; attributes[1] = 7;
    Check(SUCCEEDED(mesh.UnlockAttributeBuffer()), "unlock attributes");
}
LegacyMeshCreate restoreFactory = nullptr;
unsigned restoreCalls = 0, restoreReleases = 0, restoreUnlocks = 0, restoreFault = 0;
std::array<void*, 29> restoreVtable;
void** restoreOriginal = nullptr;
ULONG WINAPI RestoreRelease(ID3DXMesh* mesh) {
    ++restoreReleases;
    *reinterpret_cast<void***>(mesh) = restoreOriginal;
    return reinterpret_cast<ULONG(WINAPI*)(ID3DXMesh*)>(restoreOriginal[2])(mesh);
}
HRESULT WINAPI RestoreUnlockFailure(ID3DXMesh* mesh) {
    ++restoreUnlocks;
    const auto result = reinterpret_cast<HRESULT(WINAPI*)(ID3DXMesh*)>(restoreOriginal[18])(mesh);
    return FAILED(result) ? result : E_FAIL;
}
HRESULT WINAPI RestoreReadFailure(ID3DXMesh* mesh, DWORD flags, void** data) {
    if (flags & D3DLOCK_READONLY) return FailReadLock(mesh, flags, data);
    return reinterpret_cast<HRESULT(WINAPI*)(ID3DXMesh*, DWORD, void**)>(restoreOriginal[17])(mesh, flags, data);
}
HRESULT WINAPI RestoreFactoryProbe(DWORD faces, DWORD vertices, DWORD flags,
        const D3DVERTEXELEMENT9* declaration, IDirect3DDevice9* device, ID3DXMesh** out) {
    ++restoreCalls;
    if (restoreFault == 2) { *out = nullptr; return S_OK; }
    const auto result = restoreFactory(faces + (restoreFault == 3 ? 1 : 0), vertices, flags, declaration, device, out);
    if (FAILED(result) || !*out || !restoreFault) return result;
    // Single-threaded owned factory output. Keep the real Release, restoring
    // its vtable before destruction; count cleanup even on failed creation.
    restoreOriginal = *reinterpret_cast<void***>(*out);
    std::copy_n(restoreOriginal, restoreVtable.size(), restoreVtable.data());
    restoreVtable[2] = reinterpret_cast<void*>(&RestoreRelease);
    if (restoreFault == 4) restoreVtable[17] = reinterpret_cast<void*>(&FailReadLock);
    if (restoreFault == 5) restoreVtable[19] = reinterpret_cast<void*>(&FailReadLock);
    if (restoreFault == 6) restoreVtable[24] = reinterpret_cast<void*>(&FailReadLock);
    if (restoreFault == 7) restoreVtable[18] = reinterpret_cast<void*>(&RestoreUnlockFailure);
    if (restoreFault == 8) restoreVtable[17] = reinterpret_cast<void*>(&RestoreReadFailure);
    *reinterpret_cast<void***>(*out) = restoreVtable.data();
    return restoreFault == 1 ? E_FAIL : result;
}
void RestoreFailures(IDirect3DDevice9* device, HMODULE module) {
    restoreFactory = reinterpret_cast<LegacyMeshCreate>(GetProcAddress(module, "D3DXCreateMesh"));
    const auto create = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(GetProcAddress(module, "D3DXCreateMeshFVF"));
    Com<ID3DXMesh> source;
    Check(restoreFactory && create && SUCCEEDED(create(2, 4, D3DXMESH_MANAGED,
        D3DFVF_XYZ, device, &source.value)), "restore failure source");
    Fill(*source.value);
    const auto image = LegacyMeshImage::Capture(*source.value);
    const auto reject = [&](LegacyMeshImage bad, DWORD materials = 8, size_t limit = size_t(256) * 1024 * 1024) {
        restoreCalls = 0; restoreFault = 0; bool failed = false;
        try { (void)RestoreLegacyAccessoryMesh(*device, RestoreFactoryProbe, bad, materials, limit); }
        catch (const std::runtime_error&) { failed = true; }
        Check(failed && !restoreCalls, "invalid restored image reached native factory");
        Check(image.SameContent(LegacyMeshImage::Capture(*source.value)), "invalid restore changed source");
    };
    reject(image, 8, image.Bytes() - 1);
    reject(image, 7);
    auto bad = image; bad.vertexData.pop_back(); reject(bad);
    bad = image; bad.indexData.pop_back(); reject(bad);
    bad = image; bad.attributes.pop_back(); reject(bad);
    bad = image; bad.vertices = MAXDWORD; reject(bad);
    bad = image; bad.faces = MAXDWORD; reject(bad);
    bad = image; bad.stride = 0; reject(bad);
    bad = image; bad.declaration.clear(); reject(bad);
    bad = image; bad.declaration.pop_back(); reject(bad);
    bad = image; bad.declaration[0].Stream = 1; reject(bad);
    bad = image; bad.declaration[0].Type = 255; reject(bad);
    bad = image; bad.declaration[0].Offset = 65535; reject(bad);
    bad = image; bad.declaration.insert(bad.declaration.begin(), D3DVERTEXELEMENT9 D3DDECL_END()); reject(bad);
    bad = image; bad.indexData[0] = 4; reject(bad);
    bad = image; bad.indexData[0] = bad.indexData[1] = 255; reject(bad);
    bad = image; bad.attributeTable.push_back({8, 0, 1, 0, 3}); reject(bad);
    bad = image; bad.attributeTable.push_back({3, MAXDWORD, 1, 0, 3}); reject(bad);
    bad = image; bad.attributeTable.push_back({3, 1, MAXDWORD, 0, 3}); reject(bad);
    bad = image; bad.attributeTable.push_back({3, 0, 1, MAXDWORD, 3}); reject(bad);
    bad = image; bad.attributeTable.push_back({3, 0, 1, 1, MAXDWORD}); reject(bad);
    bool failed = false;
    try { (void)RestoreLegacyAccessoryMesh(*device, nullptr, image, 8); }
    catch (const std::runtime_error&) { failed = true; }
    Check(failed, "null restoration factory accepted");
    for (unsigned fault = 1; fault <= 8; ++fault) {
        restoreFault = fault; restoreCalls = restoreReleases = restoreUnlocks = 0; failed = false;
        try { (void)RestoreLegacyAccessoryMesh(*device, RestoreFactoryProbe, image, 8); }
        catch (const std::runtime_error&) { failed = true; }
        Check(failed && restoreCalls == 1 && restoreReleases == (fault == 2 ? 0u : 1u),
            "failed restore leaked its private allocation or hid failure");
        Check(fault != 7 || restoreUnlocks == 1, "failed unlock did not balance the real lock exactly once");
        Check(image.SameContent(LegacyMeshImage::Capture(*source.value)), "partial restoration changed source");
    }
    restoreFault = 0;
    auto restored = RestoreLegacyAccessoryMesh(*device, RestoreFactoryProbe, image, 8);
    Check(image.SameContent(LegacyMeshImage::Capture(*restored)), "restoration did not recover after failed native operations");
    std::cout << "PASS frozen restoration: extent/topology rejection, failed factory/locks, cleanup and recovery\n";
}
void Case(IDirect3DDevice9* device, HMODULE implementation, DWORD flags, bool custom, bool table) {
    std::cout << "case: options=" << flags << " custom=" << custom << " table=" << table << std::endl;
    const auto createFvf = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(GetProcAddress(implementation, "D3DXCreateMeshFVF"));
    const auto createDecl = reinterpret_cast<decltype(&D3DXCreateMesh)>(GetProcAddress(implementation, "D3DXCreateMesh"));
    Check(createFvf && createDecl, "mesh creation exports");
    Com<ID3DXMesh> source;
    const D3DVERTEXELEMENT9 declaration[]{
        {0, 0, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_POSITION, 0},
        {0, 12, D3DDECLTYPE_FLOAT3, D3DDECLMETHOD_DEFAULT, D3DDECLUSAGE_TANGENT, 0}, D3DDECL_END()};
    const HRESULT result = custom ? createDecl(2, 4, flags, declaration, device, &source.value) :
        createFvf(2, 4, flags, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1, device, &source.value);
    Check(SUCCEEDED(result) && source.value, "real mesh creation");
    Fill(*source.value);
    if (table) {
        const D3DXATTRIBUTERANGE ranges[]{{3, 0, 1, 0, 3}, {7, 1, 1, 1, 3}};
        Check(SUCCEEDED(source->SetAttributeTable(ranges, 2)), "set sparse material subsets");
    }
    const auto captured = LegacyMeshImage::Capture(*source.value);
    Check(captured.faces == 2 && captured.vertices == 4 && captured.stride == (custom ? 24 : 32), "mesh dimensions");
    Check(captured.indexData.size() == (flags & D3DXMESH_32BIT ? 24 : 12) &&
        captured.attributes == std::vector<DWORD>({3, 7}), "index width and attribute values");
    Check(captured.attributeTable.size() == (table ? 2 : 0) && (custom ? captured.fvf == 0 : captured.fvf != 0),
        "optional table and non-FVF declaration");
    Check(captured.SameContent(LegacyMeshImage::Capture(*source.value, captured.Bytes())), "exact capture budget");
    auto restored = RestoreLegacyAccessoryMesh(*device, createDecl, captured, 8, captured.Bytes());
    Check(captured.SameContent(LegacyMeshImage::Capture(*restored)), "frozen image restoration content");
    Check(restored.get() != source.value, "frozen image restoration reused source COM object");
    bool rejected = false;
    try { (void)LegacyMeshImage::Capture(*source.value, captured.Bytes() - 1); }
    catch (const std::runtime_error&) { rejected = true; }
    Check(rejected, "short capture budget accepted");
    auto clone = CloneLegacyAccessoryMesh(*source.value);
    Check(clone && clone.get() != source.value && captured.SameContent(LegacyMeshImage::Capture(*clone)), "clone content and identity");
    Check(!(clone->GetOptions() & D3DXMESH_VB_SHARE), "clone requested shared vertex storage");
    Com<IDirect3DDevice9> cloneDevice;
    Check(SUCCEEDED(clone->GetDevice(&cloneDevice.value)) && cloneDevice.value == device, "clone device ownership");
    Com<IDirect3DVertexBuffer9> sourceVb, cloneVb;
    Com<IDirect3DIndexBuffer9> sourceIb, cloneIb;
    Check(SUCCEEDED(source->GetVertexBuffer(&sourceVb.value)) && SUCCEEDED(clone->GetVertexBuffer(&cloneVb.value)) &&
        sourceVb.value != cloneVb.value, "independent vertex buffer COM identity");
    Check(SUCCEEDED(source->GetIndexBuffer(&sourceIb.value)) && SUCCEEDED(clone->GetIndexBuffer(&cloneIb.value)) &&
        sourceIb.value != cloneIb.value, "independent index buffer COM identity");
    void* data = nullptr;
    Check(SUCCEEDED(cloneVb->Lock(0, 1, &data, 0)), "direct clone VB lock");
    *static_cast<unsigned char*>(data) ^= 0x55;
    Check(SUCCEEDED(cloneVb->Unlock()), "direct clone VB unlock");
    Check(!captured.SameContent(LegacyMeshImage::Capture(*clone)) &&
        captured.SameContent(LegacyMeshImage::Capture(*source.value)), "clone VB write escaped to source or went undetected");
    auto current = LegacyMeshImage::Capture(*clone);
    Check(SUCCEEDED(cloneIb->Lock(0, 0, &data, 0)), "direct clone IB lock");
    if (flags & D3DXMESH_32BIT) static_cast<DWORD*>(data)[0] = 3; else static_cast<WORD*>(data)[0] = 3;
    Check(SUCCEEDED(cloneIb->Unlock()), "direct clone IB unlock");
    Check(!current.SameContent(LegacyMeshImage::Capture(*clone)), "clone IB write went undetected");
    current = LegacyMeshImage::Capture(*clone);
    DWORD* attributes = nullptr;
    Check(SUCCEEDED(clone->LockAttributeBuffer(0, &attributes)), "clone attribute lock"); attributes[1] = 17;
    Check(SUCCEEDED(clone->UnlockAttributeBuffer()), "clone attribute unlock");
    Check(!current.SameContent(LegacyMeshImage::Capture(*clone)), "attribute edit went undetected");
    if (custom) {
        current = LegacyMeshImage::Capture(*clone);
        auto semantics = current.declaration;
        semantics[1].Usage = D3DDECLUSAGE_BINORMAL;
        Check(SUCCEEDED(clone->UpdateSemantics(semantics.data())), "clone semantic edit");
        Check(!current.SameContent(LegacyMeshImage::Capture(*clone)), "semantic edit went undetected");
    }
    if (table) {
        current = LegacyMeshImage::Capture(*clone);
        // A writable attribute lock invalidates D3DX's cached range table.
        // Rebuild from the saved original table, not from the now-empty table.
        Check(current.attributeTable.empty(), "writable attributes did not invalidate the cached table");
        auto ranges = captured.attributeTable;
        ranges[0].VertexCount = 4; ranges[1].AttribId = 17;
        Check(SUCCEEDED(clone->SetAttributeTable(ranges.data(), DWORD(ranges.size()))), "clone table edit");
        Check(!current.SameContent(LegacyMeshImage::Capture(*clone)), "table edit went undetected");
    }
    Check(captured.SameContent(LegacyMeshImage::Capture(*source.value)), "clone metadata edit escaped to source");
    // D3DX allows these nested read locks. A lock is not an exclusion barrier;
    // callers must still provide the documented scene-owner serialization.
    Check(SUCCEEDED(source->LockIndexBuffer(D3DLOCK_READONLY, &data)), "source held lock");
    const bool nestedRead = captured.SameContent(LegacyMeshImage::Capture(*source.value));
    const HRESULT unlocked = source->UnlockIndexBuffer();
    Check(nestedRead && SUCCEEDED(unlocked), "nested read lock balance");
    for (const unsigned slot : {17u, 24u}) {
        rejected = false;
        {
            FailedLock failure(*source.value, slot);
            try { (void)LegacyMeshImage::Capture(*source.value); } catch (const std::runtime_error&) { rejected = true; }
        }
        Check(rejected && captured.SameContent(LegacyMeshImage::Capture(*source.value)), "failed read lock leaked or hid failure");
    }
    source.value->Release(); source.value = nullptr;
    Check(LegacyMeshImage::Capture(*clone).vertices == 4, "clone invalid after source release");
    auto replay = RestoreLegacyAccessoryMesh(*device, createDecl, captured, 8);
    Check(captured.SameContent(LegacyMeshImage::Capture(*replay)) &&
        captured.SameContent(LegacyMeshImage::Capture(*restored)), "restore consulted mutable clone or destroyed source");
    auto expanded = captured;
    expanded.vertices = 5; expanded.faces = 3;
    expanded.vertexData.resize(size_t(expanded.vertices) * expanded.stride, 0x42);
    const DWORD extra[]{4, 3, 2};
    for (const auto index : extra) {
        const auto start = expanded.indexData.size();
        const auto width = flags & D3DXMESH_32BIT ? sizeof(DWORD) : sizeof(WORD);
        expanded.indexData.resize(start + width); std::memcpy(expanded.indexData.data() + start, &index, width);
    }
    expanded.attributes.push_back(2);
    if (table) expanded.attributeTable.push_back({2, 2, 1, 2, 3});
    auto resized = RestoreLegacyAccessoryMesh(*device, createDecl, expanded, 8);
    Check(expanded.SameContent(LegacyMeshImage::Capture(*resized)) &&
        captured.SameContent(LegacyMeshImage::Capture(*restored)), "restoration shape change modified old resource");
    auto shared = captured; shared.options |= D3DXMESH_VB_SHARE;
    auto independent = RestoreLegacyAccessoryMesh(*device, createDecl, shared, 8);
    Check(!(independent->GetOptions() & D3DXMESH_VB_SHARE) && shared.SameContent(LegacyMeshImage::Capture(*independent)),
        "restoration retained vertex sharing");
}
void ImplementationLifetime(IDirect3DDevice9* device, const std::wstring& path) {
    Module module{LoadLibraryW(path.c_str())}; Check(module.value != nullptr, "lifetime module");
    auto create = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(GetProcAddress(module.value, "D3DXCreateMeshFVF"));
    Com<ID3DXMesh> source;
    Check(create && SUCCEEDED(create(2, 4, D3DXMESH_MANAGED, D3DFVF_XYZ, device, &source.value)), "lifetime source");
    Fill(*source.value);
    auto copy = CloneLegacyAccessoryMesh(*source.value);
    const auto saved = LegacyMeshImage::Capture(*copy);
    const auto rebuild = reinterpret_cast<LegacyMeshCreate>(GetProcAddress(module.value, "D3DXCreateMesh"));
    auto restored = RestoreLegacyAccessoryMesh(*device, rebuild, saved, 8);
    source.value->Release(); source.value = nullptr;
    Check(FreeLibrary(module.value) != FALSE, "release loader reference"); module.value = nullptr;
    Check(GetModuleHandleW(path.c_str()) != nullptr && saved.SameContent(LegacyMeshImage::Capture(*copy)), "copy lost implementation module");
    Com<IUnknown> identity;
    Check(SUCCEEDED(copy->QueryInterface(__uuidof(IUnknown), reinterpret_cast<void**>(&identity.value))) && identity.value == copy.get(),
        "owned mesh COM identity");
    auto* retained = copy.get(); retained->AddRef();
    copy.reset();
    identity.value->Release(); identity.value = nullptr;
    Check(GetModuleHandleW(path.c_str()) != nullptr && saved.SameContent(LegacyMeshImage::Capture(*retained)),
        "external COM reference lost implementation lifetime");
    Com<ID3DXMesh> child;
    Check(SUCCEEDED(retained->CloneMeshFVF(D3DXMESH_MANAGED, D3DFVF_XYZ, device, &child.value)), "owned child clone");
    retained->Release();
    Check(GetModuleHandleW(path.c_str()) != nullptr && saved.SameContent(LegacyMeshImage::Capture(*child.value)),
        "child mesh lost implementation lifetime");
    Com<ID3DXMesh> optimized;
    Com<ID3DXBuffer> remap, inplaceRemap;
    Check(SUCCEEDED(child->Optimize(D3DXMESHOPT_ATTRSORT, nullptr, nullptr, nullptr, &remap.value, &optimized.value)) &&
        optimized.value && remap.value, "owned optimization results");
    const auto optimizedVertices = optimized->GetNumVertices();
    Check(SUCCEEDED(optimized->OptimizeInplace(D3DXMESHOPT_ATTRSORT, nullptr, nullptr, nullptr, &inplaceRemap.value)) &&
        inplaceRemap.value, "owned inplace remap");
    const auto inplaceVertices = optimized->GetNumVertices();
    child.value->Release(); child.value = nullptr;
    optimized.value->Release(); optimized.value = nullptr;
    Check(GetModuleHandleW(path.c_str()) != nullptr && remap->GetBufferSize() == optimizedVertices * sizeof(DWORD) && remap->GetBufferPointer() &&
        inplaceRemap->GetBufferSize() == inplaceVertices * sizeof(DWORD) && inplaceRemap->GetBufferPointer(), "remap outlived its implementation mapping");
    const auto* indices = static_cast<const DWORD*>(remap->GetBufferPointer());
    Check(std::all_of(indices, indices + optimizedVertices, [](DWORD value) { return value < 4; }), "owned remap values");
    remap.value->Release(); remap.value = nullptr;
    Check(GetModuleHandleW(path.c_str()) != nullptr, "one remap released another's implementation mapping");
    inplaceRemap.value->Release(); inplaceRemap.value = nullptr;
    Check(GetModuleHandleW(path.c_str()) != nullptr && saved.SameContent(LegacyMeshImage::Capture(*restored)),
        "restored mesh lost implementation after all source-derived handles closed");
    auto* restoredReference = restored.get(); restoredReference->AddRef(); restored.reset();
    Check(saved.SameContent(LegacyMeshImage::Capture(*restoredReference)), "restored external COM lifetime");
    restoredReference->Release();
    Check(GetModuleHandleW(path.c_str()) == nullptr, "last copy leaked implementation module");
}
void SharedCloneControl(IDirect3DDevice9* device, HMODULE module) {
    const auto create = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(GetProcAddress(module, "D3DXCreateMeshFVF"));
    Com<ID3DXMesh> source, shared;
    Check(create && SUCCEEDED(create(2, 4, D3DXMESH_MANAGED, D3DFVF_XYZ, device, &source.value)), "shared control source");
    Fill(*source.value);
    Check(SUCCEEDED(source->CloneMeshFVF(D3DXMESH_MANAGED | D3DXMESH_VB_SHARE, D3DFVF_XYZ, device, &shared.value)),
        "shared control clone");
    Com<IDirect3DVertexBuffer9> first, second;
    Check(SUCCEEDED(source->GetVertexBuffer(&first.value)) && SUCCEEDED(shared->GetVertexBuffer(&second.value)) &&
        first.value == second.value, "control did not share its actual vertex buffer");
    const auto before = LegacyMeshImage::Capture(*source.value);
    auto independent = CloneLegacyAccessoryMesh(*shared.value);
    Check(before.SameContent(LegacyMeshImage::Capture(*independent)) && !(independent->GetOptions() & D3DXMESH_VB_SHARE),
        "clone of a shared source retained sharing");
    void* data = nullptr;
    Check(SUCCEEDED(second->Lock(0, 1, &data, 0)), "shared control write");
    *static_cast<unsigned char*>(data) ^= 0x80;
    Check(SUCCEEDED(second->Unlock()), "shared control unlock");
    Check(!before.SameContent(LegacyMeshImage::Capture(*source.value)) &&
        before.SameContent(LegacyMeshImage::Capture(*independent)), "shared control mutation did not distinguish independent clone");
    std::cout << "control: D3DXMESH_VB_SHARE writes reached the original; independent clone retained its bytes\n";
}
void Asset(IDirect3DDevice9* device, HMODULE module, const wchar_t* path) {
    const auto load = reinterpret_cast<decltype(&D3DXLoadMeshFromXW)>(GetProcAddress(module, "D3DXLoadMeshFromXW"));
    Com<ID3DXMesh> source;
    Com<ID3DXBuffer> materials;
    DWORD count = 0;
    Check(load && SUCCEEDED(load(path, D3DXMESH_MANAGED, device, nullptr, &materials.value, nullptr, &count, &source.value)),
        "actual accessory load");
    const auto before = LegacyMeshImage::Capture(*source.value);
    auto copy = CloneLegacyAccessoryMesh(*source.value);
    Check(before.faces && before.vertices && count && before.SameContent(LegacyMeshImage::Capture(*copy)),
        "actual accessory clone data");
    source.value->Release(); source.value = nullptr;
    Check(before.SameContent(LegacyMeshImage::Capture(*copy)), "actual accessory clone lifetime");
    const auto rebuild = reinterpret_cast<LegacyMeshCreate>(GetProcAddress(module, "D3DXCreateMesh"));
    auto restored = RestoreLegacyAccessoryMesh(*device, rebuild, before, count);
    Check(before.SameContent(LegacyMeshImage::Capture(*restored)), "actual accessory frozen image restoration");
    std::cout << "asset: faces=" << before.faces << " vertices=" << before.vertices << " materials=" << count
        << " stride=" << before.stride << " image_bytes=" << before.Bytes() << '\n';
}

void PrivateMeshesSurviveReset(IDirect3D9& d3d, D3DPRESENT_PARAMETERS parameters,
        HMODULE module, const wchar_t* assetPath, IDirect3D9Ex* d3dEx = nullptr, DWORD options = 0) {
    Com<IDirect3DDevice9> standard;
    Com<IDirect3DDevice9Ex> extended;
    constexpr DWORD behavior = D3DCREATE_SOFTWARE_VERTEXPROCESSING;
    const auto created = d3dEx ? d3dEx->CreateDeviceEx(0, D3DDEVTYPE_HAL, parameters.hDeviceWindow,
        behavior, &parameters, nullptr, &extended.value) : d3d.CreateDevice(0, D3DDEVTYPE_HAL,
        parameters.hDeviceWindow, behavior, &parameters, &standard.value);
    Check(SUCCEEDED(created), "mesh reset device");
    auto* device = extended.value ? static_cast<IDirect3DDevice9*>(extended.value) : standard.value;
    const auto load = reinterpret_cast<decltype(&D3DXLoadMeshFromXW)>(GetProcAddress(module, "D3DXLoadMeshFromXW"));
    const auto create = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(GetProcAddress(module, "D3DXCreateMeshFVF"));
    const auto rebuild = reinterpret_cast<LegacyMeshCreate>(GetProcAddress(module, "D3DXCreateMesh"));
    Com<ID3DXMesh> source;
    DWORD materials = 8;
    if (assetPath) {
        Check(load && SUCCEEDED(load(assetPath, options, device, nullptr, nullptr, nullptr, &materials, &source.value)),
            "reset source asset");
    } else {
        Check(create && SUCCEEDED(create(2, 4, options, D3DFVF_XYZ, device, &source.value)), "reset fixture source");
        Fill(*source.value);
    }
    const auto image = LegacyMeshImage::Capture(*source.value);
    Com<IDirect3DVertexBuffer9> originalVertices;
    Check(SUCCEEDED(source->GetVertexBuffer(&originalVertices.value)), "reset source vertex buffer");
    D3DVERTEXBUFFER_DESC originalDesc{};
    Check(SUCCEEDED(originalVertices->GetDesc(&originalDesc)) && originalDesc.Pool == D3DPOOL_DEFAULT,
        "reset fixture did not use a default-pool source vertex buffer");
    originalVertices.value->Release(); originalVertices.value = nullptr;

    auto copy = CloneLegacyAccessoryMesh(*source.value);
    auto restored = RestoreLegacyAccessoryMesh(*device, rebuild, image, materials);
    source.value->Release(); source.value = nullptr;
    Com<ID3DXMesh> cachedCopy;
    cachedCopy.value = copy.get(); cachedCopy->AddRef(); copy.reset();
    Com<IDirect3DVertexBuffer9> cachedVertices;
    Com<IDirect3DIndexBuffer9> cachedIndices;
    Check(SUCCEEDED(cachedCopy->GetVertexBuffer(&cachedVertices.value)) &&
        SUCCEEDED(restored->GetIndexBuffer(&cachedIndices.value)), "retain native buffers across reset");
    parameters.BackBufferWidth = 96;
    parameters.BackBufferHeight = 72;
    const auto result = d3dEx ? extended->ResetEx(&parameters, nullptr) : device->Reset(&parameters);
    if (options & D3DXMESH_DYNAMIC) {
        Check((cachedCopy->GetOptions() & D3DXMESH_DYNAMIC) == D3DXMESH_DYNAMIC &&
              (restored->GetOptions() & D3DXMESH_DYNAMIC) == D3DXMESH_DYNAMIC, "dynamic buffer usage preserved");
        if (!d3dEx && result == D3DERR_INVALIDCALL) {
            cachedVertices.value->Release(); cachedVertices.value = nullptr;
            cachedIndices.value->Release(); cachedIndices.value = nullptr;
            cachedCopy.value->Release(); cachedCopy.value = nullptr;
            restored.reset();
            Check(SUCCEEDED(device->Reset(&parameters)), "Reset after retiring dynamic copies and native buffers");
            auto replacement = RestoreLegacyAccessoryMesh(*device, rebuild, image, materials);
            Check(image.SameContent(LegacyMeshImage::Capture(*replacement)), "restore dynamic mesh after Reset");
            std::cout << "PASS dynamic D3D9 mesh restored after releasing default-pool references\n";
            return;
        }
    }
    Check(SUCCEEDED(result), "device reset while plugin retains private mesh buffers");
    Check(image.SameContent(LegacyMeshImage::Capture(*cachedCopy.value)) &&
        image.SameContent(LegacyMeshImage::Capture(*restored)), "Reset changed the private mesh content");
    Com<ID3DXMesh> reloaded;
    if (assetPath) {
        Check(SUCCEEDED(load(assetPath, 0, device, nullptr, nullptr, nullptr, &materials, &reloaded.value)),
            "reload accessory on the same native device after Reset");
        auto requested = CloneLegacyAccessoryMesh(*reloaded.value);
        Check(image.SameContent(LegacyMeshImage::Capture(*requested)), "reloaded accessory differs after Reset");
    }
    void* bytes = nullptr;
    Check(SUCCEEDED(cachedVertices->Lock(0, 0, &bytes, D3DLOCK_READONLY)) && bytes &&
        std::memcmp(bytes, image.vertexData.data(), image.vertexData.size()) == 0,
        "plugin-retained vertex buffer was invalid after Reset");
    Check(SUCCEEDED(cachedVertices->Unlock()), "retained vertex unlock after Reset");
    Check(SUCCEEDED(cachedIndices->Lock(0, 0, &bytes, D3DLOCK_READONLY)) && bytes &&
        std::memcmp(bytes, image.indexData.data(), image.indexData.size()) == 0,
        "plugin-retained index buffer was invalid after Reset");
    Check(SUCCEEDED(cachedIndices->Unlock()), "retained index unlock after Reset");
    D3DVERTEXBUFFER_DESC vertexDesc{};
    D3DINDEXBUFFER_DESC indexDesc{};
    const auto expectedPool = d3dEx || (options & D3DXMESH_DYNAMIC) ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED;
    Check(SUCCEEDED(cachedVertices->GetDesc(&vertexDesc)) && SUCCEEDED(cachedIndices->GetDesc(&indexDesc)) &&
        vertexDesc.Pool == expectedPool && indexDesc.Pool == expectedPool, "private copy storage pool on its original device");
    std::cout << "PASS private copies of default-pool meshes across " << (d3dEx ? "D3D9Ex ResetEx\n" : "D3D9 Reset\n");
}
void RestoreDrawing(IDirect3DDevice9* device, HMODULE module) {
    const auto create = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(GetProcAddress(module, "D3DXCreateMeshFVF"));
    const auto rebuild = reinterpret_cast<LegacyMeshCreate>(GetProcAddress(module, "D3DXCreateMesh"));
    Com<ID3DXMesh> source;
    constexpr DWORD fvf = D3DFVF_XYZ | D3DFVF_DIFFUSE;
    Check(create && rebuild && SUCCEEDED(create(1, 3, D3DXMESH_MANAGED, fvf, device, &source.value)), "draw source mesh");
    struct Vertex { float x, y, z; DWORD color; };
    const Vertex vertices[]{{-0.875f, 0.875f, 0.5f, 0xffff0000},
        {0.875f, 0.875f, 0.5f, 0xffff0000}, {-0.875f, -0.875f, 0.5f, 0xffff0000}};
    void* data = nullptr;
    Check(SUCCEEDED(source->LockVertexBuffer(0, &data)), "draw source vertex lock");
    std::memcpy(data, vertices, sizeof(vertices)); Check(SUCCEEDED(source->UnlockVertexBuffer()), "draw source vertex unlock");
    Check(SUCCEEDED(source->LockIndexBuffer(0, &data)), "draw source index lock");
    const WORD indices[]{0, 1, 2}; std::memcpy(data, indices, sizeof(indices));
    Check(SUCCEEDED(source->UnlockIndexBuffer()), "draw source index unlock");
    DWORD* attributes = nullptr;
    Check(SUCCEEDED(source->LockAttributeBuffer(0, &attributes)), "draw source attribute lock");
    attributes[0] = 0; Check(SUCCEEDED(source->UnlockAttributeBuffer()), "draw source attribute unlock");
    const D3DXATTRIBUTERANGE range{0, 0, 1, 0, 3};
    Check(SUCCEEDED(source->SetAttributeTable(&range, 1)), "draw source table");
    const auto before = LegacyMeshImage::Capture(*source.value);
    auto original = RestoreLegacyAccessoryMesh(*device, rebuild, before, 1);
    auto after = before;
    for (unsigned i = 0; i < 3; ++i) {
        const DWORD green = 0xff00ff00;
        std::memcpy(after.vertexData.data() + i * sizeof(Vertex) + offsetof(Vertex, color), &green, sizeof(green));
    }
    auto changed = RestoreLegacyAccessoryMesh(*device, rebuild, after, 1);
    Com<IDirect3DSurface9> target, readback, previous;
    Com<IDirect3DStateBlock9> state;
    D3DVIEWPORT9 viewport{};
    Check(SUCCEEDED(device->GetRenderTarget(0, &previous.value)) && SUCCEEDED(device->GetViewport(&viewport)) &&
        SUCCEEDED(device->CreateStateBlock(D3DSBT_ALL, &state.value)), "draw saved device state");
    Check(SUCCEEDED(device->CreateRenderTarget(64, 64, D3DFMT_A8R8G8B8, D3DMULTISAMPLE_NONE, 0, FALSE,
        &target.value, nullptr)) && SUCCEEDED(device->CreateOffscreenPlainSurface(64, 64, D3DFMT_A8R8G8B8,
        D3DPOOL_SYSTEMMEM, &readback.value, nullptr)), "draw readback surfaces");
    struct RestoreState {
        IDirect3DDevice9* device; IDirect3DSurface9* target; IDirect3DStateBlock9* state; D3DVIEWPORT9 viewport;
        ~RestoreState() { state->Apply(); device->SetRenderTarget(0, target); device->SetViewport(&viewport); }
    } restoreState{device, previous.value, state.value, viewport};
    Check(SUCCEEDED(device->SetRenderTarget(0, target.value)), "draw target");
    D3DMATRIX identity{}; identity._11 = identity._22 = identity._33 = identity._44 = 1;
    Check(SUCCEEDED(device->SetTransform(D3DTS_WORLD, &identity)) &&
        SUCCEEDED(device->SetTransform(D3DTS_VIEW, &identity)) &&
        SUCCEEDED(device->SetTransform(D3DTS_PROJECTION, &identity)), "draw transforms");
    Check(SUCCEEDED(device->SetVertexShader(nullptr)) && SUCCEEDED(device->SetPixelShader(nullptr)) &&
        SUCCEEDED(device->SetFVF(fvf)) && SUCCEEDED(device->SetRenderState(D3DRS_LIGHTING, FALSE)) &&
        SUCCEEDED(device->SetRenderState(D3DRS_ZENABLE, FALSE)) &&
        SUCCEEDED(device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE)) &&
        SUCCEEDED(device->SetRenderState(D3DRS_ALPHABLENDENABLE, FALSE)) &&
        SUCCEEDED(device->SetRenderState(D3DRS_ALPHATESTENABLE, FALSE)) &&
        SUCCEEDED(device->SetTexture(0, nullptr)) &&
        SUCCEEDED(device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1)) &&
        SUCCEEDED(device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE)) &&
        SUCCEEDED(device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1)) &&
        SUCCEEDED(device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE)) &&
        SUCCEEDED(device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE)), "draw fixed-function states");
    const auto draw = [&](ID3DXMesh& mesh) {
        Check(SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xff000000, 1, 0)), "draw clear");
        Check(SUCCEEDED(device->BeginScene()), "draw begin scene");
        const auto rendered = mesh.DrawSubset(0);
        const auto ended = device->EndScene();
        Check(SUCCEEDED(rendered) && SUCCEEDED(ended), "draw subset and end scene");
        Check(SUCCEEDED(device->GetRenderTargetData(target.value, readback.value)), "draw pixel readback");
        std::vector<DWORD> pixels(64 * 64);
        D3DLOCKED_RECT locked{};
        Check(SUCCEEDED(readback->LockRect(&locked, nullptr, D3DLOCK_READONLY)), "draw readback lock");
        for (unsigned y = 0; y < 64; ++y)
            std::memcpy(pixels.data() + 64 * y, static_cast<const unsigned char*>(locked.pBits) + y * locked.Pitch, 64 * sizeof(DWORD));
        Check(SUCCEEDED(readback->UnlockRect()), "draw readback unlock");
        return pixels;
    };
    const auto reference = draw(*source.value);
    Check(std::count(reference.begin(), reference.end(), 0xffff0000) > 1000, "draw reference contains no red triangle");
    source.value->Release(); source.value = nullptr;
    Check(reference == draw(*original), "restored DrawSubset pixels differ from released source");
    const auto green = draw(*changed);
    Check(green != reference && std::count(green.begin(), green.end(), 0xff00ff00) > 1000,
        "edited frozen image did not change rendered pixels");
    auto restored = RestoreLegacyAccessoryMesh(*device, rebuild, before, 1);
    Check(reference == draw(*restored), "reconstructed previous image did not restore rendered pixels");
    std::cout << "PASS frozen restoration DrawSubset: original pixels, edited pixels and reconstructed previous pixels\n";
}
void SceneProjection(IDirect3DDevice9* device, HMODULE module) {
    const auto create = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(GetProcAddress(module, "D3DXCreateMeshFVF"));
    Com<ID3DXMesh> source, cached, later;
    Check(create && SUCCEEDED(create(2, 4, D3DXMESH_MANAGED, D3DFVF_XYZ, device, &source.value)), "projection source");
    Fill(*source.value);
    const auto original = LegacyMeshImage::Capture(*source.value);
    auto state = std::make_unique<MMDAppState>();
    auto first = std::make_unique<mdl::AccessoryRecord>();
    auto alias = std::make_unique<mdl::AccessoryRecord>();
    auto empty = std::make_unique<mdl::AccessoryRecord>();
    first->mesh = alias->mesh = source.value;
    state->objectSlots[0] = state->objectSlots[5] = state->axisMeshObject = first.get();
    state->objectSlots[7] = alias.get(); state->objectSlots[3] = empty.get();
    const auto capture = [&](bool meshes, uint64_t generation, uint64_t revision) {
        return std::make_unique<LegacySceneMemory>(*state, LegacyMemoryCapacities{}, generation, revision, false, nullptr, meshes);
    };
    const auto object = [](void* root, unsigned slot) {
        return static_cast<mdl::AccessoryRecord*>(static_cast<MMDAppState*>(root)->objectSlots[slot]);
    };
    auto cpu = capture(false, 1, 1);
    Check(static_cast<mdl::AccessoryRecord*>(cpu->Root().objectSlots[0])->mesh == nullptr, "external CPU snapshot exposed a COM object");
    LegacySceneMemoryView view;
    view.Refresh(capture(true, 1, 1));
    void* root = view.Root();
    auto* record = object(root, 0);
    auto* mesh = static_cast<ID3DXMesh*>(record->mesh);
    cached.value = mesh; cached->AddRef();
    Check(mesh && mesh != source.value && original.SameContent(LegacyMeshImage::Capture(*mesh)), "private published mesh content");
    Check(object(root, 5) == record && static_cast<MMDAppState*>(root)->axisMeshObject == record &&
        object(root, 7) != record && object(root, 7)->mesh == mesh && !object(root, 3)->mesh, "record/resource aliases or empty mesh");
    Check(!view.HasChanges() && view.CaptureEdits().Meshes().empty(), "initial mesh view is dirty");
    void* data = nullptr;
    Check(SUCCEEDED(mesh->LockVertexBuffer(0, &data)), "projection vertex edit");
    *static_cast<unsigned char*>(data) ^= 0x23;
    Check(SUCCEEDED(mesh->UnlockVertexBuffer()), "projection vertex unlock");
    auto edited = view.CaptureEdits();
    Check(view.HasChanges() && edited.Blocks().empty() && edited.Meshes().size() == 1 && view.IsCurrent(edited), "COM edit was invisible to the scene view");
    Check(edited.Meshes()[0].sourceMeshIdentity == reinterpret_cast<uintptr_t>(source.value) &&
        edited.Meshes()[0].before->SameContent(original) && !edited.Meshes()[0].after->SameContent(original) &&
        original.SameContent(LegacyMeshImage::Capture(*source.value)), "frozen mesh evidence or source isolation");
    Com<IDirect3DVertexBuffer9> oldBuffer;
    Check(SUCCEEDED(mesh->GetVertexBuffer(&oldBuffer.value)) && SUCCEEDED(oldBuffer->Lock(0, 1, &data, 0)), "raw vertex buffer edit");
    *static_cast<unsigned char*>(data) ^= 0x45;
    Check(SUCCEEDED(oldBuffer->Unlock()) && !view.IsCurrent(edited), "raw buffer write bypassed edit-current validation");
    record->position[0] = 12.f;
    auto mixed = view.CaptureEdits();
    Check(mixed.Blocks().size() == 1 && mixed.Meshes().size() == 1 && view.IsCurrent(mixed), "mixed CPU/COM evidence");
    bool rejected = false;
    try { (void)view.CaptureEdits(8); } catch (const std::runtime_error&) { rejected = true; }
    Check(rejected, "mesh edit budget ignored");
    view.DiscardChanges();
    Check(record->mesh == mesh && record->position[0] == 0 && !view.HasChanges() && !view.IsCurrent(mixed) &&
        original.SameContent(LegacyMeshImage::Capture(*mesh)), "discard lost identity or failed to restore both domains");
    view.DiscardChanges();
    Check(record->mesh == mesh && !view.HasChanges(), "repeated mesh discard");
    Check(SUCCEEDED(mesh->LockVertexBuffer(D3DLOCK_READONLY, &data)), "held mesh lock");
    rejected = false;
    try { view.DiscardChanges(); } catch (const std::runtime_error&) { rejected = true; }
    Check(rejected && record->mesh == mesh, "discard invalidated a directly locked pointer");
    rejected = false;
    try { view.Refresh(capture(true, 1, 2)); } catch (const std::runtime_error&) { rejected = true; }
    Check(rejected && view.Root() == root && object(root, 0) == record, "refresh published over an open mesh lock");
    Check(SUCCEEDED(mesh->UnlockVertexBuffer()), "held mesh unlock");
    view.Refresh(capture(true, 1, 2));
    Check(object(root, 0)->mesh == mesh && !view.HasChanges(), "unchanged refresh replaced mesh identity");
    Check(SUCCEEDED(source->LockVertexBuffer(0, &data)), "native source edit");
    *static_cast<unsigned char*>(data) ^= 0x77;
    Check(SUCCEEDED(source->UnlockVertexBuffer()), "native source unlock");
    const auto updated = LegacyMeshImage::Capture(*source.value);
    view.Refresh(capture(true, 1, 3));
    Check(view.Root() == root && object(root, 0) == record && record->mesh == mesh &&
        updated.SameContent(LegacyMeshImage::Capture(*mesh)) && !view.HasChanges(), "native update did not retain the mesh COM identity");
    // Previously returned buffers remain valid detached COM resources. They
    // are not rebound to changed geometry by this mesh-level publication.
    Check(SUCCEEDED(oldBuffer->Lock(0, 1, &data, D3DLOCK_READONLY)), "retained old buffer lifetime");
    Check(SUCCEEDED(oldBuffer->Unlock()), "retained old buffer unlock");
    auto poison = capture(true, 1, 4);
    static_cast<mdl::AccessoryRecord*>(poison->Root().objectSlots[0])->mesh = reinterpret_cast<void*>(1);
    rejected = false;
    try { view.Refresh(std::move(poison)); } catch (const std::runtime_error&) { rejected = true; }
    Check(rejected && record->mesh == mesh && updated.SameContent(LegacyMeshImage::Capture(*mesh)), "invalid incoming COM identity partially published");
    Check(SUCCEEDED(source->LockVertexBuffer(0, &data)), "native update before incoming validation");
    *static_cast<unsigned char*>(data) ^= 0x33;
    Check(SUCCEEDED(source->UnlockVertexBuffer()), "native update before incoming validation unlock");
    auto dirtyIncoming = capture(true, 1, 4);
    auto* dirtyMesh = static_cast<ID3DXMesh*>(static_cast<mdl::AccessoryRecord*>(dirtyIncoming->Root().objectSlots[0])->mesh);
    Check(SUCCEEDED(dirtyMesh->LockVertexBuffer(0, &data)), "incoming mesh tamper lock");
    *static_cast<unsigned char*>(data) ^= 0x11;
    Check(SUCCEEDED(dirtyMesh->UnlockVertexBuffer()), "incoming mesh tamper unlock");
    const auto tampered = LegacyMeshImage::Capture(*dirtyMesh);
    rejected = false;
    try { view.Refresh(std::move(dirtyIncoming)); } catch (const std::runtime_error&) { rejected = true; }
    if (!rejected) std::cout << "incoming validation control: tampered content published="
        << tampered.SameContent(LegacyMeshImage::Capture(*mesh)) << '\n';
    Check(rejected && record->mesh == mesh && updated.SameContent(LegacyMeshImage::Capture(*mesh)) && !view.HasChanges(),
        "modified incoming mesh was published as an authoritative baseline");
    Check(SUCCEEDED(source->LockVertexBuffer(0, &data)), "restore native validation fixture");
    *static_cast<unsigned char*>(data) ^= 0x33;
    Check(SUCCEEDED(source->UnlockVertexBuffer()), "restore native validation fixture unlock");
    record->mesh = reinterpret_cast<void*>(1);
    auto pointerEdit = view.CaptureEdits();
    Check(pointerEdit.Meshes().empty() && pointerEdit.Blocks().size() == 1 &&
        !pointerEdit.Blocks()[0].changedPointers.empty(), "forged mesh pointer was followed or not classified");
    view.DiscardChanges();
    Check(record->mesh == mesh, "forged mesh pointer did not restore");
    view.Refresh(capture(true, 2, 1));
    later.value = static_cast<ID3DXMesh*>(object(root, 0)->mesh); later->AddRef();
    Check(later.value != mesh && updated.SameContent(LegacyMeshImage::Capture(*cached.value)), "new scene adopted old mesh identity or killed retained COM reference");
    state->objectSlots[0] = state->objectSlots[5] = state->objectSlots[7] = state->objectSlots[3] = state->axisMeshObject = nullptr;
    view.Refresh(capture(true, 2, 2));
    source.value->Release(); source.value = nullptr;
    first.reset(); alias.reset(); empty.reset(); state.reset();
    Check(updated.SameContent(LegacyMeshImage::Capture(*later.value)) && view.CaptureEdits().Meshes().empty(), "removed resource retained a source dependency");
    std::cout << "PASS scene mesh publication, aliases, stable COM identity, edit evidence, discard and retirement\n";
}

HRESULT CreateOn12MeshDevice(IDirect3D9& factory, IDirect3D9Ex* ex, D3DPRESENT_PARAMETERS parameters,
        Com<IDirect3DDevice9>& device) {
    constexpr DWORD behavior = D3DCREATE_HARDWARE_VERTEXPROCESSING;
    if (!ex) return factory.CreateDevice(0, D3DDEVTYPE_HAL, parameters.hDeviceWindow, behavior, &parameters, &device.value);
    IDirect3DDevice9Ex* extended = nullptr;
    const auto result = ex->CreateDeviceEx(0, D3DDEVTYPE_HAL, parameters.hDeviceWindow, behavior,
        &parameters, nullptr, &extended);
    device.value = extended;
    return result;
}

void ConfirmOn12MeshDevice(IDirect3DDevice9& device) {
    Com<IDirect3DDevice9On12> interop;
    Com<ID3D12Device> native;
    Check(SUCCEEDED(device.QueryInterface(IID_PPV_ARGS(&interop.value))) && interop.value &&
        SUCCEEDED(interop->GetD3D12Device(IID_PPV_ARGS(&native.value))) && native.value && native->GetNodeCount() != 0,
        "confirm actual D3D9On12 backend and native D3D12 device");
}

uintptr_t On12DeviceIdentity(IDirect3DDevice9& device) {
    Com<IUnknown> identity;
    Check(SUCCEEDED(device.QueryInterface(IID_PPV_ARGS(&identity.value))) && identity.value,
        "get canonical On12 device identity");
    return reinterpret_cast<uintptr_t>(identity.value);
}

uintptr_t On12MeshDeviceIdentity(ID3DXMesh& mesh) {
    Com<IDirect3DDevice9> owner;
    Check(SUCCEEDED(mesh.GetDevice(&owner.value)) && owner.value, "read device from On12 mesh");
    return On12DeviceIdentity(*owner.value);
}

template<class Buffer> void VerifyRetainedOn12Buffer(Buffer& buffer, const std::vector<unsigned char>& expected) {
    void* bytes = nullptr;
    Check(SUCCEEDED(buffer.Lock(0, 0, &bytes, D3DLOCK_READONLY)) && bytes, "read plugin-retained On12 buffer");
    const bool equal = std::memcmp(bytes, expected.data(), expected.size()) == 0;
    Check(SUCCEEDED(buffer.Unlock()) && equal, "plugin-retained On12 buffer data changed");
}

void On12SceneProjection(IDirect3D9& factory, IDirect3D9Ex* ex, Com<IDirect3DDevice9>& device,
        D3DPRESENT_PARAMETERS parameters, HMODULE module, const wchar_t* path, DWORD sourceOptions) {
    const auto oldDeviceIdentity = On12DeviceIdentity(*device.value);
    const auto create = reinterpret_cast<decltype(&D3DXCreateMeshFVF)>(GetProcAddress(module, "D3DXCreateMeshFVF"));
    const auto load = reinterpret_cast<decltype(&D3DXLoadMeshFromXW)>(GetProcAddress(module, "D3DXLoadMeshFromXW"));
    const auto sourceOn = [&](IDirect3DDevice9& owner, Com<ID3DXMesh>& source) {
        if (path) {
            DWORD materials = 0;
            Check(load && SUCCEEDED(load(path, sourceOptions, &owner, nullptr, nullptr, nullptr, &materials, &source.value)) &&
                source.value && materials, "load actual accessory on On12");
        } else {
            Check(create && SUCCEEDED(create(2, 4, sourceOptions, D3DFVF_XYZ, &owner, &source.value)) && source.value,
                "create On12 fixture mesh");
            Fill(*source.value);
        }
    };
    Com<ID3DXMesh> source;
    sourceOn(*device.value, source);
    const auto original = LegacyMeshImage::Capture(*source.value);
    Check((original.options & D3DXMESH_MANAGED) == sourceOptions, "On12 source storage pool matches the fixture");
    auto state = std::make_unique<MMDAppState>();
    auto accessory = std::make_unique<mdl::AccessoryRecord>();
    accessory->mesh = source.value;
    state->objectSlots[0] = accessory.get();
    LegacySceneMemoryView view;
    const auto refresh = [&](uint64_t generation, uint64_t revision) {
        view.Refresh(std::make_unique<LegacySceneMemory>(*state, LegacyMemoryCapacities{}, generation, revision,
            false, nullptr, true));
    };
    const auto exposedMesh = [&]() {
        return static_cast<ID3DXMesh*>(static_cast<mdl::AccessoryRecord*>(
            static_cast<MMDAppState*>(view.Root())->objectSlots[0])->mesh);
    };
    refresh(1, 1);
    Com<ID3DXMesh> cached;
    cached.value = exposedMesh();
    if (cached.value) cached->AddRef();
    Check(cached.value && cached.value != source.value && On12MeshDeviceIdentity(*cached.value) == oldDeviceIdentity &&
        original.SameContent(LegacyMeshImage::Capture(*cached.value)), "scene exposed an independent mesh on the actual On12 device");
    Com<IDirect3DVertexBuffer9> vertices;
    Com<IDirect3DIndexBuffer9> indices;
    Check(SUCCEEDED(cached->GetVertexBuffer(&vertices.value)) && vertices.value &&
        SUCCEEDED(cached->GetIndexBuffer(&indices.value)) && indices.value, "retain native scene mesh buffers on On12");
    refresh(1, 2);
    Check(exposedMesh() == cached.value, "unchanged On12 scene refresh replaced the private mesh identity");

    parameters.BackBufferWidth = 96;
    parameters.BackBufferHeight = 72;
    const bool releaseSource = !ex && sourceOptions == 0;
    if (releaseSource) {
        // Classic Reset requires the host's default-pool source to be released.
        // The retained private mesh and both native buffers are kept live.
        accessory->mesh = nullptr;
        refresh(1, 3);
        source.value->Release(); source.value = nullptr;
    }
    if (ex) {
        Com<IDirect3DDevice9Ex> extended;
        Check(SUCCEEDED(device->QueryInterface(IID_PPV_ARGS(&extended.value))) && extended.value,
            "get explicit On12Ex reset interface");
        Check(SUCCEEDED(extended->ResetEx(&parameters, nullptr)), "reset On12Ex with live scene mesh leases");
    } else
        Check(SUCCEEDED(device->Reset(&parameters)), "reset classic On12 with plugin-owned private buffers");
    if (releaseSource) {
        sourceOn(*device.value, source);
        accessory->mesh = source.value;
        refresh(1, 4);
        auto* reloaded = exposedMesh();
        Check(reloaded && reloaded != cached.value && On12MeshDeviceIdentity(*reloaded) == oldDeviceIdentity &&
            original.SameContent(LegacyMeshImage::Capture(*reloaded)), "reload accessory on classic On12 after reset");
    } else {
        refresh(1, 3);
        Check(exposedMesh() == cached.value, "On12 reset replaced live same-scene mesh identity");
    }
    Com<IDirect3DSwapChain9> refreshedChain;
    D3DPRESENT_PARAMETERS refreshed{};
    Check(SUCCEEDED(device->GetSwapChain(0, &refreshedChain.value)) && refreshedChain.value &&
        SUCCEEDED(refreshedChain->GetPresentParameters(&refreshed)) && refreshed.BackBufferWidth == 96 &&
        refreshed.BackBufferHeight == 72, "On12 reset changed the active back buffer size");
    refreshedChain.value->Release(); refreshedChain.value = nullptr;
    Check(original.SameContent(LegacyMeshImage::Capture(*cached.value)) &&
        On12MeshDeviceIdentity(*cached.value) == oldDeviceIdentity, "private scene mesh survived same-device On12 reset");
    VerifyRetainedOn12Buffer(*vertices.value, original.vertexData);
    VerifyRetainedOn12Buffer(*indices.value, original.indexData);

    Com<IDirect3DDevice9> replacement;
    parameters.BackBufferWidth = 80;
    parameters.BackBufferHeight = 80;
    Check(SUCCEEDED(CreateOn12MeshDevice(factory, ex, parameters, replacement)), "create second real On12 device");
    ConfirmOn12MeshDevice(*replacement.value);
    const auto newDeviceIdentity = On12DeviceIdentity(*replacement.value);
    Com<ID3DXMesh> reloaded;
    sourceOn(*replacement.value, reloaded);
    accessory->mesh = reloaded.value;
    refresh(2, 1);
    auto* newMesh = exposedMesh();
    Check(newMesh && newMesh != cached.value && newDeviceIdentity != oldDeviceIdentity &&
        On12MeshDeviceIdentity(*newMesh) == newDeviceIdentity && original.SameContent(LegacyMeshImage::Capture(*newMesh)),
        "replacement device has independent scene mesh with the original content");
    source.value->Release(); source.value = nullptr;
    device.value->Release(); device.value = nullptr;
    Check(original.SameContent(LegacyMeshImage::Capture(*cached.value)) &&
        On12MeshDeviceIdentity(*cached.value) == oldDeviceIdentity, "old plugin mesh retained its device after scene replacement");
    VerifyRetainedOn12Buffer(*vertices.value, original.vertexData);
    VerifyRetainedOn12Buffer(*indices.value, original.indexData);
    std::cout << "PASS " << (ex ? "D3D9On12Ex" : "D3D9On12") << " scene mesh reset and second device, "
        << (path ? "actual asset" : "fixture") << " faces=" << original.faces << " sourceOptions=" << sourceOptions << '\n';
}

bool On12MeshCases(D3DPRESENT_PARAMETERS parameters, HMODULE module, bool extended, DWORD sourceOptions,
        const std::vector<const wchar_t*>& assets) {
    const auto d3d9 = GetModuleHandleW(L"d3d9.dll");
    Check(d3d9 != nullptr, "get loaded system D3D9 runtime");
    Com<IDirect3D9> factory;
    Com<IDirect3D9Ex> ex;
    const char* mode = extended ? "D3D9On12Ex" : "D3D9On12";
    const char* entryName = extended ? "Direct3DCreate9On12Ex" : "Direct3DCreate9On12";
    const auto entry = GetProcAddress(d3d9, entryName);
    if (!entry) {
        std::cout << "SKIP " << mode << " scene mesh: system d3d9.dll does not export " << entryName << '\n';
        return false;
    }
    D3D9ON12_ARGS options{};
    options.Enable9On12 = TRUE;
    HRESULT created = S_OK;
    if (extended) {
        const auto create = reinterpret_cast<PFN_Direct3DCreate9On12Ex>(entry);
        created = create(D3D_SDK_VERSION, &options, 1, &ex.value);
    } else {
        const auto create = reinterpret_cast<PFN_Direct3DCreate9On12>(entry);
        factory.value = create(D3D_SDK_VERSION, &options, 1);
    }
    auto* d3d = extended ? static_cast<IDirect3D9*>(ex.value) : factory.value;
    if (FAILED(created) || !d3d) {
        std::cout << "SKIP " << mode << " scene mesh: factory unavailable, hr=0x" << std::hex << unsigned(created) << std::dec << '\n';
        return false;
    }
    parameters.BackBufferFormat = D3DFMT_A8R8G8B8;
    std::vector<const wchar_t*> sources{nullptr};
    sources.insert(sources.end(), assets.begin(), assets.end());
    for (const auto* path : sources) {
        Com<IDirect3DDevice9> device;
        const auto result = CreateOn12MeshDevice(*d3d, ex.value, parameters, device);
        if (FAILED(result)) {
            Check(!path, "On12 adapter disappeared during asset cases");
            std::cout << "SKIP " << mode << " scene mesh: device unavailable, hr=0x" << std::hex << unsigned(result) << std::dec << '\n';
            return false;
        }
        ConfirmOn12MeshDevice(*device.value);
        On12SceneProjection(*d3d, ex.value, device, parameters, module, path, sourceOptions);
    }
    return true;
}
}
int wmain(int argc, wchar_t** argv) {
    try {
        bool requireOn12 = false;
        std::vector<const wchar_t*> assets;
        for (int i = 1; i < argc; ++i) {
            if (std::wstring_view(argv[i]) == L"--require-on12") requireOn12 = true;
            else assets.push_back(argv[i]);
        }
        Window window; Check(window.value != nullptr, "mesh window");
        Com<IDirect3D9> d3d; d3d.value = Direct3DCreate9(D3D_SDK_VERSION); Check(d3d.value != nullptr, "D3D9");
        Com<IDirect3D9Ex> d3dEx;
        if (FAILED(Direct3DCreate9Ex(D3D_SDK_VERSION, &d3dEx.value)))
            std::cout << "SKIP private mesh ResetEx: D3D9Ex unavailable\n";
        D3DPRESENT_PARAMETERS parameters{};
        parameters.Windowed = TRUE; parameters.SwapEffect = D3DSWAPEFFECT_DISCARD; parameters.hDeviceWindow = window.value;
        parameters.BackBufferWidth = 64; parameters.BackBufferHeight = 64; parameters.BackBufferFormat = D3DFMT_UNKNOWN;
        Com<IDirect3DDevice9> device;
        Check(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, window.value,
            D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_MULTITHREADED, &parameters, &device.value)), "real D3D9 device");
        wchar_t system[MAX_PATH]; Check(GetSystemDirectoryW(system, MAX_PATH) != 0, "system directory");
        for (const auto version : {43, 32}) {
            const auto path = std::wstring(system) + L"\\d3dx9_" + std::to_wstring(version) + L".dll";
            {
                Module module{LoadLibraryW(path.c_str())}; Check(module.value != nullptr, "D3DX mesh module");
                for (const auto flags : {DWORD(D3DXMESH_MANAGED), DWORD(D3DXMESH_MANAGED | D3DXMESH_32BIT),
                        DWORD(D3DXMESH_SYSTEMMEM), DWORD(D3DXMESH_SYSTEMMEM | D3DXMESH_32BIT),
                        DWORD(D3DXMESH_DYNAMIC), DWORD(D3DXMESH_DYNAMIC | D3DXMESH_32BIT)})
                    for (const bool custom : {false, true}) for (const bool table : {false, true})
                        Case(device.value, module.value, flags, custom, table);
                SharedCloneControl(device.value, module.value);
                RestoreFailures(device.value, module.value);
                RestoreDrawing(device.value, module.value);
                SceneProjection(device.value, module.value);
                PrivateMeshesSurviveReset(*d3d.value, parameters, module.value, nullptr);
                PrivateMeshesSurviveReset(*d3d.value, parameters, module.value, nullptr, nullptr, D3DXMESH_DYNAMIC);
                if (d3dEx.value) PrivateMeshesSurviveReset(*d3d.value, parameters, module.value, nullptr, d3dEx.value, D3DXMESH_DYNAMIC);
                if (d3dEx.value) PrivateMeshesSurviveReset(*d3d.value, parameters, module.value, nullptr, d3dEx.value);
                for (const auto* asset : assets) Asset(device.value, module.value, asset);
                for (const auto* asset : assets) PrivateMeshesSurviveReset(*d3d.value, parameters, module.value, asset);
                const auto standardOn12 = On12MeshCases(parameters, module.value, false, 0, assets);
                const auto managedOn12 = standardOn12 && On12MeshCases(parameters, module.value, false, D3DXMESH_MANAGED, assets);
                const auto extendedOn12 = On12MeshCases(parameters, module.value, true, 0, assets);
                if (requireOn12) Check(standardOn12 && managedOn12 && extendedOn12, "requested real classic and Ex On12 coverage");
            }
            ImplementationLifetime(device.value, path);
        }
        std::cout << "PASS " << checks << " real D3DX mesh checks: 48 layouts/pools/table cases, independent buffers, edits and lifetime\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
