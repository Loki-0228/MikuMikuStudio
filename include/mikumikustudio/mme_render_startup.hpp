#pragma once
#include <mms/viewport_backend.h>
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
}
