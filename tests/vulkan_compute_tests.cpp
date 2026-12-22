#include "vulkan/compute.hpp"
#include "compute_test_spv.hpp"
#include <vulkan/vulkan.h>

#include <algorithm>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <vector>

namespace {
using mikumikustudio::vulkan::Compute;
constexpr auto words = std::size(mms_compute_test_spv);
enum class Fault { None, Driver, MemoryType, Map, Submit, Wait, Invalidate };
Fault fault = Fault::None;
unsigned submissions, allocations, frees, maps, unmaps, flushes, invalidations;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

template<class Operation>
void Reject(Operation op, const char* expected) {
    try {
        op();
    } catch (const std::runtime_error& error) {
        if (std::string(error.what()).find(expected) == std::string::npos) throw;
        return;
    }
    throw std::runtime_error(std::string("missing failure for ") + expected);
}
} // namespace

// Only references from the test executable and its static libraries are
// wrapped. The real loader, driver, commands, buffers and fences are used.
extern "C" {
VkResult __real_vkCreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance*);
VkResult __wrap_vkCreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* callbacks,
                                 VkInstance* instance) {
    if (fault == Fault::Driver) return VK_ERROR_INCOMPATIBLE_DRIVER;
    return __real_vkCreateInstance(info, callbacks, instance);
}

void __real_vkGetPhysicalDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties*);
void __wrap_vkGetPhysicalDeviceProperties(VkPhysicalDevice device, VkPhysicalDeviceProperties* properties) {
    __real_vkGetPhysicalDeviceProperties(device, properties);
    // Make the dispatch boundary deterministic on adapters with larger limits.
    auto& limit = properties->limits.maxComputeWorkGroupCount[0];
    limit = std::min(limit, 33u);
}

void __real_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties*);
void __wrap_vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice device, VkPhysicalDeviceMemoryProperties* memory) {
    __real_vkGetPhysicalDeviceMemoryProperties(device, memory);
    // Exercise explicit host cache management even on coherent UMA devices.
    for (std::uint32_t i = 0; i < memory->memoryTypeCount; ++i)
        memory->memoryTypes[i].propertyFlags &= ~(fault == Fault::MemoryType
            ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT : VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
}

VkResult __real_vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*, VkDeviceMemory*);
VkResult __wrap_vkAllocateMemory(VkDevice device, const VkMemoryAllocateInfo* info,
                                 const VkAllocationCallbacks* callbacks, VkDeviceMemory* memory) {
    const auto result = __real_vkAllocateMemory(device, info, callbacks, memory);
    if (result == VK_SUCCESS) ++allocations;
    return result;
}

void __real_vkFreeMemory(VkDevice, VkDeviceMemory, const VkAllocationCallbacks*);
void __wrap_vkFreeMemory(VkDevice device, VkDeviceMemory memory, const VkAllocationCallbacks* callbacks) {
    if (memory) ++frees;
    __real_vkFreeMemory(device, memory, callbacks);
}

VkResult __real_vkMapMemory(VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkMemoryMapFlags, void**);
VkResult __wrap_vkMapMemory(VkDevice device, VkDeviceMemory memory, VkDeviceSize offset,
                            VkDeviceSize bytes, VkMemoryMapFlags flags, void** output) {
    if (fault == Fault::Map) return VK_ERROR_MEMORY_MAP_FAILED;
    const auto result = __real_vkMapMemory(device, memory, offset, bytes, flags, output);
    if (result == VK_SUCCESS) ++maps;
    return result;
}

void __real_vkUnmapMemory(VkDevice, VkDeviceMemory);
void __wrap_vkUnmapMemory(VkDevice device, VkDeviceMemory memory) {
    ++unmaps;
    __real_vkUnmapMemory(device, memory);
}

VkResult __real_vkFlushMappedMemoryRanges(VkDevice, std::uint32_t, const VkMappedMemoryRange*);
VkResult __wrap_vkFlushMappedMemoryRanges(VkDevice device, std::uint32_t count, const VkMappedMemoryRange* ranges) {
    flushes += count;
    return __real_vkFlushMappedMemoryRanges(device, count, ranges);
}

VkResult __real_vkInvalidateMappedMemoryRanges(VkDevice, std::uint32_t, const VkMappedMemoryRange*);
VkResult __wrap_vkInvalidateMappedMemoryRanges(VkDevice device, std::uint32_t count,
                                               const VkMappedMemoryRange* ranges) {
    invalidations += count;
    if (fault == Fault::Invalidate) return VK_ERROR_OUT_OF_HOST_MEMORY;
    return __real_vkInvalidateMappedMemoryRanges(device, count, ranges);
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
}

namespace {
void Sample(Compute& device, std::uint32_t n) {
    const auto m = n + 2;
    std::vector<std::uint32_t> vertices(n), bones(m), result(n);
    for (std::uint32_t i = 0; i < n; ++i) vertices[i] = i;
    for (std::uint32_t i = 0; i < m; ++i) bones[i] = 7 * i;
    device.Run(vertices.data(), 4 * n, bones.data(), 4 * m, result.data(), 4 * n, n);
    for (std::uint32_t i = 0; i < n; ++i)
        Check(result[i] == 8 * i + 12 * n + 7 * m, "incorrect sample or descriptor range");
}

void Exercise() {
    Reject([] { Compute device(nullptr, 0); }, "SPIR-V");
    fault = Fault::Driver;
    Reject([] { Compute device(mms_compute_test_spv, words); }, "driver");
    fault = Fault::None;
    Reject([] { Compute device(mms_compute_test_spv, words, "MMS nonexistent adapter"); }, "nonexistent");

    std::uint32_t x = 10, y = 4, result = 97;
    const auto one = [&](Compute& device) { device.Run(&x, 4, &y, 4, &result, 4, 1); };
    fault = Fault::MemoryType;
    {
        Compute device(mms_compute_test_spv, words);
        Reject([&] { one(device); }, "host-visible");
        Check(result == 97 && allocations == 0, "incompatible memory type was used");
    }
    fault = Fault::None;
    std::string name;
    {
        Compute device(mms_compute_test_spv, words);
        name = device.DeviceName();
        Check(!name.empty(), "device name missing");
        device.Run(nullptr, 0, nullptr, 0, nullptr, 0, 0);
        Reject([&] { device.Run(nullptr, 4, &y, 4, &result, 4, 1); }, "null");
        Reject([&] { device.Run(&x, 0, &y, 4, &result, 4, 1); }, "buffer size");
        Reject([&] { device.Run(&x, 4, &y, 4, &result, SIZE_MAX, 1); }, "buffer size");
        Reject([&] { Sample(device, 33 * 64 + 1); }, "work group count");
        fault = Fault::Map;
        Reject([&] { one(device); }, "vkMapMemory");
        Check(result == 97 && !submissions, "invalid input published or submitted");
        fault = Fault::None;
        for (auto n : {1, 63, 64, 65, 33 * 64}) Sample(device, n);
        const auto previous = allocations;
        for (auto n : {2, 5, 11, 7, 64}) Sample(device, n);
        Check(previous == allocations, "shrinking samples did not reuse allocations");
        Check(submissions == 10 && flushes == 20 && invalidations == 10, "cache synchronization counts");
        std::cout << name << " software=" << device.Software() << ' ' << device.DeviceInfo() << '\n';
        fault = Fault::Invalidate;
        Reject([&] { one(device); }, "vkInvalidateMappedMemoryRanges");
        Check(result == 97, "incomplete readback published");
        fault = Fault::None;
        Sample(device, 1);
    }
    for (const auto failure : {Fault::Submit, Fault::Wait}) {
        Compute device(mms_compute_test_spv, words, name);
        Check(name == device.DeviceName(), "exact adapter request not honored");
        const auto previous = submissions;
        fault = failure;
        Reject([&] { one(device); }, "device lost");
        fault = Fault::None;
        Reject([&] { one(device); }, "unavailable");
        Check(result == 97 && submissions == previous + 1, "lost device published data or resubmitted");
    }
    Check(maps && allocations && maps == unmaps && allocations == frees, "allocation cleanup");
}
} // namespace

int main() try {
    Exercise();
    std::cout << "PASS Vulkan dispatch, reuse, readback and device loss\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << "FAIL " << e.what() << '\n';
    return 1;
}
