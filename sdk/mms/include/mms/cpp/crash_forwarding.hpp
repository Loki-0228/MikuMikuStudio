#ifndef MMS_CPP_CRASH_FORWARDING_HPP
#define MMS_CPP_CRASH_FORWARDING_HPP

// Forwards static-CRT (/MT) plugin termination events (std::terminate,
// SIGABRT, invalid parameter, pure virtual call) to a Win32 SEH exception
// (0xE0000004) so the host's SetUnhandledExceptionFilter can capture the
// call stack, write error-*.log, and save a crash backup instead of the
// plugin's isolated static CRT calling __fastfail(FAST_FAIL_FATAL_APP_EXIT)
// and terminating silently without a log.

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <atomic>
#include <csignal>
#include <cstdlib>
#include <exception>

namespace mms {
namespace detail {

constexpr DWORD kForwardedFatalCode = 0xE0000004u;

[[noreturn]] inline void ForwardPluginFatal(const char* reason) noexcept {
    ULONG_PTR params[1] = {reinterpret_cast<ULONG_PTR>(reason)};
    RaiseException(kForwardedFatalCode, EXCEPTION_NONCONTINUABLE, 1, params);
    TerminateProcess(GetCurrentProcess(), kForwardedFatalCode);
    std::_Exit(static_cast<int>(kForwardedFatalCode));
}

inline void PluginOnTerminate() noexcept {
    ForwardPluginFatal("plugin std::terminate");
}

inline void PluginOnAbort(int) noexcept {
    ForwardPluginFatal("plugin abort (SIGABRT)");
}

inline void PluginOnInvalidParameter(
    const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) noexcept {
    ForwardPluginFatal("plugin CRT invalid parameter");
}

inline void PluginOnPureCall() noexcept {
    ForwardPluginFatal("plugin pure virtual function call");
}

}  // namespace detail

inline void InstallPluginCrashForwarding() noexcept {
    static std::atomic<bool> installed{false};
    if (installed.exchange(true, std::memory_order_acq_rel)) return;
    _set_error_mode(_OUT_TO_STDERR);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::set_terminate(detail::PluginOnTerminate);
    _set_invalid_parameter_handler(detail::PluginOnInvalidParameter);
    _set_purecall_handler(detail::PluginOnPureCall);
    std::signal(SIGABRT, detail::PluginOnAbort);
}

inline void EnsureThreadStackGuarantee(ULONG bytes = 64 * 1024) noexcept {
    ULONG reserve = bytes;
    SetThreadStackGuarantee(&reserve);
}

}  // namespace mms
#else
namespace mms {
inline void InstallPluginCrashForwarding() noexcept {}
inline void EnsureThreadStackGuarantee(unsigned long = 64 * 1024) noexcept {}
}  // namespace mms
#endif

#endif  // MMS_CPP_CRASH_FORWARDING_HPP
