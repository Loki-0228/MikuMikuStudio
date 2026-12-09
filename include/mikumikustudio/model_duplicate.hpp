#pragma once
#include "mikumikustudio/build_profile.hpp"
#include <cstdint>
#include <vector>

namespace mikumikustudio {
class MMDApp;
namespace pmm_extension { struct Document; }

namespace model_duplicate {

constexpr unsigned kDuplicateUnlinkedCommand = 32824;
constexpr unsigned kDuplicateLinkedCommand = 32825;
constexpr unsigned kLinkPanelCommand = 32826;

struct ModelLinkEntry {
    std::uint64_t copyIdLo = 0;
    std::uint64_t copyIdHi = 0;
    std::uint64_t sourceIdLo = 0;
    std::uint64_t sourceIdHi = 0;
    std::int32_t frameOffset = 0;
    bool enabled = true;
    std::uint64_t syncedSceneRevision = 0;
};

#if !MMD_ORIGINAL_PROFILE
bool HandleContextMenu(MMDApp* app, void* targetHwnd, std::intptr_t lParam) noexcept;
bool HandleCommand(MMDApp* app, unsigned command) noexcept;
void CloneModelAnimationAndAppearance(unsigned char* sourceRaw, unsigned char* copyRaw) noexcept;
bool DuplicateModelSlot(MMDApp* app, unsigned sourceSlot, bool linked,
                        std::int32_t frameOffset = 0, unsigned* outCopySlot = nullptr) noexcept;
void SyncLinkedModels(MMDApp* app, double timelineFrame) noexcept;
bool SetLinkFrameOffset(MMDApp* app, unsigned copySlot, std::int32_t frameOffset) noexcept;
bool SetLinkEnabled(MMDApp* app, unsigned copySlot, bool enabled) noexcept;
bool UnlinkModel(MMDApp* app, unsigned copySlot) noexcept;
void CapturePmm(const MMDApp& app, pmm_extension::Document& document);
void LoadPmm(MMDApp& app, const pmm_extension::Document& document);
void ShowLinkManagerDialog(MMDApp* app) noexcept;
#else
inline bool HandleContextMenu(MMDApp*, void*, std::intptr_t) noexcept { return false; }
inline bool HandleCommand(MMDApp*, unsigned) noexcept { return false; }
inline void CloneModelAnimationAndAppearance(unsigned char*, unsigned char*) noexcept {}
inline bool DuplicateModelSlot(MMDApp*, unsigned, bool, std::int32_t = 0, unsigned* = nullptr) noexcept { return false; }
inline void SyncLinkedModels(MMDApp*, double) noexcept {}
inline bool SetLinkFrameOffset(MMDApp*, unsigned, std::int32_t) noexcept { return false; }
inline bool SetLinkEnabled(MMDApp*, unsigned, bool) noexcept { return false; }
inline bool UnlinkModel(MMDApp*, unsigned) noexcept { return false; }
inline void CapturePmm(const MMDApp&, pmm_extension::Document&) {}
inline void LoadPmm(MMDApp&, const pmm_extension::Document&) {}
inline void ShowLinkManagerDialog(MMDApp*) noexcept {}
#endif

}  // namespace model_duplicate
}  // namespace mikumikustudio
