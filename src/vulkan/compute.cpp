#include "compute.hpp"
#include "device_view.hpp"

#include <vulkan/vulkan.h>
#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace mikumikustudio::vulkan {
namespace {

constexpr std::uint32_t groupSize = 64;
constexpr std::uint32_t buffers = 3;

bool SupportsCompute(const VkPhysicalDeviceLimits& limits) noexcept {
    return limits.maxComputeWorkGroupInvocations >= groupSize && limits.maxComputeWorkGroupSize[0] >= groupSize &&
           limits.maxPerStageDescriptorStorageBuffers >= buffers && limits.maxDescriptorSetStorageBuffers >= buffers &&
           limits.maxPushConstantsSize >= sizeof(std::uint32_t);
}

void ValidateSpirv(const std::uint32_t* spirv, std::size_t words) {
    if (!spirv || words < 5 || words > std::numeric_limits<std::size_t>::max() / sizeof(*spirv) ||
        spirv[0] != 0x07230203u) throw std::runtime_error("invalid compute SPIR-V header");
}

template<class T>
T Info(VkStructureType type) {
    T info{};
    info.sType = type;
    return info;
}

int Priority(VkPhysicalDeviceType type) {
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return 4;
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return 3;
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return 2;
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return 0;
    default: return 1;
    }
}

struct Buffer {
    VkBuffer handle = VK_NULL_HANDLE;
    VkDeviceMemory allocation = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize capacity = 0;
    std::uint32_t heap = 0;
    bool coherent = false;

    void Release(VkDevice device) {
        if (mapped) vkUnmapMemory(device, allocation);
        if (handle) vkDestroyBuffer(device, handle, nullptr);
        if (allocation) vkFreeMemory(device, allocation, nullptr);
        *this = {};
    }
};

} // namespace

struct Compute::Impl {
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice adapter = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties properties{};
    VkPhysicalDeviceMemoryProperties memory{};
    std::uint32_t family = 0;
    VkQueueFlags flags = 0;
    std::string name;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkDescriptorSetLayout bindings = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkShaderModule shader = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkDescriptorPool descriptors = VK_NULL_HANDLE;
    VkDescriptorSet set = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer commands = VK_NULL_HANDLE;
    VkFence done = VK_NULL_HANDLE;
    std::array<Buffer, buffers> storage;
    std::mutex mutex;
    bool lost = false, pending = false;

    ~Impl() {
        if (device) {
            // Only an interrupted wait can leave this synchronous queue busy.
            if (pending) vkDeviceWaitIdle(device);
            if (done) vkDestroyFence(device, done, nullptr);
            if (pool) vkDestroyCommandPool(device, pool, nullptr);
            if (descriptors) vkDestroyDescriptorPool(device, descriptors, nullptr);
            for (auto& buffer : storage) buffer.Release(device);
            if (pipeline) vkDestroyPipeline(device, pipeline, nullptr);
            if (shader) vkDestroyShaderModule(device, shader, nullptr);
            if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
            if (bindings) vkDestroyDescriptorSetLayout(device, bindings, nullptr);
            if (instance) vkDestroyDevice(device, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
    }

    void Check(VkResult result, const char* operation) {
        if (result == VK_SUCCESS) return;
        if (result == VK_ERROR_DEVICE_LOST) lost = true;
        std::string message = std::string(operation) + " failed";
        if (!name.empty()) message += " on " + name;
        if (result == VK_ERROR_INCOMPATIBLE_DRIVER) message += " (no compatible Vulkan driver)";
        else if (lost) message += " (device lost)";
        else message += " (Vulkan result " + std::to_string(result) + ")";
        throw std::runtime_error(message);
    }

    // Publish a handle only after successful creation. A failed constructor
    // still destroys the already created objects through Impl.
    template<class Handle, class Create, class... Args>
    void Make(Handle& handle, const char* operation, Create create, Args... args) {
        Handle result{};
        Check(create(args..., nullptr, &result), operation);
        handle = result;
    }

    void Select(const std::string& requested, bool graphics) {
        auto create = Info<VkInstanceCreateInfo>(VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO);
        Make(instance, "vkCreateInstance", vkCreateInstance, &create);
        std::vector<VkPhysicalDevice> adapters;
        for (;;) {
            std::uint32_t count = 0;
            Check(vkEnumeratePhysicalDevices(instance, &count, nullptr), "enumerate Vulkan devices");
            if (!count) throw std::runtime_error("no Vulkan devices available");
            adapters.resize(count);
            const auto result = vkEnumeratePhysicalDevices(instance, &count, adapters.data());
            if (result == VK_INCOMPLETE) continue;
            Check(result, "enumerate Vulkan devices");
            adapters.resize(count);
            break;
        }
        int best = -1;
        for (const auto candidate : adapters) {
            VkPhysicalDeviceProperties props{};
            vkGetPhysicalDeviceProperties(candidate, &props);
            if (!requested.empty() && requested != props.deviceName) continue;
            if (!SupportsCompute(props.limits)) continue;
            std::uint32_t count = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
            for (std::uint32_t i = 0; i < count; ++i) {
                const auto& q = families[i];
                if (!q.queueCount || !(q.queueFlags & VK_QUEUE_COMPUTE_BIT)) continue;
                if (graphics && !(q.queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
                const int rank = Priority(props.deviceType) * 2 + !(q.queueFlags & VK_QUEUE_GRAPHICS_BIT);
                if (rank <= best) continue;
                best = rank;
                adapter = candidate;
                properties = props;
                family = i;
                flags = q.queueFlags;
            }
        }
        if (!adapter) throw std::runtime_error(std::string(graphics ? "no Vulkan graphics and compute device" :
                                                                      "no compatible Vulkan compute device") +
            (requested.empty() ? std::string{} : " named " + requested));
        name = properties.deviceName;
        vkGetPhysicalDeviceMemoryProperties(adapter, &memory);
        const float priority = 1.0f;
        auto q = Info<VkDeviceQueueCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO);
        q.queueFamilyIndex = family;
        q.queueCount = 1;
        q.pQueuePriorities = &priority;
        auto logical = Info<VkDeviceCreateInfo>(VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO);
        logical.queueCreateInfoCount = 1;
        logical.pQueueCreateInfos = &q;
        Make(device, "vkCreateDevice", vkCreateDevice, adapter, &logical);
        vkGetDeviceQueue(device, family, 0, &queue);
    }

    void Borrow(DeviceView view) {
        if (!view.device || !view.adapter || !view.queue)
            throw std::invalid_argument("incomplete borrowed Vulkan device");
        std::uint32_t count = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(view.adapter, &count, nullptr);
        std::vector<VkQueueFamilyProperties> families(count);
        vkGetPhysicalDeviceQueueFamilyProperties(view.adapter, &count, families.data());
        if (view.family >= count || !families[view.family].queueCount ||
            !(families[view.family].queueFlags & VK_QUEUE_COMPUTE_BIT))
            throw std::invalid_argument("borrowed queue does not support compute");
        adapter = view.adapter;
        device = view.device;
        queue = view.queue;
        family = view.family;
        flags = families[family].queueFlags;
        vkGetPhysicalDeviceProperties(adapter, &properties);
        vkGetPhysicalDeviceMemoryProperties(adapter, &memory);
        name = properties.deviceName;
        if (!SupportsCompute(properties.limits))
            throw std::runtime_error("insufficient compute limits on " + name);
    }

    void Initialize(const std::uint32_t* spirv, std::size_t words) {
        std::array<VkDescriptorSetLayoutBinding, buffers> entries{};
        for (std::uint32_t i = 0; i < buffers; ++i)
            entries[i] = {i, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
        auto desc = Info<VkDescriptorSetLayoutCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO);
        desc.bindingCount = buffers;
        desc.pBindings = entries.data();
        Make(bindings, "vkCreateDescriptorSetLayout", vkCreateDescriptorSetLayout, device, &desc);
        const VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(std::uint32_t)};
        auto spec = Info<VkPipelineLayoutCreateInfo>(VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO);
        spec.setLayoutCount = 1;
        spec.pSetLayouts = &bindings;
        spec.pushConstantRangeCount = 1;
        spec.pPushConstantRanges = &range;
        Make(layout, "vkCreatePipelineLayout", vkCreatePipelineLayout, device, &spec);
        auto code = Info<VkShaderModuleCreateInfo>(VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO);
        code.codeSize = words * sizeof(*spirv);
        code.pCode = spirv;
        Make(shader, "vkCreateShaderModule", vkCreateShaderModule, device, &code);
        auto stage = Info<VkComputePipelineCreateInfo>(VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO);
        stage.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
        stage.stage.module = shader;
        stage.stage.pName = "main";
        stage.layout = layout;
        Check(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &stage, nullptr, &pipeline),
              "vkCreateComputePipelines");
        vkDestroyShaderModule(device, shader, nullptr);
        shader = VK_NULL_HANDLE;

        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, buffers};
        auto dp = Info<VkDescriptorPoolCreateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO);
        dp.maxSets = dp.poolSizeCount = 1;
        dp.pPoolSizes = &size;
        Make(descriptors, "vkCreateDescriptorPool", vkCreateDescriptorPool, device, &dp);
        auto alloc = Info<VkDescriptorSetAllocateInfo>(VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO);
        alloc.descriptorPool = descriptors;
        alloc.descriptorSetCount = 1;
        alloc.pSetLayouts = &bindings;
        Check(vkAllocateDescriptorSets(device, &alloc, &set), "vkAllocateDescriptorSets");
        auto cp = Info<VkCommandPoolCreateInfo>(VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO);
        cp.queueFamilyIndex = family;
        Make(pool, "vkCreateCommandPool", vkCreateCommandPool, device, &cp);
        auto cb = Info<VkCommandBufferAllocateInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO);
        cb.commandPool = pool;
        cb.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cb.commandBufferCount = 1;
        Check(vkAllocateCommandBuffers(device, &cb, &commands), "vkAllocateCommandBuffers");
        auto fence = Info<VkFenceCreateInfo>(VK_STRUCTURE_TYPE_FENCE_CREATE_INFO);
        Make(done, "vkCreateFence", vkCreateFence, device, &fence);
    }

    void Reserve(Buffer& buffer, VkDeviceSize bytes, bool readback) {
        if (buffer.capacity >= bytes) return;
        buffer.Release(device);
        auto create = Info<VkBufferCreateInfo>(VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO);
        create.size = bytes;
        create.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        create.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        Make(buffer.handle, "vkCreateBuffer", vkCreateBuffer, device, &create);
        VkMemoryRequirements requirements{};
        vkGetBufferMemoryRequirements(device, buffer.handle, &requirements);
        int best = -1;
        auto alloc = Info<VkMemoryAllocateInfo>(VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO);
        alloc.allocationSize = requirements.size;
        for (std::uint32_t i = 0; i < memory.memoryTypeCount; ++i) {
            if (!(requirements.memoryTypeBits & (1u << i))) continue;
            const auto& type = memory.memoryTypes[i];
            const auto f = type.propertyFlags;
            if (!(f & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ||
                requirements.size > memory.memoryHeaps[type.heapIndex].size) continue;
            const bool coherent = f & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            const int rank = int(coherent) + 2 * bool(f & (readback ? VK_MEMORY_PROPERTY_HOST_CACHED_BIT :
                                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
            if (rank <= best) continue;
            best = rank;
            alloc.memoryTypeIndex = i;
            buffer.heap = type.heapIndex;
            buffer.coherent = coherent;
        }
        if (best < 0) throw std::runtime_error("no suitable host-visible storage memory on " + name);
        Make(buffer.allocation, "vkAllocateMemory", vkAllocateMemory, device, &alloc);
        Check(vkBindBufferMemory(device, buffer.handle, buffer.allocation, 0), "vkBindBufferMemory");
        void* mapped = nullptr;
        Check(vkMapMemory(device, buffer.allocation, 0, VK_WHOLE_SIZE, 0, &mapped), "vkMapMemory");
        buffer.mapped = mapped;
        buffer.capacity = bytes;
    }

    void Synchronize(const Buffer& buffer, bool readback) {
        if (buffer.coherent) return;
        // Dedicated allocations keep the full range atom aligned, including
        // a partial final atom at the end of the mapped allocation.
        auto range = Info<VkMappedMemoryRange>(VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE);
        range.memory = buffer.allocation;
        range.size = VK_WHOLE_SIZE;
        if (readback) Check(vkInvalidateMappedMemoryRanges(device, 1, &range), "vkInvalidateMappedMemoryRanges");
        else Check(vkFlushMappedMemoryRanges(device, 1, &range), "vkFlushMappedMemoryRanges");
    }

    void Dispatch(std::uint32_t count, std::uint32_t groups) {
        auto begin = Info<VkCommandBufferBeginInfo>(VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO);
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        Check(vkBeginCommandBuffer(commands, &begin), "vkBeginCommandBuffer");
        // Submission makes prior host writes available to the compute queue.
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, pipeline);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, layout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(commands, layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(count), &count);
        vkCmdDispatch(commands, groups, 1, 1);
        auto barrier = Info<VkMemoryBarrier>(VK_STRUCTURE_TYPE_MEMORY_BARRIER);
        barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
        barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                             0, 1, &barrier, 0, nullptr, 0, nullptr);
        Check(vkEndCommandBuffer(commands), "vkEndCommandBuffer");
        auto submit = Info<VkSubmitInfo>(VK_STRUCTURE_TYPE_SUBMIT_INFO);
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &commands;
        Check(vkResetFences(device, 1, &done), "vkResetFences");
        Check(vkQueueSubmit(queue, 1, &submit, done), "vkQueueSubmit");
        pending = true;
        Check(vkWaitForFences(device, 1, &done, VK_TRUE, UINT64_MAX), "vkWaitForFences");
        pending = false;
    }
};

Compute::Compute(const std::uint32_t* spirv, std::size_t words, const std::string& device, bool graphics)
    : impl_(std::make_unique<Impl>()) {
    ValidateSpirv(spirv, words);
    impl_->Select(device, graphics);
    impl_->Initialize(spirv, words);
}

Compute::Compute(const std::uint32_t* spirv, std::size_t words, DeviceView borrowed)
    : impl_(std::make_unique<Impl>()) {
    ValidateSpirv(spirv, words);
    impl_->Borrow(borrowed);
    impl_->Initialize(spirv, words);
}

Compute::~Compute() = default;

DeviceView Compute::View() const noexcept {
    return {impl_->adapter, impl_->device, impl_->queue, impl_->family};
}

const std::string& Compute::DeviceName() const noexcept { return impl_->name; }
bool Compute::Software() const noexcept { return impl_->properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU; }

std::string Compute::DeviceInfo() const {
    const auto& s = *impl_;
    std::lock_guard<std::mutex> lock(impl_->mutex);
    std::ostringstream info;
    info << "driver=" << s.properties.driverVersion << " queue_family=" << s.family
         << " queue_flags=0x" << std::hex << s.flags << std::dec
         << " max_storage_bytes=" << s.properties.limits.maxStorageBufferRange << " heap_bytes=";
    for (std::uint32_t i = 0; i < s.memory.memoryHeapCount; ++i)
        info << (i ? "," : "") << s.memory.memoryHeaps[i].size;
    if (s.storage[0].capacity && s.storage[1].capacity && s.storage[2].capacity)
        info << " buffer_heaps=" << s.storage[0].heap << ',' << s.storage[1].heap << ',' << s.storage[2].heap;
    return info.str();
}

void Compute::Run(const void* vertices, std::size_t vertexBytes, const void* bones, std::size_t boneBytes,
                  void* output, std::size_t outputBytes, std::uint32_t count) {
    if (!count) return;
    auto& s = *impl_;
    std::lock_guard<std::mutex> lock(s.mutex);
    if (s.lost || s.pending) throw std::runtime_error("Vulkan compute device unavailable after failed submission");
    const std::array<VkDeviceSize, buffers> bytes{vertexBytes, boneBytes, outputBytes};
    if (!vertices || !bones || !output) throw std::runtime_error("null compute buffer");
    for (auto size : bytes)
        if (!size || size > s.properties.limits.maxStorageBufferRange)
            throw std::runtime_error("invalid Vulkan storage buffer size " + std::to_string(size));
    const std::uint32_t groups = 1 + (count - 1) / groupSize;
    if (groups > s.properties.limits.maxComputeWorkGroupCount[0])
        throw std::runtime_error("Vulkan dispatch exceeds work group count limit");

    s.Check(vkResetCommandPool(s.device, s.pool, 0), "vkResetCommandPool");
    std::array<VkDescriptorBufferInfo, buffers> ranges{};
    std::array<VkWriteDescriptorSet, buffers> writes{};
    for (std::uint32_t i = 0; i < buffers; ++i) {
        auto& buffer = s.storage[i];
        s.Reserve(buffer, bytes[i], i == 2);
        // Shader array lengths must follow the current sample, even after
        // a larger model has occupied the same backing allocation.
        ranges[i] = {buffer.handle, 0, bytes[i]};
        auto& write = writes[i];
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = s.set;
        write.dstBinding = i;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &ranges[i];
    }
    vkUpdateDescriptorSets(s.device, buffers, writes.data(), 0, nullptr);
    std::memcpy(s.storage[0].mapped, vertices, vertexBytes);
    std::memcpy(s.storage[1].mapped, bones, boneBytes);
    s.Synchronize(s.storage[0], false);
    s.Synchronize(s.storage[1], false);
    s.Dispatch(count, groups);
    s.Synchronize(s.storage[2], true);
    std::memcpy(output, s.storage[2].mapped, outputBytes);
}

} // namespace mikumikustudio::vulkan
