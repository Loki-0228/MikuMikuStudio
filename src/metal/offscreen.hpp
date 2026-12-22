#pragma once

#include "mikumikustudio/draw_scene.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace mikumikustudio::metal {

// One synchronous offscreen job. The caller serializes Render calls and
// supplies the UTF-8 path to the offline-compiled scene.metallib.
class Offscreen {
public:
    Offscreen(std::uint32_t width, std::uint32_t height, const std::string& libraryPath);
    ~Offscreen();
    Offscreen(const Offscreen&) = delete;
    Offscreen& operator=(const Offscreen&) = delete;

    std::string DeviceName() const;
    // Opaque triangles followed by the outline shell and sorted transparency.
    core::Image Render(const std::vector<core::DrawVertex>& vertices,
                       const std::vector<std::uint32_t>& indices,
                       std::uint32_t opaqueIndices, const core::Matrix& wvp);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace mikumikustudio::metal
