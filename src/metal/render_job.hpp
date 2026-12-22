#pragma once

#include "offscreen.hpp"
#include "core/draw_list.hpp"

namespace mikumikustudio::metal {

class RenderJob {
public:
    RenderJob(const core::Model&, std::uint32_t width, std::uint32_t height);
    std::string DeviceName() const { return pass_.DeviceName(); }
    core::Image Render(const core::Pose& pose, const core::CameraPose& camera) {
        const auto wvp = mesh_.Prepare(pose, camera);
        return pass_.Render(mesh_.Vertices(), mesh_.Indices(), mesh_.OpaqueCount(), wvp);
    }
private:
    core::DrawList mesh_;
    Offscreen pass_;
};

} // namespace mikumikustudio::metal
