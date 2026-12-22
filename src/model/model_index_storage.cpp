#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "model_index_storage.hpp"
#include <map>
#include <mutex>
#include <new>
#include <optional>
#include <stdexcept>
#include <vector>

namespace mikumikustudio::model_indices {

#if defined(_WIN64) && MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
namespace {
struct Block {
    std::size_t bytes;
    std::vector<void*> pages;
    std::uint64_t revision = 0;
};

// A model can be loaded or retired on a worker. All viewport instances
// share each allocation's revision, including after a write-watch reset.
struct Registry {
    std::mutex lock;
    // Construct the map only on the allocation path. Even an empty MSVC
    // map may allocate its sentinel, which must not happen during cleanup.
    std::optional<std::map<const void*, Block>> blocks;
    std::uint64_t next = 1;
};
Registry& Storage() {
    static Registry registry;
    return registry;
}
constexpr std::size_t minimumBytes = 128 * 1024;
}
#endif

void* Allocate(std::size_t bytes) {
#if defined(_WIN64) && MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
    if (bytes >= minimumBytes) {
        if (auto* data = VirtualAlloc(nullptr, bytes, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE)) {
            try {
                SYSTEM_INFO info{};
                GetSystemInfo(&info);
                Block block{bytes, std::vector<void*>(1 + (bytes - 1) / info.dwPageSize)};
                auto& registry = Storage();
                std::lock_guard guard(registry.lock);
                if (!registry.blocks) registry.blocks.emplace();
                if (registry.blocks->emplace(data, std::move(block)).second) return data;
            } catch (const std::bad_alloc&) {
                // Tracking is optional. Keep the ordinary loader allocation path.
            }
            VirtualFree(data, 0, MEM_RELEASE);
        }
    }
#endif
    return ::operator new(bytes);
}

bool ReleaseWatched(void* data) noexcept {
#if defined(_WIN64) && MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
    if (!data) return false;
    auto& registry = Storage();
    {
        std::lock_guard guard(registry.lock);
        if (!registry.blocks || !registry.blocks->erase(data)) return false;
    }
    VirtualFree(data, 0, MEM_RELEASE);
    return true;
#else
    (void)data;
    return false;
#endif
}

std::uint64_t Observe(const void* data, std::size_t bytes) {
#if defined(_WIN64) && MMD_ENABLE_DX12 && !MMD_ORIGINAL_PROFILE
    auto& registry = Storage();
    std::lock_guard guard(registry.lock);
    if (!registry.blocks) return 0;
    const auto found = registry.blocks->find(data);
    if (found == registry.blocks->end()) return 0;
    auto& block = found->second;
    if (bytes > block.bytes) throw std::runtime_error("Native model index range exceeds its allocation");
    if (block.pages.empty() || !registry.next) return 0;

    // Always query the whole allocation, even if the live count shrank.
    // Reset before reading the source so writes during or after capture
    // remain observable. On failure retire the token but retain ownership.
    ULONG_PTR count = block.pages.size();
    DWORD granularity = 0;
    if (GetWriteWatch(WRITE_WATCH_FLAG_RESET, const_cast<void*>(data), block.bytes,
                      block.pages.data(), &count, &granularity) != 0) {
        block.pages.clear();
        return 0;
    }
    if (count || !block.revision) block.revision = registry.next++;
    return block.revision;
#else
    (void)data;
    (void)bytes;
    return 0;
#endif
}

}  // namespace mikumikustudio::model_indices
