#include "mikumikustudio/background_save.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "settings_json.hpp"
#include "autosave_rotation.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "../io/crash_snapshot.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/pmm_extension.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/ui_message.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/effect_api.hpp"
#include <atomic>
#include <cwchar>
#include <fcntl.h>
#include <io.h>
#include <share.h>

namespace mikumikustudio::autosave {
namespace fs = std::filesystem;
namespace {
Settings settings;
bool loaded = false, full = false;
// Process-local: neither changing settings nor reopening a project resets this.
bool fullWarningShown = false;
std::wstring fullFolders;
std::atomic<bool> saving{false};
std::atomic<MMDApp*> activeApp{nullptr};
std::atomic<DWORD> mainThread{0};
ULONGLONG nextSave = 0, nextScan = 0;

struct PreparedBackup {
    Settings policy;
    fs::path destination, active;
    std::uint64_t generation = 0;
    bool effects = false;
    std::function<bool()> publish;
};
SRWLOCK preparedLock = SRWLOCK_INIT;
std::unique_ptr<PreparedBackup> prepared;
// Schedule and scene metadata belong to the UI thread alone.
ULONGLONG nextCapture = 0, lastCapture = 0;
std::uint64_t lastRevision = 0;
int lastFrame = 0;

void ReplacePrepared(std::unique_ptr<PreparedBackup> next) noexcept {
    AcquireSRWLockExclusive(&preparedLock);
    prepared.swap(next);
    ReleaseSRWLockExclusive(&preparedLock);
    // Destruction can release a large snapshot. Keep it outside the lock.
}

std::unique_ptr<PreparedBackup> TakePrepared() noexcept {
    if (!TryAcquireSRWLockExclusive(&preparedLock)) return {};
    auto copy = std::move(prepared);
    ReleaseSRWLockExclusive(&preparedLock);
    return copy;
}

fs::path SettingsPath() {
    // Isolated integration tests use a disposable profile, never the user's.
    wchar_t overridePath[32768]{};
    const auto n = GetEnvironmentVariableW(L"MIKUMIKUSTUDIO_AUTOSAVE_CONFIG", overridePath, 32768);
    if (n && n < 32768) return overridePath;
    // Each installation owns its settings. Do not inherit the old shared
    // LOCALAPPDATA profile, whose absolute backup path may belong to another EXE.
    return local_data::File(L"autosave.ini");
}
fs::path NormalizeDirectoryPath(fs::path path) {
    path = path.lexically_normal();
    path.make_preferred();
    // A trailing separator is an empty filename. Trim empty components while
    // retaining the exact drive/share root, including a user-selected root.
    while (!path.empty() && path != path.root_path() && path.filename().empty()) {
        const fs::path parent = path.parent_path();
        if (parent == path) break;
        path = parent;
    }
    return path;
}
fs::path ResolveDirectory(const fs::path& path) {
    if (path.empty()) return {};
    if (path.is_absolute()) return NormalizeDirectoryPath(path);
    const auto base = local_data::ExecutableDirectory();
    return base.empty() ? fs::path{} : NormalizeDirectoryPath(base / path);
}
Settings Defaults() {
    Settings value;
    const auto directory = local_data::File(L"backups");
    if (!directory.empty()) value.directory = directory.wstring();
    return value;
}
bool HasConfigOverride() {
    wchar_t value[32768]{};
    const auto n = GetEnvironmentVariableW(L"MIKUMIKUSTUDIO_AUTOSAVE_CONFIG", value, 32768);
    return n && n < 32768;
}
bool DefaultDirectory(const Settings& value) {
    const auto directory = NormalizeDirectoryPath(value.directory);
    const auto defaultDirectory = Defaults().directory;
    return !defaultDirectory.empty() && _wcsicmp(directory.c_str(),
        NormalizeDirectoryPath(defaultDirectory).c_str()) == 0;
}
std::string SettingsJson(const Settings& value) {
    const bool besideExecutable = DefaultDirectory(value);
    const auto storedDirectory = DisplayDirectory(value.directory);
    const bool relative = !fs::path(storedDirectory).is_absolute();
    return std::string("{\"enabled\":") + settings_json::Bool(value.enabled) +
        ",\"intervalMinutes\":" + std::to_string(value.intervalMinutes) +
        ",\"maxBackups\":" + std::to_string(value.maxBackups) +
        ",\"overwriteOldest\":" + settings_json::Bool(value.overwriteOldest) +
        ",\"keepPrevious\":" + settings_json::Bool(value.keepPrevious) +
        ",\"numberedManualVersions\":" + settings_json::Bool(value.numberedManualVersions) +
        ",\"backupPattern\":" + settings_json::Quote(value.backupPattern) +
        ",\"incrementPattern\":" + settings_json::Quote(value.incrementPattern) +
        ",\"directoryMode\":" + settings_json::Quote(besideExecutable ? "executable" : relative ? "relative" : "custom") +
        ",\"directory\":" + settings_json::Quote(besideExecutable ? std::wstring(L"data/backups") : storedDirectory) + "}";
}
bool SaveCurrentSettings(const Settings& value) {
    return HasConfigOverride() ? SaveSettings(SettingsPath(), value) :
        system_settings::WriteSection("autosave", SettingsJson(value)) == system_settings::Result::Ok;
}
Settings LoadCurrentSettings() {
    if (HasConfigOverride()) return LoadSettings(SettingsPath());
    std::string body;
    const auto result = system_settings::ReadSection("autosave", body);
    if (result == system_settings::Result::Missing) {
        const auto value = LoadSettings(SettingsPath());
        system_settings::CompareExchangeSection("autosave", nullptr, SettingsJson(value));
        return value;
    }
    Settings value = Defaults();
    if (result == system_settings::Result::Ok) try {
        const auto object = settings_json::Object(body);
        value.enabled = settings_json::Bool(object, "enabled", false);
        value.intervalMinutes = settings_json::UInt(object, "intervalMinutes", 1);
        value.maxBackups = settings_json::UInt(object, "maxBackups", 100);
        value.overwriteOldest = settings_json::Bool(object, "overwriteOldest", false);
        value.keepPrevious = settings_json::Bool(object, "keepPrevious", false);
        value.numberedManualVersions = settings_json::Bool(object, "numberedManualVersions", false);
        value.backupPattern = plugins::Wide(settings_json::String(object, "backupPattern", ""));
        value.incrementPattern = plugins::Wide(settings_json::String(object, "incrementPattern", ""));
        if (value.backupPattern == save_naming::PreviousBackupDefault) value.backupPattern = save_naming::BackupDefault;
        if (value.backupPattern.empty()) value.backupPattern = save_naming::BackupDefault;
        if (value.incrementPattern.empty()) value.incrementPattern = save_naming::IncrementDefault;
        if (settings_json::String(object, "directoryMode", "executable") != "executable")
            value.directory = ResolveDirectory(plugins::Wide(settings_json::String(object, "directory"))).wstring();
        std::wstring error;
        if (!Validate(value, error)) return Defaults();
    } catch (...) { return Defaults(); }
    return value;
}
bool Regular(const fs::path& path) {
    const DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
}
bool HasBackupOwnership(const fs::path& path, int fd) {
    if (path.extension() != L".pmm") return false;
    pmm_extension::Document document;
    std::uint64_t standardSize = 0;
    if (pmm_extension::Read(fd, document, standardSize) != pmm_extension::ReadResult::Loaded) return false;
    const auto* marker = pmm_extension::Find(document, kOwnershipKey);
    const auto filename = path.filename().u8string();
    return marker && std::string(marker->value.begin(), marker->value.end()) == filename;
}

bool Owned(const fs::path& path) {
    if (!Regular(path) || path.extension() != L".pmm") return false;
    int fd = -1;
    if (_wsopen_s(&fd, path.c_str(), _O_RDONLY | _O_BINARY, _SH_DENYWR, 0)) return false;
    struct Close { int fd; ~Close() { _close(fd); } } close{fd};
    return HasBackupOwnership(path, fd);
}

std::vector<fs::path> OwnedBackups(const fs::path& directory) {
    std::vector<fs::path> result;
    std::error_code ec;
    fs::directory_iterator it(directory, ec), end;
    if (ec) throw fs::filesystem_error("Read autosave folder", directory, ec);
    for (; it != end; it.increment(ec)) {
        if (ec) throw fs::filesystem_error("Read autosave folder", directory, ec);
        if (Owned(it->path())) result.push_back(it->path());
    }
    if (ec) throw fs::filesystem_error("Read autosave folder", directory, ec);
    return result;
}

HANDLE TryLockBackupDirectory(const fs::path& directory) {
    const auto path = directory / L".mms-autosave.lock";
    return CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        OPEN_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
}

void RetryBackupRetirements(const fs::path& directory) {
    WIN32_FIND_DATAW found{};
    const auto search = FindFirstFileW((directory / L"*.pmm.mms-save.json").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) return;
    FindClose(search);
    const auto handle = TryLockBackupDirectory(directory);
    if (handle == INVALID_HANDLE_VALUE) return;
    struct Unlock { HANDLE value; ~Unlock() { CloseHandle(value); } } unlock{handle};
    try {
        plugins::RecoverBackupRetirements(directory);
    } catch (...) {
        runtime_log::WritePath("AUTOSAVE backup retirement could not be recovered", directory.c_str());
    }
}

rotation::Plan PrepareRotation(const fs::path& directory, const Settings& value) {
    plugins::RecoverBackupRetirements(directory);
    auto plan = rotation::Prepare(OwnedBackups(directory), value.maxBackups, value.overwriteOldest,
        rotation::ReadWriteTime);
    if (plan.action == rotation::Action::AgeUnavailable)
        runtime_log::WritePath("AUTOSAVE rotation deferred: could not read backup age", directory.c_str());
    return plan;
}

plugins::BackupRemoval RemoveOwnedBackup(const fs::path& path, bool removeEffects) {
    try {
        const auto result = plugins::DeletePluginBackup(path, HasBackupOwnership, removeEffects);
        if (result == plugins::BackupRemoval::CleanupIncomplete)
            runtime_log::WritePath("AUTOSAVE backup retirement recovery is pending", path.c_str());
        return result;
    } catch (...) {
        runtime_log::WritePath("AUTOSAVE could not verify or remove backup", path.c_str());
        return plugins::BackupRemoval::NotRemoved;
    }
}

enum class Rotation { WithinLimit, Replaced, CleanupIncomplete, Full };

Rotation FinishRotation(const std::vector<fs::path>& old, unsigned limit,
                        const fs::path& active, const fs::path& destination, bool effectsPublished) {
    auto remaining = old.size();
    if (remaining < limit) return Rotation::WithinLimit;

    for (const auto& candidate : old) {
        std::error_code sameError;
        if (_wcsicmp(candidate.c_str(), active.c_str()) == 0 ||
            (!active.empty() && fs::equivalent(candidate, active, sameError))) continue;
        const auto removed = RemoveOwnedBackup(candidate, true);
        if (removed == plugins::BackupRemoval::CleanupIncomplete) return Rotation::CleanupIncomplete;
        if (removed == plugins::BackupRemoval::NotRemoved) break;
        if (--remaining < limit) return Rotation::Replaced;
    }

    // Keep a published PMM/EMM together and retry cleanup at a later backup.
    // The legacy rollback only withdraws a PMM and its plugin sidecar.
    if (effectsPublished || remaining < old.size()) return Rotation::CleanupIncomplete;
    if (RemoveOwnedBackup(destination, false) != plugins::BackupRemoval::Removed) return Rotation::CleanupIncomplete;
    // MME is notified only after retention. Any EMM at this candidate's
    // path was created independently and does not belong to this rollback.
    return Rotation::Full;
}

void SetFull(MMDApp* app, bool value) {
    if (full == value) return;
    full = value;
    if (app && IsWindow(app->MainWindow())) {
        DrawMenuBar(app->MainWindow());
        PaintMenuWarning(app);
    }
}
void RefreshCapacity(MMDApp* app, bool retryRetirements = false) noexcept {
    try {
        // Publish the complete scan only. Allocation failure must not erase a
        // known-full folder or leave a partially constructed warning behind.
        std::wstring folders;
        const fs::path crashDirectory = Defaults().directory;
        const fs::path periodicDirectory = settings.directory;
        const auto inspect = [&](const fs::path& directory) {
            if (directory.empty()) return;
            try {
                if (retryRetirements) RetryBackupRetirements(directory);
                if (OwnedBackups(directory).size() >= settings.maxBackups) {
                    if (!folders.empty()) folders += L"\n";
                    folders += directory.native();
                }
            } catch (const fs::filesystem_error&) {
                // Missing or unreadable folders do not suppress the other scan.
            }
        };
        inspect(periodicDirectory);
        std::error_code ec;
        if (_wcsicmp(periodicDirectory.c_str(), crashDirectory.c_str()) != 0 &&
            !fs::equivalent(periodicDirectory, crashDirectory, ec)) inspect(crashDirectory);
        fullFolders.swap(folders);
        SetFull(app, !fullFolders.empty());
    } catch (...) {
        runtime_log::Write("AUTOSAVE capacity scan failed; retaining previous status");
    }
}
bool Ready(MMDApp* app, bool crash) {
    return app && GetCurrentThreadId() == mainThread && IsWindow(app->MainWindow()) &&
        !app->SceneMutationInProgress() && !SceneSaveInProgress() && !bake::UiLocked() &&
        (crash || (IsWindowEnabled(app->MainWindow()) && !app->RecordingWindow() &&
            !app->PlaybackActive() && !app->FrameStepPlayback() && !GetCapture()));
}
bool HasRecoveryContent(MMDApp* app) {
    // No filename does not mean no work: camera/light edits and deletion of
    // the last model must still be recoverable. Also retain loaded scenes
    // whose dirty flag has been cleared by a manual save.
    if (*app->EnvFileName() || app->SceneModified()) return true;
    for (int slot = 0; slot < kModelSlotCount; ++slot)
        if (app->ModelSlot(slot) || app->AccessorySlot(slot)) return true;
    return false;
}
void WarnIfFull(MMDApp* app) noexcept {
    if (!full || fullWarningShown || saving.load() || !Ready(app, false) ||
        !IsWindowVisible(app->MainWindow()) || IsIconic(app->MainWindow())) return;
    try {
        const std::wstring message = std::wstring(Text(app,
            L"以下备份文件夹已达到数量上限（", L"These backup folders have reached the limit (",
            L"次のバックアップフォルダーが保存数の上限（")) + std::to_wstring(settings.maxBackups) +
            Text(app, L" 份）：\n\n", L" files):\n\n", L" 件）に達しました：\n\n") + fullFolders + L"\n\n" +
            (settings.overwriteOldest ? Text(app,
                L"已开启覆盖旧备份，后续备份将尝试替换最旧的备份。",
                L"Overwrite oldest is enabled. Future backups will try to replace the oldest backup.",
                L"古いバックアップの上書きが有効です。次回は最も古いバックアップの置き換えを試みます。") : Text(app,
                L"已关闭覆盖旧备份，这些文件夹暂时无法保存新备份。请清理不再需要的备份，或在“自动备份设置”中增加上限、开启覆盖旧备份。",
                L"Overwrite oldest is disabled, so new backups cannot be saved in these folders. Remove unneeded backups, or raise the limit or enable overwriting in Automatic backup settings.",
                L"古いバックアップの上書きが無効なため、これらのフォルダーには新しく保存できません。不要なバックアップを削除するか、「自動バックアップ設定」で上限を増やすか上書きを有効にしてください。")) +
            Text(app, L"\n\n本次启动不再提示。", L"\n\nThis warning will not appear again until you restart MMS.",
                L"\n\nMMS を再起動するまで、この警告は再表示されません。");
        // Set before entering the modal loop, including any reentrant idle work.
        fullWarningShown = true;
        if (!ShowUiMessageBox(app, app->MainWindow(), message.c_str(), Text(app,
            L"备份文件夹已满", L"Backup folder is full", L"バックアップフォルダーがいっぱいです"), MB_OK | MB_ICONWARNING))
            fullWarningShown = false; // A box that could not be created was not shown.
    } catch (...) {
        fullWarningShown = false;
        runtime_log::Write("AUTOSAVE capacity warning deferred");
    }
}
fs::path NewName(MMDApp* app, bool crash, const fs::path& directory) {
    std::wstring stem = save_naming::ProjectStem(app->EnvFileName(), app->PmmProjectSettings().document);
    // A recovered backup continues the original name instead of nesting timestamps.
    const auto suffix = stem.rfind(L"_autosave_");
    if (suffix != std::wstring::npos && !pmm_extension::Find(app->PmmProjectSettings().document, save_naming::BaseKey) &&
        Owned(app->EnvFileName())) stem.resize(suffix);
    if (stem.empty()) stem = Text(app, L"未命名", L"Untitled", L"無題");
    return save_naming::Next(directory, Current().backupPattern, stem, crash);
}
Result WriteBackup(MMDApp* app, bool crash, PreparedBackup* frozen) noexcept;

void RecoverScene(bool frozenOnly) {
    auto* app = activeApp.load();
    if (!app) return;
    // A plugin can also be called by Windows or a foreign runtime without
    // entering the host's callback scope. Never re-enter it if we have a copy.
    auto backup = TakePrepared();
    const bool ui = !frozenOnly && GetCurrentThreadId() == mainThread.load();
    if (backup && ui && backup->generation != app->SceneGeneration()) backup.reset();
    if (!backup && (!ui || !Ready(app, true) || GetCapture() || plugins::InCallback())) {
        runtime_log::Write("CRASH_BACKUP skipped: no safe snapshot");
        return;
    }
    const auto result = backup ? WriteBackup(nullptr, true, backup.get()) : BackupNow(app, true);
    const char* source = backup ? "snapshot" : "live";
    const char* status = result == Result::Saved ? "saved" : result == Result::Full ? "folder full" :
        result == Result::Busy ? "scene busy or folder locked" : "save failed";
    runtime_log::Write("CRASH_BACKUP %s source=%s", status, source);
}

// Windows SEH is deliberately isolated from C++ stack-unwinding objects.
void CrashAttempt(unsigned long code, bool frozenOnly) noexcept {
    // Even the disk-only writer allocates. Skip a damaged heap or exhausted stack.
    if (code == EXCEPTION_STACK_OVERFLOW || code == 0xC0000374UL || code == 0xC0000409UL ||
        code == 0xC0000602UL || !activeApp.load() || saving.load()) {
        runtime_log::Write("CRASH_BACKUP skipped: unsafe exception, backup active, or unavailable scene");
        return;
    }
    __try {
        RecoverScene(frozenOnly);
    }
    __except (EXCEPTION_EXECUTE_HANDLER) {
        runtime_log::Write("CRASH_BACKUP failed with exception=0x%08lX", GetExceptionCode());
    }
}
}

Settings LoadSettings(const fs::path& path) {
    Settings value = Defaults();
    if (path.empty()) return value;
    wchar_t directory[32768]{};
    wchar_t directoryMode[32]{};
    GetPrivateProfileStringW(L"autosave", L"directoryMode", L"custom", directoryMode, 32, path.c_str());
    if (wcscmp(directoryMode, L"executable") != 0) {
        GetPrivateProfileStringW(L"autosave", L"directory", value.directory.c_str(), directory, 32768, path.c_str());
        value.directory = ResolveDirectory(directory).wstring();
    }
    value.enabled = GetPrivateProfileIntW(L"autosave", L"enabled", 0, path.c_str()) == 1;
    value.intervalMinutes = GetPrivateProfileIntW(L"autosave", L"intervalMinutes", 1, path.c_str());
    value.maxBackups = GetPrivateProfileIntW(L"autosave", L"maxBackups", 100, path.c_str());
    value.overwriteOldest = GetPrivateProfileIntW(L"autosave", L"overwriteOldest", 0, path.c_str()) == 1;
    value.keepPrevious = GetPrivateProfileIntW(L"autosave", L"keepPrevious", 0, path.c_str()) == 1;
    value.numberedManualVersions = GetPrivateProfileIntW(L"autosave", L"numberedManualVersions", 0, path.c_str()) == 1;
    wchar_t pattern[512]{};
    GetPrivateProfileStringW(L"autosave", L"backupPattern", save_naming::BackupDefault, pattern, 512, path.c_str());
    value.backupPattern=pattern;
    if(value.backupPattern==save_naming::PreviousBackupDefault)value.backupPattern=save_naming::BackupDefault;
    GetPrivateProfileStringW(L"autosave", L"incrementPattern", save_naming::IncrementDefault, pattern, 512, path.c_str());
    value.incrementPattern=pattern;
    std::wstring error;
    return Validate(value, error) ? value : Defaults();
}
std::wstring DisplayDirectory(const std::wstring& directory) {
    const auto path = ResolveDirectory(directory);
    const auto base = NormalizeDirectoryPath(local_data::ExecutableDirectory());
    if (path.empty() || base.empty()) return directory;
    const auto absolute = path.wstring();
    auto prefix = base.wstring();
    if (_wcsicmp(absolute.c_str(), prefix.c_str()) == 0) return L".";
    if (prefix.back() != L'\\') prefix += L"\\";
    if (absolute.size() > prefix.size() && _wcsnicmp(absolute.c_str(), prefix.c_str(), prefix.size()) == 0)
        return absolute.substr(prefix.size());
    return absolute;
}
bool Validate(const Settings& value, std::wstring& error, unsigned char language) {
    error.clear();
    if (value.intervalMinutes < 1 || value.intervalMinutes > 1440)
        error = UiText3(language, L"バックアップ間隔は 1～1440 分で指定してください。",
            L"Set the backup interval to 1–1440 minutes.", L"备份间隔须为 1 至 1440 分钟。");
    else if (value.maxBackups < 1 || value.maxBackups > 100000)
        error = UiText3(language, L"バックアップの保存上限は 1～100000 件で指定してください。",
            L"Set the backup limit to 1–100000 files.", L"备份上限须为 1 至 100000 份。");
    else if (value.directory.empty() || !fs::path(value.directory).is_absolute() ||
        value.directory.size() > 200 || value.directory.find_first_of(L"\r\n") != std::wstring::npos)
        error = UiText3(language, L"パスが 200 文字以内の有効なバックアップフォルダーを選択してください。",
            L"Choose a valid backup folder with a path of at most 200 characters.",
            L"请选择有效的备份文件夹，路径长度不超过 200 个字符。");
    return error.empty() && save_naming::Validate(value.backupPattern, error, language) &&
        save_naming::Validate(value.incrementPattern, error, language);
}
bool SaveSettings(const fs::path& path, const Settings& value) {
    std::wstring error;
    if (path.empty() || !Validate(value, error)) return false;
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) return false;
    const auto temporary = path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    const bool besideExecutable = DefaultDirectory(value);
    const auto storedDirectory = DisplayDirectory(value.directory);
    const bool relative = !fs::path(storedDirectory).is_absolute();
    const std::wstring body = L"\xfeff[autosave]\r\nenabled=" + std::to_wstring(value.enabled) +
        L"\r\nintervalMinutes=" + std::to_wstring(value.intervalMinutes) + L"\r\nmaxBackups=" +
        std::to_wstring(value.maxBackups) + L"\r\noverwriteOldest=" + std::to_wstring(value.overwriteOldest) +
        L"\r\nkeepPrevious=" + std::to_wstring(value.keepPrevious) +
        L"\r\nnumberedManualVersions=" + std::to_wstring(value.numberedManualVersions) +
        L"\r\nbackupPattern=" + value.backupPattern + L"\r\nincrementPattern=" + value.incrementPattern +
        L"\r\ndirectoryMode=" + (besideExecutable ? L"executable" : relative ? L"relative" : L"custom") +
        L"\r\ndirectory=" + (besideExecutable ? std::wstring(L"data/backups") : storedDirectory) + L"\r\n";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const DWORD size = static_cast<DWORD>(body.size() * sizeof(wchar_t));
    bool ok = WriteFile(file, body.data(), size, &written, nullptr) && written == size && FlushFileBuffers(file);
    CloseHandle(file);
    ok = ok && MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    if (!ok) DeleteFileW(temporary.c_str());
    // Invalidate the Win32 profile API cache after the atomic replacement.
    WritePrivateProfileStringW(nullptr, nullptr, nullptr, path.c_str());
    return ok;
}
const Settings& Current() {
    if (!loaded) {
        settings = LoadCurrentSettings(); loaded = true;
    }
    return settings;
}
bool Configure(MMDApp* app, const Settings& value, std::wstring& error) {
    if (!Validate(value, error, app ? app->EnglishUI() : kUiEnglish)) return false;
    if (value.enabled || value.directory != Current().directory) {
        std::error_code ec;
        fs::create_directories(value.directory, ec);
        if (ec) {
            error = Text(app, L"无法创建备份文件夹，请检查路径和权限。",
                L"Cannot create the backup folder. Check the path and permissions.",
                L"バックアップフォルダーを作成できません。パスとアクセス権を確認してください。");
            error += L"\n\n" + value.directory;
            return false;
        }
        // Validate folder changes even with periodic saving off, but allow turning
        // periodic saving off after the existing folder becomes unavailable.
        wchar_t probe[MAX_PATH]{};
        if (!GetTempFileNameW(value.directory.c_str(), L"mms", 0, probe)) {
            error = Text(app, L"备份文件夹不可写，请选择其他文件夹。",
                L"The backup folder is not writable. Choose another folder.",
                L"バックアップフォルダーに書き込めません。別のフォルダーを選択してください。");
            error += L"\n\n" + value.directory;
            return false;
        }
        DeleteFileW(probe);
    }
    if (!SaveCurrentSettings(value)) {
        error = Text(app, L"无法保存自动备份设置。", L"Cannot save automatic backup settings.",
            L"自動バックアップ設定を保存できません。");
        return false;
    }
    settings = value; loaded = true;
    DiscardCrashBackup(app);
    nextSave = GetTickCount64() + ULONGLONG(settings.intervalMinutes) * 60000;
    nextScan = 0;
    RefreshCapacity(app);
    RefreshMenu(app);
    return true;
}
std::vector<fs::path> Backups(const fs::path& directory) {
    return rotation::Rank(OwnedBackups(directory), rotation::ReadWriteTime).paths;
}
bool FolderFull() noexcept { return full; }
bool QueueBackup(MMDApp* app) noexcept {
    try {
        if (!Current().enabled || !Ready(app, false)) return false;
        if (!HasRecoveryContent(app)) return false;
        struct BackupWork {
            Settings settings;
            fs::path destination, active;
            std::vector<fs::path> old;
            HANDLE lock = INVALID_HANDLE_VALUE;
            Rotation rotation = Rotation::WithinLimit;
            ~BackupWork() { if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock); }
        };
        auto work = std::make_shared<BackupWork>();
        work->settings = settings;
        work->destination = NewName(app, false, settings.directory);
        if (work->destination.empty()) {
            background_save::SetStatus(app, background_save::Status::BackupFailed);
            return false;
        }
        if (*app->EnvFileName()) work->active = fs::absolute(app->EnvFileName());
        background_save::Options options;
        options.backup = true;
        options.beforeWrite = [work] {
            fs::create_directories(work->settings.directory);
            work->lock = TryLockBackupDirectory(work->settings.directory);
            if (work->lock == INVALID_HANDLE_VALUE) return false;
            auto plan = PrepareRotation(work->settings.directory, work->settings);
            if (!plan.CanWrite()) {
                work->rotation = Rotation::Full;
                return false;
            }
            work->old = std::move(plan.oldestFirst);
            if (plan.action == rotation::Action::Rotate) background_save::ReportBackupOverwrite();
            return true;
        };
        options.afterWrite = [work](bool effectsPublished) {
            work->rotation = FinishRotation(work->old, work->settings.maxBackups,
                work->active, work->destination, effectsPublished);
            return work->rotation != Rotation::Full;
        };
        options.completed = [app, work, generation = app->SceneGeneration()](bool success) {
            if (app->SceneGeneration() == generation) {
                if (work->rotation == Rotation::Full)
                    background_save::SetStatus(app, background_save::Status::Full);
                else if (success && work->rotation == Rotation::Replaced)
                    background_save::SetStatus(app, background_save::Status::Overwritten);
                else if (success && work->rotation == Rotation::CleanupIncomplete)
                    background_save::SetStatus(app, background_save::Status::BackupCleanupIncomplete);
            }
            nextScan = 0;
            if (success) runtime_log::WritePath("autosave", work->destination.c_str());
        };
        return background_save::Request(app, work->destination.c_str(), std::move(options));
    } catch (...) {
        background_save::SetStatus(app, background_save::Status::BackupFailed);
        runtime_log::Write("AUTOSAVE could not capture backup snapshot");
        return false;
    }
}
namespace {
Result WriteBackup(MMDApp* app, bool crash, PreparedBackup* frozen) noexcept {
    try {
        if (!frozen) {
            if (!Current().enabled && !crash) return Result::Disabled;
            if (!Ready(app, crash)) return Result::Busy;
            if (!crash && !HasRecoveryContent(app)) return Result::Empty;
        }
        if (saving.exchange(true)) return Result::Busy;
        struct Release { ~Release() { saving.store(false); } } release;
        const auto& policy = frozen ? frozen->policy : settings;
        const fs::path directory = frozen ? frozen->destination.parent_path() :
            fs::path(crash ? Defaults().directory : policy.directory);
        if (directory.empty()) return Result::Failed;
        fs::create_directories(directory);
        // Serialize instances sharing one folder; never wait inside a crash handler.
        HANDLE lock = TryLockBackupDirectory(directory);
        if (lock == INVALID_HANDLE_VALUE) return Result::Busy;
        struct Unlock { HANDLE h; ~Unlock() { CloseHandle(h); } } unlock{lock};
        const auto plan = PrepareRotation(directory, policy);
        if (!plan.CanWrite()) {
            if (!crash) RefreshCapacity(app);
            return Result::Full;
        }
        const auto destination = frozen ? frozen->destination : NewName(app, crash, directory);
        bool effectsPublished = false;
        std::unique_ptr<plugins::ProjectSave> completion;
        if (frozen) {
            if (!frozen->publish()) return Result::Failed;
            effectsPublished = frozen->effects;
        } else if (destination.empty() || !SaveSceneBackup(app, destination.c_str(), crash, effectsPublished, completion))
            return Result::Failed;
        // Commit the new backup first. A failed save must never cost an old backup.
        // Also protect the currently opened project even if it is a recovery file.
        std::error_code ec;
        const fs::path active = frozen ? frozen->active :
            (*app->EnvFileName() ? fs::absolute(app->EnvFileName(), ec) : fs::path());
        const auto rotation = FinishRotation(plan.oldestFirst, policy.maxBackups, active, destination, effectsPublished);
        if (rotation == Rotation::Full) {
            if (!crash) RefreshCapacity(app);
            return Result::Full;
        }
        if (completion) completion->FinishSerializers(true);
        if (rotation == Rotation::CleanupIncomplete)
            runtime_log::WritePath("AUTOSAVE saved; old backups could not all be removed", destination.c_str());
        // Legacy notification requires a later render callback. Crash recovery
        // can only include effects captured before the backup was committed.
        if (!crash && !effectsPublished) NotifyEffectFileSave(destination.c_str());
        if (!crash) RefreshCapacity(app);
        runtime_log::WritePath(crash ? "crash_backup" : "autosave", destination.c_str());
        return Result::Saved;
    } catch (const std::exception& error) {
        runtime_log::Write("AUTOSAVE failed: %s", error.what());
        return Result::Failed;
    } catch (...) {
        runtime_log::Write("AUTOSAVE failed with an unknown exception");
        return Result::Failed;
    }
}
}
Result BackupNow(MMDApp* app, bool crash) noexcept {
    return WriteBackup(app, crash, nullptr);
}
void DiscardCrashBackup(MMDApp* app) noexcept {
    if (!app || activeApp.load() != app) return;
    ReplacePrepared({});
    nextCapture = lastCapture = 0;
}
bool RefreshCrashBackup(MMDApp* app, ULONGLONG now) noexcept {
    try {
        if (!app || activeApp.load() != app || now < nextCapture || saving.load()) return false;
        const auto revision = app->SceneRevision();
        // Plugin state may change independently of the scene revision.
        if (lastCapture && now - lastCapture < 60000 && lastRevision == revision && lastFrame == app->CurrentFrame())
            return false;
        if (!Ready(app, false) || plugins::InCallback()) return false;
        if (!HasRecoveryContent(app)) {
            if (lastCapture) DiscardCrashBackup(app);
            return false;
        }
        nextCapture = now + 1000;
        auto backup = std::make_unique<PreparedBackup>();
        backup->policy = Current();
        const fs::path directory = Defaults().directory;
        if (directory.empty()) return false;
        backup->destination = NewName(app, true, directory);
        if (backup->destination.empty()) return false;
        if (*app->EnvFileName()) backup->active = fs::absolute(app->EnvFileName());
        backup->generation = app->SceneGeneration();
        backup->publish = FreezeCrashSnapshot(app, backup->destination.c_str(), backup->effects, lastCapture != 0);
        if (!backup->publish || activeApp.load() != app || backup->generation != app->SceneGeneration() ||
            revision != app->SceneRevision()) return false;
        ReplacePrepared(std::move(backup));
        lastCapture = GetTickCount64();
        nextCapture = lastCapture + 5000;
        lastRevision = revision;
        lastFrame = app->CurrentFrame();
        runtime_log::Trace("CRASH_BACKUP prepared revision=%llu frame=%d", lastRevision, lastFrame);
        return true;
    } catch (...) {
        runtime_log::Write("CRASH_BACKUP snapshot failed, retaining previous recovery point");
        return false;
    }
}
void Initialize(MMDApp* app) {
    Current(); mainThread = GetCurrentThreadId(); activeApp.store(app);
    DiscardCrashBackup(app);
    nextSave = GetTickCount64() + ULONGLONG(settings.intervalMinutes) * 60000;
    nextScan = 0;
    runtime_log::SetCrashBackup(TryCrashBackup, [](unsigned long code) noexcept { CrashAttempt(code, true); });
    RefreshMenu(app);
}
void Shutdown() noexcept {
    runtime_log::SetCrashBackup(nullptr);
    activeApp.store(nullptr);
    ReplacePrepared({});
}
void Tick(MMDApp* app, ULONGLONG now) noexcept {
    try {
        Current();
        if (now >= nextScan && !SceneSaveInProgress()) {
            nextScan = now + 5000;
            RefreshCapacity(app, true);
        }
        WarnIfFull(app);
        if (!settings.enabled || now < nextSave || !Ready(app, false)) return;
        nextSave = now + ULONGLONG(settings.intervalMinutes) * 60000;
        if (!HasRecoveryContent(app)) return;
        if (!QueueBackup(app)) runtime_log::Write("AUTOSAVE could not start backup");
        WarnIfFull(app);
    } catch (...) {
        runtime_log::Write("AUTOSAVE idle work deferred after an exception");
    }
}
void TryCrashBackup(unsigned long code) noexcept {
    CrashAttempt(code, false);
}
}
