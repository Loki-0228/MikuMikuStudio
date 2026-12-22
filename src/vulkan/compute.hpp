#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

namespace mikumikustudio::vulkan {
struct DeviceView;

// One synchronous, reusable compute pipeline. The embedded SPIR-V entry
// "main" uses 64 lanes per group, a uint32 count push constant and three
// storage buffers at set 0 bindings 0, 1 (inputs) and 2 (output).
class Compute {
public:
    // An empty device selects the preferred compute-capable adapter.
    Compute(const std::uint32_t* spirv, std::size_t words, const std::string& device = {},
            bool graphics = false);
    // A window owns the borrowed logical device and serializes its graphics queue.
    Compute(const std::uint32_t* spirv, std::size_t words, DeviceView borrowed);
    ~Compute();
    Compute(const Compute&) = delete;
    Compute& operator=(const Compute&) = delete;

    const std::string& DeviceName() const noexcept;
    std::string DeviceInfo() const;
    bool Software() const noexcept;
    DeviceView View() const noexcept;

    // The caller validates the shader-specific element strides and indices.
    // A zero count is a no-op. Failure throws without publishing any bytes.
    void Run(const void* vertices, std::size_t vertexBytes,
             const void* bones, std::size_t boneBytes,
             void* output, std::size_t outputBytes, std::uint32_t count);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mikumikustudio::vulkan
