#pragma once
#include <mms/mme_on12.h>
#include <mms/viewport_backend.h>
#include <Windows.h>
#include <string>
struct IDirect3DDevice9;
namespace mikumikustudio::plugins {
void SelectMmeRenderBackend(bool preferDx12) noexcept;
bool Dx9ViewportFallbackActive() noexcept;
// The committed route for this frame, independent of the saved backend preference.
class Dx9ViewportFrameScope final {
public:
    explicit Dx9ViewportFrameScope(IDirect3DDevice9*) noexcept;
    ~Dx9ViewportFrameScope() noexcept;
    Dx9ViewportFrameScope(const Dx9ViewportFrameScope&) = delete;
    Dx9ViewportFrameScope& operator=(const Dx9ViewportFrameScope&) = delete;
private:
    bool previous_ = false;
};
MmsResult QueryViewportBackendPreference(MmsViewportBackendPreferenceV1*) noexcept;
MmsResult SetDx9ViewportPreference(bool preferDx9) noexcept;
void ConfigureMmeRenderStartup(bool requestEnabled, bool mmeLoaded, HMODULE bridge) noexcept;
bool MmeOn12Attempting() noexcept;
bool FallBackMmeOn12(uint32_t reason) noexcept;
bool ConfirmMmeOn12Device(IDirect3DDevice9*) noexcept;
void RecordMmeDx9Device() noexcept;
MmsMmeOn12StatusV1 MmeRenderStatus() noexcept;
MmsMmeOn12ApiV1 MmeOn12Api() noexcept;
const char* MmeRenderReason() noexcept;
void RecordMmeStartupError(const std::string& id, const std::string& message);
std::string MmeStartupErrors();
}
