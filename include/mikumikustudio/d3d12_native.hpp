#pragma once
namespace mikumikustudio {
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
void ShutdownD3D12Native();
const char* D3D12NativeStatus();
bool WaitD3D12Native();
// Explicit test-only readback, never called by the production frame loop.
// Saves the scene and a separate <capturePath>.hud.bmp final display capture.
bool ValidateD3D12Native(const wchar_t* capturePath);
}
