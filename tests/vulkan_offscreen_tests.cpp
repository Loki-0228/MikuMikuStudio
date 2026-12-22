#include "vulkan/offscreen.hpp"
#include "vulkan/skinning.hpp"

#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>

namespace {
using namespace mikumikustudio;
using namespace mikumikustudio::vulkan;
using Color = std::array<float, 4>;
using Indices = std::vector<std::uint32_t>;

constexpr std::uint32_t width = 101, height = 53;
constexpr core::Matrix identity{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
enum class Fault { None, DepthFormat, Map, End, Submit, Wait, Readback };
Fault fault = Fault::None;
unsigned submissions = 0, invalidations = 0;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class Operation>
void Reject(Operation op, const char* expected) {
    try {
        op();
    } catch (const std::exception& error) {
        if (std::string(error.what()).find(expected) == std::string::npos) throw;
        return;
    }
    throw std::runtime_error(std::string("missing failure for ") + expected);
}
} // namespace

// Inject faults only at the executable's Vulkan API boundary. All normal
// rendering and readback run through the selected device and driver.
extern "C" {
VkResult __real_vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice, VkFormat, VkImageType,
    VkImageTiling, VkImageUsageFlags, VkImageCreateFlags, VkImageFormatProperties*);
VkResult __wrap_vkGetPhysicalDeviceImageFormatProperties(VkPhysicalDevice gpu, VkFormat format, VkImageType type,
    VkImageTiling tiling, VkImageUsageFlags usage, VkImageCreateFlags flags, VkImageFormatProperties* result) {
    if (fault == Fault::DepthFormat && format == VK_FORMAT_D32_SFLOAT) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    return __real_vkGetPhysicalDeviceImageFormatProperties(gpu, format, type, tiling, usage, flags, result);
}

void __real_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties*);
void __wrap_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice gpu, VkPhysicalDeviceMemoryProperties* properties) {
    __real_vkGetPhysicalDeviceMemoryProperties(gpu, properties);
    // Require cache invalidation even on machines with fully coherent memory.
    for (std::uint32_t i = 0; i < properties->memoryTypeCount; ++i)
        properties->memoryTypes[i].propertyFlags &= ~VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
}

VkResult __real_vkMapMemory(VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void**);
VkResult __wrap_vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset,
                            VkDeviceSize size, VkMemoryMapFlags flags, void** output) {
    if (fault == Fault::Map) return VK_ERROR_MEMORY_MAP_FAILED;
    return __real_vkMapMemory(device, memory, offset, size, flags, output);
}

VkResult __real_vkEndCommandBuffer(VkCommandBuffer);
VkResult __wrap_vkEndCommandBuffer(VkCommandBuffer commands) {
    const auto result = __real_vkEndCommandBuffer(commands);
    if (fault == Fault::End && result == VK_SUCCESS) return VK_ERROR_OUT_OF_HOST_MEMORY;
    return result;
}

VkResult __real_vkQueueSubmit(VkQueue, std::uint32_t, const VkSubmitInfo*, VkFence);
VkResult __wrap_vkQueueSubmit(VkQueue queue, std::uint32_t count, const VkSubmitInfo* info, VkFence fence) {
    ++submissions;
    if (fault == Fault::Submit) return VK_ERROR_DEVICE_LOST;
    return __real_vkQueueSubmit(queue, count, info, fence);
}

VkResult __real_vkWaitForFences(VkDevice, std::uint32_t, const VkFence*, VkBool32, std::uint64_t);
VkResult __wrap_vkWaitForFences(VkDevice device, std::uint32_t count, const VkFence* fences,
                               VkBool32 all, std::uint64_t timeout) {
    if (fault == Fault::Wait) return VK_ERROR_DEVICE_LOST;
    return __real_vkWaitForFences(device, count, fences, all, timeout);
}

VkResult __real_vkInvalidateMappedMemoryRanges(VkDevice, std::uint32_t, const VkMappedMemoryRange*);
VkResult __wrap_vkInvalidateMappedMemoryRanges(VkDevice device, std::uint32_t count,
                                               const VkMappedMemoryRange* ranges) {
    ++invalidations;
    if (fault == Fault::Readback) return VK_ERROR_OUT_OF_HOST_MEMORY;
    return __real_vkInvalidateMappedMemoryRanges(device, count, ranges);
}
}

namespace {
void Pixel(const Image& image, unsigned x, unsigned y, const std::array<int, 4>& rgba, float z) {
    const auto index = y * image.width + x;
    for (unsigned i = 0; i < 4; ++i) {
        const auto actual = image.rgba.at(index * 4 + i);
        if (std::abs(actual - rgba[i]) > 1)
            throw std::runtime_error("pixel (" + std::to_string(x) + "," + std::to_string(y) + ") channel " +
                std::to_string(i) + " expected " + std::to_string(rgba[i]) + " got " + std::to_string(actual));
    }
    Check(std::abs(image.depth.at(index) - z) < 1.e-5f, "unexpected opaque depth");
}

void Same(const Image& a, const Image& b) {
    Check(a.width == b.width && a.height == b.height && a.rgba == b.rgba && a.depth == b.depth,
          "image changed across a failed or repeated frame");
}

void Triangle(std::vector<DrawVertex>& vertices, float z, const Color& color) {
    vertices.push_back({{-.75f, -.75f, z, 1}, {}, color});
    vertices.push_back({{0, .75f, z, 1}, {}, color});
    vertices.push_back({{.75f, -.75f, z, 1}, {}, color});
}

void CheckSetup(DeviceView gpu) {
    Reject([&] { Offscreen empty({}, 1, 1); }, "missing Vulkan device");
    Reject([&] { Offscreen missing(gpu, width, height, VK_NULL_HANDLE, 1); }, "external render pass");
    Reject([&] { Offscreen empty(gpu, 0, 1); }, "empty offscreen extent");
    Reject([&] { Offscreen huge(gpu, UINT32_MAX, UINT32_MAX); }, "extent exceeds");
    auto invalid = gpu;
    invalid.family = UINT32_MAX;
    Reject([&] { Offscreen bad(invalid, width, height); }, "graphics queue");
    fault = Fault::DepthFormat;
    Reject([&] { Offscreen bad(gpu, width, height); }, "D32");
    fault = Fault::Map;
    Reject([&] { Offscreen bad(gpu, width, height); }, "vkMapMemory");
    fault = Fault::None;
}

void CheckFrame(DeviceView gpu) {
    Offscreen renderer(gpu, width, height);
    Reject([&] { renderer.Record(VK_NULL_HANDLE, 0, {}, {}, 0, identity); }, "external render pass");
    const auto clear = renderer.Render({}, {}, 0, identity);
    Check(clear.width == width && clear.height == height && clear.rgba.size() == 4 * width * height &&
          clear.depth.size() == width * height, "incorrect readback dimensions or row pitch");
    for (auto byte : clear.rgba) Check(byte == 0, "nonzero background color");
    for (auto z : clear.depth) Check(z == 1.f, "non-unit clear depth");

    std::vector<DrawVertex> vertices;
    Triangle(vertices, .6f, {1, 0, 0, 1});
    const Indices red{0, 1, 2};
    const auto before = submissions;
    Reject([&] { renderer.Render(vertices, {0, 1}, 0, identity); }, "triangle");
    Reject([&] { renderer.Render(vertices, red, 1, identity); }, "triangle");
    Reject([&] { renderer.Render(vertices, red, 6, identity); }, "triangle");
    Reject([&] { renderer.Render(vertices, {0, 1, 3}, 3, identity); }, "index");
    auto bad = identity;
    bad[1] = std::numeric_limits<float>::quiet_NaN();
    Reject([&] { renderer.Render(vertices, red, 3, bad); }, "matrix");
    vertices[1].color[0] = std::numeric_limits<float>::infinity();
    Reject([&] { renderer.Render(vertices, red, 3, identity); }, "vertex");
    vertices[1].color[0] = 1.f;
    fault = Fault::Map;
    Reject([&] { renderer.Render(vertices, red, 3, identity); }, "vkMapMemory");
    fault = Fault::End;
    Reject([&] { renderer.Render(vertices, red, 3, identity); }, "vkEndCommandBuffer");
    Check(submissions == before, "invalid frame submitted");
    fault = Fault::None;
    const auto solid = renderer.Render(vertices, red, 3, identity);
    Pixel(solid, 50, 26, {255, 0, 0, 255}, .6f);
    Pixel(solid, 1, 5, {0, 0, 0, 0}, 1.f);
    Pixel(solid, 74, 42, {255, 0, 0, 255}, .6f);
    Pixel(solid, 74, 10, {0, 0, 0, 0}, 1.f);
    auto move = identity;
    move[12] = .65f;
    move[14] = .2f;
    const auto moved = renderer.Render(vertices, {2, 1, 0}, 3, move);
    Pixel(moved, 50, 26, {0, 0, 0, 0}, 1.f);
    Pixel(moved, 83, 26, {255, 0, 0, 255}, .8f);

    // Green is behind opaque red. Blue contributes color without replacing
    // the opaque depth. All three transparent layers overlap on a clear frame.
    Triangle(vertices, .7f, {0, 1, 0, .5f});
    Triangle(vertices, .35f, {0, 0, 1, .5f});
    Triangle(vertices, .2f, {1, 0, 0, .5f});
    const auto mixed = renderer.Render(vertices, {0, 1, 2, 3, 4, 5, 8, 7, 6}, 3, identity);
    Pixel(mixed, 50, 26, {127, 0, 128, 255}, .6f);
    const auto layers = renderer.Render(vertices, {3, 4, 5, 6, 7, 8, 9, 10, 11}, 0, identity);
    Pixel(layers, 50, 26, {128, 32, 64, 223}, 1.f);
    const auto only = renderer.Render(vertices, {3, 4, 5}, 0, identity);
    Pixel(only, 50, 26, {0, 128, 0, 128}, 1.f);

    Image published = solid;
    fault = Fault::Readback;
    Reject([&] { published = renderer.Render(vertices, red, 3, move); }, "vkInvalidateMappedMemoryRanges");
    fault = Fault::None;
    Same(published, solid);
    Same(renderer.Render(vertices, red, 3, identity), solid);
    Same(renderer.Render({}, {}, 0, identity), clear);
    Check(invalidations == submissions, "missing cache invalidation after readback");

    for (auto stage : {Fault::Submit, Fault::Wait}) {
        Offscreen failing(gpu, width, height);
        const auto previous = submissions;
        fault = stage;
        Reject([&] { published = failing.Render(vertices, red, 3, move); }, "device lost");
        fault = Fault::None;
        Reject([&] { published = failing.Render(vertices, red, 3, move); }, "unavailable");
        Same(published, solid);
        Check(submissions == previous + 1, "lost device resubmitted work");
    }
}

template<class T>
T Info(VkStructureType type) {
    T value{};
    value.sType = type;
    return value;
}

// A window's side of the interface, without a display or swap chain.
// Occlusion queries check the actual draws without mapping either attachment.
struct ExternalTarget {
    DeviceView gpu;
    VkImage images[2]{};
    VkDeviceMemory memory[2]{};
    VkImageView views[2]{};
    VkRenderPass pass{};
    VkFramebuffer framebuffer{};
    VkCommandPool pool{};
    VkCommandBuffer commands{};
    VkQueryPool queries{};

    explicit ExternalTarget(DeviceView view) : gpu(view) {}
    ~ExternalTarget() {
        vkDestroyCommandPool(gpu.device, pool, nullptr);
        vkDestroyQueryPool(gpu.device, queries, nullptr);
        vkDestroyFramebuffer(gpu.device, framebuffer, nullptr);
        vkDestroyRenderPass(gpu.device, pass, nullptr);
        for (int i = 0; i < 2; ++i) {
            vkDestroyImageView(gpu.device, views[i], nullptr);
            vkDestroyImage(gpu.device, images[i], nullptr);
            vkFreeMemory(gpu.device, memory[i], nullptr);
        }
    }

    void Create() {
        auto device = gpu.device;
        VkPhysicalDeviceMemoryProperties props{};
        vkGetPhysicalDeviceMemoryProperties(gpu.adapter, &props);
        VkAttachmentDescription attachments[2]{};
        for (int i = 0; i < 2; ++i) {
            auto& a = attachments[i];
            a.format = i ? VK_FORMAT_D32_SFLOAT : VK_FORMAT_R8G8B8A8_UNORM;
            a.samples = VK_SAMPLE_COUNT_1_BIT;
            a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            a.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.finalLayout = i ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            auto image = Info<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
            image.imageType = VK_IMAGE_TYPE_2D;
            image.format = a.format;
            image.samples = a.samples;
            image.extent = {width, height, 1};
            image.mipLevels = image.arrayLayers = 1;
            image.usage = i ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            Check(vkCreateImage(device, &image, nullptr, &images[i]) == VK_SUCCESS, "external attachment");
            VkMemoryRequirements req{};
            vkGetImageMemoryRequirements(device, images[i], &req);
            auto alloc = Info<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
            alloc.allocationSize = req.size;
            auto& type = alloc.memoryTypeIndex;
            while (type < props.memoryTypeCount && (!(req.memoryTypeBits & (1u << type)) ||
                   (props.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT))) ++type;
            Check(type < props.memoryTypeCount && vkAllocateMemory(device, &alloc, nullptr, &memory[i]) == VK_SUCCESS &&
                  vkBindImageMemory(device, images[i], memory[i], 0) == VK_SUCCESS, "external attachment memory");
            auto view = Info<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.image = images[i];
            view.format = a.format;
            view.subresourceRange.aspectMask = i ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
            view.subresourceRange.levelCount = view.subresourceRange.layerCount = 1;
            Check(vkCreateImageView(device, &view, nullptr, &views[i]) == VK_SUCCESS, "external attachment view");
        }
        const VkAttachmentReference color{0, attachments[0].finalLayout}, depth{1, attachments[1].finalLayout};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color;
        subpass.pDepthStencilAttachment = &depth;
        auto render = Info<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
        render.attachmentCount = 2;
        render.pAttachments = attachments;
        render.subpassCount = 1;
        render.pSubpasses = &subpass;
        Check(vkCreateRenderPass(device, &render, nullptr, &pass) == VK_SUCCESS, "external render pass");
        auto fb = Info<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
        fb.renderPass = pass;
        fb.attachmentCount = 2;
        fb.pAttachments = views;
        fb.width = width;
        fb.height = height;
        fb.layers = 1;
        Check(vkCreateFramebuffer(device, &fb, nullptr, &framebuffer) == VK_SUCCESS, "external framebuffer");
        auto create = Info<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        create.queueFamilyIndex = gpu.family;
        Check(vkCreateCommandPool(device, &create, nullptr, &pool) == VK_SUCCESS, "external command pool");
        auto allocate = Info<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        allocate.commandPool = pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        Check(vkAllocateCommandBuffers(device, &allocate, &commands) == VK_SUCCESS, "external command buffer");
        auto query = Info<VkQueryPoolCreateInfo>(VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO);
        query.queryType = VK_QUERY_TYPE_OCCLUSION;
        query.queryCount = 3;
        Check(vkCreateQueryPool(device, &query, nullptr, &queries) == VK_SUCCESS, "external queries");
    }

    void Frame(Offscreen& renderer, bool frontFirst) {
        const auto before = submissions;
        auto begin = Info<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        Check(vkResetCommandPool(gpu.device, pool, 0) == VK_SUCCESS &&
              vkBeginCommandBuffer(commands, &begin) == VK_SUCCESS, "external begin");
        vkCmdResetQueryPool(commands, queries, 0, 3);
        VkClearValue clear[2]{};
        clear[1].depthStencil.depth = 1.f;
        auto start = Info<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
        start.renderPass = pass;
        start.framebuffer = framebuffer;
        start.renderArea.extent = {width, height};
        start.clearValueCount = 2;
        start.pClearValues = clear;
        vkCmdBeginRenderPass(commands, &start, VK_SUBPASS_CONTENTS_INLINE);
        std::vector<DrawVertex> first, second;
        Triangle(first, frontFirst ? .2f : .8f, {1, 0, 0, 1});
        Triangle(second, frontFirst ? .8f : .2f, {0, 0, 1, .5f});
        const Indices triangle{0, 1, 2};
        vkCmdBeginQuery(commands, queries, 0, 0);
        renderer.Record(commands, 0, {}, {}, 0, identity);
        Reject([&] { renderer.Record(commands, 2, first, triangle, 3, identity); }, "slot");
        Reject([&] { renderer.Record(commands, 0, first, {0, 1, 2, 0, 1, 3}, 3, identity); }, "index");
        fault = Fault::Map;
        if (frontFirst)
            Reject([&] { renderer.Record(commands, 0, first, triangle, 3, identity); }, "vkMapMemory");
        vkCmdEndQuery(commands, queries, 0);

        // On the second frame both mappings must be reused. If either
        // slot aliases the other, equal depths pass LESS_OR_EQUAL twice.
        if (frontFirst) fault = Fault::None;
        vkCmdBeginQuery(commands, queries, 1, 0);
        renderer.Record(commands, 0, first, triangle, 3, identity);
        vkCmdEndQuery(commands, queries, 1);
        vkCmdBeginQuery(commands, queries, 2, 0);
        renderer.Record(commands, 1, second, triangle, 0, identity);
        vkCmdEndQuery(commands, queries, 2);
        fault = Fault::None;
        vkCmdEndRenderPass(commands);
        Check(vkEndCommandBuffer(commands) == VK_SUCCESS && before == submissions, "unexpected internal submission");
        auto submit = Info<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &commands;
        Check(vkQueueSubmit(gpu.queue, 1, &submit, VK_NULL_HANDLE) == VK_SUCCESS &&
              vkQueueWaitIdle(gpu.queue) == VK_SUCCESS, "external submission");
        std::uint64_t hits[3]{};
        Check(vkGetQueryPoolResults(gpu.device, queries, 0, 3, sizeof(hits), hits, sizeof(hits[0]),
              VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT) == VK_SUCCESS, "external query results");
        Check(!hits[0] && hits[1] && bool(hits[2]) == !frontFirst, "partial draw or overwritten frame slot");
    }
};

void CheckExternal(DeviceView gpu) {
    ExternalTarget target(gpu);
    target.Create();
    Reject([&] { Offscreen empty(gpu, width, height, target.pass, 0); }, "slot");
    fault = Fault::DepthFormat;
    Offscreen renderer(gpu, width, height, target.pass, 2);
    fault = Fault::None;
    Reject([&] { renderer.Render({}, {}, 0, identity); }, "private framebuffer");
    Reject([&] { renderer.Record(VK_NULL_HANDLE, 0, {}, {}, 0, identity); }, "command buffer");
    target.Frame(renderer, true);
    target.Frame(renderer, false);
}
} // namespace

int main() try {
    // Use the ordinary device selector solely to supply a graphics queue.
    Skinning owner({}, true, true);
    const auto gpu = owner.Device().View();
    std::cout << owner.Device().DeviceName() << " software=" << owner.Device().Software() << '\n';
    CheckSetup(gpu);
    CheckFrame(gpu);
    CheckExternal(gpu);
    std::cout << "PASS offscreen orientation, depth, premultiplied blending, reuse, failed frames and external pass slots\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL " << e.what() << '\n';
    return 1;
}
