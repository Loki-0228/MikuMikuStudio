#pragma once
#include <Windows.h>
#include "save_naming.hpp"
#include <string>
#include <vector>
#include <filesystem>
#include <memory>

namespace mikumikustudio {
class MMDApp;
namespace plugins { class ProjectSave; }
// Save to a separate path and keep the active project's name and dirty state.
bool SaveSceneCopy(MMDApp*, const wchar_t* destination);
// Save an autosave or recovery copy and report whether its EMM was committed.
bool SaveSceneBackup(MMDApp*, const wchar_t* destination, bool crash, bool& effectsPublished,
                     std::unique_ptr<plugins::ProjectSave>& completion);
bool SceneSaveInProgress() noexcept;
// UI snapshot capture and completion only; background disk IO permits edits.
bool SceneSaveBlocksEdits() noexcept;
namespace autosave {
inline constexpr unsigned kSettingsCommand = 32813;
inline constexpr char kOwnershipKey[] = "org.mikumikustudio.autosave.filename";
struct Settings {
    bool enabled = false; // Periodic saving only; crash recovery is always armed.
    unsigned intervalMinutes = 1;
    unsigned maxBackups = 100;
    bool overwriteOldest = false;
    bool keepPrevious = false; // Preserve same-directory PMM1 and paired EMM versions.
    // Manual saves only; numbering stays independent of periodic backup retention.
    bool numberedManualVersions = false;
    std::wstring backupPattern = save_naming::BackupDefault;
    std::wstring incrementPattern = save_naming::IncrementDefault;
    std::wstring directory; // Periodic copies only. Crash copies use data/backups.
};
enum class Result { Saved, Disabled, Busy, Full, Failed, Empty };
// Production settings use the autosave section in data/settings.json.
// These explicit INI helpers support tests and one-time legacy migration.
// The default backup directory is resolved beside the current EXE.
Settings LoadSettings(const std::filesystem::path&);
// Display and store installation-contained folders relative to the EXE;
// the live Settings directory remains absolute.
std::wstring DisplayDirectory(const std::wstring&);
bool SaveSettings(const std::filesystem::path&, const Settings&);
bool Validate(const Settings&, std::wstring& error, unsigned char language = kUiEnglish);
const Settings& Current();
bool Configure(MMDApp*, const Settings&, std::wstring& error);
void Initialize(MMDApp*);
void Shutdown() noexcept;
// Invoked only by the outer main loop, never from a nested dialog message loop.
// Optional backup work must not propagate C++ failures into the message loop
// or the fatal-error callback. A failed attempt can be retried later.
void Tick(MMDApp*, ULONGLONG now) noexcept;
Result BackupNow(MMDApp*, bool crash = false) noexcept;
// Periodic UI path: captures now and writes through the shared save worker.
bool QueueBackup(MMDApp*) noexcept;
// A single in-memory recovery point for faults that cannot inspect the live
// scene. Refresh on the UI thread, discard on project replacement.
bool RefreshCrashBackup(MMDApp*, ULONGLONG now) noexcept;
void DiscardCrashBackup(MMDApp*) noexcept;
void TryCrashBackup(unsigned long exceptionCode) noexcept;
// Owned backups, oldest known first, with unknown ages at the end.
std::vector<std::filesystem::path> Backups(const std::filesystem::path&);
bool FolderFull() noexcept;
void RefreshMenu(MMDApp*);
bool HandleCommand(MMDApp*, unsigned);
void PaintMenuWarning(MMDApp*, HDC dc = nullptr);
const wchar_t* Text(MMDApp*, const wchar_t* zh, const wchar_t* en, const wchar_t* ja);
}
}
