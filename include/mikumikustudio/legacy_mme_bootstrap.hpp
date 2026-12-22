#pragma once
#include <filesystem>
#include <string>
#include <string_view>

namespace mikumikustudio::plugins {
struct LegacyMmeStartupStatus {
    std::string id, error;
    std::filesystem::path directory, settingsFile, packageEntry;
    bool loaded = false;
};
// UI thread, before the first D3D creation. A false result means a legacy hook
// initializer failed after it might have touched the host: do not create D3D.
bool BootstrapLegacyMme() noexcept;
const LegacyMmeStartupStatus& LegacyMmeStatus() noexcept;
bool LegacyMmeAssignmentWriterAvailable() noexcept;
bool WriteLegacyMmeAssignments(const wchar_t* temporaryPmm) noexcept;
// Hand off both GetModuleHandle variants to LegacyMainDataBinding.
void ReleaseLegacyMmeHandleRoutes() noexcept;
void RestoreLegacyMmeHandleRoutes() noexcept;
void LogLegacyMmeBinding(std::wstring_view relativePath, const char* layout, const char* result) noexcept;

// Redirect only this thread's managed MME preference I/O for a synchronous
// internal command. The caller keeps the temporary file name alive.
class ScopedLegacyMmeSettingsFile {
    const wchar_t* previous_;
public:
    explicit ScopedLegacyMmeSettingsFile(const wchar_t* temporary) noexcept;
    ~ScopedLegacyMmeSettingsFile();
    ScopedLegacyMmeSettingsFile(const ScopedLegacyMmeSettingsFile&) = delete;
    ScopedLegacyMmeSettingsFile& operator=(const ScopedLegacyMmeSettingsFile&) = delete;
};
}
