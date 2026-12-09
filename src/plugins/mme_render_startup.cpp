#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include "common.hpp"
#include "../app/settings_json.hpp"

namespace mikumikustudio::plugins {
namespace {
constexpr char viewportBackendSection[] = "viewportBackend";
bool dx9Locked = false;
bool dx9Preferred = false;
thread_local bool dx9ViewportFrame = false;
}
void SelectMmeRenderBackend(bool preferDx12) noexcept {
    dx9Locked = !preferDx12;
    dx9Preferred = false;
    try {
        Json settings;
        system_settings::Result read;
        if (settings_json::Read(viewportBackendSection, settings, read))
            dx9Preferred = settings_json::Bool(settings, "preferDx9", false);
    } catch (...) {}
}
Dx9ViewportFrameScope::Dx9ViewportFrameScope(IDirect3DDevice9* device) noexcept
    : previous_(dx9ViewportFrame) {
    dx9ViewportFrame = device != nullptr;
}
Dx9ViewportFrameScope::~Dx9ViewportFrameScope() noexcept {
    dx9ViewportFrame = previous_;
}
bool Dx9ViewportFallbackActive() noexcept {
    return dx9ViewportFrame || dx9Locked || dx9Preferred;
}
MmsResult QueryViewportBackendPreference(MmsViewportBackendPreferenceV1* out) noexcept {
    if (!Valid(out)) return MMS_E_ARGUMENT;
    // Lock the switch when this process has no usable native DX12 preview, so
    // the assignment window greys out "切换到 DX12".  The struct layout stays
    // unchanged for plugins built against the current SDK.
    const bool dx12Available = mikumikustudio::D3D12NativeAvailable();
    *out = {Header<MmsViewportBackendPreferenceV1>(), dx9Locked || dx9Preferred,
        0,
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
}
