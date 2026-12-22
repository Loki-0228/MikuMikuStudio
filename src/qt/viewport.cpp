#include "viewport.hpp"
#include "vulkan/render_job.hpp"
#include "vulkan/skinning.hpp"

#include <QMouseEvent>
#include <QPlatformSurfaceEvent>
#include <QScopeGuard>
#include <QWheelEvent>
#include <array>
#include <exception>
#include <stdexcept>
#include <utility>

namespace mikumikustudio::desktop {

class Viewport::Renderer final : public QVulkanWindowRenderer {
public:
    explicit Renderer(Viewport& window) : window_(window) {}

    core::VertexSkinner* Skinner() const { return lost_ ? nullptr : skinning_.get(); }

    void initResources() override {
        lost_ = false;
        gpu_ = {window_.physicalDevice(), window_.device(), window_.graphicsQueue(),
                window_.graphicsQueueFamilyIndex()};
        try {
            skinning_ = std::make_unique<vulkan::Skinning>(gpu_);
        } catch (const std::exception& error) {
            Report(QString::fromUtf8(error.what()));
        }
    }

    void initSwapChainResources() override try {
        // Qt waits on image acquisition at COLOR_ATTACHMENT_OUTPUT. The first
        // layout transition must follow that wait. Also order reuse of the
        // single depth image across different swap-chain image indices.
        if (window_.sampleCountFlagBits() != VK_SAMPLE_COUNT_1_BIT)
            throw std::runtime_error("The viewport requires single-sample attachments");
        VkAttachmentDescription targets[2]{};
        for (auto& target : targets) {
            target.samples = VK_SAMPLE_COUNT_1_BIT;
            target.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            target.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            target.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            target.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            target.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        }
        targets[0].format = window_.colorFormat();
        targets[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        targets[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        targets[1].format = window_.depthStencilFormat();
        targets[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const VkAttachmentReference depth{1, targets[1].finalLayout};
        VkSubpassDescription draw{};
        draw.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        draw.colorAttachmentCount = 1;
        draw.pColorAttachments = &color;
        draw.pDepthStencilAttachment = &depth;
        VkSubpassDependency acquire{};
        acquire.srcSubpass = VK_SUBPASS_EXTERNAL;
        acquire.dstSubpass = 0;
        acquire.srcStageMask = acquire.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        acquire.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        acquire.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo spec{};
        spec.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        spec.attachmentCount = 2;
        spec.pAttachments = targets;
        spec.subpassCount = 1;
        spec.pSubpasses = &draw;
        spec.dependencyCount = 1;
        spec.pDependencies = &acquire;
        VkRenderPass pass{};
        if (vkCreateRenderPass(gpu_.device, &spec, nullptr, &pass) != VK_SUCCESS)
            throw std::runtime_error("Cannot create viewport render pass");
        pass_ = pass;
        const auto size = window_.swapChainImageSize();
        VkFramebufferCreateInfo frame{};
        frame.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        frame.renderPass = pass_;
        frame.width = std::uint32_t(size.width());
        frame.height = std::uint32_t(size.height());
        frame.layers = 1;
        frame.attachmentCount = 2;
        framebuffers_.reserve(window_.swapChainImageCount());
        for (int i = 0; i < window_.swapChainImageCount(); ++i) {
            const VkImageView views[]{window_.swapChainImageView(i), window_.depthStencilImageView()};
            frame.pAttachments = views;
            VkFramebuffer result{};
            if (vkCreateFramebuffer(gpu_.device, &frame, nullptr, &result) != VK_SUCCESS)
                throw std::runtime_error("Cannot create viewport framebuffer");
            framebuffers_.push_back(result);
        }
    } catch (const std::exception& e) {
        releaseSwapChainResources();
        Report(QString::fromUtf8(e.what()));
    }

    void releaseSwapChainResources() override {
        // Qt has waited for the device. A new swap chain can change the
        // physical extent, render pass and number of concurrent frames.
        inFlight_ = {};
        active_.reset();
        boundModel_.reset();
        for (auto target : framebuffers_) vkDestroyFramebuffer(gpu_.device, target, nullptr);
        framebuffers_.clear();
        if (pass_) vkDestroyRenderPass(gpu_.device, pass_, nullptr);
        pass_ = VK_NULL_HANDLE;
    }

    void releaseResources() override {
        releaseSwapChainResources();
        skinning_.reset();
        gpu_ = {};
    }

    void logicalDeviceLost() override {
        lost_ = true;
        Report(QStringLiteral("Vulkan logical device lost"));
    }

    void physicalDeviceLost() override {
        lost_ = true;
        Report(QStringLiteral("Vulkan physical device lost"));
    }

    void startNextFrame() override {
        const auto ready = qScopeGuard([this] { window_.frameReady(); });
        const auto commands = window_.currentCommandBuffer();
        const auto size = window_.swapChainImageSize();
        const auto pass = pass_;
        const auto image = std::size_t(window_.currentSwapChainImageIndex());
        if (lost_ || !commands || !pass || size.isEmpty() || image >= framebuffers_.size()) return;
        VkClearValue clear[2]{};
        clear[0].color = {{.25f, .25f, .25f, 1.f}};
        clear[1].depthStencil.depth = 1.f;
        VkRenderPassBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        begin.renderPass = pass;
        begin.framebuffer = framebuffers_[image];
        begin.renderArea.extent = {std::uint32_t(size.width()), std::uint32_t(size.height())};
        begin.clearValueCount = 2;
        begin.pClearValues = clear;
        vkCmdBeginRenderPass(commands, &begin, VK_SUBPASS_CONTENTS_INLINE);
        const auto end = qScopeGuard([commands] { vkCmdEndRenderPass(commands); });

        // Qt recycles a frame slot only after its previous submission.
        // A model switch can leave older jobs alive in the other slots.
        const auto slot = std::uint32_t(window_.currentFrame());
        inFlight_[slot].reset();
        if (!Skinner() || !window_.model_ || !window_.pose_) {
            active_.reset();
            boundModel_.reset();
            return;
        }
        try {
            if (boundModel_ != window_.model_) {
                active_ = std::make_shared<vulkan::RenderJob>(gpu_, *window_.model_, begin.renderArea.extent.width,
                    begin.renderArea.extent.height, pass, std::uint32_t(window_.concurrentFrameCount()));
                boundModel_ = window_.model_;
            }
            active_->Record(commands, slot, *window_.pose_, window_.camera_);
            inFlight_[slot] = active_;
            ++window_.drawCount_;
        } catch (const std::exception& error) {
            Report(QString::fromUtf8(error.what()));
        }
    }

private:
    void Report(QString message) {
        // Finish recording before a UI callback can open a dialog or close the window.
        QMetaObject::invokeMethod(&window_, [window = &window_, message = std::move(message)] {
            if (window->onError) window->onError(message);
        }, Qt::QueuedConnection);
    }

    Viewport& window_;
    vulkan::DeviceView gpu_{};
    VkRenderPass pass_ = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> framebuffers_;
    std::unique_ptr<vulkan::Skinning> skinning_;
    std::shared_ptr<const core::Model> boundModel_;
    std::shared_ptr<vulkan::RenderJob> active_;
    std::array<std::shared_ptr<vulkan::RenderJob>, QVulkanWindow::MAX_CONCURRENT_FRAME_COUNT> inFlight_;
    bool lost_ = false;
};

Viewport::~Viewport() {
    ReleaseSurface();
}

void Viewport::ReleaseSurface() {
    if (!handle()) return;
    // Wayland tears down the native surface during hide, before destroy()
    // delivers its platform event. Retire Vulkan resources while it exists.
    if (isValid()) {
        QPlatformSurfaceEvent retiring(QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed);
        QVulkanWindow::event(&retiring);
        renderer_ = nullptr;
    }
    destroy();
}

QVulkanWindowRenderer* Viewport::createRenderer() {
    renderer_ = new Renderer(*this);
    return renderer_;
}

core::VertexSkinner* Viewport::Skinner() const {
    return renderer_ ? renderer_->Skinner() : nullptr;
}

void Viewport::SetScene(std::shared_ptr<const core::Model> model, std::shared_ptr<const core::Pose> pose,
                        const core::CameraPose& camera) {
    model_ = std::move(model);
    pose_ = std::move(pose);
    camera_ = camera;
    requestUpdate();
}

void Viewport::mousePressEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return QVulkanWindow::mousePressEvent(event);
    lastPosition_ = event->position();
    dragging_ = true;
    event->accept();
}

void Viewport::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() != Qt::LeftButton) return QVulkanWindow::mouseReleaseEvent(event);
    dragging_ = false;
    event->accept();
}

void Viewport::mouseMoveEvent(QMouseEvent* event) {
    if (!dragging_ || !(event->buttons() & Qt::LeftButton)) return QVulkanWindow::mouseMoveEvent(event);
    const auto delta = event->position() - lastPosition_;
    lastPosition_ = event->position();
    event->accept();
    if (onOrbit && !delta.isNull()) onOrbit(float(delta.x()), float(delta.y()), 0.f);
}

void Viewport::wheelEvent(QWheelEvent* event) {
    const auto angle = event->angleDelta().y();
    if (!onOrbit || !angle) return QVulkanWindow::wheelEvent(event);
    event->accept();
    onOrbit(0.f, 0.f, float(angle) / 120.f);
}

} // namespace mikumikustudio::desktop
