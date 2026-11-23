#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
struct MmsObjectRef;
namespace mikumikustudio {
class MMDApp;
namespace effect_save {
class CapturedEffects;
class CompletionTracker;
struct LiveIdentity;
struct PublishedPair;
}
namespace plugins {
class ProjectSave {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    // Capture serializers on the UI thread. The snapshot owns its byte copies;
    // no plugin lease or live scene pointer is needed by PublishDisk.
    explicit ProjectSave(MMDApp*);
    ~ProjectSave();
    // One disk publication per snapshot. May run on a worker; the caller keeps
    // this object alive and joins that worker before Complete or destruction.
    bool PublishDisk(const wchar_t* staged, const wchar_t* destination, bool copy, bool keepPrevious = false, bool numberedManualVersions = false) noexcept;
    // Native SAVE-02 entry, not part of the plugin SDK. Only an adapter with
    // a verified frozen capture may opt in; a void MME notification cannot.
    // A published frozen snapshot cannot use the ordinary Complete entry.
    bool PublishFrozenDisk(const wchar_t* staged, const wchar_t* destination, bool copy,
        bool keepPrevious, const effect_save::CapturedEffects&, effect_save::PublishedPair&) noexcept;
    bool CompleteFrozenDisk(const wchar_t* destination,
        const effect_save::CompletionTracker&, const effect_save::LiveIdentity&) noexcept;
    // UI thread only, using the same destination/copy arguments as PublishDisk.
    // False means the runtime changed or completion is not ready; an already
    // published pair remains valid. The caller separately checks its scene
    // generation before completing. Never reloads plugin state or edits history.
    bool Complete(const wchar_t* destination, bool copy) noexcept;
    // Synchronous UI compatibility wrapper. Success describes disk publication,
    // even if a replaced runtime no longer accepts the completion metadata.
    bool Publish(const wchar_t* staged, const wchar_t* destination, bool copy);
};
bool PrepareProjectLoad(MMDApp*, const wchar_t*);
// Called at the first destructive step, before releasing any old scene data.
bool BeginProjectSceneReplacement(MMDApp*);
void CommitProjectLoad(MMDApp*);
void CancelProjectLoad(MMDApp*);
bool ResetPluginProject(MMDApp*);
void PluginProjectSaved(MMDApp*, const wchar_t*);
// Host lifecycle notifications. Each real host action below queues one event
// for the next safe message boundary; when no plugin runtime owns the app the
// call is a no-op.
void PluginNotifyProjectClosed(MMDApp*);
void PluginNotifyLanguageChanged(MMDApp*);
void PluginNotifyDeviceLost(MMDApp*);
void PluginNotifyDeviceRestored(MMDApp*);
// Marks loss and releases plugin device leases before any native Reset work.
// False defers Reset until the current callback has returned. Returns true when
// no plugin runtime owns this application.
bool PluginPrepareDeviceReset(MMDApp*);
void PluginNotifyObjectRemoved(MMDApp*, const void* native);
// A retained deletion supplies the identity captured before its publication.
void PluginNotifyRetainedObjectRemoval(MMDApp*, const MmsObjectRef&);
void PluginNotifyDpiChanged(MMDApp*, unsigned dpi);
void PluginNotifyPropertyChanged(MMDApp*, const std::string& propertyId, uint64_t revision);
void PluginFramePresented(MMDApp*);
void PluginFrameBegin(MMDApp*);
void PluginFrameEnd(MMDApp*);
// Pure filesystem work. The caller holds the backup directory lock. Verify
// ownership and remove this backup only while its project save lock is held.
enum class BackupRemoval { NotRemoved, Removed, SidecarLeft };
BackupRemoval DeletePluginBackup(const std::filesystem::path&,
    bool (*isOwned)(const std::filesystem::path&),
    void (*afterDelete)(const std::filesystem::path&) noexcept = nullptr);
}
}
