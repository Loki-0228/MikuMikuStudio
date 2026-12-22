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
constexpr unsigned kDuplicateDetachedCommand = 32827;
constexpr unsigned kReplaceModelCommand = 32828;
constexpr unsigned kBatchAdjustKeysCommand = 32829;
constexpr unsigned kTransferExternalParentCommand = 32830;
constexpr unsigned kSurfacePickAttachCommand = 32831;

enum class DuplicateMode {
    KeepMotion,  // Linked copy: keeps animation synced with source via modelLinks.
    KeepAll,     // Independent copy: keeps all keyframes, pose and appearance.
    Detached,    // Clean copy: model geometry only, no copied keyframes or links.
};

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
bool HandleViewportSurfacePick(MMDApp* app, void* hwnd, int clientX, int clientY) noexcept;
bool HandleViewportShortcutModelPick(MMDApp* app, void* hwnd, int clientX, int clientY) noexcept;
void InstallModelComboViewportPickHook(MMDApp* app, void* comboHwnd) noexcept;
bool IsViewportModelPickPending() noexcept;
void CancelViewportModelPick() noexcept;
bool HandleViewportModelPickClick(MMDApp* app, void* hwnd, int clientX, int clientY) noexcept;
bool HandleCommand(MMDApp* app, unsigned command) noexcept;
void CloneModelAnimationAndAppearance(unsigned char* sourceRaw, unsigned char* copyRaw) noexcept;
bool DuplicateModelSlot(MMDApp* app, unsigned sourceSlot, bool linked,
                        std::int32_t frameOffset = 0, unsigned* outCopySlot = nullptr) noexcept;
bool DuplicateModelSlot(MMDApp* app, unsigned sourceSlot, DuplicateMode mode,
                        std::int32_t frameOffset = 0, unsigned* outCopySlot = nullptr) noexcept;
bool ReplaceModelSlotWithFile(MMDApp* app, unsigned sourceSlot, const wchar_t* filePath,
                              unsigned* outNewSlot = nullptr) noexcept;
bool PromptAndReplaceModelSlot(MMDApp* app, unsigned sourceSlot) noexcept;
void SyncLinkedModels(MMDApp* app, double timelineFrame) noexcept;
bool SetLinkFrameOffset(MMDApp* app, unsigned copySlot, std::int32_t frameOffset) noexcept;
bool SetLinkEnabled(MMDApp* app, unsigned copySlot, bool enabled) noexcept;
bool UnlinkModel(MMDApp* app, unsigned copySlot) noexcept;
void CapturePmm(const MMDApp& app, pmm_extension::Document& document);
void LoadPmm(MMDApp& app, const pmm_extension::Document& document);
void ShowLinkManagerDialog(MMDApp* app) noexcept;
void ShowBatchAdjustDialog(MMDApp* app) noexcept;
void ShowTransferExternalParentDialog(MMDApp* app) noexcept;
void ShowSurfaceAttachDialog(MMDApp* app) noexcept;
#else
inline bool HandleContextMenu(MMDApp*, void*, std::intptr_t) noexcept { return false; }
inline bool HandleViewportSurfacePick(MMDApp*, void*, int, int) noexcept { return false; }
inline bool HandleViewportShortcutModelPick(MMDApp*, void*, int, int) noexcept { return false; }
inline void InstallModelComboViewportPickHook(MMDApp*, void*) noexcept {}
inline bool IsViewportModelPickPending() noexcept { return false; }
inline void CancelViewportModelPick() noexcept {}
inline bool HandleViewportModelPickClick(MMDApp*, void*, int, int) noexcept { return false; }
inline bool HandleCommand(MMDApp*, unsigned) noexcept { return false; }
inline void CloneModelAnimationAndAppearance(unsigned char*, unsigned char*) noexcept {}
inline bool DuplicateModelSlot(MMDApp*, unsigned, bool, std::int32_t = 0, unsigned* = nullptr) noexcept { return false; }
inline bool DuplicateModelSlot(MMDApp*, unsigned, DuplicateMode, std::int32_t = 0, unsigned* = nullptr) noexcept { return false; }
inline bool ReplaceModelSlotWithFile(MMDApp*, unsigned, const wchar_t*, unsigned* = nullptr) noexcept { return false; }
inline bool PromptAndReplaceModelSlot(MMDApp*, unsigned) noexcept { return false; }
inline void SyncLinkedModels(MMDApp*, double) noexcept {}
inline bool SetLinkFrameOffset(MMDApp*, unsigned, std::int32_t) noexcept { return false; }
inline bool SetLinkEnabled(MMDApp*, unsigned, bool) noexcept { return false; }
inline bool UnlinkModel(MMDApp*, unsigned) noexcept { return false; }
inline void CapturePmm(const MMDApp&, pmm_extension::Document&) {}
inline void LoadPmm(MMDApp&, const pmm_extension::Document&) {}
inline void ShowLinkManagerDialog(MMDApp*) noexcept {}
inline void ShowBatchAdjustDialog(MMDApp*) noexcept {}
inline void ShowTransferExternalParentDialog(MMDApp*) noexcept {}
inline void ShowSurfaceAttachDialog(MMDApp*) noexcept {}
#endif

}  // namespace model_duplicate
}  // namespace mikumikustudio
