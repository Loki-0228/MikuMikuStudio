#pragma once

#include <vulkan/vulkan.h>
#include <QVulkanWindow>
#include "mikumikustudio/core_camera.hpp"

#include <cstdint>
#include <functional>
#include <memory>

namespace mikumikustudio::desktop {

class Viewport final : public QVulkanWindow {
public:
    Viewport() = default;
    ~Viewport() override;
    void ReleaseSurface();

    std::function<void(const QString&)> onError;
    std::function<void(float dx, float dy, float wheel)> onOrbit;

    void SetScene(std::shared_ptr<const core::Model> model, std::shared_ptr<const core::Pose> pose,
                  const core::CameraPose& camera);
    std::uint64_t DrawCount() const { return drawCount_; }
    // Borrow only for a synchronous evaluation on the GUI thread.
    core::VertexSkinner* Skinner() const;

private:
    class Renderer;
    QVulkanWindowRenderer* createRenderer() override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void wheelEvent(QWheelEvent*) override;

    Renderer* renderer_ = nullptr; // Owned by QVulkanWindow.
    std::shared_ptr<const core::Model> model_;
    std::shared_ptr<const core::Pose> pose_;
    core::CameraPose camera_;
    std::uint64_t drawCount_ = 0;
    QPointF lastPosition_;
    bool dragging_ = false;
};

} // namespace mikumikustudio::desktop
