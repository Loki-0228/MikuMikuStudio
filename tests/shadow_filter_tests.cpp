// Hidden production-host acceptance test; run each invocation in its own directory.
// Entry: MikuMikuDance.exe <model-without-FX.pmx> <new-output-directory> --mme 0|1 [--fixed-model-only]
// Link like mme_shadow_filter_tests: mikumikustudio_core, MinHook, winmm,
// dsound, generated resources, res/MMD.rc and exports/MikuMikuDance.def.
// Keep OUTPUT_NAME=MikuMikuDance and ENABLE_EXPORTS=ON for the real MME case.
// Place the real MME DLLs beside only the --mme 1 copy. Use the default desktop;
// all windows created by this process are hidden. No other process is touched.
#define NOMINMAX
#include "mikumikustudio/shadow_filter.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/d3dx_effect.hpp"
#include <MinHook.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

using namespace mikumikustudio;
using namespace mikumikustudio::d3dx;
using Microsoft::WRL::ComPtr;
namespace sf = mikumikustudio::shadow_filter;
namespace {
unsigned checks = 0;
void Check(bool good, const char* why) {
    ++checks;
    std::printf("%s %s\n", good ? "PASS" : "FAIL", why);
    if (!good) throw std::runtime_error(why);
}
void Hr(HRESULT hr, const char* why) {
    if (FAILED(hr)) std::printf("HRESULT %08lx\n", hr);
    Check(SUCCEEDED(hr), why);
}

decltype(&ShowWindow) realShow = nullptr;
BOOL WINAPI Hide(HWND window, int) { return realShow(window, SW_HIDE); }
int WINAPI UnexpectedA(HWND, LPCSTR text, LPCSTR, UINT) {
    std::fprintf(stderr, "FAIL unexpected dialog: %s\n", text);
    std::exit(2);
}
int WINAPI UnexpectedW(HWND, LPCWSTR text, LPCWSTR, UINT) {
    std::fwprintf(stderr, L"FAIL unexpected dialog: %ls\n", text);
    std::exit(2);
}
LRESULT CALLBACK Guard(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_CREATEWND) {
        auto* create = reinterpret_cast<CBT_CREATEWNDW*>(lp)->lpcs;
        if (!(create->style & WS_CHILD)) {
            create->style &= ~WS_VISIBLE;
            create->x = create->y = -32000;
        }
    }
    if (code == HCBT_ACTIVATE) return 1;
    return CallNextHookEx(nullptr, code, wp, lp);
}

MMDApp* host = nullptr;
IDirect3DDevice9* ownedDevice = nullptr;
UINT deviceLimit = 0;
void* createEntry = nullptr;
void* drawEntry = nullptr;
std::filesystem::path output;
std::ofstream draws, summary;

// A private-data IUnknown lets the test observe actual COM resource destruction
// without keeping the texture alive or assuming a driver's AddRef return value.
const GUID lifetimeGuid = {0x68145d8e,0xbac0,0x48c5,{0x88,0xf8,0x8a,0x09,0x61,0x94,0xe7,0x1d}};
using DeathFlag = std::shared_ptr<std::atomic<bool>>;
struct LifetimeProbe final : IUnknown {
    std::atomic<ULONG> references{1};
    DeathFlag died;
    explicit LifetimeProbe(DeathFlag value) : died(std::move(value)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (id != IID_IUnknown) return E_NOINTERFACE;
        *out = static_cast<IUnknown*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references;
        if (!left) { died->store(true); delete this; }
        return left;
    }
};
std::unordered_map<IDirect3DTexture9*, DeathFlag> lifetimes;
using CreateTexture = HRESULT(WINAPI*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD,
                                      D3DFORMAT, D3DPOOL, IDirect3DTexture9**, HANDLE*);
CreateTexture realCreateTexture = nullptr;
bool probeAllocations = false, failOneAllocation = false;
UINT probeSize = 0;
unsigned allocationAttempts = 0, injectedFailures = 0, probeErrors = 0;
HRESULT WINAPI CreateTextureProbe(IDirect3DDevice9* device, UINT width, UINT height,
    UINT levels, DWORD usage, D3DFORMAT format, D3DPOOL pool,
    IDirect3DTexture9** texture, HANDLE* shared) {
    const bool match = probeAllocations && device == ownedDevice &&
        width == probeSize && height == probeSize && format == D3DFMT_R32F &&
        (usage & D3DUSAGE_RENDERTARGET) && pool == D3DPOOL_DEFAULT;
    if (match) {
        ++allocationAttempts;
        if (failOneAllocation) {
            failOneAllocation = false;
            ++injectedFailures;
            if (texture) *texture = nullptr;
            return D3DERR_OUTOFVIDEOMEMORY;
        }
    }
    const HRESULT hr = realCreateTexture(device, width, height, levels, usage,
                                         format, pool, texture, shared);
    if (match && SUCCEEDED(hr) && texture && *texture) {
        auto died = std::make_shared<std::atomic<bool>>(false);
        auto* probe = new LifetimeProbe(died);
        const HRESULT marked = (*texture)->SetPrivateData(lifetimeGuid, probe,
                                                          sizeof(IUnknown*), D3DSPD_IUNKNOWN);
        probe->Release();
        if (FAILED(marked)) ++probeErrors;
        else lifetimes[*texture] = std::move(died);
    }
    return hr;
}
DeathFlag Life(IDirect3DTexture9* texture) {
    const auto found = lifetimes.find(texture);
    Check(found != lifetimes.end() && probeErrors == 0, "fine texture has a destruction probe");
    return found->second;
}

UINT HardwareLimit(IDirect3DDevice9* device) {
    D3DCAPS9 caps{}; Hr(device->GetDeviceCaps(&caps), "read actual device limits");
    return (std::min)({8192u, UINT(caps.MaxTextureWidth), UINT(caps.MaxTextureHeight)});
}
// Prefiltering preserves the coverage grid; it must not override slider density.
UINT SharedSize(UINT coarse, UINT) { return coarse; }
D3DSURFACE_DESC TextureDesc(IDirect3DTexture9* texture) {
    D3DSURFACE_DESC desc{};
    Check(texture != nullptr, "texture exists");
    Hr(texture->GetLevelDesc(0, &desc), "read real texture dimensions");
    return desc;
}
bool SameObject(IUnknown* a, IUnknown* b) {
    if (!a || !b) return a == b;
    ComPtr<IUnknown> ia, ib;
    if (FAILED(a->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(ia.GetAddressOf()))) ||
        FAILED(b->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(ib.GetAddressOf())))) return false;
    return ia.Get() == ib.Get();
}

// Independent snapshot used to check TargetScope rather than trusting it to
// verify itself. The state block also keeps the host usable after fixture work.
struct DeviceSnapshot {
    IDirect3DDevice9* device;
    ComPtr<IDirect3DStateBlock9> state;
    std::array<ComPtr<IDirect3DSurface9>,4> targets;
    ComPtr<IDirect3DSurface9> depth;
    ComPtr<IDirect3DBaseTexture9> sampler0;
    D3DVIEWPORT9 viewport{};
    DWORD z = 0, cull = 0, mag = 0;
    UINT count = 0;
    bool active = true;
    explicit DeviceSnapshot(IDirect3DDevice9* value) : device(value) {
        D3DCAPS9 caps{}; Hr(device->GetDeviceCaps(&caps), "snapshot caps");
        count = (std::clamp)(UINT(caps.NumSimultaneousRTs),1u,4u);
        Hr(device->CreateStateBlock(D3DSBT_ALL,&state), "snapshot state block");
        Hr(state->Capture(), "capture independent device state");
        for (UINT i=0;i<count;++i) {
            const HRESULT hr=device->GetRenderTarget(i,&targets[i]);
            Check(SUCCEEDED(hr) || (i && hr==D3DERR_NOTFOUND), "snapshot render targets");
        }
        const HRESULT hr=device->GetDepthStencilSurface(&depth);
        Check(SUCCEEDED(hr)||hr==D3DERR_NOTFOUND, "snapshot depth");
        Hr(device->GetViewport(&viewport), "snapshot viewport");
        Hr(device->GetTexture(0,&sampler0), "snapshot sampler texture");
        Hr(device->GetRenderState(D3DRS_ZENABLE,&z), "snapshot depth state");
        Hr(device->GetRenderState(D3DRS_CULLMODE,&cull), "snapshot cull state");
        Hr(device->GetSamplerState(0,D3DSAMP_MAGFILTER,&mag), "snapshot filter state");
    }
    void Verify() {
        for (UINT i=0;i<count;++i) {
            ComPtr<IDirect3DSurface9> value;
            const HRESULT hr=device->GetRenderTarget(i,&value);
            Check((SUCCEEDED(hr)||hr==D3DERR_NOTFOUND) && SameObject(value.Get(),targets[i].Get()),
                  "TargetScope restored render target identity");
        }
        ComPtr<IDirect3DSurface9> liveDepth; device->GetDepthStencilSurface(&liveDepth);
        Check(SameObject(liveDepth.Get(),depth.Get()), "TargetScope restored depth identity");
        D3DVIEWPORT9 live{}; Hr(device->GetViewport(&live), "read restored viewport");
        Check(std::memcmp(&live,&viewport,sizeof(live))==0, "TargetScope restored exact viewport");
        ComPtr<IDirect3DBaseTexture9> texture; Hr(device->GetTexture(0,&texture), "read restored sampler");
        Check(SameObject(texture.Get(),sampler0.Get()), "TargetScope restored sampler texture");
        DWORD value=0;
        Hr(device->GetRenderState(D3DRS_ZENABLE,&value), "read restored depth state");
        Check(value==z, "TargetScope restored depth enable");
        Hr(device->GetRenderState(D3DRS_CULLMODE,&value), "read restored cull state");
        Check(value==cull, "TargetScope restored cull mode");
        Hr(device->GetSamplerState(0,D3DSAMP_MAGFILTER,&value), "read restored sampler filter");
        Check(value==mag, "TargetScope restored sampler filter");
    }
    void Restore() noexcept {
        if (!active) return;
        active=false;
        device->SetDepthStencilSurface(nullptr);
        for(UINT i=1;i<count;++i)device->SetRenderTarget(i,nullptr);
        device->SetRenderTarget(0,targets[0].Get());
        for(UINT i=1;i<count;++i)if(targets[i])device->SetRenderTarget(i,targets[i].Get());
        device->SetDepthStencilSurface(depth.Get());
        state->Apply();device->SetViewport(&viewport);
    }
    ~DeviceSnapshot() { Restore(); }
};

struct CoarseFixture {
    D3DRenderer* renderer;
    IDirect3DTexture9* oldTexture;
    IDirect3DSurface9* oldSurface;
    IDirect3DSurface9* oldDepth;
    int oldWidth,oldHeight;
    ComPtr<IDirect3DTexture9> texture;
    ComPtr<IDirect3DSurface9> surface,depth;
    explicit CoarseFixture(UINT size) : renderer(host->Renderer()),
        oldTexture(renderer->hdrTexture),oldSurface(renderer->shadowSurface),
        oldDepth(renderer->shadowDepthSurface),oldWidth(renderer->renderTargetWidth),
        oldHeight(renderer->renderTargetHeight) {
        probeAllocations=false;
        sf::ReleaseRenderer(renderer,true);
        auto* device=renderer->device;
        Hr(device->CreateTexture(size,size,1,D3DUSAGE_RENDERTARGET,D3DFMT_R32F,
                                 D3DPOOL_DEFAULT,&texture,nullptr), "create actual coarse texture");
        Hr(texture->GetSurfaceLevel(0,&surface), "coarse level-zero surface");
        Hr(device->CreateDepthStencilSurface(size,size,D3DFMT_D24X8,D3DMULTISAMPLE_NONE,
                                            0,FALSE,&depth,nullptr), "create actual coarse depth");
        // A cleared, current-frame coarse map is enough for API lifetime tests.
        // The later FrameDriver section separately exercises real scene casters.
        {
            DeviceSnapshot saved(device);
            Hr(device->SetDepthStencilSurface(nullptr), "detach depth for coarse clear");
            for(UINT i=1;i<saved.count;++i)Hr(device->SetRenderTarget(i,nullptr), "detach MRT for coarse clear");
            Hr(device->SetRenderTarget(0,surface.Get()), "bind fixture coarse target");
            Hr(device->SetDepthStencilSurface(depth.Get()), "bind fixture coarse depth");
            Hr(device->Clear(0,nullptr,D3DCLEAR_TARGET|D3DCLEAR_ZBUFFER,0xffffffff,1,0), "initialize current coarse depth");
        }
        renderer->hdrTexture=texture.Get();renderer->shadowSurface=surface.Get();
        renderer->shadowDepthSurface=depth.Get();renderer->renderTargetWidth=renderer->renderTargetHeight=size;
        probeSize=SharedSize(size,HardwareLimit(device));probeAllocations=true;
    }
    ~CoarseFixture() {
        probeAllocations=false;
        sf::ReleaseRenderer(renderer,true);
        renderer->hdrTexture=oldTexture;renderer->shadowSurface=oldSurface;
        renderer->shadowDepthSurface=oldDepth;renderer->renderTargetWidth=oldWidth;renderer->renderTargetHeight=oldHeight;
    }
};

std::array<float,4> EffectSize() {
    sf::ConfigureEffect(host,host->Renderer()->effect);
    // Match a real receiving draw after the frame-wide neutral setup.
    sf::ConfigureDetailReceiver(host,host->Renderer()->effect,true);
    std::array<float,4> result{};
    using GetArray=HRESULT(WINAPI*)(void*,const char*,float*,UINT);
    Hr(EffectMethod<GetArray,33>(host->Renderer()->effect)(host->Renderer()->effect,
        "MdsShadowMapSize",result.data(),4), "effect exposes actual sample/coarse dimensions");
    return result;
}
void CheckSize(UINT sample,UINT coarse) {
    const auto size=EffectSize();
    if(size[0]!=float(sample)||size[1]!=float(sample)||size[2]!=float(coarse)||size[3]!=float(coarse))
        std::printf("SIZE expected=%u,%u,%u,%u actual=%.9g,%.9g,%.9g,%.9g enhanced=%d mode=%d caps=%d\n",
            sample,sample,coarse,coarse,size[0],size[1],size[2],size[3],int(host->ShadowFilterEnhanced()),int(host->ShadowMode()),host->Renderer()->shaderModelCaps);
    Check(size[0]==float(sample)&&size[1]==float(sample)&&
          size[2]==float(coarse)&&size[3]==float(coarse), "effect dimensions match actual textures and fallback mode");
}
bool EffectFlag(const char* name) {
    BOOL value=FALSE;
    using GetBool=HRESULT(WINAPI*)(void*,const char*,BOOL*);
    Hr(EffectMethod<GetBool,25>(host->Renderer()->effect)(host->Renderer()->effect,
        name,&value), name);
    return value!=FALSE;
}
bool EffectEnabled() {
    sf::ConfigureEffect(host,host->Renderer()->effect);
    // Match a real receiving draw after the frame-wide neutral setup.
    sf::ConfigureDetailReceiver(host,host->Renderer()->effect,true);
    return EffectFlag("MdsShadowFilterEnhanced");
}
void ClearFine(sf::FineDepthTarget* fine) {
    sf::TargetScope scope;
    Hr(scope.Begin(ownedDevice,*fine), "begin optional same-projection target scope");
    Hr(scope.Restore(), "restore optional target scope");
    sf::MarkRendered(host,true);
}
void ScopeTests(sf::FineDepthTarget* fine) {
    DeviceSnapshot original(ownedDevice);
    ComPtr<IDirect3DSurface9> color0,color1,depth;
    Hr(ownedDevice->CreateRenderTarget(128,96,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&color0,nullptr), "scope fixture RT0");
    Hr(ownedDevice->CreateDepthStencilSurface(128,96,D3DFMT_D24X8,D3DMULTISAMPLE_NONE,0,FALSE,&depth,nullptr), "scope fixture depth");
    Hr(ownedDevice->SetDepthStencilSurface(nullptr), "detach original depth");
    for(UINT i=1;i<original.count;++i)Hr(ownedDevice->SetRenderTarget(i,nullptr), "detach original MRT");
    Hr(ownedDevice->SetRenderTarget(0,color0.Get()), "install scope fixture RT0");
    if(original.count>1) {
        Hr(ownedDevice->CreateRenderTarget(128,96,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&color1,nullptr), "scope fixture RT1");
        Hr(ownedDevice->SetRenderTarget(1,color1.Get()), "install scope fixture RT1");
    }
    Hr(ownedDevice->SetDepthStencilSurface(depth.Get()), "install scope fixture depth");
    const D3DVIEWPORT9 view{7,5,80,60,.1f,.9f};
    Hr(ownedDevice->SetViewport(&view), "install non-default viewport");
    Hr(ownedDevice->SetTexture(0,host->Renderer()->hdrTexture), "install sampler fixture");
    Hr(ownedDevice->SetRenderState(D3DRS_ZENABLE,FALSE), "install depth state");
    Hr(ownedDevice->SetRenderState(D3DRS_CULLMODE,D3DCULL_NONE), "install cull state");
    Hr(ownedDevice->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_LINEAR), "install sampler state");
    DeviceSnapshot expected(ownedDevice);
    {
        sf::TargetScope scope;
        Hr(scope.Begin(ownedDevice,*fine), "scope replaces custom RT/depth/viewport");
        ComPtr<IDirect3DSurface9> active;Hr(ownedDevice->GetRenderTarget(0,&active), "read active fine RT");
        Check(SameObject(active.Get(),fine->Surface()), "active RT is the fine texture surface");
        Hr(ownedDevice->SetRenderState(D3DRS_ZENABLE,TRUE), "mutate scoped depth state");
        Hr(ownedDevice->SetRenderState(D3DRS_CULLMODE,D3DCULL_CW), "mutate scoped cull state");
        Hr(ownedDevice->SetSamplerState(0,D3DSAMP_MAGFILTER,D3DTEXF_POINT), "mutate scoped sampler state");
        Hr(scope.Restore(), "explicit TargetScope restore");
        Hr(scope.Restore(), "TargetScope restore is idempotent");
    }
    expected.Verify();
    { sf::TargetScope scope;Hr(scope.Begin(ownedDevice,*fine), "begin destructor restoration check"); }
    expected.Verify();
    sf::FineDepthTarget invalid;
    { sf::TargetScope scope;Check(FAILED(scope.Begin(ownedDevice,invalid)), "invalid scope target rejected"); }
    expected.Verify();
    expected.Restore();original.Restore();
}

void FixedModelTests() {
    auto* renderer=host->Renderer();
    host->ShadowFilterEnhanced()=false;host->ShadowMode()=1;
    host->AdaptiveShadowResolution()=false;
    CoarseFixture fixture(512);
    probeSize=1024;
    unsigned char owner{},other{}; // Opaque identities; the API must not dereference them.
    std::array<float,16> coverage{},projection{},result{};
    coverage[0]=coverage[5]=coverage[10]=coverage[15]=1;
    projection=coverage;projection[0]=projection[5]=2;
    const auto plan=[&]{sf::PlanModel(host,&owner,projection,coverage,1024,1024);};
    const auto binding=[&](unsigned char* model,bool receives) {
        sf::ConfigureDetailReceiver(host,renderer->effect,receives,model);
        ComPtr<IDirect3DBaseTexture9> texture;
        Hr(ownedDevice->GetTexture(3,&texture),"read detail receiver binding");
        return texture;
    };
    sf::Invalidate(host);plan();
    Check(!sf::PrepareModel(host,&owner,false,result),"failed coverage pass cannot allocate a model map");
    auto* target=sf::PrepareModel(host,&owner,true,result);
    Check(target&&target->Size()==1024&&result==projection,"fixed model allocates requested projection");
    auto died=Life(target->Texture());
    Check(!binding(&owner,true),"unrendered fixed map cannot be sampled");
    sf::MarkModelRendered(host,&owner,true);
    Check(SameObject(binding(&owner,true).Get(),target->Texture()),"owning receiver uses its fixed map");
    Check(!binding(&other,true)&&!binding(nullptr,true)&&!binding(&owner,false),
        "other models, accessories and unshadowed materials do not inherit the map");
    const auto attempts=allocationAttempts;
    sf::Invalidate(host);plan();
    Check(!sf::ReadModelInfo(host,&owner).valid,"next frame invalidates fixed contents");
    target=sf::PrepareModel(host,&owner,true,result);
    Check(target&&allocationAttempts==attempts,"next frame reuses fixed allocation");
    sf::MarkModelRendered(host,&owner,false);
    Check(!binding(&owner,true),"failed model caster pass falls back to coverage");
    sf::MarkModelRendered(host,&owner,true);binding(&owner,true);
    host->AdaptiveShadowResolution()=true;sf::Invalidate(host);
    Check(died->load()&&!sf::ReadModelInfo(host,&owner).valid,"dynamic mode releases fixed maps and bindings");
    plan();Check(!sf::PrepareModel(host,&owner,true,result),"dynamic mode rejects fixed map planning");
    const auto rawCoverage=[&] {
        ComPtr<IDirect3DBaseTexture9> texture;
        Hr(ownedDevice->GetTexture(6,&texture),"read private coverage binding");
        return texture;
    };
    // Reuse one effect across receivers. A frame-wide refresh between every
    // change would mask stale per-material filter flags.
    sf::ConfigureEffect(host,renderer->effect);
    const auto beforeDynamic=allocationAttempts;
    for(bool enhanced:{true,false,true}) {
        host->ShadowFilterEnhanced()=enhanced;
        sf::Invalidate(host);
        Check(!rawCoverage(),"invalidation unbinds raw coverage while dynamic precision stays on");
        sf::PlanDetail(host,projection,coverage,coverage.data(),10.f,1024);
        auto* layer=sf::PrepareDetail(host,true,result);
        Check(layer&&result==projection&&allocationAttempts==beforeDynamic+1,
            "filter toggles retain the dynamic layer allocation and projection");
        sf::MarkDetailRendered(host,true);
        Check(!binding(&owner,false)&&!rawCoverage()&&!EffectFlag("MdsShadowFilterEnhanced")&&
              !EffectFlag("MdsLayerFilterEnhanced"),"non-receivers clear both enhancement switches");
        Check(SameObject(binding(&owner,true).Get(),layer->Texture())&&EffectFlag("MdsDetailEnabled"),
            "dynamic precision supplies the detail map with either filter setting");
        Check(!EffectFlag("MdsProgressiveBridge"),"dynamic precision never enables virtual-grid filtering");
        Check(SameObject(rawCoverage().Get(),enhanced?renderer->hdrTexture:nullptr)&&
              EffectFlag("MdsShadowFilterEnhanced")==enhanced&&EffectFlag("MdsLayerFilterEnhanced")==enhanced,
            "each receiver synchronizes coverage and layer filters with its private sampler");
    }
    host->ShadowFilterEnhanced()=false;
    host->AdaptiveShadowResolution()=false;sf::Invalidate(host);plan();
    target=sf::PrepareModel(host,&owner,true,result);Check(target!=nullptr,"fixed mode restores allocation");
    died=Life(target->Texture());sf::Invalidate(host);
    Check(sf::PlannedModels(host).empty()&&died->load(),"unloaded or no longer needed models release their maps");
    plan();target=sf::PrepareModel(host,&owner,true,result);Check(target!=nullptr,"replan after removal");
    died=Life(target->Texture());sf::MarkModelRendered(host,&owner,true);binding(&owner,true);
    sf::ReleaseRenderer(renderer);
    Check(died->load()&&!sf::ReadModelInfo(host,&owner).valid,"device reset releases bound fixed resources");
    plan();failOneAllocation=true;const auto before=allocationAttempts;
    Check(!sf::PrepareModel(host,&owner,true,result)&&!failOneAllocation,"fixed allocation failure falls back");
    sf::Invalidate(host);plan();
    Check(!sf::PrepareModel(host,&owner,true,result)&&allocationAttempts==before+1,"failure does not retry every frame");
    sf::ReleaseRenderer(renderer);plan();
    target=sf::PrepareModel(host,&owner,true,result);Check(target!=nullptr,"device recovery clears failed request");
    died=Life(target->Texture());host->ShadowMode()=0;sf::Invalidate(host);
    Check(died->load(),"shadow off releases fixed maps");
    host->ShadowMode()=1;
    summary<<"fixed-model,lifecycle-and-receiver-isolation,passed\n";
}

void FinalizeShared(const char* reason) {
    Hr(ownedDevice->BeginScene(),reason);
    sf::FinalizeDepth(host,true);
    Hr(ownedDevice->EndScene(),"complete shared depth pass");
}
void CheckSharedSampling(UINT size) {
    const auto shared=sf::ReadSamplingState(host);
    const auto native=sf::ReadNativeSamplingState(host);
    Check(shared.prefiltered&&!shared.enhanced&&shared.texture!=host->Renderer()->hdrTexture,
          "shared receiver uses prefiltered depth without applying another kernel");
    Check(shared.mapSize[0]==size&&shared.mapSize[1]==size&&shared.mapSize[2]==0&&shared.mapSize[3]==0,
          "shared output preserves actual coverage dimensions");
    Check(native.enhanced&&native.texture==host->Renderer()->hdrTexture&&!native.prefiltered,
          "native receiver keeps raw coverage for its reconstruction kernel");
    CheckSize(size,0);
    Check(EffectEnabled(),"native effect keeps its own raw-depth reconstruction enabled");
}
void ApiTests() {
    auto* renderer=host->Renderer();const UINT cap=HardwareLimit(ownedDevice);
    Check(cap>=8192, "acceptance device supports all requested 512..8192 size cases");
    host->ShadowFilterEnhanced()=true;host->ShadowMode()=2;
    // TargetScope is also used by camera layers and per-model maps. Its state
    // restoration remains required even though shared filtering has no fine pass.
    {
        sf::FineDepthTarget target;
        Hr(target.Ensure(ownedDevice,1,1024),"allocate independent detail scope fixture");
        ScopeTests(&target);
    }
    for(UINT coarse:{512u,1024u,2048u,4096u,8192u}) {
        CoarseFixture fixture(coarse);
        const auto before=allocationAttempts;
        sf::Invalidate(host);
        Check(sf::VisibleTexture(host)==renderer->hdrTexture,"new frame starts on current raw coverage");
        Check(!sf::Prepare(host,true)&&allocationAttempts==before,
              "coverage preparation neither reallocates density nor adds a caster pass");
        CheckSize(coarse,0);
        DeviceSnapshot saved(ownedDevice);
        FinalizeShared("filter initialized current-frame coverage");
        saved.Verify();
        CheckSharedSampling(coarse);
        const auto desc=TextureDesc(sf::VisibleTexture(host));
        Check(desc.Width==coarse&&desc.Height==coarse&&desc.Format==D3DFMT_R32F,
              "shared R32F allocation has exactly the coverage grid");
        Check(allocationAttempts==before+2,"new shared key allocates only scratch and output textures");
        auto died=Life(sf::VisibleTexture(host));
        sf::Invalidate(host);
        Check(sf::VisibleTexture(host)==renderer->hdrTexture,"invalidation never publishes last frame's filtered image");
        Check(!sf::Prepare(host,true),"next frame still requires no redundant caster target");
        FinalizeShared("filter next frame using retained allocation");
        Check(allocationAttempts==before+2,"unchanged frame reuses resources but regenerates contents");
        CheckSharedSampling(coarse);
        sf::Invalidate(host);
        Check(!sf::Prepare(host,false),"failed native pass cannot prepare filtered contents");
        FinalizeShared("verify failed native pass cannot publish a filtered frame");
        Check(sf::VisibleTexture(host)==renderer->hdrTexture&&allocationAttempts==before+2,
              "failed native pass keeps raw fallback and performs no allocation");
        sf::Prepare(host,true);FinalizeShared("recover current contents before toggle-off lifetime check");
        died=Life(sf::VisibleTexture(host));
        host->ShadowFilterEnhanced()=false;sf::Invalidate(host);
        Check(died->load()&&sf::VisibleTexture(host)==renderer->hdrTexture,
              "toggle off releases optional shared resources");
        Check(!EffectEnabled(),"toggle off selects original shader branch");
        host->ShadowFilterEnhanced()=true;sf::Prepare(host,true);
        FinalizeShared("restore shared resources after toggle");
        died=Life(sf::VisibleTexture(host));
        sf::ReleaseRenderer(renderer,true);
        Check(died->load()&&sf::VisibleTexture(host)==renderer->hdrTexture,
              "shutdown-style release forgets state and destroys shared output");
        summary<<"api,"<<coarse<<','<<coarse<<",passed\n";
    }
    {
        CoarseFixture fixture(512);
        sf::Prepare(host,true);FinalizeShared("prepare resource for capability checks");
        auto died=Life(sf::VisibleTexture(host));
        host->ShadowMode()=0;sf::Invalidate(host);
        Check(died->load()&&!sf::Prepare(host,true)&&!EffectEnabled(),
              "shadow off releases shared resources and bypasses enhancement");
        host->ShadowMode()=2;sf::Prepare(host,true);
        FinalizeShared("restore resources after shadow mode change");
        died=Life(sf::VisibleTexture(host));
        const int caps=renderer->shaderModelCaps;renderer->shaderModelCaps=2;sf::Invalidate(host);
        Check(died->load()&&!sf::Prepare(host,true)&&!EffectEnabled(),
              "SM2 capability bypasses optional resources and shader parameters");
        renderer->shaderModelCaps=caps;
    }
    probeAllocations=false;failOneAllocation=false;
}

using Draw=HRESULT(WINAPI*)(IDirect3DDevice9*,D3DPRIMITIVETYPE,INT,UINT,UINT,UINT,UINT);
Draw realDraw=nullptr;
bool observingFrame=false;
std::string frameTag;
struct Counts { unsigned shadowCoarse=0,shadowFine=0,visible=0,bad=0,fine=0,accessory=0,raw=0; } counts;
struct ShaderInfo { unsigned id=0; bool nativeShadow=false; };
std::unordered_map<IDirect3DPixelShader9*,ShaderInfo> shaders;
unsigned shaderSerial=0;
ShaderInfo Classify(IDirect3DPixelShader9* shader) {
    if(!shader)return {};
    auto found=shaders.find(shader);if(found!=shaders.end())return found->second;
    ShaderInfo info{++shaderSerial,false};
    UINT bytes=0;
    if(SUCCEEDED(shader->GetFunction(nullptr,&bytes))&&bytes) {
        std::vector<DWORD> code((bytes+3)/4);
        if(SUCCEEDED(shader->GetFunction(code.data(),&bytes))) {
            using Disassemble=HRESULT(WINAPI*)(const DWORD*,BOOL,LPCSTR,void**);
            const auto disassemble=reinterpret_cast<Disassemble>(GetProcAddress(d3dx::Get().module,"D3DXDisassembleShader"));
            void* text=nullptr;
            if(disassemble&&SUCCEEDED(disassemble(code.data(),FALSE,nullptr,&text))) {
                using Data=const char*(WINAPI*)(void*);using Size=DWORD(WINAPI*)(void*);
                const std::string assembly(EffectMethod<Data,3>(text)(text),EffectMethod<Size,4>(text)(text));
                static_cast<IUnknown*>(text)->Release();
                info.nativeShadow=assembly.find("MdsShadowMapSize")!=std::string::npos;
                std::ofstream file(output/("shader-"+std::to_string(info.id)+".txt"));file<<assembly;
            }
        }
    }
    shaders.emplace(shader,info);return info;
}
HRESULT WINAPI ObserveDraw(IDirect3DDevice9* device,D3DPRIMITIVETYPE type,INT base,
                           UINT min,UINT vertices,UINT start,UINT primitives) {
    if(!observingFrame)return realDraw(device,type,base,min,vertices,start,primitives);
    ComPtr<IDirect3DSurface9> target;D3DSURFACE_DESC rt{},sample{},coarse{},expected{};
    if(SUCCEEDED(device->GetRenderTarget(0,&target))&&target)target->GetDesc(&rt);
    ComPtr<IDirect3DBaseTexture9> texture;device->GetTexture(0,&texture);
    if(texture&&texture->GetType()==D3DRTYPE_TEXTURE)static_cast<IDirect3DTexture9*>(texture.Get())->GetLevelDesc(0,&sample);
    auto* renderer=host->Renderer();if(renderer->hdrTexture)renderer->hdrTexture->GetLevelDesc(0,&coarse);
    auto* visible=sf::VisibleTexture(host);if(visible)visible->GetLevelDesc(0,&expected);
    ComPtr<IDirect3DPixelShader9> shader;device->GetPixelShader(&shader);const auto info=Classify(shader.Get());
    const bool shadow=rt.Format==D3DFMT_R32F;
    // PMX materials without the receive-self-shadow flag deliberately bind
    // spriteTexture with the same shader. They are not shadow-map samples.
    const bool unshadowed = texture && SameObject(texture.Get(), renderer->spriteTexture);
    const bool nativeVisible=!shadow&&info.nativeShadow&&!unshadowed;
    const bool sharedVisible=!shadow&&!unshadowed&&sample.Format==D3DFMT_R32F;
    unsigned sharedTag=0x51444653,readTag=0;
    DWORD tagBytes=sizeof(readTag);
    const GUID sharedGuid={0x775d5621,0xd8a7,0x4d7f,{0x93,0x4f,0x6a,0x11,0x72,0x03,0x52,0x29}};
    bool sameShared=false;
    if(sharedVisible&&visible) {
        visible->SetPrivateData(sharedGuid,&sharedTag,sizeof sharedTag,0);
        sameShared=SUCCEEDED(texture->GetPrivateData(sharedGuid,&readTag,&tagBytes))&&readTag==sharedTag;
        visible->FreePrivateData(sharedGuid);
        if(!sameShared)++counts.bad;
    }
    const HRESULT result=realDraw(device,type,base,min,vertices,start,primitives);
    if(shadow) {
        if(rt.Width==coarse.Width)++counts.shadowCoarse;else ++counts.shadowFine;
    }
    if(nativeVisible) {
        ++counts.visible;
        if(host->ActiveRenderObject()==host->AccessorySlot(0))++counts.accessory;
        const UINT desired=host->ShadowFilterEnhanced()?SharedSize(coarse.Width,deviceLimit):coarse.Width;
        const bool fine=texture&&!SameObject(texture.Get(),renderer->hdrTexture);
        counts.fine+=fine;
        ComPtr<IDirect3DBaseTexture9> raw;
        const HRESULT rawResult=device->GetTexture(6,&raw);
        const bool rawBound=SUCCEEDED(rawResult)&&SameObject(raw.Get(),renderer->hdrTexture);
        counts.raw+=rawBound;
        if(FAILED(rawResult)||(host->ShadowFilterEnhanced()? !rawBound : raw!=nullptr))++counts.bad;
        if(FAILED(result)||sample.Format!=D3DFMT_R32F||sample.Width!=expected.Width||
           sample.Height!=expected.Height||sample.Width!=desired)++counts.bad;
    }
    draws<<frameTag<<','<<(shadow?"shadow":nativeVisible?"visible-native":sharedVisible?"visible-external":"other")<<','<<info.id<<','
         <<rt.Width<<','<<rt.Height<<','<<unsigned(rt.Format)<<','<<sample.Width<<','<<sample.Height<<','
         <<unsigned(sample.Format)<<','<<coarse.Width<<','<<expected.Width<<','<<long(result)<<','
         <<texture.Get()<<','<<visible<<','<<sameShared<<'\n';
    return result;
}

void ConfigureFrame(bool enhanced,int mode) {
    MSG message{};
    while(PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){TranslateMessage(&message);DispatchMessageW(&message);}
    host->EditMode()=ViewportEditMode::Camera;
    host->ShadowFilterEnhanced()=enhanced;host->ShadowMode()=mode;
    host->state.selfShadowEnabled=1;host->ShadowDistance()=mode==1?.005f:.001f;
    host->AdaptiveShadowResolution()=false;host->ShadowResolutionLimit()=4096;
    host->NativePhysicsOverridden()=true;host->PlaybackPhysicsMode()=0;
    host->DeltaTime()=1.f/30;host->state.messageSeen=10;
}
void Frame(bool enhanced,int mode,const char* tag) {
    frameTag=tag;counts={};
    ConfigureFrame(enhanced,mode);
    observingFrame=true;FrameDriver(host);observingFrame=false;
    Check(counts.shadowCoarse>0, "real scene casters drew into coarse R32F");
    Check(counts.visible>0, "actual visible native shadow shader draws were observed");
    Check(counts.accessory>0, "receiving X accessory uses the same correctly sized shadow map");
    Check(counts.bad==0, "actual visible DrawIndexedPrimitive sampled the expected production texture");
    if(enhanced)Check(counts.fine==counts.visible&&counts.raw==counts.visible,
        "same frame shares filtered depth on sampler 0 and raw native coverage on sampler 6");
    else Check(counts.fine==0&&counts.raw==0,"disabled filter uses raw shared map and clears private native sampler");
    std::printf("FRAME %s shadow_coarse=%u shadow_fine=%u visible=%u fine_bindings=%u errors=%u\n",
        tag,counts.shadowCoarse,counts.shadowFine,counts.visible,counts.fine,counts.bad);
    summary<<"frame,"<<tag<<','<<counts.visible<<','<<counts.fine<<','<<counts.bad<<"\n";draws.flush();summary.flush();
    ComPtr<IDirect3DSurface9> surface;
    Hr(ownedDevice->GetRenderTarget(0,&surface), "read frame output target");
    Hr(d3dx::Get().saveSurfaceToFileW((output/(std::string(tag)+".png")).c_str(),3,surface.Get(),nullptr,nullptr), "save actual frame evidence");
    Check(!IsWindowVisible(host->MainWindow()), "owned host remained hidden");
}
} // namespace

using DrawUp=HRESULT(WINAPI*)(IDirect3DDevice9*,D3DPRIMITIVETYPE,UINT,const void*,UINT);
DrawUp realUp=nullptr;
bool failUp=false;
HRESULT WINAPI UpProbe(IDirect3DDevice9* d,D3DPRIMITIVETYPE type,UINT count,const void* data,UINT stride) {
    if(d==ownedDevice&&failUp){failUp=false;return E_FAIL;}
    return realUp(d,type,count,data,stride);
}
void SharedChecks() {
    auto* renderer=host->Renderer();
    host->ShadowFilterEnhanced()=true;host->ShadowMode()=2;
    CoarseFixture fixture(512);
    sf::Invalidate(host);
    Check(!sf::Prepare(host,true),"shared prefilter consumes current coverage directly");
    FinalizeShared("warm shared resources before timing");
    DeviceSnapshot snapshot(ownedDevice);
    ComPtr<IDirect3DQuery9> start,end,frequency,disjoint;
    bool timing=SUCCEEDED(ownedDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP,&start))&&
        SUCCEEDED(ownedDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMP,&end))&&
        SUCCEEDED(ownedDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPFREQ,&frequency))&&
        SUCCEEDED(ownedDevice->CreateQuery(D3DQUERYTYPE_TIMESTAMPDISJOINT,&disjoint));
    Hr(ownedDevice->BeginScene(),"begin isolated shared depth preprocessing");
    if(timing){disjoint->Issue(D3DISSUE_BEGIN);frequency->Issue(D3DISSUE_END);start->Issue(D3DISSUE_END);}
    sf::FinalizeDepth(host,true);
    if(timing){end->Issue(D3DISSUE_END);disjoint->Issue(D3DISSUE_END);}
    Hr(ownedDevice->EndScene(),"end isolated shared depth preprocessing");
    snapshot.Verify();CheckSharedSampling(512);
    if(timing) {
        UINT64 a=0,b=0,f=0;BOOL invalid=TRUE;const auto until=GetTickCount64()+10000;
        HRESULT ready=S_FALSE;
        while((ready=end->GetData(&b,sizeof b,D3DGETDATA_FLUSH))==S_FALSE&&GetTickCount64()<until)Sleep(1);
        if(ready==S_OK&&start->GetData(&a,sizeof a,0)==S_OK&&frequency->GetData(&f,sizeof f,0)==S_OK&&
           disjoint->GetData(&invalid,sizeof invalid,0)==S_OK&&!invalid&&f)
            std::printf("SHARED_GPU warmed_two_pass_ms=%.6f note=single_isolated_timestamp_not_FPS\n",1000.*double(b-a)/double(f));
        else std::puts("SHARED_GPU timing unavailable");
    }
    sf::Invalidate(host);Check(sf::VisibleTexture(host)==renderer->hdrTexture,"frame invalidation cannot reuse prior prefiltered texture");
    sf::Prepare(host,true);
    auto** vt=*reinterpret_cast<void***>(ownedDevice);
    Check(MH_CreateHook(vt[83],&UpProbe,reinterpret_cast<void**>(&realUp))==MH_OK&&MH_EnableHook(vt[83])==MH_OK,"hook only owned DrawPrimitiveUP failure");
    {
        DeviceSnapshot failedSnapshot(ownedDevice);
        failUp=true;FinalizeShared("inject shared draw failure");
        failedSnapshot.Verify();
    }
    Check(!failUp,"injected draw failure consumed by shared pass");
    Check(sf::VisibleTexture(host)==renderer->hdrTexture,"failed shared draw publishes raw fallback, not old filtered frame");
    const unsigned afterDrawFailure=allocationAttempts;
    sf::Invalidate(host);sf::Prepare(host,true);FinalizeShared("verify draw failure cache");
    Check(allocationAttempts==afterDrawFailure&&sf::VisibleTexture(host)==renderer->hdrTexture,
          "shared draw failure stays cached for unchanged device and size");
    MH_DisableHook(vt[83]);MH_RemoveHook(vt[83]);
    sf::ReleaseRenderer(renderer);sf::Prepare(host,true);
    FinalizeShared("reset clears shared failure cache");CheckSharedSampling(512);
    sf::ReleaseRenderer(renderer);sf::Prepare(host,true);
    probeSize=512;probeAllocations=true;failOneAllocation=true;unsigned before=allocationAttempts;
    FinalizeShared("inject shared allocation failure");
    Check(!failOneAllocation&&allocationAttempts==before+1,"first shared R32F allocation safely failed");
    Check(sf::VisibleTexture(host)==renderer->hdrTexture,"allocation failure returns current raw depth");
    for(int i=0;i<3;++i) {
        sf::Invalidate(host);sf::Prepare(host,true);FinalizeShared("verify allocation failure cache");
    }
    Check(allocationAttempts==before+1&&sf::VisibleTexture(host)==renderer->hdrTexture,
          "allocation failure remains cached without repeat allocations");
    // Changing actual coverage identity/dimensions permits recovery without a reset.
    probeAllocations=false;
    ComPtr<IDirect3DTexture9> replacement;
    Hr(ownedDevice->CreateTexture(1024,1024,1,D3DUSAGE_RENDERTARGET,D3DFMT_R32F,D3DPOOL_DEFAULT,&replacement,nullptr),
       "create replacement coverage identity");
    renderer->hdrTexture=replacement.Get();renderer->renderTargetWidth=renderer->renderTargetHeight=1024;
    probeSize=1024;probeAllocations=true;sf::Invalidate(host);sf::Prepare(host,true);
    FinalizeShared("changed coverage key permits retry");
    Check(allocationAttempts==before+3,"changed coverage key allocates fresh scratch and output");
    CheckSharedSampling(1024);
    auto died=Life(sf::VisibleTexture(host));
    host->ShadowFilterEnhanced()=false;sf::Invalidate(host);
    Check(died->load()&&sf::VisibleTexture(host)==renderer->hdrTexture,"toggle off releases shared resources and returns native map");
    sf::ReleaseRenderer(renderer);renderer->hdrTexture=fixture.texture.Get();
    renderer->renderTargetWidth=renderer->renderTargetHeight=512;
    probeAllocations=false;failOneAllocation=false;
}

void SharedSizeChecks() {
    host->ShadowFilterEnhanced()=true;host->ShadowMode()=2;
    for(UINT coarse:{512u,1024u,2048u,4096u,8192u}) {
        CoarseFixture fixture(coarse);
        sf::Invalidate(host);auto* fine=sf::Prepare(host,true);
        if(fine)ClearFine(fine);
        const unsigned before=allocationAttempts;
        Hr(ownedDevice->BeginScene(),"begin shared size sample");sf::FinalizeDepth(host,true);Hr(ownedDevice->EndScene(),"end shared size sample");
        auto* visible=sf::VisibleTexture(host);D3DSURFACE_DESC desc{};
        Check(visible!=host->Renderer()->hdrTexture&&SUCCEEDED(visible->GetLevelDesc(0,&desc))&&desc.Width==SharedSize(coarse,deviceLimit),"shared filtered allocation uses current actual size, including capped coarse");
        CheckSharedSampling(coarse);
        Check(allocationAttempts==before+2,"shared size creates exactly scratch and final maps");
        sf::Invalidate(host);Check(sf::VisibleTexture(host)==host->Renderer()->hdrTexture,"resized shared frame starts invalid");
        fine=sf::Prepare(host,true);if(fine)ClearFine(fine);
        Hr(ownedDevice->BeginScene(),"begin repeated shared size sample");sf::FinalizeDepth(host,true);Hr(ownedDevice->EndScene(),"end repeated shared size sample");
        Check(allocationAttempts==before+2,"unchanged shared size reuses allocations without per-frame recreate");
        summary<<"shared-size,"<<coarse<<','<<desc.Width<<",passed\n";
    }
    sf::ReleaseRenderer(host->Renderer());
}

int wmain(int argc,wchar_t** argv) {
    std::setvbuf(stdout,nullptr,_IONBF,0);
    SetErrorMode(SEM_FAILCRITICALERRORS|SEM_NOGPFAULTERRORBOX);
    const bool fixedOnly=argc==6&&std::wcscmp(argv[5],L"--fixed-model-only")==0;
    if((argc!=5&&!fixedOnly)||std::wcscmp(argv[3],L"--mme")!=0||
       (std::wcscmp(argv[4],L"0")!=0&&std::wcscmp(argv[4],L"1")!=0)) {
        std::fwprintf(stderr,L"Usage: MikuMikuDance.exe model-without-FX.pmx new-output-directory --mme 0|1 [--fixed-model-only]\n");return 64;
    }
    HHOOK guard=nullptr;HMODULE systemD3d=nullptr;
    ComPtr<IDirect3D9> raw;ComPtr<IDirect3DDevice9> dummy;
    bool hooks=false,initializedHost=false;int exitCode=1;
    try {
        output=std::filesystem::absolute(argv[2]);
        Check(!std::filesystem::exists(output), "output directory is new; prior evidence will not be overwritten");
        std::filesystem::create_directories(output);
        draws.open(output/"draw-bindings.csv");summary.open(output/"summary.csv");
        draws<<"frame,pass,shader,rt_width,rt_height,rt_format,s0_width,s0_height,s0_format,coarse_width,expected_width,hresult,s0_pointer,visible_pointer,same_resource_tag\n";
        Check(bool(draws)&&bool(summary), "open evidence outputs");
        Check(MH_Initialize()==MH_OK, "initialize process-local hooks");hooks=true;
        Check(MH_CreateHook(&ShowWindow,&Hide,reinterpret_cast<void**>(&realShow))==MH_OK, "hook own window visibility");
        Check(MH_CreateHook(&MessageBoxA,&UnexpectedA,nullptr)==MH_OK&&MH_CreateHook(&MessageBoxW,&UnexpectedW,nullptr)==MH_OK, "reject initialization and runtime dialogs");
        Check(MH_EnableHook(MH_ALL_HOOKS)==MH_OK, "enable hidden guards");
        guard=SetWindowsHookExW(WH_CBT,Guard,nullptr,GetCurrentThreadId());Check(guard!=nullptr, "install current-thread hidden guard");
        host=new MMDApp;g_Block=host;host->state=MMDAppState{};host->InitDefaults();
        Check(InitMainWindowAndD3D(host,GetModuleHandleW(nullptr),SW_HIDE), "initialize real hidden production host");
        initializedHost=true;
        const bool mme=GetModuleHandleW(L"MMEffect.dll")!=nullptr;
        Check(mme==(argv[4][0]==L'1'), "actual MME presence matches explicit run mode");
        wchar_t modulePath[32768]{};
        if(mme)GetModuleFileNameW(GetModuleHandleW(L"MMEffect.dll"),modulePath,32768);
        std::printf("MME enabled=%d\n",mme);
        std::ofstream modules(output/"modules.txt");
        modules<<"MME enabled="<<mme<<"\n"<<std::filesystem::path(modulePath).u8string()<<"\n";
        Check(host->Renderer()->shaderModelCaps>=3, "production device exposes SM3");
        Check(std::filesystem::exists(argv[1]), "no-FX model fixture exists");
        wcscpy_s(host->EnvFileName(),256,argv[1]);LoadModelFile(host,argv[1],false);
        Check(host->ModelSlot(0)!=nullptr, "real model fixture loaded");
        // A receiving .x accessory shares the default effect with PMX draws.
        // It must use the same fine texture as the dimensions in that effect.
        const auto receiver=output/L"receiver.x";
        std::ofstream(receiver)<<R"(xof 0303txt 0032
Mesh Receiver {
4; -10;0;-10;, -10;0;10;, 10;0;10;, 10;0;-10;;
2; 3;0,1,2;, 3;0,2,3;;
MeshMaterialList { 1;2;0,0;; Material {0.6;0.6;0.6;1.0;;5.0;0.0;0.0;0.0;;0.1;0.1;0.1;;} }
}
)";
        LoadAccessoryFile(receiver.c_str());
        Check(host->AccessorySlot(0)!=nullptr, "receiving X accessory fixture loaded");
        host->AccessorySlot(0)->shadowEnabled=1;
        host->AccessoryKeys(0)[0].shadowEnabled=1;
        ownedDevice=host->Renderer()->device;
        deviceLimit=HardwareLimit(ownedDevice);
        auto** ownedTable=*reinterpret_cast<void***>(ownedDevice);
        createEntry=ownedTable[23];
        Check(MH_CreateHook(createEntry,&CreateTextureProbe,reinterpret_cast<void**>(&realCreateTexture))==MH_OK&&
              MH_EnableHook(createEntry)==MH_OK, "observe and selectively fail only owned-device fine allocations");

        if(fixedOnly) {
            ConfigureFrame(false,2);FrameDriver(host);
            Check(host->Renderer()->effect!=nullptr,"deferred host effect initialized");
            Hr(FxSetInt(host->Renderer()->effect,"MdsDetailEnabled",0),"production effect supports fixed model sampling");
            FixedModelTests();
        } else {
        wchar_t system[MAX_PATH]{};GetSystemDirectoryW(system,MAX_PATH);
        systemD3d=LoadLibraryW((std::filesystem::path(system)/L"d3d9.dll").c_str());Check(systemD3d!=nullptr, "load actual system D3D9");
        auto create=reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(GetProcAddress(systemD3d,"Direct3DCreate9"));Check(create!=nullptr, "resolve actual D3D9 factory");
        raw.Attach(create(D3D_SDK_VERSION));Check(raw!=nullptr, "create system D3D9 interface");
        D3DPRESENT_PARAMETERS pp{};pp.Windowed=TRUE;pp.SwapEffect=D3DSWAPEFFECT_DISCARD;pp.hDeviceWindow=host->MainWindow();
        pp.BackBufferWidth=pp.BackBufferHeight=32;pp.BackBufferFormat=D3DFMT_A8R8G8B8;
        Hr(raw->CreateDevice(0,D3DDEVTYPE_HAL,host->MainWindow(),D3DCREATE_HARDWARE_VERTEXPROCESSING,&pp,&dummy), "obtain actual driver draw entry");
        auto** table=*reinterpret_cast<void***>(dummy.Get());
        drawEntry=table[82];
        Check(MH_CreateHook(drawEntry,&ObserveDraw,reinterpret_cast<void**>(&realDraw))==MH_OK&&MH_EnableHook(drawEntry)==MH_OK, "audit final driver DrawIndexedPrimitive bindings");
        ConfigureFrame(false,2);FrameDriver(host); // Finish deferred model/viewport initialization.
        Frame(false,2,"disabled-before");
        ApiTests();
        SharedChecks();
        SharedSizeChecks();
        Frame(true,1,"enhanced-mode1");
        Frame(true,2,"enhanced-mode2");
        shaders.clear(); // Shader COM identities may be reused after device reset.
        Check(PostDeviceReset(host), "production reset succeeds with no retained optional default-pool resources");
        Check(sf::VisibleTexture(host)==host->Renderer()->hdrTexture, "reset invalidates prior fine image");
        Frame(true,2,"enhanced-after-reset");
        Frame(false,2,"disabled-after");
        }
        summary<<"checks,"<<checks<<",passed\n";summary.flush();exitCode=0;
    } catch(const std::exception& error) {
        std::fprintf(stderr,"FAIL shadow filter acceptance: %s\n",error.what());
    }
    observingFrame=probeAllocations=failOneAllocation=false;
    if(hooks&&createEntry)MH_DisableHook(createEntry);
    if(hooks&&drawEntry)MH_DisableHook(drawEntry);
    dummy.Reset();raw.Reset();
    if(host){if(initializedHost)ShutdownCleanup(host);delete host;host=nullptr;g_Block=nullptr;}
    ownedDevice=nullptr;
    if(guard)UnhookWindowsHookEx(guard);
    if(hooks){MH_DisableHook(MH_ALL_HOOKS);MH_Uninitialize();}
    if(systemD3d)FreeLibrary(systemD3d);
    std::printf("%s shadow_filter_tests checks=%u\n",exitCode?"FAIL":"PASS",checks);
    return exitCode;
}
