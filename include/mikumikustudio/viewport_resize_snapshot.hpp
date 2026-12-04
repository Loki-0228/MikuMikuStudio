#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>

struct IDirect3DDevice9;
namespace mikumikustudio {
class MMDApp;
namespace viewport_resize_snapshot {
// Sample on the editor UI thread. Compare deltas across frames or a gesture.
struct Statistics {
    std::uint64_t gpuCopies{}, resolves{}, cpuReadbacks{};
};
Statistics Counters(MMDApp* app) noexcept;
// Call on the editor UI thread around the final, windowed D3D9 presentation.
void Prepare(MMDApp* app, IDirect3DDevice9* device, const RECT& frame) noexcept;
// Returns true when the windowed non-COPY implicit chain needed a separate
// cropped presentation. In that case result is the actual swap-chain HRESULT.
bool PresentPrepared(MMDApp* app, const RECT& target, HRESULT& result) noexcept;
void Commit(MMDApp* app, bool success) noexcept;
// Copy the last frame to a windowed COPY swap chain once at drag entry.
// Present and Paint take client coordinates of the same editor window.
bool Capture(MMDApp* app) noexcept;
bool Ready(MMDApp* app) noexcept;
bool Present(MMDApp* app, const RECT& target) noexcept;
bool Paint(MMDApp* app, HDC dc, const RECT& target) noexcept;
void DiscardFrozen(MMDApp* app) noexcept;
void ResetDevice(MMDApp* app) noexcept;
void Clear(MMDApp* app) noexcept;
}
}
