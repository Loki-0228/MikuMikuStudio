#include "triangle_sort.hpp"
#include "sort_spv.hpp"

#include <cmath>
#include <cstddef>
#include <cstring>
#include <stdexcept>
#include <string>

namespace mikumikustudio::vulkan {
namespace {

using U32 = std::uint32_t;
// glslang std430 layout of d3d12_sort.hlsl's Vertex. The shader reads
// only the first float3. Neither DrawVertex nor the DX12 stride matches it.
constexpr VkDeviceSize vertexStride = 128;
constexpr U32 groupWidth = 64;
struct Pass {
    U32 firstIndex, triangleCount, paddedCount, mode;
    U32 k, j, depthBase, reserved;
    std::array<float, 4> depthTransform;
};
static_assert(sizeof(Pass) == 48 && offsetof(Pass, depthTransform) == 32);

template<typename T>
T Info(VkStructureType type) {
    T value{};
    value.sType = type;
    return value;
}

struct Buffer {
    VkBuffer handle{};
    VkDeviceMemory memory{};
    std::byte* mapped{};
    VkDeviceSize capacity{};
    bool coherent{};

    void Release(VkDevice device) {
        if (mapped) vkUnmapMemory(device, memory);
        if (handle) vkDestroyBuffer(device, handle, nullptr);
        if (memory) vkFreeMemory(device, memory, nullptr);
        *this = {};
    }
};

} // namespace

struct TriangleSort::Impl {
    DeviceView view;
    VkPhysicalDeviceLimits limits{};
    VkPhysicalDeviceMemoryProperties memory{};
    VkDescriptorSetLayout bindings{};
    VkPipelineLayout layout{};
    VkShaderModule shader{};
    VkPipeline pipeline{};
    VkDescriptorPool descriptors{};
    VkDescriptorSet set{};
    VkCommandPool pool{};
    VkCommandBuffer commands{};
    VkFence done{};
    Buffer transfer, keys;
    bool pending = false, lost = false;

    explicit Impl(DeviceView v) : view(v) {}

    ~Impl() {
        auto device = view.device;
        if (pending) vkQueueWaitIdle(view.queue);
        if (done) vkDestroyFence(device, done, nullptr);
        if (pool) vkDestroyCommandPool(device, pool, nullptr);
        if (descriptors) vkDestroyDescriptorPool(device, descriptors, nullptr);
        keys.Release(device);
        transfer.Release(device);
        if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
        if (shader) vkDestroyShaderModule(device, shader, nullptr);
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
        if (bindings) vkDestroyDescriptorSetLayout(device, bindings, nullptr);
    }

    void Check(VkResult result, const char* operation) {
        if (result == VK_SUCCESS) return;
        lost = result == VK_ERROR_DEVICE_LOST;
        throw std::runtime_error(std::string("Vulkan triangle sort ") + operation +
            (lost ? " failed (device lost)" : " failed (" + std::to_string(result) + ")"));
    }

    template<class Handle, class Create, class Spec>
    void Make(Handle& handle, Create create, const Spec& spec, const char* name) {
        Handle result{};
        Check(create(view.device, &spec, nullptr, &result), name);
        handle = result;
    }

    void Initialize() {
        if (!view.adapter || !view.device || !view.queue) throw std::invalid_argument("invalid sort device");
        VkPhysicalDeviceProperties props{};
        vkGetPhysicalDeviceProperties(view.adapter, &props);
        limits = props.limits;
        if (limits.maxPushConstantsSize < sizeof(Pass) || limits.maxPerStageDescriptorStorageBuffers < 4 ||
            limits.maxDescriptorSetStorageBuffers < 4 || limits.maxComputeWorkGroupInvocations < groupWidth ||
            limits.maxComputeWorkGroupSize[0] < groupWidth)
            throw std::runtime_error("insufficient Vulkan compute limits for triangle sort");
        vkGetPhysicalDeviceMemoryProperties(view.adapter, &memory);
        auto device = view.device;
        VkDescriptorSetLayoutBinding slots[4]{};
        for (U32 i = 0; i < 4; ++i)
            slots[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        auto ds = Info<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        ds.bindingCount = 4;
        ds.pBindings = slots;
        Make(bindings, vkCreateDescriptorSetLayout, ds, "descriptor layout");
        const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(Pass)};
        auto pl = Info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        pl.setLayoutCount = pl.pushConstantRangeCount = 1;
        pl.pSetLayouts = &bindings;
        pl.pPushConstantRanges = &range;
        Make(layout, vkCreatePipelineLayout, pl, "pipeline layout");
        auto code = Info<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        code.codeSize = sizeof(mms_sort_spv);
        code.pCode = mms_sort_spv;
        Make(shader, vkCreateShaderModule, code, "shader");
        auto cp = Info<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        cp.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        cp.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        cp.stage.module = shader;
        cp.stage.pName = "main";
        cp.layout = layout;
        Check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &cp, nullptr, &pipeline), "pipeline");
        vkDestroyShaderModule(device, shader, nullptr);
        shader = VK_NULL_HANDLE;

        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 4};
        auto dp = Info<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        dp.maxSets = dp.poolSizeCount = 1;
        dp.pPoolSizes = &size;
        Make(descriptors, vkCreateDescriptorPool, dp, "descriptor pool");
        auto dsAlloc = Info<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        dsAlloc.descriptorPool = descriptors;
        dsAlloc.descriptorSetCount = 1;
        dsAlloc.pSetLayouts = &bindings;
        Check(vkAllocateDescriptorSets(device, &dsAlloc, &set), "descriptor set");
        auto poolInfo = Info<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        poolInfo.queueFamilyIndex = view.family;
        Make(pool, vkCreateCommandPool, poolInfo, "command pool");
        auto cb = Info<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        cb.commandPool = pool;
        cb.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cb.commandBufferCount = 1;
        Check(vkAllocateCommandBuffers(device, &cb, &commands), "command buffer");
        Make(done, vkCreateFence, Info<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO), "fence");
    }

    void Reserve(Buffer& buffer, VkDeviceSize bytes, bool host) {
        if (buffer.capacity >= bytes) return;
        buffer.Release(view.device);
        auto info = Info<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        info.size = bytes;
        info.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        Make(buffer.handle, vkCreateBuffer, info, "storage buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(view.device, buffer.handle, &req);
        auto alloc = Info<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        alloc.allocationSize = req.size;
        int best = -1;
        for (U32 i = 0; i < memory.memoryTypeCount; ++i) {
            const auto& type = memory.memoryTypes[i];
            const auto flags = type.propertyFlags;
            if (!(req.memoryTypeBits & (1u << i)) || req.size > memory.memoryHeaps[type.heapIndex].size ||
                (host && !(flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT))) continue;
            const bool coherent = flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            const int score = host ? 2 * bool(flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) + coherent :
                                     bool(flags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (score <= best) continue;
            best = score;
            alloc.memoryTypeIndex = i;
            buffer.coherent = coherent;
        }
        if (best < 0) throw std::runtime_error("no suitable Vulkan triangle sort buffer memory");
        Make(buffer.memory, vkAllocateMemory, alloc, "memory allocation");
        Check(vkBindBufferMemory(view.device, buffer.handle, buffer.memory, 0), "bind memory");
        if (host) {
            void* data = nullptr;
            Check(vkMapMemory(view.device, buffer.memory, 0, VK_WHOLE_SIZE, 0, &data), "map");
            buffer.mapped = static_cast<std::byte*>(data);
        }
        buffer.capacity = bytes;
    }

    void Synchronize(bool readback) {
        if (transfer.coherent) return;
        auto range = Info<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
        range.memory = transfer.memory;
        range.size = VK_WHOLE_SIZE;
        if (readback) Check(vkInvalidateMappedMemoryRanges(view.device, 1, &range), "invalidate");
        else Check(vkFlushMappedMemoryRanges(view.device, 1, &range), "flush");
    }

    void Dispatch(Pass pass, U32 groups) {
        auto begin = Info<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Check(vkBeginCommandBuffer(commands, &begin), "begin");
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        auto run = [&](U32 mode) {
            pass.mode = mode;
            vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(pass), &pass);
            vkCmdDispatch(commands, groups, 1, 1);
            // Each bitonic stage depends on writes from other workgroups.
            auto barrier = Info<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
            barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
            barrier.dstAccessMask = mode == 2 ? VK_ACCESS_HOST_READ_BIT :
                VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                mode == 2 ? VK_PIPELINE_STAGE_HOST_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                0, 1, &barrier, 0, nullptr, 0, nullptr);
        };
        run(0);
        for (pass.k = 2; pass.k <= pass.paddedCount; pass.k *= 2)
            for (pass.j = pass.k / 2; pass.j; pass.j /= 2) run(1);
        run(2);
        Check(vkEndCommandBuffer(commands), "end");
        auto submit = Info<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &commands;
        Check(vkResetFences(view.device, 1, &done), "reset fence");
        Check(vkQueueSubmit(view.queue, 1, &submit, done), "submit");
        pending = true;
        Check(vkWaitForFences(view.device, 1, &done, VK_TRUE, UINT64_MAX), "wait");
        pending = false;
    }
};

TriangleSort::TriangleSort(DeviceView view) : impl_(std::make_unique<Impl>(view)) { impl_->Initialize(); }
TriangleSort::~TriangleSort() = default;

std::vector<U32> TriangleSort::Sort(const std::vector<DrawVertex>& vertices, const std::vector<U32>& indices,
                                    const std::array<float, 4>& depthTransform) {
    auto& s = *impl_;
    if (s.pending || s.lost) throw std::runtime_error("Vulkan sort unavailable after failed submission");
    for (auto x : depthTransform)
        if (!std::isfinite(x)) throw std::invalid_argument("non-finite sort depth transform");
    if (indices.empty()) return {};
    if (indices.size() % 3) throw std::invalid_argument("incomplete triangle");
    const auto limit = s.limits.maxStorageBufferRange;
    if (vertices.size() > limit / vertexStride || indices.size() > limit / sizeof(U32))
        throw std::length_error("triangle sort exceeds storage limit");
    for (auto i : indices)
        if (i >= vertices.size()) throw std::out_of_range("invalid sort vertex index");
    Pass pass{};
    pass.triangleCount = static_cast<U32>(indices.size() / 3);
    pass.depthTransform = depthTransform;
    pass.paddedCount = 1;
    while (pass.paddedCount < pass.triangleCount) pass.paddedCount *= 2;
    const auto groups = (pass.paddedCount + groupWidth - 1) / groupWidth;
    const VkDeviceSize keyBytes = pass.paddedCount * 2 * sizeof(U32);
    if (keyBytes > limit || groups > s.limits.maxComputeWorkGroupCount[0])
        throw std::length_error("triangle sort exceeds Vulkan key or dispatch limit");

    const auto align = [a = s.limits.minStorageBufferOffsetAlignment](VkDeviceSize n) {
        return (n + a - 1) & ~(a - 1);
    };
    const VkDeviceSize vertexBytes = vertices.size() * vertexStride;
    const VkDeviceSize indexBytes = indices.size() * sizeof(U32);
    const auto src = align(vertexBytes), dst = src + align(indexBytes);
    auto device = s.view.device;
    s.Check(vkResetCommandPool(device, s.pool, 0), "reset commands");
    s.Reserve(s.transfer, dst + indexBytes, true);
    s.Reserve(s.keys, keyBytes, false);
    const VkDescriptorBufferInfo regions[]{
        {s.transfer.handle, 0, vertexBytes}, {s.transfer.handle, src, indexBytes},
        {s.keys.handle, 0, keyBytes}, {s.transfer.handle, dst, indexBytes}};
    VkWriteDescriptorSet writes[4]{};
    for (U32 i = 0; i < 4; ++i) {
        auto& w = writes[i];
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = s.set;
        w.dstBinding = i;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &regions[i];
    }
    vkUpdateDescriptorSets(device, 4, writes, 0, nullptr);
    auto* data = s.transfer.mapped;
    for (std::size_t i = 0; i < vertices.size(); ++i)
        std::memcpy(data + i * vertexStride, vertices[i].position.data(), 3 * sizeof(float));
    std::memcpy(data + src, indices.data(), indexBytes);
    s.Synchronize(false);
    s.Dispatch(pass, groups);
    s.Synchronize(true);
    std::vector<U32> result(indices.size());
    std::memcpy(result.data(), data + dst, indexBytes);
    for (std::size_t i = 0; i < result.size(); i += 3)
        if (result[i] == UINT32_MAX) throw std::runtime_error("non-finite Vulkan sort depth");
    return result;
}

} // namespace mikumikustudio::vulkan
