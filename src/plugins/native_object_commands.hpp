#pragma once
#include "mikumikustudio/build_profile.hpp"
#if !MMD_ORIGINAL_PROFILE
#include <Windows.h>
#include <mms/plugin.h>
#include <memory>
#include <string>
#include "shared_history.hpp"
namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins {
class HistoryChange;
// Internal migration routes only. A bound route consumes failure/cancellation;
// the caller must never continue into the legacy immediate-free deletion.
bool TryDeleteBoundModel(MMDApp*, HWND) noexcept;
bool TryDeleteBoundAccessory(MMDApp*, HWND) noexcept;
inline constexpr NativeHistoryAction kAccessoryObjectDeletionHistoryLabel{"Delete accessory", HistoryKind::SceneObject};
inline constexpr NativeHistoryAction kAccessoryObjectImportHistoryLabel{"Import accessory", HistoryKind::SceneObject};
inline constexpr NativeHistoryAction kModelObjectDeletionHistoryLabel{"Delete model", HistoryKind::SceneObject};
inline constexpr NativeHistoryAction kModelObjectImportHistoryLabel{"Import model", HistoryKind::SceneObject};
// The modern accessory panel always uses the journal, including normal startup.
void DeleteAccessoryWithHistory(MMDApp*, HWND) noexcept;
bool TryDeleteModelWithHistory(MMDApp*, HWND) noexcept;
MmsResult RemoveAccessoryFromPlugin(MMDApp&, MmsObjectRef) noexcept;
MmsResult RemoveModelFromPlugin(MMDApp&, MmsObjectRef) noexcept;
bool TryImportBoundModel(MMDApp*, const wchar_t*, bool showInfo) noexcept;
// Runs while the prepared model is still private. Failure drops it before journal admission.
using ModelImportInitializer = MmsResult (*)(unsigned char* model, void* context) noexcept;
bool TryImportModelWithHistory(MMDApp*, const wchar_t*, bool showInfo, MmsResult&,
    ModelImportInitializer initialize = nullptr, void* context = nullptr) noexcept;
bool TryImportBoundAccessory(MMDApp*, const wchar_t*) noexcept;
MmsResult ImportAccessoryWithHistory(MMDApp*, const wchar_t*, std::string* diagnostic = nullptr) noexcept;
MmsResult ImportAccessoryFromPlugin(MMDApp&, const wchar_t*, MmsObjectRef&) noexcept;
MmsResult ImportModelFromPlugin(MMDApp&, const wchar_t*, MmsObjectRef&) noexcept;
bool TryEditBoundAccessorySettings(MMDApp*) noexcept;
// Full GUI save captures the source before its file dialog, with or without a
// migration binding. A bound direct writer uses the same guarded publication.
bool TrySaveEnhancedModelDialog(MMDApp*, HWND) noexcept;
bool TrySaveBoundEnhancedModel(MMDApp*, const wchar_t* path) noexcept;
bool InitializeBoundAccessorySettings(MMDApp*, HWND, int& count) noexcept;
bool BoundAccessorySettingsDialog(const MMDApp*, HWND) noexcept;
// Consumes every bound OK, including a refused or stale dialog. The plan is
// read here, but only published by the caller after the modal has closed.
bool AcceptBoundAccessorySettings(MMDApp*, HWND) noexcept;
// deferUi is only for the Manager's already-authorized top-level edit call.
// The caller queues the normal deferred publication notification afterwards.
MmsResult RunBoundObjectHistory(MMDApp&, SharedHistory&, bool redo, bool deferUi = false) noexcept;
// Modal model-order plans are immutable and their scratch editor is closed.
// A successful journal publication remains committed if UI refresh must retry.
MmsResult CommitBoundModelOrder(MMDApp&, SharedHistory&, std::shared_ptr<HistoryChange>, bool calculate) noexcept;
// The operation guard covers confirmation and post-publication Win32 calls.
// Only its synchronous, message-free journal section receives authorization.
bool NativeObjectOperationActive(const MMDApp*) noexcept;
bool NativeObjectPublicationAuthorized(const MMDApp*) noexcept;
// Deferred plugin publication uses this same UI-only refresh. Failed control
// writes are retryable; save/reset must not serialize partial object lists.
bool RefreshBoundObjectUi(MMDApp&, SharedHistory&) noexcept;
// Deferred consumption of one accumulated publication mask. SceneReadout runs
// the original full object/scene refresh above; every other mask only updates
// the history controls and, for Viewport, requests drawing. It never marks the
// project dirty or resets physics: those belong to the publication itself, so an
// old deferred request cannot dirty a scene that was saved afterwards.
bool RefreshBoundHistoryUi(MMDApp&, SharedHistory&, HistoryEffects) noexcept;
bool NativeObjectUiPending(const MMDApp*) noexcept;
void ForgetBoundObjectUi(const MMDApp*) noexcept;
}
#endif
