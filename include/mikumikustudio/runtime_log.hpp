#pragma once

#include <cstdarg>

namespace mikumikustudio::runtime_log {
// Runtime diagnostics for the shipped build.  Always enabled, independently
// of the porting-era DIAG probes. The newest messages stay in a bounded
// in-memory ring. A fatal fault saves error-*.log in the diagnostic
// folder (cache/logs beside the EXE by default) and shows a modal report.
// The process only ends after the user presses OK.
void Initialize() noexcept;
// Publish the current UI language while application state is healthy. Crash
// reporting reads only this lock-free snapshot (0 = Japanese, 1 = English,
// 2 = Simplified Chinese), never the application or settings objects.
void SetUiLanguage(unsigned char language) noexcept;
// Optional application-owned, best-effort recovery before showing a fatal error.
// Diagnostics itself remains independent of project serialization.
using CrashBackup = void (*)(unsigned long exceptionCode) noexcept;
// After shutdown begins, only an explicitly registered disk-only writer may run.
void SetCrashBackup(CrashBackup callback, CrashBackup duringShutdown = nullptr) noexcept;
// Publish a validated absolute folder before a fault. No application/settings
// access or heap allocation is needed to retrieve it from the crash handler.
void SetErrorLogDirectory(const wchar_t* directory) noexcept;
void Write(const char* format, ...) noexcept;
void WritePath(const char* label, const wchar_t* path) noexcept;
// The phase must be a string literal (no allocation or application-state
// dereference is needed to retrieve it from the fault handler).
void SetPhase(const char* phase) noexcept;
void Heartbeat(int frame) noexcept;
// Optional append-only diagnostic channel for the hardening guards: the line is
// written to the path named by MIKUMIKUSTUDIO_TRACE_FILE, and nothing at all
// happens - no file, no directory, no descriptor - when that variable is unset
// or empty.  A normal run therefore still creates nothing on disk; the
// variable exists only for field diagnostics.
void Trace(const char* format, ...) noexcept;
void TraceV(const char* format, va_list args) noexcept;
// Marks the process as exiting (the user confirmed the close / the message
// loop ended).  A fault from here on is a teardown fault: the window is gone
// and the settings are already written, so it is recorded silently instead of
// raising the modal report - closing the program normally must not end in an
// error box.
void BeginShutdown() noexcept;
void NormalExit(int code) noexcept;
// Records `reason` and stops the process: the modal last-error window is
// shown first, and the process terminates only once it is acknowledged.
// Use for startup failures that would otherwise exit without any report.
[[noreturn]] void Fatal(const char* reason) noexcept;
}
