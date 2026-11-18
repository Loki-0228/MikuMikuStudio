#include "original_camera_memory.hpp"
#include "legacy_main_data_binding.hpp"
#include <cstring>

namespace mikumikustudio::plugins {
namespace {
void* Reserve(size_t bytes) {
    auto* value = VirtualAlloc(nullptr, bytes, MEM_RESERVE, PAGE_NOACCESS);
    if (!value) throw std::runtime_error("cannot reserve original camera memory view");
    return value;
}
void CommitPage(void* memory, size_t offset, size_t pageSize) {
    auto* page = static_cast<unsigned char*>(memory) + (offset / pageSize) * pageSize;
    if (!VirtualAlloc(page, pageSize, MEM_COMMIT, PAGE_READWRITE))
        throw std::runtime_error("cannot commit original camera memory fields");
}
}
OriginalCameraMemory::OriginalCameraMemory() : thread_(GetCurrentThreadId()) {
    SYSTEM_INFO info{}; GetSystemInfo(&info);
    try {
        reservation_ = Reserve(sizeof(OriginalCameraFields926));
        CommitPage(reservation_, 0, info.dwPageSize);
        CommitPage(reservation_, offsetof(OriginalCameraFields926, distance), info.dwPageSize);
    } catch (...) {
        if (reservation_) VirtualFree(reservation_, 0, MEM_RELEASE);
        throw;
    }
}
OriginalCameraMemory::~OriginalCameraMemory() {
    binding_.reset();
    if (reservation_) VirtualFree(reservation_, 0, MEM_RELEASE);
}
void OriginalCameraMemory::Bind(HMODULE module) {
    if (!module || binding_ || thread_ != GetCurrentThreadId())
        throw std::runtime_error("original camera memory binding boundary");
    // The loader still verifies the original artifact and its 9.26 field
    // layout. Resolve its import/getter through the shared binding instead of
    // hardcoding this DLL's IAT RVA and one compiler-specific call address.
    auto binding = std::make_unique<LegacyMainDataBinding>(module);
    binding->Publish(reservation_);
    binding_ = std::move(binding);
}
void OriginalCameraMemory::Sync(const MmsLegacyCameraStateV1& state, bool cameraMode) noexcept {
    auto& view = *static_cast<OriginalCameraFields926*>(reservation_);
    std::memcpy(view.position, state.position, sizeof(view.position));
    std::memcpy(view.rotation, state.rotation, sizeof(view.rotation));
    view.distance = state.distance; view.cameraMode = cameraMode ? 1 : 0; mode_ = cameraMode;
}
bool OriginalCameraMemory::ReadChanges(MmsLegacyCameraStateV1& state) const noexcept {
    const auto& view = *static_cast<const OriginalCameraFields926*>(reservation_);
    // Mode is a real, read-only mirror for this profile. Do not silently accept
    // unsupported writes, even though the pinned original only reads this byte.
    if (view.cameraMode != unsigned(mode_)) return false;
    std::memcpy(state.position, view.position, sizeof(view.position));
    std::memcpy(state.rotation, view.rotation, sizeof(view.rotation));
    state.distance = view.distance;
    return true;
}
}
