#pragma once
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
struct MmsObjectRef;
namespace mikumikustudio {
class MMDApp;
namespace effect_save {
class CompletionTracker;
struct LiveIdentity;
}
namespace plugins {
bool CanRefreshRecovery(MMDApp*) noexcept;
class ProjectSave {
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool PublishFrozenDisk(const wchar_t* staged, int stagedFd, const wchar_t* destination,
        bool copy, bool keepPrevious) noexcept;
public:
    // Capture serializers on the UI thread. The snapshot owns its byte copies;
    // no plugin lease or live scene pointer is needed by PublishDisk.
    explicit ProjectSave(MMDApp*);
    ProjectSave(MMDApp*, const wchar_t* destination, uint32_t kind);
    ~ProjectSave();
    void FinishSerializers(bool published) noexcept;
    bool CaptureEffects(const wchar_t* destination, bool copy, bool numbered, bool captureLegacyBackupEffects);
    bool CanPublishTo(const wchar_t* destination) const noexcept;
    bool HasCapturedEffects() const noexcept;
    bool CapturedEffectsCurrent() const noexcept;
    bool AdoptEffectProjectPath(const wchar_t* destination) const noexcept;
    // One disk publication per snapshot. May run on a worker; the caller keeps
    // this object alive and joins that worker before Complete or destruction.
    bool PublishDisk(const wchar_t* staged, const wchar_t* destination, bool copy, bool keepPrevious = false, bool numberedManualVersions = false) noexcept;
    // Borrow the worker's exclusively opened, delete-on-close PMM stage for
    // this publication call. The caller retains the descriptor.
    bool PublishFrozenDisk(int stagedFd, const wchar_t* destination, bool copy, bool keepPrevious) noexcept;
    bool CompleteFrozenDisk(const wchar_t* destination,
        const effect_save::CompletionTracker&, const effect_save::LiveIdentity&) noexcept;
    // UI thread only, using the same destination/copy arguments as PublishDisk.
    // False means the runtime changed or completion is not ready; an already
    // published pair remains valid. Only the captured scene generation may
    // adopt the saved records. Never reloads plugin state or edits history.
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
void PluginNotifyObjectDuplicated(MMDApp*, const void* sourceNative, const void* copyNative, bool linked, std::int32_t frameOffset);
// A retained deletion supplies the identity captured before its publication.
void PluginNotifyRetainedObjectRemoval(MMDApp*, const MmsObjectRef&);
void PluginNotifyDpiChanged(MMDApp*, unsigned dpi);
void PluginNotifyPropertyChanged(MMDApp*, const std::string& propertyId, uint64_t revision);
void PluginFramePresented(MMDApp*);
void PluginFrameBegin(MMDApp*);
bool PluginDrawPaused(MMDApp*) noexcept;
void PluginFrameEnd(MMDApp*);
// The caller holds the backup directory lock. Validate the ownership marker
// on the supplied open PMM descriptor, then retire its file group under the
// project save lock. The ownership callback borrows the descriptor.
enum class BackupRemoval { NotRemoved, Removed, CleanupIncomplete };
BackupRemoval DeletePluginBackup(const std::filesystem::path&,
    bool (*isOwned)(const std::filesystem::path&, int), bool removeEffects);
// Resume interrupted backup retirements while holding the directory lock.
void RecoverBackupRetirements(const std::filesystem::path&);
}
}
