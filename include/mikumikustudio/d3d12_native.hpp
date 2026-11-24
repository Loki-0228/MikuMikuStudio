#pragma once
#include <cstddef>
struct IDirect3DSurface9;
namespace mikumikustudio {

void EnableD3D12Cpu(bool enabled);
class MMDApp;
void EnableD3D12Native(bool enabled, bool validation = false);
bool RenderD3D12Native(MMDApp*,const float world[16]);
enum class D3D12ViewportResult { Unavailable, Deferred, Presented };
D3D12ViewportResult RenderD3D12Viewport(MMDApp*, const float world[16], bool interactive);
bool DeferBusyD3D12Viewport();
bool D3D12ViewportNeedsRetry();
bool D3D12PlaybackSampleHeld(MMDApp*);
// Shared route decision for the scene and AA controls; it creates no device.
bool D3D12NativeEligible(MMDApp*);
bool D3D12NativeNeedsFrame();
bool D3D12ViewportPassNeedsFrame();
enum class D3D12VideoSample { Inactive, Pending, Ready, Failed };
D3D12VideoSample RenderD3D12VideoSample(MMDApp*, const float world[16]);
bool D3D12VideoExportActive(MMDApp*) noexcept;
bool D3D12StillExportRequested(MMDApp*) noexcept;
// A zero pitch requests tightly packed bottom-up video. A nonzero pitch
// requests top-down BGRA for the image encoder's system-memory surface.
bool ReadD3D12VideoFrame(MMDApp*, void* bgra, std::size_t bytes, std::size_t topDownPitch = 0) noexcept;
bool ReadD3D12CaptureSurface(MMDApp*, IDirect3DSurface9*, int width, int height, bool showPreview);
void FinishD3D12VideoExport(MMDApp*) noexcept;
void InvalidateD3D12MaterialPreview() noexcept;
void ShutdownD3D12Native();
// Whether the native DX12 preview can present in this process. The viewport
// backend switch is disabled when this is false, so a machine without a usable
// D3D12 device cannot offer an unavailable backend.
bool D3D12NativeAvailable();
// Keep the preview device, pipelines and textures while another renderer owns
// the main window; ResumeD3D12Native is unnecessary because the next eligible
// frame resumes inside RenderD3D12Viewport.
void SuspendD3D12Native();
// Wait for submitted frames and drop the identity-derived caches only, keeping
// the device and pipelines for the next model frame.
void ForgetD3D12Model();
const char* D3D12NativeStatus();
bool WaitD3D12Native();
// Explicit test-only readback, never called by the production frame loop.
// Saves the scene and a separate <capturePath>.hud.bmp final display capture.
bool ValidateD3D12Native(const wchar_t* capturePath);
}
