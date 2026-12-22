#pragma once
#include <cstddef>
#include <string>
#include <vector>
struct IDirect3DSurface9;
namespace mikumikustudio {
namespace deformed_mesh_capture { struct Mesh; }

void EnableD3D12Cpu(bool enabled);
class MMDApp;
void EnableD3D12Native(bool enabled, bool validation = false);
bool RenderD3D12Native(MMDApp*,const float world[16]);
enum class D3D12ViewportResult { Unavailable, Deferred, Presented };
struct FrameCameraMatrices {
    float world[16], view[16], projection[16];
};
D3D12ViewportResult RenderD3D12Viewport(MMDApp*, const FrameCameraMatrices&, bool interactive);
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
// The mapped top-down BGRA pixels are valid only during the callback.
struct D3D12VideoFrame {
    const void* pixels;
    std::size_t pitch, bytes;
    unsigned width, height, output;
};
using D3D12VideoConsumer = bool (*)(void*, const D3D12VideoFrame&);
bool ConsumeD3D12VideoFrames(MMDApp*, bool drain, D3D12VideoConsumer, void*) noexcept;
bool D3D12VideoPreviewFallbackDue(MMDApp*) noexcept;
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
// Synchronous DX12 mesh readback for baking and ABC export.
void BeginD3D12MeshCapture(bool selectedOnly);
void BeginD3D12MeshCaptureFrame();
bool ReadD3D12MeshCapture(std::vector<deformed_mesh_capture::Mesh>& nativeMeshes,
                          std::vector<deformed_mesh_capture::Mesh>& renderedMeshes,
                          std::string& error);
void EndD3D12MeshCapture() noexcept;
bool D3D12MeshCaptureActive() noexcept;
}
