#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include "common.hpp"
#include "../app/settings_json.hpp"
#include <d3d9on12.h>
#include <map>

namespace mikumikustudio::plugins {
namespace {
using BridgeSwitch = BOOL (WINAPI*)(BOOL);
BridgeSwitch bridgeSwitch = nullptr;
DWORD startupThread = 0;
std::map<std::string, std::string> startupErrors;
MmsMmeOn12StatusV1 state{Header<MmsMmeOn12StatusV1>(), MMS_MME_BACKEND_D3D9ON12};
constexpr char viewportBackendSection[] = "viewportBackend";
bool dx9Locked = false;
bool dx9Preferred = false;
thread_local bool dx9ViewportFrame = false;
}
void SelectMmeRenderBackend(bool preferDx12) noexcept {
    startupThread = GetCurrentThreadId();
    dx9Locked = !preferDx12;
    dx9Preferred = false;
    try {
        Json settings;
        system_settings::Result read;
        if (settings_json::Read(viewportBackendSection, settings, read))
            dx9Preferred = settings_json::Bool(settings, "preferDx9", false);
    } catch (...) {}
    state.requestedBackend = (dx9Locked || dx9Preferred) ? MMS_MME_BACKEND_DX9 : MMS_MME_BACKEND_D3D9ON12;
}
Dx9ViewportFrameScope::Dx9ViewportFrameScope(IDirect3DDevice9* device) noexcept
    : previous_(dx9ViewportFrame) {
    dx9ViewportFrame = false;
    if (!device) return;
    IDirect3DDevice9On12* interop = nullptr;
    const auto result = device->QueryInterface(IID_PPV_ARGS(&interop));
    if (interop) interop->Release();
    // A successful On12 query must not be exposed as native DX9. Unexpected
    // device errors also leave the scoped native-DX9 dispatcher disabled.
    dx9ViewportFrame = result == E_NOINTERFACE;
}
Dx9ViewportFrameScope::~Dx9ViewportFrameScope() noexcept {
    dx9ViewportFrame = previous_;
}
bool Dx9ViewportFallbackActive() noexcept {
    return dx9ViewportFrame || dx9Locked ||
        (dx9Preferred && state.actualBackend != MMS_MME_BACKEND_D3D9ON12);
}
MmsResult QueryViewportBackendPreference(MmsViewportBackendPreferenceV1* out) noexcept {
    if (!Valid(out)) return MMS_E_ARGUMENT;
    // Lock the switch when this process has no usable native DX12 preview, so
    // the assignment window greys out "切换到 DX12".  The struct layout stays
    // unchanged for plugins built against the current SDK.
    const bool dx12Available = mikumikustudio::D3D12NativeAvailable();
    *out = {Header<MmsViewportBackendPreferenceV1>(), dx9Locked || dx9Preferred,
        dx9Preferred && state.actualBackend == MMS_MME_BACKEND_D3D9ON12,
        static_cast<uint32_t>(dx9Locked || !dx12Available)};
    return MMS_OK;
}
MmsResult SetDx9ViewportPreference(bool preferDx9) noexcept {
    if (dx9Locked) return MMS_E_UNSUPPORTED;
    if (preferDx9 == dx9Preferred) return MMS_OK;
    const auto body = preferDx9 ? "{\"preferDx9\":true}" : "{\"preferDx9\":false}";
    if (system_settings::WriteSection(viewportBackendSection, body) != system_settings::Result::Ok)
        return MMS_E_FAILED;
    dx9Preferred = preferDx9;
    return MMS_OK;
}
void ConfigureMmeRenderStartup(bool enabled, bool loaded, HMODULE bridge) noexcept {
    startupThread = GetCurrentThreadId();
    state.startupRequestEnabled = enabled; state.mmeLoaded = loaded;
    if (state.requestedBackend == MMS_MME_BACKEND_DX9) { state.reason = MMS_MME_ON12_EXPLICIT_DX9; return; }
    if (!enabled) { state.reason = MMS_MME_ON12_NO_REQUEST; return; }
    if (!loaded) { state.reason = MMS_MME_ON12_MME_UNAVAILABLE; return; }
    const auto configure = bridge ? reinterpret_cast<BridgeSwitch>(GetProcAddress(bridge, "MMSSetMmeDx12PatchEnabled")) : nullptr;
    if (!configure || !configure(TRUE)) { state.reason = MMS_MME_ON12_BRIDGE_UNAVAILABLE; return; }
    bridgeSwitch = configure; state.bridgeSupported = 1; state.reason = MMS_MME_ON12_PENDING;
}
bool MmeOn12Attempting() noexcept { return bridgeSwitch != nullptr; }
bool FallBackMmeOn12(uint32_t reason) noexcept {
    if (bridgeSwitch && !bridgeSwitch(FALSE)) { state.reason = MMS_MME_ON12_DISABLE_FAILED; return false; }
    bridgeSwitch = nullptr; state.actualBackend = MMS_MME_BACKEND_UNAVAILABLE; state.reason = reason; return true;
}
bool ConfirmMmeOn12Device(IDirect3DDevice9* device) noexcept {
    if (!bridgeSwitch || !device) return false;
    IDirect3DDevice9On12* interop = nullptr;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&interop))) || !interop) return false;
    ID3D12Device* gpu = nullptr;
    const auto result = interop->GetD3D12Device(IID_PPV_ARGS(&gpu));
    interop->Release();
    if (FAILED(result) || !gpu) return false;
    gpu->Release(); state.actualBackend = MMS_MME_BACKEND_D3D9ON12; state.reason = MMS_MME_ON12_ACTIVE; return true;
}
void RecordMmeDx9Device() noexcept {
    if (!bridgeSwitch) state.actualBackend = state.mmeLoaded ? MMS_MME_BACKEND_DX9 : MMS_MME_BACKEND_UNAVAILABLE;
}
MmsMmeOn12StatusV1 MmeRenderStatus() noexcept { return state; }
const char* MmeRenderReason() noexcept {
    switch (state.reason) {
    case MMS_MME_ON12_ACTIVE: return "D3D12 active via D3D9On12 (shared host/MME device)";
    case MMS_MME_ON12_EXPLICIT_DX9: return "DX9 selected explicitly";
    case MMS_MME_ON12_NO_REQUEST: return "DX9: no enabled mme-d3d9on12 startup request";
    case MMS_MME_ON12_MME_UNAVAILABLE: return "DX9: original MME did not load";
    case MMS_MME_ON12_BRIDGE_UNAVAILABLE: return "DX9 fallback: loaded MME bridge does not support D3D9On12";
    case MMS_MME_ON12_FACTORY_FAILED: return "DX9 fallback: D3D9On12 factory creation failed";
    case MMS_MME_ON12_DEVICE_FAILED: return "DX9 fallback: D3D9On12 device creation failed";
    case MMS_MME_ON12_CONFIRMATION_FAILED: return "DX9 fallback: device did not expose D3D9On12";
    case MMS_MME_ON12_DISABLE_FAILED: return "startup aborted: bridge could not restore DX9";
    default: return "D3D9On12 pending device confirmation";
    }
}
void RecordMmeStartupError(const std::string& id, const std::string& message) { startupErrors[id] = message; }
std::string MmeStartupErrors() {
    std::string text;
    for (const auto& error : startupErrors) { if (text.size() > 12000) break; text += error.first + ": " + error.second + "\n\n"; }
    return text;
}
MmsMmeOn12ApiV1 MmeOn12Api() noexcept {
    MmsMmeOn12ApiV1 api{Header<MmsMmeOn12ApiV1>(), nullptr};
    api.query = [](void*, MmsMmeOn12StatusV1* out) -> MmsResult {
        if (!Valid(out)) return MMS_E_ARGUMENT;
        if (startupThread && GetCurrentThreadId() != startupThread) return MMS_E_THREAD;
        *out = state; return MMS_OK;
    };
    return api;
}
}
