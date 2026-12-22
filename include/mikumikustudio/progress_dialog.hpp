#pragma once

#include <mms/ui_progress.h>
#include <cstdint>
#include <string>

namespace mikumikustudio::progress_dialog {

struct SessionState {
    uint64_t handle = 0;
    float progress = 0.0f;
    uint64_t current = 0;
    uint64_t total = 0;
    bool topmost = false;
    bool open = false;
    std::wstring title;
    std::wstring stage;
    std::wstring item;
};

// Low-level API used by both the host and the mms.ui.progress 1.0 provider.
// Thread-safe for UI-thread calls; owner == 0 denotes the host itself.
MmsResult Begin(uint64_t owner, const MmsUiProgressDescV1& desc, MmsHandle& outHandle,
                bool showWindow = true) noexcept;
MmsResult Update(uint64_t owner, MmsHandle handle, const MmsUiProgressUpdateV1& state) noexcept;
MmsResult End(uint64_t owner, MmsHandle handle, MmsResult finalResult,
              const char* finalTextUtf8 = nullptr) noexcept;
MmsResult SetTopmost(uint64_t owner, MmsHandle handle, bool enabled) noexcept;
void CloseOwner(uint64_t owner) noexcept;
void SetVideoExportHandle(MmsHandle handle) noexcept;
MmsHandle VideoExportHandle() noexcept;
void SetActiveLoadHandle(MmsHandle handle) noexcept;
MmsHandle ActiveLoadHandle() noexcept;
void ReportLoadSubstep(const wchar_t* stageWide, const wchar_t* itemWide,
                       uint64_t current, uint64_t total,
                       float fraction = -1.0f, bool force = false) noexcept;
bool QueryState(MmsHandle handle, SessionState& out) noexcept;
void SetDefaultUiLanguage(int lang) noexcept; // 0=JA, 1=EN, 2=ZH
void SetOwnerWindow(void* hwnd) noexcept;
bool DefaultTopmost() noexcept;
void SetDefaultTopmost(bool enabled) noexcept;

// Convenience RAII helper for host workflows (PMM load, video export, etc.).
class ScopedProgress {
public:
    ScopedProgress() noexcept = default;
    ScopedProgress(const char* titleUtf8, const char* initialStageUtf8,
                   bool topmostDefault = false, bool showWindow = true) noexcept;
    ~ScopedProgress() noexcept;
    ScopedProgress(const ScopedProgress&) = delete;
    ScopedProgress& operator=(const ScopedProgress&) = delete;

    void UpdateFraction(float fraction, const char* stageUtf8 = nullptr,
                        const char* itemUtf8 = nullptr, bool force = false) noexcept;
    void UpdateCount(uint64_t current, uint64_t total, const char* stageUtf8 = nullptr,
                     const char* itemUtf8 = nullptr, bool force = false) noexcept;
    void UpdateWide(float fraction, uint64_t current, uint64_t total,
                    const wchar_t* stageWide = nullptr, const wchar_t* itemWide = nullptr,
                    bool force = false) noexcept;
    void Finish(MmsResult result = MMS_OK, const char* finalTextUtf8 = nullptr) noexcept;
    bool Active() const noexcept { return handle_ != 0; }
    MmsHandle Handle() const noexcept { return handle_; }

private:
    MmsHandle handle_ = 0;
};

}  // namespace mikumikustudio::progress_dialog
