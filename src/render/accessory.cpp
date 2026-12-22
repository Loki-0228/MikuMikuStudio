#include "mikumikustudio/original_import.hpp"
#include "mikumikustudio/legacy_mme.hpp"
#include "mikumikustudio/legacy_mme_bootstrap.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include <mms/dx9_material.h>
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/accessory_import.hpp"
#include "mikumikustudio/ui_message.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/import_texture_cache.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mikumikustudio/mesh_import.hpp"
#include "../io/mesh_diagnostic_text.hpp"
#include "../plugins/native_object_commands.hpp"
#endif
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/deformed_mesh_capture.hpp"
// ===========================================================================
// Accessory object, loader and render helpers
//   0x00460B30  application slot/UI loader
//   0x004C4A10  fixed-function renderer
//   0x004C52D0  shadow-map renderer
//   0x004C55C0  effect renderer
//   0x004C5F40  .x/.vac object loader
// ===========================================================================
#include "mikumikustudio/perf_timing.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <d3d9.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <cmath>
#include <cerrno>
#include <cctype>
#include <filesystem>
#include <limits>
#include <memory>
#include <new>
#include <string>
#include <utility>

#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/d3d_object_guard.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/d3dx_effect.hpp"
#include "mikumikustudio/d3dx_mesh.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/display_preview.hpp"
#include "mikumikustudio/panel_controls.hpp"

#include "mikumikustudio/texture_lookup.hpp"
#include "mikumikustudio/draw_order.hpp"
#include "mikumikustudio/shadow_filter.hpp"

#include "mikumikustudio/d3d9_resource_pool.hpp"

namespace mikumikustudio {
void RefreshRequest(int area);
void PostLanguageSweep2(MMDApp* app);  // VA 0x0040D070, was declared here as
                                       // Sub40D070 (real body: ui_view_refresh.cpp)

namespace {

using Matrix = d3dx::D3DXMATRIXF;

// D3DXLoadMeshFromX* returns an array of this COM-facing record through its
// ID3DXBuffer.  Its trailing filename is a native pointer: 72 bytes in the
// x86 reference process, but 80 bytes on x64 after alignment.  Keeping it as
// a real type avoids silently applying the x86 stride to x64 material data.
struct D3dxMaterialRecord {
    D3DMATERIAL9 material;
    char* textureFileName;
};

static_assert(offsetof(D3dxMaterialRecord, textureFileName) ==
                  (sizeof(void*) == 8 ? 72 : sizeof(D3DMATERIAL9)),
              "D3DX material filename placement");

void CopyAccessoryMaterial(D3DMATERIAL9& destination, const D3DMATERIAL9& source) {
    destination = source;
    destination.Ambient = destination.Diffuse;
    destination.Diffuse.r *= 0.1f;
    destination.Diffuse.g *= 0.1f;
    destination.Diffuse.b *= 0.1f;
    destination.Specular.r *= 0.1f;
    destination.Specular.g *= 0.1f;
    destination.Specular.b *= 0.1f;
}

void FxTechnique(void* effect, const char* name) {
    d3dx::FxSetTechnique(effect, name);
}

void FxInt(void* effect, const char* name, int value) {
    d3dx::FxSetInt(effect, name, value);
}

void FxFloat4(void* effect, const char* name, const float value[4]) {
    d3dx::FxSetFloatArray(effect, name, value, 4);
}

void FxMatrix(void* effect, const char* name, const Matrix* value) {
    d3dx::FxSetMatrix(effect, name, value);
}

void FxMatrixTranspose(void* effect, const char* name, const Matrix* value) {
    d3dx::FxSetMatrixTranspose(effect, name, value);
}

void FxBegin(void* effect) {
    UINT passes = 0;
    d3dx::FxBegin(effect, &passes);
}

void FxBeginPass(void* effect) {
    d3dx::FxBeginPass(effect, 0);
}

using d3dx::FxEndPass;
using d3dx::FxEnd;

void Identity(Matrix* value) {
    std::memset(value, 0, sizeof(*value));
    value->m[0][0] = value->m[1][1] = value->m[2][2] =
        value->m[3][3] = 1.0f;
}

void ReleaseCom(void* object) {
    if (object == nullptr)
        return;
    reinterpret_cast<IUnknown*>(object)->Release();  // vtable slot 2
}

struct OwnedCom {
    void* value = nullptr;
    ~OwnedCom() { Reset(); }
    void Reset() { ReleaseCom(std::exchange(value, nullptr)); }
};

// Porting-era trace under MIKUMIKUSTUDIO_PMM_TRACE_DIR (CMake option
// MIKUMIKUSTUDIO_DIAG, default OFF); the OFF stub keeps the call sites
// valid and inlines away to nothing.
#ifdef MIKUMIKUSTUDIO_DIAG
void TraceAccessoryLoadStage(const char* stage, const void* value) {
    const char* directory = std::getenv("MIKUMIKUSTUDIO_PMM_TRACE_DIR");
    if (directory == nullptr || directory[0] == '\0')
        return;
    char path[MAX_PATH];
    sprintf_s(path, "%s\\pmm_model_load.log", directory);
    FILE* stream = nullptr;
    if (fopen_s(&stream, path, "ab") != 0 || stream == nullptr)
        return;
    fprintf(stream, "stage=accessory-load-%s value=%p\r\n", stage, value);
    fclose(stream);
}
#else
inline void TraceAccessoryLoadStage(const char*, const void*) {}
#endif

IDirect3DTexture9* CachedTexture(D3DRenderer* sub, const wchar_t* path) {
    if (auto* texture = native_mesh::Texture(path)) return static_cast<IDirect3DTexture9*>(texture);
    const auto* entry = FindTextureResource(sub, path);
    return entry ? reinterpret_cast<IDirect3DTexture9*>(entry->comObject) : nullptr;
}

using MeshDrawSubset = HRESULT(__stdcall*)(void*, DWORD);

// Field diagnostic (active only while MIKUMIKUSTUDIO_TRACE_FILE names a path):
// snapshots the first qwords of each accessory mesh's object header on first
// draw and reports the first frame on which they change.  The reported crash
// sits inside ID3DXMesh::DrawSubset, which binds the mesh's own device and
// buffers; a header that mutates between frames is heap corruption, one that is
// already wrong on the first draw is a creation-side defect.
void TraceMeshHeader(void* mesh) noexcept {
    static const char* path = nullptr;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        path = std::getenv("MIKUMIKUSTUDIO_TRACE_FILE");
    }
    if (path == nullptr || path[0] == '\0')
        return;
    constexpr int kWords = 8;
    struct Entry {
        const void* mesh;
        void* words[kWords];
    };
    static Entry entries[64];
    static int count = 0;
    const auto* words = reinterpret_cast<void* const*>(mesh);
    for (int i = 0; i < count; ++i) {
        if (entries[i].mesh != mesh)
            continue;
        if (std::memcmp(entries[i].words, words, sizeof(entries[i].words)) == 0)
            return;
        std::memcpy(entries[i].words, words, sizeof(entries[i].words));
        runtime_log::Trace("MESHHEADER %p CHANGED %p %p %p %p %p %p %p %p", mesh,
                           words[0], words[1], words[2], words[3], words[4],
                           words[5], words[6], words[7]);
        return;
    }
    if (count >= 64)
        return;
    entries[count].mesh = mesh;
    std::memcpy(entries[count].words, words, sizeof(entries[count].words));
    ++count;
    runtime_log::Trace("MESHHEADER %p first %p %p %p %p %p %p %p %p", mesh,
                       words[0], words[1], words[2], words[3], words[4],
                       words[5], words[6], words[7]);
}

HRESULT DrawSubset(MMDApp* app, void* accessory, DWORD index, const D3DMATRIX* zplotObjectWorld = nullptr) {
    // Bisect switch for the crash investigation: with
    // MIKUMIKUSTUDIO_SKIP_ACCESSORY_DRAW set, the accessory mesh draw is not
    // issued at all.  If the field crash disappears, the corruption lives in
    // this draw path; if it stays, the accessory draw is only the victim.
    // Unset (the shipped case) costs one cached env probe.
    static const bool skip = [] {
        const char* value = std::getenv("MIKUMIKUSTUDIO_SKIP_ACCESSORY_DRAW");
        return value != nullptr && value[0] != '\0' && value[0] != '0';
    }();
    if (skip)
        return S_OK;
    void* mesh = native_mesh::AccessoryMesh(accessory);
    // The mesh is an ID3DXMesh; DrawSubset forwards to the device with the
    // mesh's own vertex/index buffers, so a sentinel left in the field faults
    // inside d3d9.dll rather than here (see d3d_object_guard.hpp).
    if (mesh != nullptr && !PlausibleD3dObject(mesh)) {
        runtime_log::Write("RESOURCE invalid accessory_mesh=%p accessory=%p",
                           mesh, accessory);
        runtime_log::Trace("RESOURCE invalid accessory_mesh=%p accessory=%p "
                           "materials=%u", mesh, accessory,
                           static_cast<unsigned>(
                               mdl::Accessory(accessory)->materialCount));
        if (mdl::Accessory(accessory)->sourcePath[0] != L'\0') {
            runtime_log::WritePath("RESOURCE accessory path",
                                   mdl::Accessory(accessory)->sourcePath);
            char utf8[1024]{};
            if (WideCharToMultiByte(CP_UTF8, 0,
                                    mdl::Accessory(accessory)->sourcePath, -1,
                                    utf8, sizeof(utf8), nullptr, nullptr))
                runtime_log::Trace("RESOURCE accessory path=%s", utf8);
        }
        return E_FAIL;
    }
    if (mesh != nullptr) {
        TraceMeshHeader(mesh);
        struct Draw { void* mesh; DWORD index; } draw{mesh, index};
        const auto submit = [](void* p) -> HRESULT {
            const auto& draw = *static_cast<Draw*>(p);
            return reinterpret_cast<MeshDrawSubset>((*reinterpret_cast<void***>(draw.mesh))[3])(draw.mesh, draw.index);
        };
        const MmsDx9GeometryV1 geometry{static_cast<IUnknown*>(mesh), index};
        HRESULT result;
        if (app->Renderer() && plugins::RecordDx9Material(app, app->Renderer()->device, submit, &draw, geometry, result,
                nullptr, zplotObjectWorld))
            return result;
        return submit(&draw);
    }
    return D3DERR_INVALIDCALL;
}

void AccessoryPlacement(MMDApp* app, void* accessory, Matrix* world) {
    auto& api = d3dx::Get();
    Matrix part;
    const float scale = mdl::Accessory(accessory)->scale * 10.0f;
    api.scaling(world, scale, scale, scale);
    api.rotZ(&part, mdl::Accessory(accessory)->rotation[2]);
    api.multiply(world, world, &part);
    api.rotX(&part, mdl::Accessory(accessory)->rotation[0]);
    api.multiply(world, world, &part);
    api.rotY(&part, mdl::Accessory(accessory)->rotation[1]);
    api.multiply(world, world, &part);
    api.translation(&part, mdl::Accessory(accessory)->position[0],
                    mdl::Accessory(accessory)->position[1], mdl::Accessory(accessory)->position[2]);
    api.multiply(world, world, &part);

    const int modelSlot = mdl::Accessory(accessory)->parentModel;
    // x64 0x7FF7CB4C19F3 只判 parentModel == -1（cmp dword[r10+240h],-1），
    // 无上界检查；这里的上界取槽容量防止越界索引槽数组
    if (modelSlot < 0 || modelSlot >= kModelSlotCount)
        return;
    auto* model = app->ModelSlot(modelSlot);
    if (model == nullptr)
        return;
    const auto* bones = display_preview::Bones(model);
    const int boneCount = mdl::Mdl(model)->boneCount;
    const int boneIndex = std::max(mdl::Accessory(accessory)->parentBone, 0);
    // Deliberate hardening: the original placement function tests the parent slot
    // only for -1 (cmp dword ptr [r10+240h], -1 at 0x1400A19F3), then sign-extends
    // the parent bone index (movsxd r8, [r10+244h] at 0x1400A1B10), scales it by
    // the 0x270-byte bone stride (imul r8, r8, 0x270 at 0x1400A1B1F) and
    // dereferences it (0x1400A1B2D) without comparing it against the model bone
    // count, so an out-of-range index reads outside the bone table. The original
    // has no lower clamp either, so the max(..., 0) below is itself an addition of
    // this port; the upper bound added here treats an out-of-range bone as
    // unparented and leaves the world matrix at the accessory's own transform,
    // exactly as the parentModel == -1 path above does.
    // Defect RB-06.
    if (!bones || boneIndex >= boneCount)
        return;
    const auto* bone = &bones[boneIndex];
    api.translation(&part, bone->position[0], bone->position[1],
                    bone->position[2]);
    api.multiply(world, world, &part);
    api.multiply(world, world, reinterpret_cast<const Matrix*>(bone->matInit));
}

// Faithful transcription of sub_4C4A10's per-material texture setup
// (0x4C4D86..0x4C4FFC).  The original runs NO preamble here - the device
// cascade is restored by the post-draw reset in RenderAccessoryFixedOne.
// Sphere/sub textures sample via CAMERASPACENORMAL (0x10000) through the
// scale-only matrix diag(0.5, -0.5, 0) built once in the prologue; the
// old reconstruction used CAMERASPACEREFLECTIONVECTOR and no transform.
void ConfigureFixedTexture(void* accessory, D3DRenderer* sub,
                           IDirect3DDevice9* device, DWORD material,
                           IDirect3DTexture9* screenTexture) {
    auto* paths = reinterpret_cast<unsigned char*>(mdl::Accessory(accessory)->texturePaths);
    auto* types = mdl::Accessory(accessory)->textureTypes;
    const unsigned char type = types != nullptr ? types[material] : 0;
    const wchar_t* first = paths != nullptr
        ? reinterpret_cast<const wchar_t*>(paths + 2048 * material) : L"";
    const wchar_t* second = paths != nullptr
        ? reinterpret_cast<const wchar_t*>(paths + 2048 * material + 1024)
        : L"";

    D3DMATRIX sphereTexel{};
    sphereTexel._11 = 0.5f;
    sphereTexel._22 = -0.5f;
    sphereTexel._33 = 0.0f;
    sphereTexel._44 = 1.0f;

    switch (type) {
    case 1:  // 0x4C4D94: sphere modulate
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
        device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS,
                                     D3DTTFF_COUNT2);
        device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0x10000);
        device->SetTransform(D3DTS_TEXTURE0, &sphereTexel);
        device->SetTexture(0, CachedTexture(sub, first));
        break;
    case 2:  // 0x4C4E2A: sphere add
        device->SetTransform(D3DTS_TEXTURE0, &sphereTexel);
        device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_ADD);
        device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS,
                                     D3DTTFF_COUNT2);
        device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0x10000);
        device->SetTexture(0, CachedTexture(sub, first));
        break;
    case 3:  // 0x4C4EBC: screen texture
        device->SetTexture(0, screenTexture);
        break;
    case 4:  // 0x4C4EE0: sub texture, stage-1 modulate
    case 5:  // 0x4C4F25: sub texture, stage-1 add
        device->SetTexture(0, CachedTexture(sub, first));
        device->SetTransform(D3DTS_TEXTURE1, &sphereTexel);
        device->SetTextureStageState(1, D3DTSS_COLOROP,
            type == 5 ? D3DTOP_ADD : D3DTOP_MODULATE);
        device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS,
                                     D3DTTFF_COUNT2);
        device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0x10000);
        device->SetTexture(1, CachedTexture(sub, second));
        break;
    default:  // 0x4C4FE6: plain texture
        device->SetTexture(0, CachedTexture(sub, first));
        break;
    }
}

// 0x4C505F..0x4C50D9: after every DrawSubset the original restores the
// fixed cascade (stage 0 back to MODULATE/passthrough, stage 1 disabled)
// so the next material - and later passes - start from a known state.
void ResetAccessoryTextureStages(IDirect3DDevice9* device) {
    device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    device->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
    device->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
    device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    device->SetTextureStageState(1, D3DTSS_TEXTURETRANSFORMFLAGS, 0);
    device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0);
}

IDirect3DTexture9* AccessoryScreenTexture(MMDApp* app) {
    return app->CaptureMode() == ScreenCaptureMode::BackgroundRefresh
        ? app->AviBackgroundTexture()
        : app->CaptureTexture();
}

auto BuildAccessoryDrawOrder(MMDApp* app) {
    return BuildDrawOrder<255>(
        [&](int slot) { return native_mesh::RenderAccessory(app->AccessorySlot(slot)); },
        [](const mdl::AccessoryRecord* object) { return object->order; });
}

void SetAccessoryLight(MMDApp* app, IDirect3DDevice9* device,
                       bool accessoryPass) {
    D3DLIGHT9& light = app->SceneLight();
    light.Diffuse.r = accessoryPass ? 10.0f : 0.0f;
    light.Diffuse.g = accessoryPass ? 10.0f : 0.0f;
    light.Diffuse.b = accessoryPass ? 10.0f : 0.0f;
    const float delta = accessoryPass ? -0.300000011920929f
                                      : 0.300000011920929f;
    light.Ambient.r += delta;
    light.Ambient.g += delta;
    light.Ambient.b += delta;
    device->SetLight(0, &light);
}

// Diagnostic-only real-time trace.  Nothing is opened (and no file is ever
// created) unless MIKUMIKUSTUDIO_TRACE_FILE names a path, so a normal run -
// including every release run - still writes nothing to disk.
void AccessoryTrace(const char* format, ...) {
    const char* path = std::getenv("MIKUMIKUSTUDIO_TRACE_FILE");
    if (path == nullptr || path[0] == '\0')
        return;
    FILE* stream = std::fopen(path, "a");
    if (stream == nullptr)
        return;
    va_list args;
    va_start(args, format);
    std::vfprintf(stream, format, args);
    va_end(args);
    std::fputc('\n', stream);
    std::fclose(stream);
}
void RenderAccessoryFixedOne(MMDApp* app, void* accessory,
                             bool projectedGroundShadow) {
    if (accessory == nullptr || mdl::Accessory(accessory)->visible == 0)
        return;
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    if (device == nullptr || !d3dx::Get().Load())
        return;

    Matrix base;
    Matrix world;
    device->GetTransform(D3DTS_WORLD, reinterpret_cast<D3DMATRIX*>(&base));
    AccessoryPlacement(app, accessory, &world);
    d3dx::Get().multiply(&world, &world, &base);
    device->SetTransform(D3DTS_WORLD,
                         reinterpret_cast<const D3DMATRIX*>(&world));
    device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    device->SetRenderState(D3DRS_DESTBLEND,
        !projectedGroundShadow && mdl::Accessory(accessory)->additiveBlend != 0
            ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA);
    device->SetRenderState(static_cast<D3DRENDERSTATETYPE>(143), TRUE);

    const DWORD count = mdl::Accessory(accessory)->materialCount;
    auto* materials = static_cast<D3DMATERIAL9*>(mdl::Accessory(accessory)->materials);
    mdl::Accessory(accessory)->currentMaterial = -1;
    if (projectedGroundShadow) {
        D3DMATERIAL9 shadow{};
        const float gray = app->ProjectedShadowAmbientIntensity();
        shadow.Diffuse.a = 0.699999988079071f;
        shadow.Ambient.r = gray;
        shadow.Ambient.g = gray;
        shadow.Ambient.b = gray;
        shadow.Ambient.a = gray;
        shadow.Specular.a = 1.0f;
        // MME derives a fixed-function shadow's EgColor from Diffuse, while
        // the native pass uses Ambient (its directional diffuse light is 0).
        // Supply the same brightness in both channels for mixed materials.
        shadow.Diffuse.r = gray;
        shadow.Diffuse.g = gray;
        shadow.Diffuse.b = gray;
        device->SetMaterial(&shadow);
        device->SetTexture(0, nullptr);
        for (DWORD i = 0; i < count; ++i) {
            ++mdl::Accessory(accessory)->currentMaterial;
            DrawSubset(app, accessory, i);
            AccessoryTrace("acs order=%d mat=%u after-DrawSubset", mdl::Accessory(accessory)->order, static_cast<unsigned>(i));
            ResetAccessoryTextureStages(device);
            AccessoryTrace("acs order=%d mat=%u after-ResetStages", mdl::Accessory(accessory)->order, static_cast<unsigned>(i));
        }
    } else {
        for (DWORD i = 0; i < count; ++i) {
            ++mdl::Accessory(accessory)->currentMaterial;
            // 0x4C4D86: texture states first, then the material copy
            // (alpha scaled by +1184) immediately before the subset draw.
            AccessoryTrace("acs order=%d mat=%u before-texture mesh=%p screen=%p",
                mdl::Accessory(accessory)->order, static_cast<unsigned>(i),
                mdl::Accessory(accessory)->mesh,
                static_cast<void*>(AccessoryScreenTexture(app)));
            ConfigureFixedTexture(accessory, sub, device, i,
                                  AccessoryScreenTexture(app));
            D3DMATERIAL9 material =
                materials[i];
            material.Diffuse.a *= mdl::Accessory(accessory)->opacity;
            device->SetMaterial(&material);
            AccessoryTrace("acs order=%d mat=%u before-DrawSubset mesh=%p vtbl=%p",
                mdl::Accessory(accessory)->order, static_cast<unsigned>(i),
                mdl::Accessory(accessory)->mesh,
                mdl::Accessory(accessory)->mesh != nullptr
                    ? *reinterpret_cast<void**>(mdl::Accessory(accessory)->mesh)
                      : nullptr);
            deformed_mesh_capture::MaterialScope exportMaterial(accessory,i,true);
            DrawSubset(app, accessory, i);
            AccessoryTrace("acs order=%d mat=%u after-DrawSubset", mdl::Accessory(accessory)->order, static_cast<unsigned>(i));
            ResetAccessoryTextureStages(device);
            AccessoryTrace("acs order=%d mat=%u after-ResetStages", mdl::Accessory(accessory)->order, static_cast<unsigned>(i));
        }
    }
    mdl::Accessory(accessory)->currentMaterial = -1;
    // 0x4C50FD..0x4C5141: color write off, world restore - and no texture
    // unbinding (the original leaves the last bindings in place).
    device->SetRenderState(static_cast<D3DRENDERSTATETYPE>(143), FALSE);
    device->SetTransform(D3DTS_WORLD,
                         reinterpret_cast<const D3DMATRIX*>(&base));
}

void SelectEffectTechnique(void* accessory, D3DRenderer* sub,
                           IDirect3DDevice9* device, void* effect,
                           DWORD material, IDirect3DTexture9* screenTexture) {
    auto* paths = reinterpret_cast<unsigned char*>(mdl::Accessory(accessory)->texturePaths);
    auto* types = mdl::Accessory(accessory)->textureTypes;
    const unsigned char type = types != nullptr ? types[material] : 0;
    const wchar_t* first = paths != nullptr
        ? reinterpret_cast<const wchar_t*>(paths + 2048 * material) : L"";
    const wchar_t* second = paths != nullptr
        ? reinterpret_cast<const wchar_t*>(paths + 2048 * material + 1024)
        : L"";
    device->SetTexture(1, nullptr);
    device->SetTexture(2, nullptr);
    if (type == 3) {
        // Screen/reflection materials (the Ray-style stage uses these) sample
        // the accessory screen capture.  That slot is created lazily by
        // CaptureAccessoryScreenTexture and released on device reset, so a
        // stale or bogus value used to travel straight into SetTexture - the
        // observed crash is a read at 0xFFFFFFFFFFFFFFFF inside d3d9.dll.
        // Only hand the device a plausible user-mode pointer; anything else is
        // logged and replaced with "no texture", which the effect tolerates.
        IDirect3DTexture9* screen = screenTexture;
        const std::uintptr_t address =
            reinterpret_cast<std::uintptr_t>(screen);
        if (address != 0 && (address < 0x10000 || address == ~std::uintptr_t(0))) {
            runtime_log::Write(
                "FX screen texture invalid pointer=%p material=%u",
                static_cast<const void*>(screen),
                static_cast<unsigned>(material));
            screen = nullptr;
        }
        device->SetTexture(1, screen);
        FxTechnique(effect, "DiffuseBSTextureTec");
        return;
    }
    IDirect3DTexture9* firstTexture = CachedTexture(sub, first);
    if (firstTexture == nullptr) {
        FxTechnique(effect, "DiffuseBufferShadowTec");
        return;
    }
    device->SetTexture(1, firstTexture);
    if (type == 1 || type == 2) {
        FxTechnique(effect, "DiffuseBSSphiaTec");
        FxInt(effect, "spadd", type == 2);
        return;
    }
    if (type == 4 || type == 5) {
        IDirect3DTexture9* secondTexture = CachedTexture(sub, second);
        if (secondTexture != nullptr) {
            device->SetTexture(2, secondTexture);
            FxTechnique(effect, "DiffuseBSSphiaTexTec");
            FxInt(effect, "spadd", type == 5);
            return;
        }
    }
    FxTechnique(effect, "DiffuseBSTextureTec");
}

bool ExtractXTexture(const wchar_t* xFile, int material, char out[256]) {
    FILE* stream = nullptr;
    out[0] = '\0';
    if (_wfopen_s(&stream, xFile, L"r") != 0 || stream == nullptr)
        return false;
    char line[256];
    int seen = 0;
    while (fgets(line, sizeof(line), stream) != nullptr) {
        char* word = strstr(line, "Material");
        if (word != nullptr && word != line &&
            (word[-1] == ' ' || word[-1] == '\t')) {
            bool onlySpace = true;
            for (char* p = line; p < word - 1; ++p)
                onlySpace = onlySpace && (*p == ' ' || *p == '\t');
            if (onlySpace && seen++ > material)
                break;
        }
        if (seen <= material)
            continue;
        char* texture = strstr(line, "TextureFilename");
        if (texture == nullptr)
            continue;
        char* quote = strchr(texture, '"');
        if (quote == nullptr && fgets(line, sizeof(line), stream) != nullptr)
            quote = strchr(line, '"');
        if (quote != nullptr) {
            char* end = strrchr(quote + 1, '"');
            if (end != nullptr) {
                *end = '\0';
                strcpy_s(out, 256, quote + 1);
            }
        }
        break;
    }
    fclose(stream);
    return out[0] != '\0';
}

void WideToAnsi(const wchar_t* source, char* destination, int count) {
    text_encoding::EncodeDisplay(destination, count, source);
}

bool LoadOneTexture(D3DRenderer* sub, void* accessory, const wchar_t* meshPath,
                    DWORD material, const char* name, int pathOffset) {
    wchar_t converted[256] = {};
    wchar_t* directory = mdl::Accessory(accessory)->directory;
    auto* wrapperBytes = reinterpret_cast<unsigned char*>(sub);
    ConvertMaterialName(wrapperBytes, name, converted,
                        0x100, directory);
    auto* paths = reinterpret_cast<unsigned char*>(mdl::Accessory(accessory)->texturePaths);
    wchar_t* destination = reinterpret_cast<wchar_t*>(
        paths + 2048 * material + pathOffset);
    swprintf_s(destination, 0x200, L"%s%s", directory, converted);
    if (LoadTextureShared(wrapperBytes, destination))
        return true;
    char fallback[256] = {};
    if (!ExtractXTexture(meshPath, static_cast<int>(material), fallback))
        return false;
    ConvertMaterialName(wrapperBytes, fallback, converted,
                        0x100, directory);
    swprintf_s(destination, 0x200, L"%s%s", directory, converted);
    return LoadTextureShared(wrapperBytes, destination) != 0;
}

#if !MMD_ORIGINAL_PROFILE
accessory_import::Result PopulateObj(mdl::AccessoryRecord& record, const wchar_t* path,
                                    IDirect3DDevice9* device, import_texture_cache::Preparation& textures) {
    using accessory_import::Result;
    std::vector<mesh_import::ObjMaterial> materials;
    const auto hr = mesh_import::LoadObj(path, device, &record.mesh, materials);
    if (hr == E_OUTOFMEMORY || hr == D3DERR_OUTOFVIDEOMEMORY) return Result::Memory;
    if (hr == D3DERR_DEVICELOST || hr == D3DERR_DEVICENOTRESET) return Result::NotReady;
    if (FAILED(hr)) return Result::InvalidMesh;
    const auto count = materials.size();
    record.materialCount = static_cast<DWORD>(count);
    record.materials = std::calloc(count, sizeof(D3DMATERIAL9));
    record.texturePaths = static_cast<char (*)[2048]>(std::calloc(count, 2048));
    record.textureTypes = static_cast<std::uint8_t*>(std::calloc(count, 1));
    if (!record.materials || !record.texturePaths || !record.textureTypes) return Result::Memory;
    for (size_t i = 0; i < count; ++i) {
        CopyAccessoryMaterial(static_cast<D3DMATERIAL9*>(record.materials)[i], materials[i].material);
        const auto& path = materials[i].diffuseTexture;
        if (path.empty() || path.native().size() >= 512) continue;
        auto* destination = reinterpret_cast<wchar_t*>(record.texturePaths[i]);
        wcscpy_s(destination, 512, path.c_str());
        textures.Load(destination);
        if (textures.Status() != MMS_OK) return Result::TextureFailure;
    }
    return Result::Ready;
}
#endif

// ---- "Cannot find xfile!!" (x64 sub_7FF7CB4FC560 not-found paths) -------
// 0x7FF7CB551448: JP caption "アクセサリ読込"; 0x7FF7CB552858: JP text
// "xファイルが見つかりません" (SJIS, byte-exact).
constexpr char kCaptionLoadAccessoryJp[] =
    "\x83\x41\x83\x4E\x83\x5A\x83\x54\x83\x8A\x93\xC7\x8D\x9E";
constexpr char kMsgCannotFindXfileJp[] =
    "x\x83\x74\x83\x40\x83\x43\x83\x8B\x82\xAA\x8C\xA9\x82\xC2\x82\xA9"
    "\x82\xE8\x82\xDC\x82\xB9\x82\xF1";
// 0x7FF7CB551458: JP twin of the caller's "This is not x_file." text
// ("正しいｘファイルではありません").
constexpr char kMsgNotXFileJp[] =
    "\x90\xB3\x82\xB5\x82\xA2\x82\x98\x83\x74\x83\x40\x83\x43\x83\x8B"
    "\x82\xC5\x82\xCD\x82\xA0\x82\xE8\x82\xDC\x82\xB9\x82\xF1";

// The original object loader pops this box (uType 0) on every not-found
// path - empty resolved path, missing directory separator, and a failed
// open of the resolved file - before returning 0 to the caller (which then
// adds its own "This is not x_file." box, mirroring the double prompt of
// the original).
void ShowCannotFindXfile(MMDApp* app) {
    const bool english = app->state.englishUI != 0;
    LegacyUiMessageBoxA(static_cast<HWND>(app->Hwnd()),
                english
                    ? "Cannot find xfile!!\n\nIf Japanese font is "
                      "included in the filename,please rewrite it in "
                      "English font."
                    : kMsgCannotFindXfileJp,
                english ? "load accessory" : kCaptionLoadAccessoryJp,
                MB_OK);
}

}  // namespace

// Declared before LoadAccessoryObject, defined below it (with the VA note).
bool NormalizeAccessoryMeshFvf(void*& mesh, IDirect3DDevice9* device);

#if !MMD_ORIGINAL_PROFILE
HRESULT mesh_import::LoadAccessoryAnchor(std::uint32_t materialCount, IDirect3DDevice9* device,
                                         void** materials, void** mesh) {
    if (!materialCount || materialCount > 65536 || !device || !mesh) return E_INVALIDARG;
    auto& dx = d3dx::Get();
    if (!dx.Load() || !dx.loadMeshFromXInMemory) return E_FAIL;
    try {
        constexpr char material[] = "Material {0.8;0.8;0.8;1.0;;0.0;0.0;0.0;0.0;;0.0;0.0;0.0;;}";
        const auto count = std::to_string(materialCount);
        std::string source = "xof 0303txt 0032\nMesh {3;0.0;0.0;0.0;,0.0;0.0;0.0;,0.0;0.0;0.0;;";
        source.reserve(source.size() + 128 + materialCount * (sizeof(material) + 18));
        source += count + ";";
        for (std::uint32_t i = 0; i < materialCount; ++i)
            source += i + 1 == materialCount ? "3;0,1,2;;" : "3;0,1,2;,";
        source += "MeshMaterialList {" + count + ";" + count + ";";
        for (std::uint32_t i = 0; i < materialCount; ++i) {
            source += std::to_string(i);
            source += i + 1 == materialCount ? ";;" : ",";
        }
        for (std::uint32_t i = 0; i < materialCount; ++i) source += material;
        source += "}}";
        DWORD loadedCount = 0;
        // D3DX can duplicate the three vertices at each subset boundary.
        const DWORD options = materialCount > 65535 / 3 ? 0x221 : 0x220;
        const auto hr = dx.loadMeshFromXInMemory(source.data(), static_cast<DWORD>(source.size()),
            SceneMeshOptions(device, options), device, nullptr, materials, nullptr, &loadedCount, mesh);
        if (SUCCEEDED(hr) && loadedCount != materialCount) {
            ReleaseCom(std::exchange(*mesh, nullptr));
            if (materials) ReleaseCom(std::exchange(*materials, nullptr));
            return E_FAIL;
        }
        return hr;
    } catch (const std::bad_alloc&) {
        return E_OUTOFMEMORY;
    }
}

static HRESULT SetAnimatedMaterials(mdl::AccessoryRecord& record, IDirect3DDevice9* device,
                                    std::uint32_t count) {
    if (!count || count > 65536) return E_INVALIDARG;
    using Allocation = std::unique_ptr<void, decltype(&std::free)>;
    Allocation materials(std::calloc(count, sizeof(D3DMATERIAL9)), &std::free);
    Allocation paths(std::calloc(count, sizeof(*record.texturePaths)), &std::free);
    Allocation types(std::calloc(count, sizeof(*record.textureTypes)), &std::free);
    if (!materials || !paths || !types) return E_OUTOFMEMORY;
    OwnedCom previous{std::exchange(record.mesh, nullptr)};
    OwnedCom buffer;
    // MME obtains the accessory identity from the address of this output field.
    const auto hr = mesh_import::LoadAccessoryAnchor(count, device, &buffer.value, &record.mesh);
    if (FAILED(hr) || !buffer.value || !NormalizeAccessoryMeshFvf(record.mesh, device)) {
        ReleaseCom(record.mesh);
        record.mesh = std::exchange(previous.value, nullptr);
        return FAILED(hr) ? hr : E_FAIL;
    }
    using Data = void*(WINAPI*)(void*);
    const auto data = reinterpret_cast<Data>((*reinterpret_cast<void***>(buffer.value))[3]);
    const auto* source = static_cast<D3dxMaterialRecord*>(data(buffer.value));
    for (std::uint32_t i = 0; i < count; ++i)
        CopyAccessoryMaterial(static_cast<D3DMATERIAL9*>(materials.get())[i], source[i].material);
    std::free(record.materials);
    std::free(record.texturePaths);
    std::free(record.textureTypes);
    record.materials = materials.release();
    record.texturePaths = static_cast<decltype(record.texturePaths)>(paths.release());
    record.textureTypes = static_cast<decltype(record.textureTypes)>(types.release());
    record.materialCount = count;
    plugins::InvalidateSceneBind(&record, MMS_CHANNEL_MESH | MMS_CHANNEL_BINDING |
        MMS_CHANNEL_MATERIALS | MMS_CHANNEL_TEXTURES);
    return S_OK;
}

bool accessory_import::RestoreAnimatedMaterials(MMDApp& app, mdl::AccessoryRecord& record, std::uint32_t count) {
    if (record.materialCount == count && record.mesh) return true;
    return app.Renderer() && SUCCEEDED(SetAnimatedMaterials(record, app.Renderer()->device, count));
}
#endif

// VA 0x004C4700 - moved out of the anonymous namespace so the PMM loaders
// (0x459221 / 0x4541D9) and the shutdown chain (0x462F9C / 0x46324D) bind to
// this one definition instead of the old no-op stub (was Sub4C4700).
void DisposeAccessory(void* accessory) {
    plugins::ForgetSceneObject(accessory);
    native_mesh::Forget(accessory);
    if (accessory == nullptr)
        return;
    mdl::AccessoryRecord& record = *mdl::Accessory(accessory);
    ReleaseCom(record.mesh);
    record.mesh = nullptr;
    // 0x4C4717..0x4C4755: original free order is +4, then +12, then +8
    // (the loop order here used to be +4, +8, +12) and uses free(), not
    // operator delete.
    free(record.materials);
    record.materials = nullptr;
    free(record.textureTypes);
    record.textureTypes = nullptr;
    free(record.texturePaths);
    record.texturePaths = nullptr;
}

namespace accessory_import {
static bool LoadObjectWithMaterialCount(MMDApp* app, void* accessory, const wchar_t* path,
                                        MissingFileNotice notice, std::uint32_t animatedMaterialCount) {
    auto* sub = app->Renderer();
    if (!original_import::Reference(path, app->Hwnd(), app->EnglishUI())) return false;
    TraceAccessoryLoadStage("entry", accessory);
    PathResolutionWorkspace& paths = app->PathWorkspace();
    // The picker and PMM reader supply concrete paths. Looking up their
    // UserFile suffix again can replace the chosen file with a namesake.
    std::filesystem::path literal(path);
    const wchar_t* resolved = literal.is_absolute()
        ? literal.make_preferred().c_str() : ResolveUserFilePath(paths, path);
    if (!original_import::Reference(resolved, app->Hwnd(), app->EnglishUI())) return false;
    const wchar_t* importedName = wcsrchr(resolved, L'\\');
    if (!original_import::Reference(importedName ? importedName + 1 : resolved,
            app->Hwnd(), app->EnglishUI(), 99)) return false;
    if (resolved[0] == L'\0') {
        if (notice == MissingFileNotice::Show) ShowCannotFindXfile(app);
        return false;
    }

    wchar_t source[256];
    wcscpy_s(source, resolved);
    wchar_t* tail = wcsrchr(source, L'\\');
    if (tail == nullptr) {
        if (notice == MissingFileNotice::Show) ShowCannotFindXfile(app);
        return false;
    }
    mdl::AccessoryRecord& record = *mdl::Accessory(accessory);
    WideToAnsi(tail + 1, record.name, sizeof record.name);
    tail[1] = L'\0';
    wcscpy_s(record.directory, source);
    SetCurrentDirectoryW(source);
    wcscpy_s(record.sourcePath, resolved);

    // The original opens the resolved file before the .vac split; a failed
    // open is the third "Cannot find xfile!!" path (x64 sub_7FF7CB4FC71F).
#if !MMD_ORIGINAL_PROFILE
    if (!mesh_import::IsSupported(resolved) && !mesh_import::IsObj(resolved))
#endif
    {
        FILE* probe = nullptr;
        if (_wfopen_s(&probe, resolved, L"r") != 0 || probe == nullptr) {
            if (notice == MissingFileNotice::Show) ShowCannotFindXfile(app);
            return false;
        }
        fclose(probe);
    }

    wchar_t meshPath[256];
    wcscpy_s(meshPath, resolved);
    const auto extension = std::filesystem::path(resolved).extension();
    if (_wcsicmp(extension.c_str(), L".vac") == 0) {
        FILE* vac = nullptr;
        if (_wfopen_s(&vac, resolved, L"r") != 0 || vac == nullptr)
            return false;
        char line[256] = {};
        fgets(line, sizeof(line), vac);
        fgets(line, sizeof(line), vac);
        if (char* lf = strchr(line, '\n'))
            *lf = '\0';
#if MMD_ORIGINAL_PROFILE
        if (!original_import::Legacy(line, sizeof line, 255)) {
            fclose(vac);
            original_import::Refuse(app->Hwnd(), app->EnglishUI());
            return false;
        }
#endif
        if (!ResolveVacMeshPath(line, record.directory, meshPath, std::size(meshPath), paths)) {
            fclose(vac);
            return false;
        }
        const wchar_t* meshName = wcsrchr(meshPath, L'\\');
        if (!meshName || !original_import::Reference(meshPath, app->Hwnd(), app->EnglishUI()) ||
            !original_import::Reference(meshName + 1, app->Hwnd(), app->EnglishUI(), 99)) {
            fclose(vac);
            return false;
        }
        WideToAnsi(meshName + 1, record.name, static_cast<unsigned>(sizeof record.name));
        wcsncpy_s(record.directory, std::size(record.directory), meshPath, meshName + 1 - meshPath);
        fscanf_s(vac, "%f", &record.scale);
        fscanf_s(vac, "%f,%f,%f", &record.position[0],
                 &record.position[1], &record.position[2]);
        fscanf_s(vac, "%f,%f,%f", &record.rotation[0],
                 &record.rotation[1], &record.rotation[2]);
        fgets(line, sizeof(line), vac);
        fgets(line, sizeof(line), vac);
        std::int32_t shadowDisabled = 0;
        fscanf_s(vac, "%d", &shadowDisabled);
        record.shadowEnabled = shadowDisabled == 0;
        fclose(vac);
    }

#if !MMD_ORIGINAL_PROFILE
    if (mesh_import::IsSupported(resolved))
        return sub && SUCCEEDED(SetAnimatedMaterials(record, sub->device, animatedMaterialCount));
    if (mesh_import::IsObj(meshPath)) {
        if (!sub || !sub->device) return false;
        try {
            import_texture_cache::Preparation textures(*sub);
            if (PopulateObj(record, meshPath, sub->device, textures) != Result::Ready) return false;
            std::shared_ptr<import_texture_cache::Retained> retained;
            std::unique_ptr<import_texture_cache::Publication> publication;
            if (textures.Finish(retained, publication) != MMS_OK || !publication->IsCurrent()) return false;
            publication->Publish();
            return true;
        } catch (const std::exception& error) {
            runtime_log::Write("OBJ accessory import failed: %s", error.what());
            return false;
        }
    }
#endif

    auto& api = d3dx::Get();
    if (!api.Load())
        return false;
    OwnedCom materialBuffer;
    DWORD materialCount = 0;
    // MME associates the truncated object ID with the native address of
    // this output slot. Keep it in the accessory record, not on the stack.
    void*& mesh = record.mesh;
    const auto loaded = api.loadMeshFromXW(meshPath, SceneMeshOptions(sub->device, 544), sub->device, nullptr,
            &materialBuffer.value, nullptr, &materialCount, &mesh);
    if (FAILED(loaded))
        return false;
    TraceAccessoryLoadStage("mesh-loaded", mesh);
    record.materialCount = materialCount;
    record.materials = ::operator new(sizeof(D3DMATERIAL9) * materialCount);
    record.texturePaths = static_cast<char (*)[2048]>(
        ::operator new(2048 * materialCount));
    record.textureTypes = static_cast<std::uint8_t*>(
        ::operator new(materialCount));
    std::memset(record.texturePaths, 0, 2048 * materialCount);
    std::memset(record.textureTypes, 0, materialCount);

    if (materialBuffer.value != nullptr) {
        TraceAccessoryLoadStage("material-buffer", materialBuffer.value);
        using GetPointer = void*(__stdcall*)(void*);
        auto* sourceMaterials = static_cast<D3dxMaterialRecord*>(
            reinterpret_cast<GetPointer>(
                (*reinterpret_cast<void***>(materialBuffer.value))[3])(
                    materialBuffer.value));
        for (DWORD i = 0; i < materialCount; ++i) {
            auto* destination = static_cast<D3DMATERIAL9*>(
                mdl::Accessory(accessory)->materials) + i;
            const D3dxMaterialRecord& source = sourceMaterials[i];
            CopyAccessoryMaterial(*destination, source.material);
            char* texture = source.textureFileName;
            if (texture == nullptr || texture[0] == '\0')
                continue;
#if MMD_ORIGINAL_PROFILE
            std::string encoded;
            if (!original_file_encoding::Name(texture, strlen(texture), nullptr, 2047, encoded)) {
                materialBuffer.Reset();
                original_import::Refuse(app->Hwnd(), app->EnglishUI());
                return false;
            }
#endif
            auto* types = mdl::Accessory(accessory)->textureTypes;
            if (char* star = strchr(texture, '*')) {
                *star = '\0';
                LoadOneTexture(sub, accessory, meshPath, i, texture, 0);
                const char* sphere = star + 1;
                types[i] = strstr(sphere, ".sph") != nullptr ? 4
                    : strstr(sphere, ".spa") != nullptr ? 5 : 0;
                LoadOneTexture(sub, accessory, meshPath, i, sphere, 1024);
            } else {
                types[i] = strstr(texture, "screen.bmp") != nullptr ? 3
                    : strstr(texture, ".sph") != nullptr ? 1
                    : strstr(texture, ".spa") != nullptr ? 2 : 0;
                if (types[i] != 3)
                    LoadOneTexture(sub, accessory, meshPath, i, texture, 0);
            }
        }
        materialBuffer.Reset();
    }

    TraceAccessoryLoadStage("materials-complete", mesh);

    // The FVF normalisation lives in NormalizeAccessoryMeshFvf (see below) so
    // the ID3DXMesh vtable slots it depends on stay under a regression test.
    void*& meshSlot = mdl::Accessory(accessory)->mesh;
    if (!NormalizeAccessoryMeshFvf(meshSlot, sub->device)) {
        // ReleaseCom does not null the caller's variable (this file's convention
        // is that the call site does), and the slot must be cleared here: the
        // caller on failure runs DisposeAccessory, which would release the same
        // mesh a second time, and the PMD/PMM load paths skip DisposeAccessory
        // entirely, leaving a released-but-non-null pointer that later frames
        // hand to DrawSubset.  Defect RB-01.
        ReleaseCom(meshSlot);
        meshSlot = nullptr;
        return false;
    }
    TraceAccessoryLoadStage("complete", meshSlot);
    return true;
}

bool LoadObject(MMDApp* app, void* accessory, const wchar_t* path, MissingFileNotice notice) {
    return LoadObjectWithMaterialCount(app, accessory, path, notice, 1);
}
} // namespace accessory_import

bool LoadAccessoryObject(MMDApp* app, void* accessory, const wchar_t* path) {
    return accessory_import::LoadObject(app, accessory, path, accessory_import::MissingFileNotice::Show);
}

// 0x4C5F40 tail: the loader normalises the accessory mesh to the FVF the
// fixed-function accessory pass expects (274 = XYZ | NORMAL | TEX1) by cloning
// it through the ID3DXMesh options/FVF pair.  Kept as its own entry point so
// the vtable slots it depends on stay covered by a regression test.
//
// GetDeclaration writes an array of vertex elements; it must never be called
// as GetVertexBuffer with a pointer-sized output slot (that corrupts the stack).
bool NormalizeAccessoryMeshFvf(void*& mesh, IDirect3DDevice9* device) {
    if (mesh == nullptr || device == nullptr || !d3dx::Get().Load())
        return false;
    IDirect3DDevice9* owner = nullptr;
    if (FAILED(d3dx::MeshDevice(mesh, &owner)) || owner == nullptr)
        return false;
    const bool sameDevice = owner == device;
    owner->Release();
    if (sameDevice && d3dx::MeshFvf(mesh) == 274)
        return true;
    // Let the clone own its references. Sharing COM buffers is legal, but
    // sharing a vertex buffer while changing its layout is not requested.
    constexpr DWORD kShareVertexBuffer = 0x1000;
    const DWORD options = d3dx::MeshOptions(mesh) & ~kShareVertexBuffer;
    void* clone = nullptr;
    const HRESULT hr = d3dx::CloneMeshFvf(mesh, options, 274, device, &clone);
    if (FAILED(hr) || clone == nullptr)
        return false;
    ReleaseCom(mesh);
    mesh = clone;
    d3dx::Get().computeNormals(mesh, nullptr);
    return true;
}

void SetEditFloat(HWND hwnd, int id, const char* format, float value) {
    char text[256];
    sprintf_s(text, format, value);
    SetDlgItemTextA(hwnd, id, text);
}


void DeleteAccessory(mdl::AccessoryRecord* accessory,  // was Sub40A6F0
                     int releaseObject) {                              // 0x40A6F0
    DisposeAccessory(accessory);
    if ((releaseObject & 1) != 0)
        ::operator delete(accessory);
}

#if !MMD_ORIGINAL_PROFILE
namespace {
using MmePreparationSwitch = BOOL (WINAPI*)(BOOL);

MmePreparationSwitch AccessoryPreparationSwitch(HMODULE bridge) noexcept {
    return bridge ? reinterpret_cast<MmePreparationSwitch>(
        GetProcAddress(bridge, "MMSSetMmeAccessoryPreparation")) : nullptr;
}

bool CanPrepareAccessory(HMODULE bridge, MmePreparationSwitch preparation, bool fileMesh) noexcept {
    if (preparation || (!bridge && !LegacyMmeModule())) return true;
    // The managed original bridge records a file-backed mesh's final output
    // address and enumerates published objects when it next begins a scene.
    return bridge && plugins::LegacyMmeStatus().loaded && fileMesh;
}

class ScopedMmeAccessoryPreparation {
    MmePreparationSwitch toggle_;
    BOOL previous_ = FALSE;
public:
    explicit ScopedMmeAccessoryPreparation(MmePreparationSwitch toggle) noexcept : toggle_(toggle) {
        if (toggle_) previous_ = toggle_(TRUE);
    }
    ~ScopedMmeAccessoryPreparation() { if (toggle_) toggle_(previous_); }
    ScopedMmeAccessoryPreparation(const ScopedMmeAccessoryPreparation&) = delete;
    ScopedMmeAccessoryPreparation& operator=(const ScopedMmeAccessoryPreparation&) = delete;
};

struct AnimatedAccessorySource {
    std::filesystem::path archive;
    mesh_bake_cache::LiveSampler fbx;
    int lastFrame = 0;
    std::uint32_t materialCount = 1;

    ~AnimatedAccessorySource() {
        if (!archive.empty()) DeleteFileW(archive.c_str());
    }

    bool Read(const std::filesystem::path& path, int slot, std::string& error) {
        if (mesh_import::IsFbx(path.c_str()))
            return mesh_import::OpenFbx(path, slot, lastFrame, fbx, error);
        std::error_code ec;
        const auto directory = local_data::CacheFile(L"mesh_import");
        if (!directory.empty()) std::filesystem::create_directories(directory, ec);
        wchar_t temporary[MAX_PATH]{};
        if (directory.empty() || ec || !GetTempFileNameW(directory.c_str(), L"msh", 0, temporary)) {
            error = "Cannot create a temporary mesh import file";
            return false;
        }
        try { archive = temporary; }
        catch (...) { DeleteFileW(temporary); throw; }
        return mesh_import::Convert(path, archive, slot, lastFrame, error, &materialCount);
    }
};
}
#endif

static void LoadAccessoryFileImpl(const wchar_t* path, bool fromEditor) {
    MMDApp* app = g_Block;
    if (app == nullptr || path == nullptr)
        return;
#if !MMD_ORIGINAL_PROFILE
    const bool importMesh = mesh_import::IsSupported(path);
    const bool importObj = mesh_import::IsObj(path);
    const auto bridge = LegacyMmeHackModule();
    const bool canPrepare = CanPrepareAccessory(bridge, AccessoryPreparationSwitch(bridge), !importMesh && !importObj);
    if ((importMesh || importObj) &&
        (app->PlaybackActive() || app->RecordingWindow() || app->SceneMutationInProgress())) return;
    if ((!importMesh || canPrepare) && plugins::TryImportBoundAccessory(app, path)) return;
#else
    (void)fromEditor;
#endif
    int slot = 0;
    while (slot < 255 && app->AccessorySlot(slot) != nullptr)
        ++slot;
    if (slot >= 255) {
        app->state.enterKeyState = 1;
        static const char kJpAccLimit[] =
            "\x92\xc7\x89\xc1\x82\xc5\x82\xab\x82\xe9\x83\x41\x83\x4e"
            "\x83\x5a\x83\x54\x83\x8a\x82\xcc\x8d\xc5\x91\xe5\x90\x94"
            "\x82\xcd%d\x8c\xc2\x82\xdc\x82\xc5\x82\xc5\x82\xb7";
        static const char kJpAccTitle[] =
            "\x83\x41\x83\x4e\x83\x5a\x83\x54\x83\x8a\x93\xc7\x8d\x9e";  // アクセサリ読込
        wchar_t text[128]{};
        swprintf_s(text, UiText3(app,
            L"アクセサリは %d 個までしか追加できません。",
            L"You cannot add accessory over %d",
            L"最多只能添加 %d 个配件。"), 255);
        ShowUiMessageBox(app, static_cast<HWND>(app->Hwnd()), text,
            UiText3(app, L"アクセサリ読込", L"load accessory", L"加载配件"), MB_OK);
        return;
    }

#if !MMD_ORIGINAL_PROFILE
    if (fromEditor && canPrepare) {
        std::string diagnostic;
        const auto result = plugins::ImportAccessoryWithHistory(app, path, &diagnostic);
        if (result == MMS_OK || result == MMS_E_CANCELLED) return;
        if (!diagnostic.empty()) {
            const auto details = mesh_diagnostic::Text(app->EnglishUI(), diagnostic);
            ShowUiMessageBox(app, app->MainWindow(), details.c_str(),
                        UiText3(app, L"メッシュを読み込めません", L"Could not import mesh", L"导入网格失败"),
                        MB_OK | MB_ICONERROR);
            return;
        }
        if (result == MMS_E_NOT_FOUND && !importObj && !importMesh) {
            ShowCannotFindXfile(app);
            return;
        }
        const wchar_t* const titles[] = {L"アクセサリ読込", L"Load accessory", L"载入附件"};
        const wchar_t* const invalid[] = {L"アクセサリファイルを読み込めません。",
            L"Could not read the accessory file.", L"无法读取附件文件。"};
        const wchar_t* const failed[] = {L"アクセサリを現在のシーンに追加できません。",
            L"Could not add the accessory to the current scene.", L"无法将附件加入当前场景。"};
        const auto language = app->EnglishUI() <= 2 ? app->EnglishUI() : 1;
        const auto* text = result == MMS_E_ARGUMENT || result == MMS_E_NOT_FOUND ? invalid[language] : failed[language];
        ShowUiMessageBox(app, app->MainWindow(), text, titles[language], MB_OK | MB_ICONERROR);
        return;
    }
    AnimatedAccessorySource animated;
    std::string meshError;
    std::filesystem::path meshSource;
    const auto reportMeshError = [&] {
        const auto details = mesh_diagnostic::Text(app->EnglishUI(), meshError);
        const wchar_t* title = UiText3(app, L"メッシュを読み込めません", L"Could not import mesh", L"导入网格失败");
        ShowUiMessageBox(app, app->MainWindow(), details.c_str(), title, MB_OK | MB_ICONERROR);
    };
    if (importMesh || importObj) {
        std::error_code ec;
        meshSource = std::filesystem::absolute(path, ec).make_preferred();
        if (ec || meshSource.native().size() >= 256) {
            meshError = "The mesh source path is invalid or too long";
            reportMeshError();
            return;
        }
        path = meshSource.c_str();
        if (importMesh && !animated.Read(meshSource, slot, meshError)) {
            reportMeshError();
            return;
        }
    }
#endif
    void* accessory = ::operator new(sizeof(mdl::AccessoryRecord),
                                     std::nothrow);
    if (accessory == nullptr)
        return;
    std::memset(accessory, 0, sizeof(mdl::AccessoryRecord));
    Sub04B0Init(accessory);
    app->AccessorySlot(slot) = static_cast<mdl::AccessoryRecord*>(accessory);
#if !MMD_ORIGINAL_PROFILE
    const bool loaded = importMesh ? accessory_import::LoadObjectWithMaterialCount(app, accessory, path,
        accessory_import::MissingFileNotice::Show, animated.materialCount) : LoadAccessoryObject(app, accessory, path);
#else
    const bool loaded = LoadAccessoryObject(app, accessory, path);
#endif
    if (!loaded) {
        DisposeAccessory(accessory);
        ::operator delete(accessory);
        app->AccessorySlot(slot) = nullptr;
#if !MMD_ORIGINAL_PROFILE
        if (importObj) {
            const wchar_t* details[] = {L"OBJ メッシュを読み込めません。",
                L"Could not read the OBJ mesh.", L"无法读取 OBJ 网格。"};
            const wchar_t* titles[] = {L"メッシュの読み込み", L"Import mesh", L"导入网格"};
            const auto language = app->EnglishUI() <= 2 ? app->EnglishUI() : 1;
            ShowUiMessageBox(app, app->MainWindow(), details[language], titles[language], MB_OK | MB_ICONERROR);
            return;
        }
#endif
        const bool english = app->state.englishUI != 0;
        LegacyUiMessageBoxA(static_cast<HWND>(app->Hwnd()),
            english
                ? "This is not x_file.\n\nIf Japanese font is included in "
                  "the filename,please rewrite it in English font."
                : kMsgNotXFileJp,
            english ? "load accessory" : kCaptionLoadAccessoryJp, MB_OK);
        return;
    }

#if !MMD_ORIGINAL_PROFILE
    if (importMesh && !(animated.fbx
        ? mesh_bake_cache::InstallLive(*app, slot, animated.lastFrame, std::move(animated.fbx), meshError)
        : mesh_bake_cache::Install(*app, animated.archive, meshError))) {
        DisposeAccessory(accessory);
        ::operator delete(accessory);
        app->AccessorySlot(slot) = nullptr;
        reportMeshError();
        return;
    }
    if (importMesh) app->state.lastRegisteredFrame = std::max(app->state.lastRegisteredFrame, static_cast<std::uint32_t>(animated.lastFrame));
#endif
    HWND hwnd = static_cast<HWND>(app->Hwnd());
    plugins::RefreshSceneBindCounts(*app);
    app->SceneModified() = 1;
    const auto name = text_encoding::Display(mdl::Accessory(accessory)->name);
    LRESULT displayIndex = SendDlgItemMessageW(
        hwnd, panel::kAccessoryCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
    mdl::Accessory(accessory)->order =
        static_cast<std::uint8_t>(displayIndex);
    // Appending an accessory must not move the user-selected boundary between
    // accessories rendered before and after the models, including a zero split.
    SendDlgItemMessageA(hwnd, panel::kAccessoryCombo, CB_SETCURSEL, displayIndex, 0);
    app->SelectedAccessorySlot() = static_cast<std::uint8_t>(slot);
    SendDlgItemMessageW(hwnd, panel::kRegisterScopeCombo, CB_ADDSTRING, 0,
                        reinterpret_cast<LPARAM>(name.c_str()));
    SendDlgItemMessageA(hwnd, panel::kMainComboGround, CB_SETCURSEL, 0, 0);
    SendDlgItemMessageA(hwnd, panel::kAttachBoneCombo, CB_SHOWDROPDOWN, 0, 0);
    CheckDlgButton(hwnd, panel::kAccessoryVisibleCheckbox, BST_CHECKED);
    mdl::Accessory(accessory)->parentModel = -1;
    SetEditFloat(hwnd, 478, "%3.4f", mdl::Accessory(accessory)->position[0]);
    SetEditFloat(hwnd, 479, "%3.4f", mdl::Accessory(accessory)->position[1]);
    SetEditFloat(hwnd, 480, "%3.4f", mdl::Accessory(accessory)->position[2]);
    constexpr float kRadToDeg = 180.0f / 3.141592025756836f;
    SetEditFloat(hwnd, 481, "%3.4f", mdl::Accessory(accessory)->rotation[0] * kRadToDeg);
    SetEditFloat(hwnd, 482, "%3.4f", mdl::Accessory(accessory)->rotation[1] * kRadToDeg);
    SetEditFloat(hwnd, 483, "%3.4f", mdl::Accessory(accessory)->rotation[2] * kRadToDeg);
    SetEditFloat(hwnd, 484, "%3.4f", mdl::Accessory(accessory)->scale);
    SetEditFloat(hwnd, 485, "%3.2f", mdl::Accessory(accessory)->opacity);
    EnableMenuItem(GetMenu(hwnd), 0xF9, MF_ENABLED);
    CheckDlgButton(hwnd, panel::kAccessoryAddBlendCheckbox, BST_UNCHECKED);
    CheckDlgButton(hwnd, panel::kAccessoryShadowCheckbox,
                   mdl::Accessory(accessory)->shadowEnabled ? BST_CHECKED
                                                     : BST_UNCHECKED);

    auto* frame = app->AccessoryKeys(slot);
    if (frame != nullptr) {
        std::memcpy(frame[0].position,
                    reinterpret_cast<unsigned char*>(mdl::Accessory(accessory)->position),
                    sizeof(frame[0].position));
        std::memcpy(frame[0].rotation,
                    reinterpret_cast<unsigned char*>(mdl::Accessory(accessory)->rotation),
                    sizeof(frame[0].rotation));
        frame[0].scale = mdl::Accessory(accessory)->scale;
        frame[0].opacity = mdl::Accessory(accessory)->opacity;
        frame[0].shadowEnabled = mdl::Accessory(accessory)->shadowEnabled;
    }
    RefreshRequest(app->SelectedAccessorySlot());
    PostLanguageSweep2(app);
}

void LoadAccessoryFile(const wchar_t* path) { LoadAccessoryFileImpl(path, false); } // 0x460B30

void accessory_import::LoadFromEditor(const wchar_t* path) { LoadAccessoryFileImpl(path, true); }

#if !MMD_ORIGINAL_PROFILE
namespace accessory_import {
namespace {
thread_local const testing::MeshApi* privateMeshApi = nullptr;
using File = std::unique_ptr<FILE, decltype(&fclose)>;

bool AbsolutePath(const wchar_t* path) noexcept {
    return path && ((path[0] == L'\\' && path[1] == L'\\') ||
        (path[0] && path[1] == L':' && (path[2] == L'\\' || path[2] == L'/')));
}
bool CanonicalPath(const std::wstring& input, std::size_t capacity, std::wstring& output) {
    if (input.empty() || input.size() >= capacity || !AbsolutePath(input.c_str())) return false;
    wchar_t full[512]{};
    const DWORD count = GetFullPathNameW(input.c_str(), 512, full, nullptr);
    if (!count || count >= capacity || count >= 512) return false;
    output.assign(full, count);
    std::replace(output.begin(), output.end(), L'/', L'\\');
    return true;
}
bool ExistingFile(const std::wstring& path) noexcept {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && !(attributes & FILE_ATTRIBUTE_DIRECTORY);
}
std::wstring Directory(const std::wstring& path) {
    return path.substr(0, path.find_last_of(L'\\') + 1);
}
// Decode in the same code-page order as ResolveAnsiUserFile, but anchor every
// relative path explicitly. No probe depends on the process working directory.
bool ResolvePrivateName(const char* name, const std::wstring& directory,
                        std::size_t capacity, std::wstring& output) {
    output.clear();
    if (!name || !*name) return false;
    const bool utf8 = text_encoding::HasUtf8Bom(name);
    for (UINT cp : {GetACP(), 932u, 936u, 950u, 949u, 65001u}) {
        std::wstring decoded, absolute;
        if (text_encoding::Decode(utf8 ? name + 3 : name, utf8 ? CP_UTF8 : cp, decoded) &&
            !decoded.empty()) {
            std::replace(decoded.begin(), decoded.end(), L'/', L'\\');
            // Drive-relative and root-relative references need ambient process
            // state, so this private loader does not accept those forms.
            const bool rooted = decoded[0] == L'\\' || decoded.find(L':') != std::wstring::npos;
            if ((!rooted || AbsolutePath(decoded.c_str())) &&
                CanonicalPath(AbsolutePath(decoded.c_str()) ? decoded : directory + decoded,
                              capacity, absolute)) {
                if (output.empty()) output = absolute;
                if (ExistingFile(absolute)) { output = std::move(absolute); return true; }
            }
        }
        if (utf8) break;
    }
    return false;
}
bool ReadVacLine(FILE* file, char (&line)[1024]) noexcept {
    if (!fgets(line, sizeof line, file)) return false;
    const auto count = std::strlen(line);
    if (count == sizeof line - 1 && line[count - 1] != '\n' && !feof(file)) return false;
    auto end = count;
    while (end && (line[end - 1] == '\r' || line[end - 1] == '\n')) line[--end] = 0;
    return true;
}
bool ReadFloats(const char* text, float* values, unsigned count) noexcept {
    for (unsigned i = 0; i < count; ++i) {
        char* end = nullptr;
        errno = 0;
        const float value = std::strtof(text, &end);
        if (end == text || errno == ERANGE || !std::isfinite(value)) return false;
        while (*end && std::isspace(static_cast<unsigned char>(*end))) ++end;
        values[i] = value;
        if (i + 1 == count) return *end == 0;
        if (*end != ',') return false;
        text = end + 1;
    }
    return false;
}
Result ReadPrivateVac(const MMDApp& app, const std::wstring& source, mdl::AccessoryRecord& record, std::wstring& meshPath) {
    FILE* raw = nullptr;
    if (_wfopen_s(&raw, source.c_str(), L"rb") || !raw) return Result::NotFound;
    File file(raw, fclose);
    char line[1024]{};
    if (!ReadVacLine(raw, line) || !ReadVacLine(raw, line)) return Result::InvalidVac;
    const auto directory = Directory(source);
    if (!ResolvePrivateName(line, directory, 256, meshPath)) {
        auto paths = app.PathWorkspace();
        wchar_t relocated[kPathFieldCapacity]{};
        if (!ResolveVacMeshPath(line, directory.c_str(), relocated, std::size(relocated), paths) ||
            !CanonicalPath(relocated, 256, meshPath))
            return meshPath.empty() ? Result::InvalidVac : Result::NotFound;
    }
    if (!ReadVacLine(raw, line) || !ReadFloats(line, &record.scale, 1) ||
        !ReadVacLine(raw, line) || !ReadFloats(line, record.position, 3) ||
        !ReadVacLine(raw, line) || !ReadFloats(line, record.rotation, 3)) return Result::InvalidVac;
    // The legacy standalone importer does not bind the optional bone name.
    // Older VAC files omit the shadow line; their default is shadow enabled.
    record.shadowEnabled = 1;
    if (ReadVacLine(raw, line) && ReadVacLine(raw, line)) {
        const char* text = line;
        while (*text && std::isspace(static_cast<unsigned char>(*text))) ++text;
        if (*text && std::strncmp(text, "//", 2) != 0) {
            char* end = nullptr; errno = 0;
            const long disabled = std::strtol(text, &end, 10);
            if (end == text || errno == ERANGE) return Result::InvalidVac;
            while (*end && std::isspace(static_cast<unsigned char>(*end))) ++end;
            if (*end) return Result::InvalidVac;
            record.shadowEnabled = disabled == 0;
        }
    }
    return Result::Ready;
}
void* MaterialAllocation(std::size_t count, std::size_t size) {
    if (count > (std::numeric_limits<std::size_t>::max)() / size) throw std::bad_alloc();
    auto* result = std::malloc(count * size);
    if (!result && count) throw std::bad_alloc();
    return result;
}
Result LoadPrivateTexture(import_texture_cache::Preparation& textures, mdl::AccessoryRecord& record,
                          const std::wstring& meshPath, DWORD material, const char* name, unsigned half) {
    std::wstring path;
    ResolvePrivateName(name, record.directory, 512, path);
    if (path.empty()) {
        runtime_log::Trace("ACCESSORY_IMPORT refused invalid texture path material=%lu", static_cast<unsigned long>(material));
        return Result::InvalidPath;
    }
    auto* destination = reinterpret_cast<wchar_t*>(record.texturePaths[material] + half * 1024);
    wcscpy_s(destination, 512, path.c_str());
    if (textures.Load(destination)) return Result::Ready;
    if (textures.Status() != MMS_OK) return Result::TextureFailure;
    // Retain the existing text-X fallback for filenames returned incorrectly
    // by D3DX, but inspect the actual mesh rather than the VAC descriptor.
    char fallback[256]{};
    if (ExtractXTexture(meshPath.c_str(), static_cast<int>(material), fallback)) {
        ResolvePrivateName(fallback, record.directory, 512, path);
        if (path.empty()) return Result::InvalidPath;
        wcscpy_s(destination, 512, path.c_str());
        textures.Load(destination);
    }
    return textures.Status() == MMS_OK ? Result::Ready : Result::TextureFailure;
}
}

void Prepared::Reset() noexcept {
    // The optional cache binding is parked under the unpublished pointer.
    // The candidate never entered the scene census. The original MMHack
    // cannot associate its recorded output slot with a live accessory.
    if (object_) {
        if (cached_) mesh_bake_cache::Forget(object_);
        ReleaseCom(object_->mesh);
        std::free(object_->materials); std::free(object_->texturePaths); std::free(object_->textureTypes);
        delete object_; object_ = nullptr;
    }
    mdl::KeyPoolDestroy(keys_);
    keys_ = nullptr;
    cached_ = false;
}
Prepared::~Prepared() noexcept { Reset(); }
Prepared::Prepared(Prepared&& other) noexcept
    : object_(std::exchange(other.object_, nullptr)), keys_(std::exchange(other.keys_, nullptr)),
      cached_(std::exchange(other.cached_, false)) {}
Prepared& Prepared::operator=(Prepared&& other) noexcept {
    if (this != &other) {
        Reset(); object_ = std::exchange(other.object_, nullptr); keys_ = std::exchange(other.keys_, nullptr);
        cached_ = std::exchange(other.cached_, false);
    }
    return *this;
}
void Prepared::Release(mdl::AccessoryRecord*& object, mdl::AccessoryKey*& keys) noexcept {
    if (object || keys) return;
    object = std::exchange(object_, nullptr); keys = std::exchange(keys_, nullptr);
    cached_ = false;
}
testing::ScopedMeshApi::ScopedMeshApi(MeshApi api) noexcept : api_(api), previous_(privateMeshApi) {
    privateMeshApi = &api_;
}
testing::ScopedMeshApi::~ScopedMeshApi() noexcept { privateMeshApi = previous_; }

Result Prepare(MMDApp& app, const wchar_t* path, import_texture_cache::Preparation& textures,
               Prepared& out, int slot, std::string* diagnostic) noexcept {
    if (diagnostic) diagnostic->clear();
    if (out.Object() || out.Keys()) return Result::NotReady;
    // Both bridges enumerate published objects. The built-in bridge also
    // suppresses recording during preparation; the managed original bridge
    // needs the file mesh hook to record the final address on the candidate.
    const auto bridge = LegacyMmeHackModule();
    const auto preparation = AccessoryPreparationSwitch(bridge);
    const bool animated = mesh_import::IsSupported(path);
    if (!CanPrepareAccessory(bridge, preparation, !animated && !mesh_import::IsObj(path))) return Result::NotReady;
    ScopedMmeAccessoryPreparation privateMme(preparation);
    auto* renderer = app.Renderer();
    if (!renderer || !renderer->device) return Result::NotReady;
    if (textures.Status() != MMS_OK) return Result::TextureFailure;
    if (!textures.IsFor(*renderer)) return Result::NotReady;
    if (!path || wcsnlen_s(path, 256) >= 256 || !AbsolutePath(path)) return Result::InvalidPath;
    try {
        std::wstring source;
        if (!CanonicalPath(path, 256, source)) return Result::InvalidPath;
        if (!ExistingFile(source)) return Result::NotFound;
        if (animated && (slot < 0 || slot >= kModelSlotCount)) return Result::InvalidPath;
        Prepared candidate;
        candidate.object_ = new mdl::AccessoryRecord{};
        Sub04B0Init(candidate.object_);
        auto& record = *candidate.object_;
        std::wstring meshPath = source;
        const auto dot = source.find_last_of(L'.');
        if (dot != std::wstring::npos && _wcsicmp(source.c_str() + dot, L".vac") == 0) {
            const auto result = ReadPrivateVac(app, source, record, meshPath);
            if (result != Result::Ready) return result;
        }
        const auto directory = Directory(meshPath);
        if (!text_encoding::EncodeDisplay(record.name, sizeof record.name,
                meshPath.c_str() + directory.size())) return Result::InvalidPath;
        wcscpy_s(record.sourcePath, source.c_str());
        wcscpy_s(record.directory, directory.c_str());
        if (animated) {
            AnimatedAccessorySource geometry;
            std::string error;
            if (!geometry.Read(source, slot, error)) {
                if (diagnostic) *diagnostic = std::move(error);
                return Result::InvalidMesh;
            }
            const auto hr = SetAnimatedMaterials(record, renderer->device, geometry.materialCount);
            if (hr == E_OUTOFMEMORY || hr == D3DERR_OUTOFVIDEOMEMORY) return Result::Memory;
            if (hr == D3DERR_DEVICELOST || hr == D3DERR_DEVICENOTRESET) return Result::NotReady;
            if (FAILED(hr)) return Result::InvalidMesh;
            const bool prepared = geometry.fbx
                ? mesh_bake_cache::StageImportedAccessory(candidate.object_, slot, geometry.lastFrame,
                    std::move(geometry.fbx), error)
                : mesh_bake_cache::StageImportedAccessory(candidate.object_, slot, geometry.archive, error);
            if (!prepared) {
                if (diagnostic) *diagnostic = std::move(error);
                return Result::InvalidMesh;
            }
            candidate.cached_ = true;
        } else if (mesh_import::IsObj(meshPath.c_str())) {
            const auto result = PopulateObj(record, meshPath.c_str(), renderer->device, textures);
            if (result != Result::Ready) return result;
        } else {
            testing::MeshApi meshApi;
            if (privateMeshApi) meshApi = *privateMeshApi;
            else {
                auto& api = d3dx::Get();
                if (!api.Load()) return Result::NotReady;
                meshApi = {api.loadMeshFromXW, NormalizeAccessoryMeshFvf};
            }
            if (!meshApi.load || !meshApi.normalize) return Result::NotReady;
            OwnedCom materialBuffer;
            DWORD materialCount = 0;
            const HRESULT loaded = meshApi.load(meshPath.c_str(), SceneMeshOptions(renderer->device, 544), renderer->device, nullptr,
                &materialBuffer.value, nullptr, &materialCount, &record.mesh);
            if (loaded == E_OUTOFMEMORY || loaded == D3DERR_OUTOFVIDEOMEMORY) return Result::Memory;
            if (loaded == D3DERR_DEVICELOST || loaded == D3DERR_DEVICENOTRESET) return Result::NotReady;
            if (FAILED(loaded) || !record.mesh) return Result::InvalidMesh;
            record.materialCount = materialCount;
            D3dxMaterialRecord* sourceMaterials = nullptr;
            if (materialCount) {
                if (!materialBuffer.value) return Result::InvalidMesh;
                using Size = DWORD(WINAPI*)(void*);
                using Data = void*(WINAPI*)(void*);
                const auto vtable = *reinterpret_cast<void***>(materialBuffer.value);
                const auto bytes = reinterpret_cast<Size>(vtable[4])(materialBuffer.value);
                if (materialCount > bytes / sizeof(D3dxMaterialRecord)) return Result::InvalidMesh;
                sourceMaterials = static_cast<D3dxMaterialRecord*>(reinterpret_cast<Data>(vtable[3])(materialBuffer.value));
                if (!sourceMaterials) return Result::InvalidMesh;
                record.materials = MaterialAllocation(materialCount, sizeof(D3DMATERIAL9));
                record.texturePaths = static_cast<char (*)[2048]>(MaterialAllocation(materialCount, 2048));
                record.textureTypes = static_cast<std::uint8_t*>(MaterialAllocation(materialCount, 1));
                std::memset(record.texturePaths, 0, 2048 * std::size_t(materialCount));
                std::memset(record.textureTypes, 0, materialCount);
            }
            for (DWORD i = 0; i < materialCount; ++i) {
                CopyAccessoryMaterial(static_cast<D3DMATERIAL9*>(record.materials)[i], sourceMaterials[i].material);
                const char* rawName = sourceMaterials[i].textureFileName;
                if (!rawName || !*rawName) continue;
                if (strnlen_s(rawName, 2048) == 2048) return Result::InvalidMesh;
                std::string name(rawName);
                const auto star = name.find('*');
                if (star != std::string::npos) {
                    name[star] = 0;
                    auto result = LoadPrivateTexture(textures, record, meshPath, i, name.c_str(), 0);
                    if (result != Result::Ready) return result;
                    const char* sphere = name.c_str() + star + 1;
                    record.textureTypes[i] = std::strstr(sphere, ".sph") ? 4 : std::strstr(sphere, ".spa") ? 5 : 0;
                    result = LoadPrivateTexture(textures, record, meshPath, i, sphere, 1);
                    if (result != Result::Ready) return result;
                } else {
                    record.textureTypes[i] = std::strstr(rawName, "screen.bmp") ? 3 :
                        std::strstr(rawName, ".sph") ? 1 : std::strstr(rawName, ".spa") ? 2 : 0;
                    if (record.textureTypes[i] != 3) {
                        const auto result = LoadPrivateTexture(textures, record, meshPath, i, rawName, 0);
                        if (result != Result::Ready) return result;
                    }
                }
            }
            if (!meshApi.normalize(record.mesh, renderer->device)) return Result::InvalidMesh;
        }
        candidate.keys_ = mdl::KeyPoolCreate<mdl::AccessoryKey>();
        auto& first = candidate.keys_[0];
        first.visible = record.visible; first.shadowEnabled = record.shadowEnabled;
        first.parentModel = record.parentModel; first.parentBone = record.parentBone;
        std::memcpy(first.position, record.position, sizeof first.position);
        std::memcpy(first.rotation, record.rotation, sizeof first.rotation);
        first.scale = record.scale; first.opacity = record.opacity;
        out = std::move(candidate);
        return Result::Ready;
    } catch (const std::bad_alloc&) { return Result::Memory; }
    catch (...) { return Result::InvalidMesh; }
}
}
#endif

// was Sub413CB0, VA 0x00413CB0 - register the accessory's current state at
// one frame into its 10000-record key list (visible/shadow/parent fields +
// pos/rot/scale/opacity), the same walk/overwrite/splice insert as the
// other registrars.
void RegisterAccessoryKey(MMDApp* app, int frameArg, int slot) {
    if(frameArg<0){negative_frames::RegisterAccessory(app,slot,frameArg);return;}  // 0x413CB0
    if (app == nullptr || slot < 0 || slot >= 255)
        return;
    auto* object = reinterpret_cast<unsigned char*>(app->AccessorySlot(slot));
    auto* keys = app->AccessoryKeys(slot);
    if (object == nullptr || keys == nullptr)
        return;
    const std::uint32_t frame = static_cast<std::uint32_t>(frameArg);
    const mdl::AccessoryRecord& accessory = *mdl::Accessory(object);

    const auto fill = [&](int index) {
        mdl::AccessoryKey& key = keys[index];
        key.visible = accessory.visible;
        key.shadowEnabled = accessory.shadowEnabled;
        key.parentModel = accessory.parentModel;
        key.parentBone = accessory.parentBone;
        std::memcpy(key.position, accessory.position, sizeof key.position);
        std::memcpy(key.rotation, accessory.rotation, sizeof key.rotation);
        key.scale = accessory.scale;
        key.opacity = accessory.opacity;
        key.selected = 1;
    };

    int current = 0;
    if (keys[0].frame < frame) {
        for (;;) {
            const int next = static_cast<int>(keys[current].next);
            if (next == 0)
                break;
            current = next;
            if (keys[current].frame >= frame)
                break;
        }
    }
    if (keys[current].frame == frame) {
        fill(current);
        curve_host::NotifyLegacyRegistered(app, curve_host::Kind::Accessory, slot, frameArg);
        return;
    }

    std::uint32_t freeIndex = 0;
    if (!mdl::KeyPoolFreeSlot(app->AccessoryKeys(slot), freeIndex)) {
        ShowUiMessageBox(app, static_cast<HWND>(app->Hwnd()),
            app->EnglishUI() == 2 ? L"无法扩展关键帧存储，本次注册已取消。" :
            app->EnglishUI() == 0 ? L"メモリを確保できないため、登録を中止しました。" :
            L"Unable to allocate keyframe storage. Registration was cancelled.",
            L"MikuMikuStudio", MB_OK | MB_ICONERROR);
        return;
    }
    keys = app->AccessoryKeys(slot);
    if (keys[current].frame < frame) {
        keys[current].next = static_cast<std::uint32_t>(freeIndex);
        keys[freeIndex].previous = static_cast<std::uint32_t>(current);
    } else {
        const int previous = static_cast<int>(keys[current].previous);
        keys[previous].next = static_cast<std::uint32_t>(freeIndex);
        keys[freeIndex].previous = static_cast<std::uint32_t>(previous);
        keys[current].previous = static_cast<std::uint32_t>(freeIndex);
        keys[freeIndex].next = static_cast<std::uint32_t>(current);
    }
    keys[freeIndex].frame = frame;
    fill(freeIndex);
    if (frame > app->LastRegisteredFrame())
        app->LastRegisteredFrame() = frame;
    curve_host::NotifyLegacyRegistered(app, curve_host::Kind::Accessory, slot, frameArg);
}

void RenderAccessoriesFixed(MMDApp* app) {                      // 0x4C4A10
    RenderAccessoriesFixedRange(app, 0, 255);
}

void RenderAccessoriesFixedRange(MMDApp* app, int firstOrder,
                                int lastOrder) {
    MMD_PERF_SCOPE(Accessories);
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    if (device == nullptr || !d3dx::Get().Load())
        return;
    app->ActiveRenderPass() = AccessoryRenderPass::FixedFunction;
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    SetAccessoryLight(app, device, true);
    const auto orderedAccessories = BuildAccessoryDrawOrder(app);
    for (int order = std::max(firstOrder, 0); order < std::min(lastOrder, 255); ++order) {
        void* accessory = orderedAccessories[order].model;
        if (accessory == nullptr || mdl::Accessory(accessory)->visible == 0)
            continue;
        app->ActiveRenderObject() = accessory;
        RenderAccessoryFixedOne(app, accessory, false);
        app->ActiveRenderObject() = nullptr;
    }
    AccessoryTrace("acs tail: before SetAccessoryLight");
    SetAccessoryLight(app, device, false);
    AccessoryTrace("acs tail: after SetAccessoryLight");
}

void RenderAccessoriesProjectedGroundShadow(MMDApp* app) {
    const bool cameraGate = app->PlaybackActive() != 0 ||
        app->UsesViewportTool();
    if (app->GroundShadowEnabled() == 0 || !cameraGate ||
        app->LightDirection()[1] >= 0.0f)
        return;
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    if (device == nullptr || !d3dx::Get().Load())
        return;

    Matrix base;
    Matrix projection{};
    Matrix projected;
    device->GetTransform(D3DTS_WORLD, reinterpret_cast<D3DMATRIX*>(&base));
    projection.m[0][0] = 1.0f;
    projection.m[1][0] = -app->LightDirection()[0] /
                          app->LightDirection()[1];
    projection.m[1][2] = -app->LightDirection()[2] /
                          app->LightDirection()[1];
    projection.m[2][2] = 1.0f;
    projection.m[3][1] = 0.10000000149011612f;
    projection.m[3][3] = 1.0f;
    d3dx::Get().multiply(&projected, &projection, &base);
    device->SetTransform(D3DTS_WORLD,
                         reinterpret_cast<const D3DMATRIX*>(&projected));
    device->SetRenderState(D3DRS_CULLMODE, D3DCULL_NONE);
    device->SetRenderState(D3DRS_ZFUNC, D3DCMP_LESS);
    device->SetTexture(0, nullptr);
    RenderAccessoriesProjectedGroundShadowGeometry(app);
    device->SetTransform(D3DTS_WORLD,
                         reinterpret_cast<const D3DMATRIX*>(&base));
}

void RenderAccessoriesProjectedGroundShadowGeometry(MMDApp* app) {
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    if (device == nullptr)
        return;
    app->ActiveRenderPass() =
        AccessoryRenderPass::ProjectedGroundShadow;
    for (int slot = 0; slot < 255; ++slot) {
        void* accessory = native_mesh::RenderAccessory(app->AccessorySlot(slot));
        if (accessory == nullptr)
            continue;
        if (mdl::Accessory(accessory)->shadowEnabled == 0)
            continue;
        device->SetRenderState(D3DRS_ALPHABLENDENABLE,
                               app->ProjectedShadowBlendEnabled());
        app->ActiveRenderObject() = accessory;
        RenderAccessoryFixedOne(app, accessory, true);
        app->ActiveRenderObject() = nullptr;
    }
    D3DMATERIAL9 shadowMaterial = app->ProjectedShadowMaterial();
    // Keep MME's Diffuse-derived EgColor consistent with the native ambient
    // shadow. The scene's directional diffuse light is zero for this pass.
    shadowMaterial.Diffuse.r = shadowMaterial.Ambient.r;
    shadowMaterial.Diffuse.g = shadowMaterial.Ambient.g;
    shadowMaterial.Diffuse.b = shadowMaterial.Ambient.b;
    device->SetMaterial(&shadowMaterial);
    device->SetTexture(0, app->ProjectedShadowRestoreTexture());
    // x64 0x7FF7CB4C06FF：配件投射循环结束、SetMaterial/SetTexture 复位
    // （0x7FF7CB4C06A5..0x7FF7CB4C06DD）之后、模型影走查（0x7FF7CB4C0710..）
    // 之前，按"transparent ground shadow(&T)"开关（app+0x9FCA2）重写
    // ALPHABLENDENABLE；pass 起始段不写 RS(27)。该字节即 PMM 存档里的
    // projectedShadowBlendEnabled（保存点 0x7FF7CB498408）。
    device->SetRenderState(D3DRS_ALPHABLENDENABLE,
                           app->ProjectedShadowBlendEnabled());
    if (app->ProjectedShadowBlendEnabled() != 0) {
        // The following model silhouette is drawn through fixed-function
        // materials. Accessories normally set these factors one by one, but
        // with no accessories (or after an additive one) they can be stale.
        device->SetRenderState(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
        device->SetRenderState(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    }
}

static bool RenderAccessoriesShadowImpl(MMDApp* app,bool checked) {                     // 0x4C52D0
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    void* effect = sub->effect;
    if (device == nullptr || effect == nullptr || !d3dx::Get().Load())
        return false;
    bool succeeded=true;
    for (int slot = 0; slot < 255; ++slot) {
        void* accessory = native_mesh::RenderAccessory(app->AccessorySlot(slot));
        if (accessory == nullptr || mdl::Accessory(accessory)->visible == 0 ||
            mdl::Accessory(accessory)->shadowEnabled == 0 ||
            mdl::Accessory(accessory)->additiveBlend != 0)
            continue;
        Matrix world;
        Matrix light;
        AccessoryPlacement(app, accessory, &world);
        d3dx::Get().multiply(
            &light, &world,
            reinterpret_cast<const Matrix*>(&app->LightViewProjection()));
        const HRESULT lightSet=d3dx::FxSetMatrix(effect, "matLightViewProj", &light);
        const HRESULT projectionSet=d3dx::FxSetMatrix(effect, "matWorldViewProj", &light);
        if(checked&&(FAILED(lightSet)||FAILED(projectionSet)))return false;
        D3DMATERIAL9 material{};
        material.Diffuse.a = 1.0f;
        material.Specular.a = 1.0f;
        const HRESULT materialSet=device->SetMaterial(&material);
        const HRESULT textureSet=device->SetTexture(0, nullptr);
        if(checked&&(FAILED(materialSet)||FAILED(textureSet)))return false;
        const HRESULT began=d3dx::FxBeginPass(effect,0);
        if(checked&&FAILED(began))return false;
        auto* materials = static_cast<const D3DMATERIAL9*>(mdl::Accessory(accessory)->materials);
        const DWORD count = mdl::Accessory(accessory)->materialCount;
        const auto previousObject = app->ActiveRenderObject();
        app->ActiveRenderObject() = accessory;
        mdl::Accessory(accessory)->currentMaterial = -1;
        for (DWORD i = 0; i < count; ++i) {
            ++mdl::Accessory(accessory)->currentMaterial;
            if (materials[i].Diffuse.a != 0.9800000190734863f)
                if(FAILED(DrawSubset(app, accessory, i, reinterpret_cast<const D3DMATRIX*>(&world))))succeeded=false;
        }
        app->ActiveRenderObject() = previousObject;
        if(FAILED(FxEndPass(effect)))succeeded=false;
        mdl::Accessory(accessory)->currentMaterial = -1;
    }
    return succeeded;
}

void RenderAccessoriesShadow(MMDApp* app) {
    (void)RenderAccessoriesShadowImpl(app,false);
}
bool RenderAccessoriesShadowChecked(MMDApp* app) {
    return RenderAccessoriesShadowImpl(app,true);
}

void RenderAccessoriesEffect(MMDApp* app) {                     // 0x4C55C0
    RenderAccessoriesEffectRange(app, 0, 255);
}

void RenderAccessoriesEffectRange(MMDApp* app, int firstOrder,
                                  int lastOrder) {
    MMD_PERF_SCOPE(Accessories);
    D3DRenderer* sub = app->Renderer();
    auto* device = sub->device;
    void* effect = sub->effect;
    if (device == nullptr || effect == nullptr || !d3dx::Get().Load())
        return;
#if !MMD_ORIGINAL_PROFILE
    // Reset between render paths; enable shared layers for each shadow receiver.
    shadow_filter::ConfigureDetailReceiver(app, effect, false);
#endif
    const float* light = reinterpret_cast<const float*>(&app->SceneLight());
    // 0x4C593B..0x4C594F: the effect accessory renderer does not feed the
    // raw ambient/emissive sum to EgColor.  Its RGB channels are attenuated
    // by app+0xA0CF0 (the projected/self-shadow colour factor copied into
    // the caller's stack immediately before sub_4C55C0).  Omitting this
    // factor makes additive light meshes and screen/reflection accessories
    // accumulate far too brightly, which is especially obvious in the
    // recursive mirror of sample_v2.pmm.
    const float edgeFactor = app->ProjectedShadowAmbientIntensity();
    device->SetRenderState(D3DRS_ALPHABLENDENABLE, TRUE);
    SetAccessoryLight(app, device, true);
    const auto orderedAccessories = BuildAccessoryDrawOrder(app);
    for (int order = std::max(firstOrder, 0); order < std::min(lastOrder, 255); ++order) {
        void* accessory = orderedAccessories[order].model;
        if (accessory == nullptr || mdl::Accessory(accessory)->visible == 0)
            continue;
        app->ActiveRenderObject() = accessory;
        if (mdl::Accessory(accessory)->shadowEnabled == 0) {
#if !MMD_ORIGINAL_PROFILE
            shadow_filter::ConfigureDetailReceiver(app, effect, false);
#endif
            app->ActiveRenderPass() =
                AccessoryRenderPass::FixedFunction;
            RenderAccessoryFixedOne(app, accessory, false);
            app->ActiveRenderObject() = nullptr;
            continue;
        }
        AccessoryTrace("acs order=%d step=effect-branch hdr=%p",
            mdl::Accessory(accessory)->order,
            static_cast<void*>(sub->hdrTexture));
        app->ActiveRenderPass() = AccessoryRenderPass::Effect;
#if !MMD_ORIGINAL_PROFILE
        // local*world*coverage is already in the same coverage space as models.
        shadow_filter::ConfigureDetailReceiver(app, effect, true);
#endif
        device->SetTexture(0, shadow_filter::VisibleTexture(app));
        device->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
        Matrix world;
        Matrix value;
        AccessoryPlacement(app, accessory, &world);
        d3dx::Get().multiply(
            &value, &world,
            reinterpret_cast<const Matrix*>(&app->LightViewProjection()));
        FxMatrix(effect, "matLightViewProj", &value);
        d3dx::Get().multiply(
            &value, &world,
            reinterpret_cast<const Matrix*>(&app->WorldViewProjection()));
        FxMatrix(effect, "matWorldViewProj", &value);
        FxMatrix(effect, "matWorld", &world);
        Matrix inverseScale;
        const float inv = 1.0f / (mdl::Accessory(accessory)->scale * 10.0f);
        d3dx::Get().scaling(&inverseScale, inv, inv, inv);
        FxMatrixTranspose(effect, "matRotate", &inverseScale);
        d3dx::Get().multiply(&value, &inverseScale, &world);
        d3dx::Get().multiply(&value, &value, &inverseScale);
        FxMatrix(effect, "matWRotate", &value);
        device->SetRenderState(D3DRS_DESTBLEND,
            mdl::Accessory(accessory)->additiveBlend != 0
                ? D3DBLEND_ONE : D3DBLEND_INVSRCALPHA);

        const DWORD count = mdl::Accessory(accessory)->materialCount;
        auto* materials = static_cast<D3DMATERIAL9*>(mdl::Accessory(accessory)->materials);
        mdl::Accessory(accessory)->currentMaterial = -1;
        for (DWORD i = 0; i < count; ++i) {
            ++mdl::Accessory(accessory)->currentMaterial;
            auto* material = &materials[i];
            D3DMATERIAL9 copy = *material;
            copy.Diffuse.a *= mdl::Accessory(accessory)->opacity;
            device->SetMaterial(&copy);
            float edge[4] = {
                (material->Ambient.r * light[9] + material->Emissive.r) *
                    edgeFactor,
                (material->Ambient.g * light[10] + material->Emissive.g) *
                    edgeFactor,
                (material->Ambient.b * light[11] + material->Emissive.b) *
                    edgeFactor,
                copy.Diffuse.a};
            float specular[4] = {
                material->Specular.r * light[5],
                material->Specular.g * light[6],
                material->Specular.b * light[7], material->Power};
            if (specular[3] == 0.0f)
                specular[3] = 0.1f;
            float diffuse[4] = {
                material->Diffuse.r * light[9],
                material->Diffuse.g * light[10],
                material->Diffuse.b * light[11], 1.0f};
            FxFloat4(effect, "EgColor", edge);
            FxFloat4(effect, "SpcColor", specular);
            FxFloat4(effect, "DifColor", diffuse);
            AccessoryTrace("acs order=%d mat=%u step=effect-material",
                mdl::Accessory(accessory)->order, static_cast<unsigned>(i));
            SelectEffectTechnique(accessory, sub, device, effect, i,
                AccessoryScreenTexture(app));
            FxBegin(effect);
            FxBeginPass(effect);
            AccessoryTrace("acs order=%d mat=%u step=effect-DrawSubset mesh=%p",
                mdl::Accessory(accessory)->order, static_cast<unsigned>(i),
                mdl::Accessory(accessory)->mesh);
            deformed_mesh_capture::MaterialScope exportMaterial(accessory,i,true);
            DrawSubset(app, accessory, i);
            FxEndPass(effect);
            FxEnd(effect);
        }
        mdl::Accessory(accessory)->currentMaterial = -1;
        device->SetVertexShader(nullptr);
        device->SetPixelShader(nullptr);
        app->ActiveRenderObject() = nullptr;
    }
    AccessoryTrace("acs tail: before SetAccessoryLight");
    SetAccessoryLight(app, device, false);
    AccessoryTrace("acs tail: after SetAccessoryLight");
}

}  // namespace mikumikustudio
