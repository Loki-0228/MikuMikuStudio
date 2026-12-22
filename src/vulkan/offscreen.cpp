#include "offscreen.hpp"
#include "scene_vert_spv.hpp"
#include "scene_frag_spv.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <iterator>
#include <limits>
#include <stdexcept>
#include <string>

namespace mikumikustudio::vulkan {
namespace {
constexpr VkFormat colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
constexpr VkFormat depthFormat = VK_FORMAT_D32_SFLOAT;
constexpr VkFormat attributeFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
static_assert(sizeof(core::Matrix) == 64 && sizeof(float) == 4);

template<class T>
T Info(VkStructureType type) {
    T value{};
    value.sType = type;
    return value;
}

template<class Values>
bool Finite(const Values& values) {
    return std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); });
}

struct Attachment {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;

    void Release(VkDevice device) {
        if (view) vkDestroyImageView(device, view, nullptr);
        if (image) vkDestroyImage(device, image, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
    }
};

struct TransferBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize capacity = 0;
    bool coherent = false;

    void Release(VkDevice device) {
        if (mapped) vkUnmapMemory(device, memory);
        if (buffer) vkDestroyBuffer(device, buffer, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        *this = {};
    }
};
} // namespace

struct Offscreen::Impl {
    DeviceView gpu;
    VkExtent2D size;
    VkPhysicalDeviceMemoryProperties memory{};
    std::uint32_t maxIndex = 0;
    std::size_t planeBytes = 0;
    Attachment color, depth;
    std::vector<TransferBuffer> uploads;
    TransferBuffer readback;
    // Only the private render pass is owned. External passes are used at
    // pipeline creation and never stored or destroyed here.
    VkRenderPass pass = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule vertex = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
    VkPipeline opaque = VK_NULL_HANDLE, transparent = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence done = VK_NULL_HANDLE;
    bool lost = false, pending = false;

    Impl(DeviceView gpu, VkExtent2D size) : gpu(gpu), size(size) {}

    ~Impl() {
        auto device = gpu.device;
        if (pending) vkQueueWaitIdle(gpu.queue);
        if (done) vkDestroyFence(device, done, nullptr);
        if (pool) vkDestroyCommandPool(device, pool, nullptr);
        if (transparent) vkDestroyPipeline(device, transparent, nullptr);
        if (opaque) vkDestroyPipeline(device, opaque, nullptr);
        if (vertex) vkDestroyShaderModule(device, vertex, nullptr);
        if (fragment) vkDestroyShaderModule(device, fragment, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (framebuffer) vkDestroyFramebuffer(device, framebuffer, nullptr);
        if (pass) vkDestroyRenderPass(device, pass, nullptr);
        color.Release(device);
        depth.Release(device);
        for (auto& upload : uploads) upload.Release(device);
        readback.Release(device);
    }

    void Check(VkResult result, const char* operation) {
        if (result == VK_SUCCESS) return;
        if (result == VK_ERROR_DEVICE_LOST) lost = true;
        throw std::runtime_error(std::string(operation) + " failed" +
            (lost ? " (device lost)" : " (Vulkan result " + std::to_string(result) + ")"));
    }

    template<class Handle, class Fn, class CreateInfo>
    void Make(Handle& target, const char* operation, Fn create, const CreateInfo& info) {
        Handle handle{};
        Check(create(gpu.device, &info, nullptr, &handle), operation);
        target = handle;
    }

    void ValidateDevice(std::uint32_t frameSlots) {
        if (!gpu.device || !gpu.queue || !gpu.adapter || !size.width || !size.height)
            throw std::invalid_argument("missing Vulkan device or empty offscreen extent");
        std::uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(gpu.adapter, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(gpu.adapter, &count, families.data());
        if (gpu.family >= count || !families[gpu.family].queueCount ||
            !(families[gpu.family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
            throw std::runtime_error("offscreen rendering requires a graphics queue");
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(gpu.adapter, &props);
        const auto& limits = props.limits;
        if (!frameSlots || frameSlots > limits.maxMemoryAllocationCount)
            throw std::invalid_argument("invalid offscreen frame slot count");
        const auto pixels = std::uint64_t(size.width) * size.height;
        if (size.width > limits.maxFramebufferWidth || size.height > limits.maxFramebufferHeight ||
            size.width > limits.maxViewportDimensions[0] || size.height > limits.maxViewportDimensions[1] ||
            size.width > limits.viewportBoundsRange[1] || size.height > limits.viewportBoundsRange[1] ||
            pixels > std::numeric_limits<std::size_t>::max() / 8)
            throw std::invalid_argument("offscreen extent exceeds device or readback limits");
        planeBytes = std::size_t(pixels) * 4;
        // The borrowed device need not enable fullDrawIndexUint32.
        maxIndex = std::min(0x00ffffffu, limits.maxDrawIndexedIndexValue);
        VkFormatProperties format{};
        vkGetPhysicalDeviceFormatProperties(gpu.adapter, attributeFormat, &format);
        if (!(format.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT))
            throw std::runtime_error("missing float4 vertex input support");
        vkGetPhysicalDeviceMemoryProperties(gpu.adapter, &memory);
    }

    std::uint32_t Allocate(VkDeviceMemory& target, const VkMemoryRequirements& req,
                           VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred) {
        std::uint32_t choice = memory.memoryTypeCount;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            const auto& type = memory.memoryTypes[i];
            if (!(req.memoryTypeBits & (1u << i)) || (type.propertyFlags & required) != required ||
                (type.propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT) ||
                memory.memoryHeaps[type.heapIndex].size < req.size) continue;
            choice = i;
            if ((type.propertyFlags & preferred) == preferred) break;
        }
        if (choice == memory.memoryTypeCount) throw std::runtime_error("no suitable offscreen memory type");
        auto info = Info<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        info.allocationSize = req.size;
        info.memoryTypeIndex = choice;
        Make(target, "vkAllocateMemory", vkAllocateMemory, info);
        return choice;
    }

    void Reserve(TransferBuffer& b, VkDeviceSize bytes, bool output) {
        if (b.capacity >= bytes) return;
        b.Release(gpu.device);
        auto info = Info<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        info.size = bytes;
        info.usage = output ? VkBufferUsageFlags(VK_BUFFER_USAGE_TRANSFER_DST_BIT) :
            VkBufferUsageFlags(VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
        info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        Make(b.buffer, "vkCreateBuffer", vkCreateBuffer, info);
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(gpu.device, b.buffer, &req);
        const auto type = Allocate(b.memory, req, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT,
            output ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT : VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        b.coherent = memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        Check(vkBindBufferMemory(gpu.device, b.buffer, b.memory, 0), "vkBindBufferMemory");
        void* mapped = nullptr;
        Check(vkMapMemory(gpu.device, b.memory, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
        b.mapped = mapped;
        b.capacity = bytes;
    }

    void CreateAttachment(Attachment& target, VkFormat format, bool isDepth) {
        VkFormatProperties features{};
        vkGetPhysicalDeviceFormatProperties(gpu.adapter, format, &features);
        if (!isDepth && !(features.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT))
            throw std::runtime_error("missing offscreen RGBA8 blend support");
        auto image = Info<VkImageCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO);
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = format;
        image.extent = {size.width, size.height, 1};
        image.mipLevels = image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
            (isDepth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
        image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        VkImageFormatProperties limits{};
        Check(vkGetPhysicalDeviceImageFormatProperties(gpu.adapter, format, image.imageType, image.tiling,
            image.usage, 0, &limits), isDepth ? "D32 attachment and transfer" : "RGBA8 attachment and transfer");
        if (size.width > limits.maxExtent.width || size.height > limits.maxExtent.height ||
            planeBytes > limits.maxResourceSize || !(limits.sampleCounts & VK_SAMPLE_COUNT_1_BIT))
            throw std::runtime_error("offscreen image exceeds format limits");
        Make(target.image, "vkCreateImage", vkCreateImage, image);
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(gpu.device, target.image, &req);
        Allocate(target.memory, req, 0, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        Check(vkBindImageMemory(gpu.device, target.image, target.memory, 0), "vkBindImageMemory");
        auto view = Info<VkImageViewCreateInfo>(VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO);
        view.image = target.image;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange.aspectMask = isDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT;
        view.subresourceRange.levelCount = view.subresourceRange.layerCount = 1;
        Make(target.view, "vkCreateImageView", vkCreateImageView, view);
    }

    void CreateTargets() {
        CreateAttachment(color, colorFormat, false);
        CreateAttachment(depth, depthFormat, true);
        VkAttachmentDescription attachments[2]{};
        attachments[0].format = colorFormat;
        attachments[1].format = depthFormat;
        for (auto& a : attachments) {
            a.samples = VK_SAMPLE_COUNT_1_BIT;
            a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            a.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        }
        const VkAttachmentReference rgba{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const VkAttachmentReference z{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &rgba;
        subpass.pDepthStencilAttachment = &z;
        // Both stores and the final layout transitions precede the two copies.
        VkSubpassDependency dep{};
        dep.srcSubpass = 0;
        dep.dstSubpass = VK_SUBPASS_EXTERNAL;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dep.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        auto render = Info<VkRenderPassCreateInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO);
        render.attachmentCount = 2;
        render.pAttachments = attachments;
        render.subpassCount = render.dependencyCount = 1;
        render.pSubpasses = &subpass;
        render.pDependencies = &dep;
        Make(pass, "vkCreateRenderPass", vkCreateRenderPass, render);
        const VkImageView views[]{color.view, depth.view};
        auto target = Info<VkFramebufferCreateInfo>(VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO);
        target.renderPass = pass;
        target.attachmentCount = 2;
        target.pAttachments = views;
        target.width = size.width;
        target.height = size.height;
        target.layers = 1;
        Make(framebuffer, "vkCreateFramebuffer", vkCreateFramebuffer, target);
        Reserve(readback, 2 * planeBytes, true);
    }

    void CreatePipelines(VkRenderPass target) {
        const VkPushConstantRange matrix{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(core::Matrix)};
        auto spec = Info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        spec.pushConstantRangeCount = 1;
        spec.pPushConstantRanges = &matrix;
        Make(layout, "vkCreatePipelineLayout", vkCreatePipelineLayout, spec);
        auto module = Info<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        module.pCode = mms_scene_vert_spv;
        module.codeSize = sizeof(mms_scene_vert_spv);
        Make(vertex, "vkCreateShaderModule", vkCreateShaderModule, module);
        module.pCode = mms_scene_frag_spv;
        module.codeSize = sizeof(mms_scene_frag_spv);
        Make(fragment, "vkCreateShaderModule", vkCreateShaderModule, module);
        VkPipelineShaderStageCreateInfo shaders[2]{};
        for (auto& shader : shaders) {
            shader.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            shader.pName = "main";
        }
        shaders[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        shaders[0].module = vertex;
        shaders[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        shaders[1].module = fragment;
        const VkVertexInputBindingDescription binding{0, sizeof(DrawVertex), VK_VERTEX_INPUT_RATE_VERTEX};
        const VkVertexInputAttributeDescription attributes[] = {
            {0, 0, attributeFormat, offsetof(DrawVertex, position)},
            {1, 0, attributeFormat, offsetof(DrawVertex, color)},
            {2, 0, attributeFormat, offsetof(DrawVertex, normal)}};
        auto input = Info<VkPipelineVertexInputStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO);
        input.vertexBindingDescriptionCount = 1;
        input.pVertexBindingDescriptions = &binding;
        input.vertexAttributeDescriptionCount = 3;
        input.pVertexAttributeDescriptions = attributes;
        auto assembly = Info<VkPipelineInputAssemblyStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO);
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        const VkViewport viewport{0, 0, float(size.width), float(size.height), 0, 1};
        const VkRect2D scissor{{0, 0}, size};
        auto vp = Info<VkPipelineViewportStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO);
        vp.viewportCount = vp.scissorCount = 1;
        vp.pViewports = &viewport;
        vp.pScissors = &scissor;
        auto raster = Info<VkPipelineRasterizationStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO);
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_CLOCKWISE;
        raster.lineWidth = 1;
        auto samples = Info<VkPipelineMultisampleStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO);
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        auto test = Info<VkPipelineDepthStencilStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO);
        test.depthTestEnable = test.depthWriteEnable = VK_TRUE;
        test.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        VkPipelineColorBlendAttachmentState attachment{};
        attachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                    VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        attachment.srcColorBlendFactor = attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
        attachment.dstColorBlendFactor = attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        auto blend = Info<VkPipelineColorBlendStateCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO);
        blend.attachmentCount = 1;
        blend.pAttachments = &attachment;
        auto pipe = Info<VkGraphicsPipelineCreateInfo>(VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO);
        pipe.stageCount = 2;
        pipe.pStages = shaders;
        pipe.pVertexInputState = &input;
        pipe.pInputAssemblyState = &assembly;
        pipe.pViewportState = &vp;
        pipe.pRasterizationState = &raster;
        pipe.pMultisampleState = &samples;
        pipe.pDepthStencilState = &test;
        pipe.pColorBlendState = &blend;
        pipe.layout = layout;
        pipe.renderPass = target;
        Check(vkCreateGraphicsPipelines(gpu.device, VK_NULL_HANDLE, 1, &pipe, nullptr, &opaque), "opaque pipeline");
        test.depthWriteEnable = VK_FALSE;
        attachment.blendEnable = VK_TRUE;
        Check(vkCreateGraphicsPipelines(gpu.device, VK_NULL_HANDLE, 1, &pipe, nullptr, &transparent), "alpha pipeline");
        vkDestroyShaderModule(gpu.device, fragment, nullptr);
        vkDestroyShaderModule(gpu.device, vertex, nullptr);
        fragment = vertex = VK_NULL_HANDLE;
    }

    void Initialize(VkRenderPass externalPass, std::uint32_t frameSlots) {
        ValidateDevice(frameSlots);
        uploads.resize(frameSlots);
        if (externalPass) {
            CreatePipelines(externalPass);
            return;
        }
        CreateTargets();
        CreatePipelines(pass);
        auto create = Info<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        create.queueFamilyIndex = gpu.family;
        Make(pool, "vkCreateCommandPool", vkCreateCommandPool, create);
        auto allocate = Info<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        allocate.commandPool = pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        Check(vkAllocateCommandBuffers(gpu.device, &allocate, &cmd), "vkAllocateCommandBuffers");
        auto fence = Info<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        Make(done, "vkCreateFence", vkCreateFence, fence);
    }

    struct Batch {
        VkBuffer buffer;
        VkDeviceSize indexOffset;
        std::uint32_t count, split;
    };

    Batch Prepare(std::uint32_t slot, const std::vector<DrawVertex>& vertices,
                  const std::vector<std::uint32_t>& indices, std::uint32_t opaqueIndices, const core::Matrix& wvp) {
        if (lost || pending) throw std::runtime_error("offscreen device unavailable after failed submission");
        if (slot >= uploads.size()) throw std::invalid_argument("offscreen frame slot out of range");
        if (indices.size() > UINT32_MAX || opaqueIndices > indices.size() || opaqueIndices % 3 || indices.size() % 3)
            throw std::invalid_argument("offscreen indices must be two complete triangle lists");
        if (!Finite(wvp)) throw std::invalid_argument("non-finite offscreen matrix");
        for (const auto& v : vertices)
            if (!Finite(v.position) || !Finite(v.color) || !Finite(v.normal))
                throw std::invalid_argument("non-finite offscreen vertex");
        for (auto i : indices)
            if (i >= vertices.size() || i > maxIndex) throw std::invalid_argument("offscreen vertex index out of range");
        if (indices.empty()) return {};

        const auto vertexBytes = vertices.size() * sizeof(DrawVertex);
        const auto indexBytes = indices.size() * sizeof(std::uint32_t);
        if (vertexBytes > std::numeric_limits<std::size_t>::max() - indexBytes)
            throw std::length_error("offscreen geometry size overflow");
        auto& upload = uploads[slot];
        Reserve(upload, vertexBytes + indexBytes, false);
        std::memcpy(upload.mapped, vertices.data(), vertexBytes);
        std::memcpy(static_cast<std::uint8_t*>(upload.mapped) + vertexBytes, indices.data(), indexBytes);
        if (!upload.coherent) {
            auto range = Info<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
            range.size = VK_WHOLE_SIZE;
            range.memory = upload.memory;
            Check(vkFlushMappedMemoryRanges(gpu.device, 1, &range), "vkFlushMappedMemoryRanges");
        }
        return {upload.buffer, vertexBytes, static_cast<std::uint32_t>(indices.size()), opaqueIndices};
    }

    void Draw(VkCommandBuffer commands, const Batch& batch, const core::Matrix& wvp) const noexcept {
        if (!batch.count) return;
        const VkDeviceSize zero = 0;
        vkCmdBindVertexBuffers(commands, 0, 1, &batch.buffer, &zero);
        vkCmdBindIndexBuffer(commands, batch.buffer, batch.indexOffset, VK_INDEX_TYPE_UINT32);
        vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(wvp), wvp.data());
        if (batch.split) {
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, opaque);
            vkCmdDrawIndexed(commands, batch.split, 1, 0, 0, 0);
        }
        if (batch.count > batch.split) {
            vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, transparent);
            vkCmdDrawIndexed(commands, batch.count - batch.split, 1, batch.split, 0, 0);
        }
    }

    void RecordReadback(const Batch& batch, const core::Matrix& wvp) {
        auto begin = Info<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Check(vkBeginCommandBuffer(cmd, &begin), "vkBeginCommandBuffer");
        VkClearValue clear[2]{};
        clear[1].depthStencil.depth = 1.0f;
        auto start = Info<VkRenderPassBeginInfo>(VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO);
        start.renderPass = pass;
        start.framebuffer = framebuffer;
        start.renderArea.extent = size;
        start.clearValueCount = 2;
        start.pClearValues = clear;
        vkCmdBeginRenderPass(cmd, &start, VK_SUBPASS_CONTENTS_INLINE);
        Draw(cmd, batch, wvp);
        vkCmdEndRenderPass(cmd);
        VkBufferImageCopy copy{};
        copy.imageExtent = {size.width, size.height, 1};
        copy.imageSubresource.layerCount = 1;
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vkCmdCopyImageToBuffer(cmd, color.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
        copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
        copy.bufferOffset = planeBytes;
        vkCmdCopyImageToBuffer(cmd, depth.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.buffer, 1, &copy);
        auto barrier = Info<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
        Check(vkEndCommandBuffer(cmd), "vkEndCommandBuffer");
    }

    void Submit() {
        auto submit = Info<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        Check(vkResetFences(gpu.device, 1, &done), "vkResetFences");
        Check(vkQueueSubmit(gpu.queue, 1, &submit, done), "vkQueueSubmit");
        pending = true;
        Check(vkWaitForFences(gpu.device, 1, &done, VK_TRUE, UINT64_MAX), "vkWaitForFences");
        pending = false;
    }
};

Offscreen::Offscreen(DeviceView gpu, std::uint32_t width, std::uint32_t height)
    : impl_(std::make_unique<Impl>(gpu, VkExtent2D{width, height})) {
    impl_->Initialize(VK_NULL_HANDLE, 1);
}

Offscreen::Offscreen(DeviceView gpu, std::uint32_t width, std::uint32_t height,
                     VkRenderPass externalPass, std::uint32_t frameSlots)
    : impl_(std::make_unique<Impl>(gpu, VkExtent2D{width, height})) {
    if (!externalPass) throw std::invalid_argument("missing external render pass");
    impl_->Initialize(externalPass, frameSlots);
}

Offscreen::~Offscreen() = default;

void Offscreen::Record(VkCommandBuffer commands, std::uint32_t slot, const std::vector<DrawVertex>& vertices,
                       const std::vector<std::uint32_t>& indices, std::uint32_t opaqueIndices, const core::Matrix& wvp) {
    auto& s = *impl_;
    if (s.pass) throw std::logic_error("Record requires an external render pass");
    if (!commands) throw std::invalid_argument("missing external command buffer");
    const auto batch = s.Prepare(slot, vertices, indices, opaqueIndices, wvp);
    s.Draw(commands, batch, wvp);
}

Image Offscreen::Render(const std::vector<DrawVertex>& vertices, const std::vector<std::uint32_t>& indices,
                        std::uint32_t opaqueIndices, const core::Matrix& wvp) {
    auto& s = *impl_;
    if (!s.pass) throw std::logic_error("Render requires a private framebuffer");
    const auto batch = s.Prepare(0, vertices, indices, opaqueIndices, wvp);
    Image result{s.size.width, s.size.height, {}, {}};
    result.rgba.resize(s.planeBytes);
    result.depth.resize(s.planeBytes / sizeof(float));
    s.Check(vkResetCommandPool(s.gpu.device, s.pool, 0), "vkResetCommandPool");
    s.RecordReadback(batch, wvp);
    s.Submit();
    if (!s.readback.coherent) {
        auto range = Info<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
        range.size = VK_WHOLE_SIZE;
        range.memory = s.readback.memory;
        s.Check(vkInvalidateMappedMemoryRanges(s.gpu.device, 1, &range), "vkInvalidateMappedMemoryRanges");
    }
    const auto* data = static_cast<const std::uint8_t*>(s.readback.mapped);
    std::memcpy(result.rgba.data(), data, s.planeBytes);
    std::memcpy(result.depth.data(), data + s.planeBytes, s.planeBytes);
    return result;
}

} // namespace mikumikustudio::vulkan
