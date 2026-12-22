#pragma once
#include "mikumikustudio/gpu_model.hpp"
#include <array>
#include <memory>
#include <vector>

namespace mikumikustudio {
// Host-only stock scene views. They consume the current pose on the primary
// queue. No independent evaluation, plugin effects or additional presentation.
struct D3D12SceneView {
    std::uint64_t id = 0;
    unsigned width = 0, height = 0;
    float world[16]{}, view[16]{}, projection[16]{};
    GpuOutlineView eye{};
    // Limit the requested BGRA8 image. Working buffers and retained images
    // consume the device's memory budget separately.
    std::uint64_t maximumImageBytes = UINT64_MAX;
    // Independent of preview AA. Request 1, 2, 4 or 8 samples. Unsupported
    // modes reject the auxiliary group. Consumers always receive resolved BGRA.
    unsigned samples = 1;
    // Use a stock shadow pass fitted to this camera when scene shadows are enabled.
    bool selfShadow = false;
    // Project scene casters onto the floor with this view's depth and stencil.
    bool groundShadow = false;
    // Logical per-view bytes for sorted indices, depth keys and their readback.
    // Excludes allocation alignment and the primary viewport's share.
    std::uint64_t maximumSortBytes = UINT64_MAX;
};

struct D3D12SceneImage {
    std::uint64_t id, deviceGeneration, frameSerial, physicsStep;
    double seconds;
    unsigned width, height;
    // BGRA8. Color and optional previous color are borrowed SRVs in
    // PIXEL_SHADER_RESOURCE | NON_PIXEL_SHADER_RESOURCE. Restore after use.
    ID3D12Resource* color;
    ID3D12Resource* previousColor;
    const float* worldViewProjection;
    const float* previousWorldViewProjection;
    ID3D12GraphicsCommandList* commands;
};

using D3D12SceneConsumer = bool (*)(void*, const D3D12SceneImage&);

// An immutable host image. A successful batch publishes all requested views
// together. A rejected batch leaves the caller's previous leases untouched.
struct D3D12SceneLease {
    std::uint64_t id, deviceGeneration, frameSerial, scene, revision, physicsStep, reset;
    double seconds;
    unsigned width, height, samples;
    bool selfShadow, groundShadow;
    std::array<float, 16> worldViewProjection;
    virtual ~D3D12SceneLease() = default;
    // Read-only SRV on the producing queue. Keep the lease through the last
    // consumer fence. Never use it on another device generation.
    virtual ID3D12Resource* ReadyColor(std::uint64_t currentDeviceGeneration) const noexcept = 0;
    // Tightly packed, top-down BGRA8. No wait or partial writes if unavailable.
    virtual bool CopyBgra(std::vector<std::uint8_t>& bytes) const = 0;
};
struct D3D12SceneCapture {
    bool readback = false;
    std::vector<std::shared_ptr<const D3D12SceneLease>> images;
    // Allow an interactive preview to defer presentation while the queue is busy.
    bool nonblocking = false;
    // Host test seam. A failure skips Present, success still presents normally.
    long (*presentFailureForTesting)(void* context, unsigned flags) noexcept = nullptr;
    void* presentTestContext = nullptr;
};

// Call on the window thread. The callback records commands only. Returning false discards the auxiliary
// lists together, preserving the primary presentation and prior camera images.
// Publish results only on success. Present can fail after GPU submission, so
// keep consumer resources alive until queue completion even on a false return.
// Wait before mapping explicit readbacks.
bool RenderD3D12SceneViews(MMDApp*, const float world[16], const D3D12SceneView* views,
                          std::size_t count, D3D12SceneConsumer, void* user,
                          D3D12SceneCapture* capture = nullptr);
} // namespace mikumikustudio
