// ===========================================================================
// MikuMikuStudio - runtime diagnostics and crash reports
// ===========================================================================
// Normal diagnostics stay in a bounded in-memory ring. Anything that would
// kill the process (unhandled exception, std::terminate, abort, invalid
// parameter, failed startup) saves an error log in the diagnostic
// folder (default: cache/logs beside the EXE) and shows the ring in a modal
// "last error" window.
// MessageBoxW blocks the failing thread, so the process stays alive until the
// user presses OK - a silent flash-exit becomes a readable error report.
//
// Fault-handler constraints:
//   * diagnostics must not allocate, wait for a user-space lock or dereference
//     application state; a busy ring slot is skipped after one atomic attempt,
//     and every buffer is static or on the stack;
//   * the phase is a string literal only (see runtime_log.hpp);
//   * a faulting thread that already reported is not reported twice.
// Project recovery installs a separate, guarded best-effort callback.
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <intrin.h>   // _ReturnAddress

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <csignal>
#include <cstring>
#include <cwchar>
#include <exception>

#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/error_dialogs.hpp"
#include "mikumikustudio/ui_language.hpp"

namespace mikumikustudio::runtime_log {
namespace {

// ---- in-memory record -----------------------------------------------------
constexpr int kRingLines = 192;    // ~60 KiB of history
constexpr int kLineBytes = 320;
constexpr int kDialogLines = 48;   // newest entries rendered into the dialog
constexpr int kDialogChars = 12000;

struct RingLine {
    // Both writers and snapshot readers claim once, without waiting. A fault
    // while owning a slot loses that slot; it cannot stall the crash handler.
    std::atomic_flag occupied = ATOMIC_FLAG_INIT;
    unsigned long long sequence = 0;
    unsigned int length = 0;
    char text[kLineBytes];
};

RingLine ring[kRingLines];
std::atomic<unsigned long long> nextSequence{1};
std::atomic<const char*> phase{"startup"};
std::atomic<bool> reporting{false};
std::atomic<bool> shuttingDown{false};
std::atomic<bool> errorDialogsEnabled{true};
static_assert(std::atomic<unsigned char>::is_always_lock_free);
std::atomic<unsigned char> uiLanguage{kUiEnglish};
constexpr unsigned char kLogLanguage = 3;
std::atomic<CrashBackup> crashBackup{nullptr};
std::atomic<CrashBackup> shutdownBackup{nullptr};
std::atomic<ULONGLONG> lastHeartbeat{0};
wchar_t dialogText[kDialogChars];
wchar_t crashDirectory[32768];
wchar_t cacheDirectory[32768];
SRWLOCK errorDirectoryLock = SRWLOCK_INIT;
wchar_t configuredErrorDirectory[32768];
wchar_t errorLogPath[32768];
char reportUtf8[kDialogChars * 3];
DWORD errorLogFailure = ERROR_SUCCESS;
unsigned long long savedSequence = 1;

const wchar_t* ReportText(unsigned char language, const wchar_t* log,
    const wchar_t* ja, const wchar_t* en, const wchar_t* zh) noexcept {
    if (language == kUiJapanese) return ja;
    if (language == kUiEnglish) return en;
    if (language == kUiChinese) return zh;
    return log;
}
#if defined(MMS_RUNTIME_LOG_TESTS)
using WriteClaimProbe = void (*)() noexcept;
std::atomic<WriteClaimProbe> writeClaimProbe{nullptr};
#endif

void PrepareCrashDirectory() noexcept {
    const DWORD length = GetModuleFileNameW(nullptr, crashDirectory, _countof(crashDirectory));
    if (!length || length >= _countof(crashDirectory)) {
        crashDirectory[0] = L'\0';
        errorLogFailure = ERROR_FILENAME_EXCED_RANGE;
        return;
    }
    wchar_t* separator = std::wcsrchr(crashDirectory, L'\\');
    if (!separator || wcscpy_s(separator + 1,
        _countof(crashDirectory) - (separator + 1 - crashDirectory), L"cache\\logs")) {
        crashDirectory[0] = L'\0';
        errorLogFailure = ERROR_BAD_PATHNAME;
        return;
    }
    wcscpy_s(cacheDirectory, crashDirectory);
    *std::wcsrchr(cacheDirectory, L'\\') = L'\0';
}

void Append(const char* text, size_t size) noexcept {
    if (text == nullptr || size == 0) return;
    if (size > kLineBytes - 1) size = kLineBytes - 1;
    const unsigned long long sequence =
        nextSequence.fetch_add(1, std::memory_order_relaxed);
    RingLine& line = ring[sequence % kRingLines];
    if (line.occupied.test_and_set(std::memory_order_acquire)) return;
    if (line.sequence >= sequence) {
        line.occupied.clear(std::memory_order_release);
        return; // A delayed writer must not replace a newer completed wrap.
    }
#if defined(MMS_RUNTIME_LOG_TESTS)
    if (auto probe = writeClaimProbe.exchange(nullptr)) probe();
#endif
    std::memcpy(line.text, text, size);
    line.text[size] = '\0';
    line.length = static_cast<unsigned int>(size);
    line.sequence = sequence;
    line.occupied.clear(std::memory_order_release);
}

// Copy while owning the slot, then release it before formatting or disk I/O.
// Sequence checks alone would not make concurrent reads of plain text legal.
unsigned CopyLine(unsigned long long sequence, char (&copy)[kLineBytes]) noexcept {
    RingLine& line = ring[sequence % kRingLines];
    if (line.occupied.test_and_set(std::memory_order_acquire)) return 0;
    unsigned length = 0;
    if (line.sequence == sequence && line.length > 0 && line.length < kLineBytes) {
        length = line.length;
        std::memcpy(copy, line.text, length);
        copy[length] = '\0';
    }
    line.occupied.clear(std::memory_order_release);
    return length;
}

// UTC "HH:MM:SS.mmm [tid=N] message".
void Format(char* buffer, size_t capacity, const char* format, va_list args) noexcept {
    SYSTEMTIME now{};
    GetSystemTime(&now);
    const int prefix = std::snprintf(buffer, capacity,
        "%02u:%02u:%02u.%03u [tid=%lu] ",
        now.wHour, now.wMinute, now.wSecond, now.wMilliseconds,
        GetCurrentThreadId());
    if (prefix <= 0 || static_cast<size_t>(prefix) >= capacity) {
        buffer[0] = '\0';
        return;
    }
    std::vsnprintf(buffer + prefix, capacity - static_cast<size_t>(prefix),
                   format, args);
    buffer[capacity - 1] = '\0';
}

void Record(const char* format, va_list args) noexcept {
    char buffer[kLineBytes];
    Format(buffer, sizeof(buffer), format, args);
    Append(buffer, std::strlen(buffer));
}

// ---- dialog rendering -----------------------------------------------------
void AppendText(int& used, const wchar_t* format, ...) noexcept {
    if (used < 0 || used >= kDialogChars - 1) {
        used = kDialogChars - 1;
        return;
    }
    va_list args;
    va_start(args, format);
    const int written = _vsnwprintf_s(dialogText + used,
        static_cast<size_t>(kDialogChars - used), _TRUNCATE, format, args);
    va_end(args);
    if (written < 0) {                       // truncated: buffer is terminated
        used = kDialogChars - 1;
        return;
    }
    used += written;
    dialogText[used] = L'\0';
}

// Narrow strings inside the report are UTF-8 (they can carry Chinese text);
// never print them through the ANSI "%hs" path.
const wchar_t* Widen(const char* utf8, wchar_t* buffer, int capacity) noexcept {
    if (utf8 == nullptr) utf8 = "";
    const int converted = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, buffer, capacity);
    if (converted <= 0) buffer[0] = L'\0';
    return buffer;
}

const wchar_t* ExceptionName(DWORD code, unsigned char language) noexcept {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return ReportText(language, L"访问冲突 / access violation",
        L"アクセス違反", L"access violation", L"访问冲突");
    case EXCEPTION_IN_PAGE_ERROR: return ReportText(language, L"分页错误 / in-page error",
        L"ページインエラー", L"in-page error", L"分页错误");
    case EXCEPTION_ILLEGAL_INSTRUCTION: return ReportText(language, L"非法指令 / illegal instruction",
        L"不正な命令", L"illegal instruction", L"非法指令");
    case EXCEPTION_PRIV_INSTRUCTION: return ReportText(language, L"特权指令 / privileged instruction",
        L"特権命令", L"privileged instruction", L"特权指令");
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return ReportText(language, L"整数除零 / integer divide by zero",
        L"整数のゼロ除算", L"integer divide by zero", L"整数除零");
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return ReportText(language, L"浮点除零 / float divide by zero",
        L"浮動小数点のゼロ除算", L"float divide by zero", L"浮点除零");
    case EXCEPTION_STACK_OVERFLOW: return ReportText(language, L"栈溢出 / stack overflow",
        L"スタックオーバーフロー", L"stack overflow", L"栈溢出");
    case EXCEPTION_DATATYPE_MISALIGNMENT: return ReportText(language, L"对齐错误 / misaligned access",
        L"アラインメント違反", L"misaligned access", L"对齐错误");
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return ReportText(language, L"数组越界 / array bounds exceeded",
        L"配列範囲外のアクセス", L"array bounds exceeded", L"数组越界");
    case 0xC0000374: return ReportText(language, L"堆损坏 / heap corruption",
        L"ヒープの破損", L"heap corruption", L"堆损坏");
    case 0xC0000409: return ReportText(language, L"栈缓冲区溢出 / stack buffer overrun",
        L"スタックバッファーオーバーラン", L"stack buffer overrun", L"栈缓冲区溢出");
    case 0xC0000602: return ReportText(language, L"fail-fast 异常 / fail-fast exception",
        L"fail-fast 例外", L"fail-fast exception", L"fail-fast 异常");
    case 0xE0000004: return ReportText(language, L"应用检测到致命状态 / fatal application state",
        L"アプリケーションが致命的な状態を検出しました", L"fatal application state", L"应用检测到致命状态");
    default: return ReportText(language, L"未知 / unknown", L"不明", L"unknown", L"未知");
    }
}

const wchar_t* AccessName(ULONG_PTR operation, unsigned char language) noexcept {
    switch (operation) {
    case 0: return ReportText(language, L"读取 / read", L"読み取り", L"read", L"读取");
    case 1: return ReportText(language, L"写入 / write", L"書き込み", L"write", L"写入");
    case 8: return ReportText(language, L"执行 / execute", L"実行", L"execute", L"执行");
    default: return ReportText(language, L"其他 / other", L"その他", L"other", L"其他");
    }
}

// Walks the ring oldest-first so the dialog reads like the tail of a log.
void AppendRecentLines(int& used) noexcept {
    wchar_t wide[kLineBytes];
    const unsigned long long next = nextSequence.load(std::memory_order_acquire);
    const unsigned long long first =
        next > static_cast<unsigned long long>(kDialogLines)
            ? next - static_cast<unsigned long long>(kDialogLines)
            : 1ULL;
    for (unsigned long long sequence = first; sequence < next; ++sequence) {
        char copy[kLineBytes];
        const unsigned length = CopyLine(sequence, copy);
        if (!length) continue;
        const int converted = MultiByteToWideChar(CP_UTF8, 0, copy,
            static_cast<int>(length), wide, kLineBytes - 1);
        if (converted <= 0) continue;
        wide[converted] = L'\0';
        AppendText(used, L"%ls\r\n", wide);
        if (used >= kDialogChars - 1) return;
    }
}

// ---- faulting backtrace ---------------------------------------------------
// A fault inside a system DLL (d3d9.dll above all) names only that module in
// the exception record; the callers that made the fatal call are the part the
// report actually needs.  The chain is therefore unwound from the faulting
// context with the kernel-provided table walker, which reads the already
// mapped .pdata of every image: no allocation, no symbol handler, no file.
constexpr int kBacktraceFrames = 24;
void* backtraceFrames[kBacktraceFrames];
int backtraceCount = 0;

constexpr unsigned kCallsiteBefore = 16;
constexpr unsigned kCallsiteAfter = 8;
struct FaultEvidence {
    // The exception context is copied before recovery runs. Do not follow any
    // application or graphics-object pointers found in these registers.
    CONTEXT context;
    bool contextAvailable;
    bool nullExecute;
    bool returnAvailable;
    ULONG_PTR returnAddress;
    unsigned char callsite[kCallsiteBefore + kCallsiteAfter];
    bool readable[kCallsiteBefore + kCallsiteAfter];
};

// Only the winner of reporting.exchange(true) accesses these buffers. Keep
// context copies and module paths off the failing thread's reserved stack.
struct FaultScratch {
    FaultEvidence evidence;
    CONTEXT unwind;
    wchar_t systemD3d[MAX_PATH];
    wchar_t chainedD3d[MAX_PATH];
    wchar_t modulePath[MAX_PATH];
    HMODULE seenModules[10];
};
FaultScratch faultScratch{};

bool ReadFaultMemory(void* destination, ULONG_PTR address, size_t size) noexcept {
    if (!address || !size || address + size - 1 < address) return false;
    MEMORY_BASIC_INFORMATION region{};
    if (!VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) ||
        region.State != MEM_COMMIT || (region.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        return false;
    constexpr DWORD readable = PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
        PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY;
    const auto base = reinterpret_cast<ULONG_PTR>(region.BaseAddress);
    if (!(region.Protect & readable) || address - base >= region.RegionSize ||
        size > region.RegionSize - (address - base)) return false;
    __try {
        std::memcpy(destination, reinterpret_cast<const void*>(address), size);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

void CaptureFaultEvidence(FaultEvidence& evidence, const EXCEPTION_RECORD& record,
                          const CONTEXT* context) noexcept {
    std::memset(&evidence, 0, sizeof(evidence));
    evidence.contextAvailable = ReadFaultMemory(&evidence.context,
        reinterpret_cast<ULONG_PTR>(context), sizeof(evidence.context));
    evidence.nullExecute =
        (record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
         record.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
        record.NumberParameters >= 2 && record.ExceptionInformation[0] == 8 &&
        record.ExceptionInformation[1] == 0;
    if (!evidence.contextAvailable || !evidence.nullExecute) return;
    ULONG_PTR stack = 0;
#if defined(_M_X64)
    stack = static_cast<ULONG_PTR>(evidence.context.Rsp);
#elif defined(_M_IX86)
    stack = static_cast<ULONG_PTR>(evidence.context.Esp);
#endif
    // A null indirect CALL leaves its return address on the faulting stack.
    // A JMP need not do so; keep the raw stack candidate rather than guessing
    // an instruction or following a possibly corrupt object/vtable pointer.
    evidence.returnAvailable = ReadFaultMemory(&evidence.returnAddress, stack,
                                                sizeof(evidence.returnAddress));
    if (!evidence.returnAvailable || evidence.returnAddress < kCallsiteBefore) return;
    const auto start = evidence.returnAddress - kCallsiteBefore;
    for (unsigned i = 0; i < _countof(evidence.callsite); ++i) {
        if (start + i < start) break;
        evidence.readable[i] = ReadFaultMemory(&evidence.callsite[i], start + i, 1);
    }
}

void CaptureBacktrace(const CONTEXT* context) noexcept {
    backtraceCount = 0;
    if (context == nullptr) return;
#if defined(_M_X64)
    CONTEXT& current = faultScratch.unwind;
    current = *context;
    backtraceFrames[backtraceCount++] = reinterpret_cast<void*>(current.Rip);
    // A CALL through a null function pointer still pushes its return address.
    // Unwind that first leaf frame too, otherwise execute-at-zero reports lose
    // the caller and show nothing beyond '#0 0000000000000000'.
    while (backtraceCount < kBacktraceFrames) {
        DWORD64 imageBase = 0;
        PRUNTIME_FUNCTION entry =
            RtlLookupFunctionEntry(current.Rip, &imageBase, nullptr);
        if (entry == nullptr) {
            // The saved RSP can itself be corrupt. Never touch a guard page
            // or rely on running on the same stack to make it readable.
            DWORD64 caller = 0;
            if (current.Rsp > ~DWORD64{0} - sizeof(DWORD64) ||
                !ReadFaultMemory(&caller, current.Rsp, sizeof(caller))) break;
            current.Rip = caller;
            current.Rsp += sizeof(DWORD64);
        } else {
            void* handlerData = nullptr;
            DWORD64 establisherFrame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, imageBase, current.Rip, entry,
                             &current, &handlerData, &establisherFrame,
                             nullptr);
        }
        if (current.Rip == 0) break;
        backtraceFrames[backtraceCount++] =
            reinterpret_cast<void*>(current.Rip);
    }
#elif defined(_M_IX86)
    // x86 builds can omit frame pointers. Retain the fault address and, for a
    // null CALL, the stack return candidate without guessing a frame chain.
    backtraceFrames[backtraceCount++] = reinterpret_cast<void*>(context->Eip);
    if (context->Eip == 0) {
        ULONG_PTR caller = 0;
        if (ReadFaultMemory(&caller, context->Esp, sizeof(caller)) && caller)
            backtraceFrames[backtraceCount++] = reinterpret_cast<void*>(caller);
    }
#endif
}

void CaptureBacktraceSafely(const CONTEXT* context) noexcept {
    __try { CaptureBacktrace(context); }
    __except (EXCEPTION_EXECUTE_HANDLER) { Write("BACKTRACE stopped at an unreadable frame"); }
}

// "module.dll+0x1234" for an address inside a mapped image, else the address.
void FormatFrame(wchar_t* buffer, int capacity, const void* address) noexcept {
    buffer[0] = L'\0';
    const ULONG_PTR value = reinterpret_cast<ULONG_PTR>(address);
    HMODULE module = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(value), &module) &&
        module != nullptr) {
        wchar_t path[MAX_PATH]{};
        const DWORD length = GetModuleFileNameW(module, path, MAX_PATH);
        const wchar_t* name = path;
        for (DWORD i = 0; i < length; ++i) {
            if (path[i] == L'\\' || path[i] == L'/') name = path + i + 1;
        }
        _snwprintf_s(buffer, static_cast<size_t>(capacity), _TRUNCATE,
                     L"%ls+0x%llX", name,
                     static_cast<unsigned long long>(
                         value - reinterpret_cast<ULONG_PTR>(module)));
        return;
    }
    _snwprintf_s(buffer, static_cast<size_t>(capacity), _TRUNCATE, L"%p",
                 address);
}

bool ModuleIdentity(HMODULE module, DWORD& timestamp, DWORD& imageSize) noexcept {
    const auto base = reinterpret_cast<ULONG_PTR>(module);
    MEMORY_BASIC_INFORMATION mapping{};
    if (!VirtualQuery(module, &mapping, sizeof(mapping)) ||
        mapping.Type != MEM_IMAGE || mapping.AllocationBase != module) return false;
    IMAGE_DOS_HEADER dos{};
    if (!ReadFaultMemory(&dos, base, sizeof(dos)) ||
        dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew <= 0 ||
        base + static_cast<ULONG_PTR>(dos.e_lfanew) < base) return false;
    const auto header = base + static_cast<ULONG_PTR>(dos.e_lfanew);
    if (!VirtualQuery(reinterpret_cast<void*>(header), &mapping, sizeof(mapping)) ||
        mapping.Type != MEM_IMAGE || mapping.AllocationBase != module) return false;
    IMAGE_NT_HEADERS nt{};
    if (!ReadFaultMemory(&nt, header, sizeof(nt)) ||
        nt.Signature != IMAGE_NT_SIGNATURE ||
        nt.FileHeader.SizeOfOptionalHeader < sizeof(nt.OptionalHeader) ||
        nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR_MAGIC) return false;
    timestamp = nt.FileHeader.TimeDateStamp;
    imageSize = nt.OptionalHeader.SizeOfImage;
    return true;
}

void AppendFaultEvidence(int& used, const FaultEvidence* evidence, unsigned char language) noexcept {
    if (!evidence) return;
    if (!evidence->contextAvailable) {
        AppendText(used, ReportText(language, L"故障上下文 / fault context: unreadable\r\n",
            L"障害コンテキスト：読み取れません\r\n", L"fault context: unreadable\r\n", L"故障上下文：无法读取\r\n"));
        return;
    }
    const auto& context = evidence->context;
    AppendText(used, ReportText(language, L"故障寄存器 / fault context registers:\r\n",
        L"障害コンテキストのレジスター：\r\n", L"fault context registers:\r\n", L"故障寄存器：\r\n"));
#if defined(_M_X64)
    AppendText(used, L"  RIP=%016llX RSP=%016llX RBP=%016llX EFLAGS=%08lX\r\n",
        context.Rip, context.Rsp, context.Rbp, context.EFlags);
    AppendText(used, L"  RAX=%016llX RBX=%016llX RCX=%016llX RDX=%016llX\r\n",
        context.Rax, context.Rbx, context.Rcx, context.Rdx);
    AppendText(used, L"  RSI=%016llX RDI=%016llX R8=%016llX R9=%016llX\r\n",
        context.Rsi, context.Rdi, context.R8, context.R9);
    AppendText(used, L"  R10=%016llX R11=%016llX R12=%016llX R13=%016llX\r\n",
        context.R10, context.R11, context.R12, context.R13);
    AppendText(used, L"  R14=%016llX R15=%016llX\r\n", context.R14, context.R15);
#elif defined(_M_IX86)
    AppendText(used, L"  EIP=%08lX ESP=%08lX EBP=%08lX EFLAGS=%08lX\r\n",
        context.Eip, context.Esp, context.Ebp, context.EFlags);
    AppendText(used, L"  EAX=%08lX EBX=%08lX ECX=%08lX EDX=%08lX\r\n",
        context.Eax, context.Ebx, context.Ecx, context.Edx);
    AppendText(used, L"  ESI=%08lX EDI=%08lX\r\n", context.Esi, context.Edi);
#else
    AppendText(used, ReportText(language, L"  unsupported register layout\r\n",
        L"  未対応のレジスター構成\r\n", L"  unsupported register layout\r\n", L"  不支持的寄存器布局\r\n"));
#endif
    if (!evidence->nullExecute) return;
    if (!evidence->returnAvailable) {
        AppendText(used, ReportText(language, L"空调用位置 / null execute callsite: stack return unreadable\r\n",
            L"NULL 呼び出し位置：スタックの戻り先を読み取れません\r\n",
            L"null execute callsite: stack return unreadable\r\n", L"空调用位置：无法读取栈返回地址\r\n"));
        return;
    }
    wchar_t frame[320];
    FormatFrame(frame, _countof(frame), reinterpret_cast<void*>(evidence->returnAddress));
    AppendText(used, ReportText(language, L"空调用位置 / null execute callsite: stack_return=%p (%ls)\r\n",
        L"NULL 呼び出し位置：stack_return=%p (%ls)\r\n", L"null execute callsite: stack_return=%p (%ls)\r\n",
        L"空调用位置：stack_return=%p (%ls)\r\n"),
        reinterpret_cast<void*>(evidence->returnAddress), frame);
    AppendText(used, ReportText(language, L"  bytes[-16,+8) (| = return address; ?? = unreadable): ",
        L"  bytes[-16,+8) (| = 戻り先; ?? = 読み取り不可): ",
        L"  bytes[-16,+8) (| = return address; ?? = unreadable): ",
        L"  bytes[-16,+8) (| = 返回地址; ?? = 无法读取): "));
    for (unsigned i = 0; i < _countof(evidence->callsite); ++i) {
        if (i == kCallsiteBefore) AppendText(used, L"| ");
        if (evidence->readable[i]) AppendText(used, L"%02X ",
            static_cast<unsigned>(evidence->callsite[i]));
        else AppendText(used, L"?? ");
    }
    AppendText(used, L"\r\n");
}

int BuildReport(const char* reason, const EXCEPTION_RECORD* record,
                const FaultEvidence* evidence = nullptr, unsigned char language = kLogLanguage) noexcept {
    wchar_t narrow[512];
    int used = 0;
    dialogText[0] = L'\0';
    AppendText(used, ReportText(language, L"MikuMikuStudio 遇到致命错误。\r\nMikuMikuStudio hit a fatal error.\r\n\r\n",
        L"MikuMikuStudio で致命的なエラーが発生しました。\r\n\r\n",
        L"MikuMikuStudio hit a fatal error.\r\n\r\n", L"MikuMikuStudio 遇到致命错误。\r\n\r\n"));
    if (reason != nullptr && *reason != '\0')
        AppendText(used, ReportText(language, L"原因 / reason: %ls\r\n",
            L"原因：%ls\r\n", L"reason: %ls\r\n", L"原因：%ls\r\n"),
                   Widen(reason, narrow, _countof(narrow)));
    if (record != nullptr) {
        AppendText(used, ReportText(language, L"错误代码 / code: 0x%08lX  %ls\r\n",
            L"エラーコード：0x%08lX  %ls\r\n", L"code: 0x%08lX  %ls\r\n", L"错误代码：0x%08lX  %ls\r\n"),
                   static_cast<unsigned long>(record->ExceptionCode),
                   ExceptionName(record->ExceptionCode, language));
        AppendText(used, ReportText(language, L"错误地址 / address: %p\r\n",
            L"エラーアドレス：%p\r\n", L"address: %p\r\n", L"错误地址：%p\r\n"), record->ExceptionAddress);
        MEMORY_BASIC_INFORMATION region{};
        if (record->ExceptionAddress != nullptr &&
            VirtualQuery(record->ExceptionAddress, &region, sizeof(region))) {
            AppendText(used, ReportText(language, L"所属模块 / module: base=%p offset=0x%llX\r\n",
                L"モジュール：base=%p offset=0x%llX\r\n", L"module: base=%p offset=0x%llX\r\n",
                L"所属模块：base=%p offset=0x%llX\r\n"),
                region.AllocationBase,
                static_cast<unsigned long long>(
                    reinterpret_cast<ULONG_PTR>(record->ExceptionAddress) -
                    reinterpret_cast<ULONG_PTR>(region.AllocationBase)));
        }
        if ((record->ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
             record->ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
            record->NumberParameters >= 2) {
            AppendText(used, ReportText(language, L"访问类型 / access: %ls target=0x%llX\r\n",
                L"アクセス：%ls target=0x%llX\r\n", L"access: %ls target=0x%llX\r\n", L"访问类型：%ls target=0x%llX\r\n"),
                AccessName(record->ExceptionInformation[0], language),
                static_cast<unsigned long long>(record->ExceptionInformation[1]));
        }
    }
    AppendText(used, ReportText(language, L"阶段 / phase: %ls\r\n",
        L"段階：%ls\r\n", L"phase: %ls\r\n", L"阶段：%ls\r\n"),
               Widen(phase.load(), narrow, _countof(narrow)));
    AppendText(used, ReportText(language, L"线程 / thread: %lu\r\n",
        L"スレッド：%lu\r\n", L"thread: %lu\r\n", L"线程：%lu\r\n"), GetCurrentThreadId());
    AppendText(used, ReportText(language, L"进程 / process: %lu  arch=%u build=%hs %hs image_base=%p\r\n",
        L"プロセス：%lu  arch=%u build=%hs %hs image_base=%p\r\n",
        L"process: %lu  arch=%u build=%hs %hs image_base=%p\r\n",
        L"进程：%lu  arch=%u build=%hs %hs image_base=%p\r\n"),
        GetCurrentProcessId(), static_cast<unsigned>(sizeof(void*) * 8),
        __DATE__, __TIME__, GetModuleHandleW(nullptr));
    AppendFaultEvidence(used, evidence, language);
    if (backtraceCount > 0) {
        AppendText(used, ReportText(language, L"调用栈 / backtrace (module+offset):\r\n",
            L"コールスタック（モジュール + オフセット）：\r\n", L"backtrace (module+offset):\r\n",
            L"调用栈（模块 + 偏移）：\r\n"));
        for (int i = 0; i < backtraceCount; ++i) {
            wchar_t frame[320];
            FormatFrame(frame, _countof(frame), backtraceFrames[i]);
            AppendText(used, L"  #%d %ls\r\n", i, frame);
        }
    }
    // Equal DLL names do not imply equal code offsets. Record mapped identities
    // without loading libraries, allocating, or consulting the damaged scene.
    AppendText(used, ReportText(language, L"运行库 / loaded graphics modules:\r\n",
        L"読み込まれたグラフィックスモジュール：\r\n", L"loaded graphics modules:\r\n", L"已加载的图形模块：\r\n"));
    auto& systemD3d = faultScratch.systemD3d;
    auto& chainedD3d = faultScratch.chainedD3d;
    const auto systemLength = GetSystemDirectoryW(systemD3d, MAX_PATH);
    if (systemLength && systemLength < MAX_PATH - 11)
        wcscat_s(systemD3d, L"\\d3d9.dll");
    else systemD3d[0] = 0;
    const auto executableLength = GetModuleFileNameW(nullptr, chainedD3d, MAX_PATH);
    if (executableLength && executableLength < MAX_PATH) {
        if (auto* slash = std::wcsrchr(chainedD3d, L'\\')) {
            slash[1] = 0;
            if (std::wcslen(chainedD3d) < MAX_PATH - 15) wcscat_s(chainedD3d, L"x64\\d3d9.dll");
            else chainedD3d[0] = 0;
        }
    } else chainedD3d[0] = 0;
    const wchar_t* modules[] = {nullptr, L"d3d9.dll", L"d3dx9_43.dll", L"d3dx9_32.dll",
        L"MMEffect.dll", L"MMHack.dll", L"d3dcompiler_43.dll", L"d3dcompiler_47.dll", systemD3d, chainedD3d};
    auto& seen = faultScratch.seenModules;
    static_assert(_countof(modules) == _countof(seen));
    unsigned seenCount = 0;
    for (const wchar_t* name : modules) {
        const auto module = GetModuleHandleW(name);
        if (!module) continue;
        bool duplicate = false;
        for (unsigned i = 0; i < seenCount; ++i) if (seen[i] == module) duplicate = true;
        if (duplicate) continue;
        seen[seenCount++] = module;
        auto& path = faultScratch.modulePath;
        path[0] = 0;
        DWORD timestamp = 0, imageSize = 0;
        const auto length = GetModuleFileNameW(module, path, MAX_PATH);
        path[MAX_PATH - 1] = 0;
        const wchar_t* identityName = length ? path :
            name && *name ? name : L"<main image>";
        if (ModuleIdentity(module, timestamp, imageSize))
            AppendText(used, L"  %ls%ls base=%p image_size=0x%lX timestamp=0x%08lX\r\n",
                identityName, length >= MAX_PATH ? L" [path truncated]" : L"",
                module, imageSize, timestamp);
        else
            AppendText(used, L"  %ls%ls base=%p image_size=unavailable timestamp=unavailable\r\n",
                identityName, length >= MAX_PATH ? L" [path truncated]" : L"", module);
    }
    return used;
}

bool WriteBytes(HANDLE file, const char* bytes, DWORD size) noexcept {
    DWORD written = 0;
    if (!WriteFile(file, bytes, size, &written, nullptr) || written != size) {
        errorLogFailure = GetLastError();
        if (!errorLogFailure) errorLogFailure = ERROR_WRITE_FAULT;
        return false;
    }
    return true;
}

bool WriteHistory(HANDLE file, unsigned long long first) noexcept {
    const auto next = nextSequence.load(std::memory_order_acquire);
    const auto oldest = next > kRingLines ? next - kRingLines : 1ULL;
    if (first < oldest) first = oldest;
    for (auto sequence = first; sequence < next; ++sequence) {
        char copy[kLineBytes];
        const unsigned length = CopyLine(sequence, copy);
        if (!length) continue;
        if (!WriteBytes(file, copy, length) || !WriteBytes(file, "\r\n", 2)) return false;
    }
    savedSequence = next;
    return true;
}

void SaveErrorLog(const char* reason, const EXCEPTION_RECORD* record,
                  const FaultEvidence* evidence = nullptr) noexcept {
    // Never wait on a lock held by a faulting thread. Early-startup errors and
    // a fault during a settings update retain the prepared default folder.
    const bool locked = TryAcquireSRWLockShared(&errorDirectoryLock) != FALSE;
    struct Unlock { bool held; ~Unlock() { if (held) ReleaseSRWLockShared(&errorDirectoryLock); } } unlock{locked};
    const wchar_t* directory = locked && *configuredErrorDirectory ? configuredErrorDirectory : crashDirectory;
    if (!*directory) return;
    if (_wcsicmp(directory, crashDirectory) == 0 && !CreateDirectoryW(cacheDirectory, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        errorLogFailure = GetLastError();
        return;
    }
    if (!CreateDirectoryW(directory, nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        errorLogFailure = GetLastError();
        return;
    }
    SYSTEMTIME now{}; GetLocalTime(&now);
    HANDLE file = INVALID_HANDLE_VALUE;
    for (unsigned collision = 0; collision < 32; ++collision) {
        if (_snwprintf_s(errorLogPath, _countof(errorLogPath), _TRUNCATE,
            L"%ls\\error-%04u%02u%02u-%02u%02u%02u-%03u-%lu-%u.log", directory,
            now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
            now.wMilliseconds, GetCurrentProcessId(), collision) < 0) {
            errorLogFailure = ERROR_FILENAME_EXCED_RANGE;
            break;
        }
        file = CreateFileW(errorLogPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
        if (file != INVALID_HANDLE_VALUE) break;
        errorLogFailure = GetLastError();
        if (errorLogFailure != ERROR_FILE_EXISTS && errorLogFailure != ERROR_ALREADY_EXISTS) break;
    }
    if (file == INVALID_HANDLE_VALUE) { errorLogPath[0] = L'\0'; return; }
    errorLogFailure = ERROR_SUCCESS;
    const int used = BuildReport(reason, record, evidence);
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, dialogText, used,
        reportUtf8, sizeof(reportUtf8), nullptr, nullptr);
    bool ok = bytes > 0 && WriteBytes(file, reportUtf8, bytes) &&
        WriteBytes(file, "\r\nLast messages (UTC):\r\n", sizeof("\r\nLast messages (UTC):\r\n") - 1) && WriteHistory(file, 1);
    if (!FlushFileBuffers(file) && !errorLogFailure) errorLogFailure = GetLastError();
    CloseHandle(file);
    if (!ok && !errorLogFailure) errorLogFailure = ERROR_WRITE_FAULT;
}

void SaveRecoveryResult() noexcept {
    if (!*errorLogPath || errorLogFailure) return;
    HANDLE file = CreateFileW(errorLogPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
        OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE) { errorLogFailure = GetLastError(); return; }
    WriteHistory(file, savedSequence);
    if (!FlushFileBuffers(file) && !errorLogFailure) errorLogFailure = GetLastError();
    CloseHandle(file);
}

void ShowLastError(const char* reason, const EXCEPTION_RECORD* record,
                   const FaultEvidence* evidence = nullptr) noexcept {
    if (!ErrorDialogsEnabled()) return;
    const auto language = uiLanguage.load(std::memory_order_relaxed);
    int used = BuildReport(reason, record, evidence, language);
    if (*errorLogPath && !errorLogFailure)
        AppendText(used, ReportText(language, nullptr, L"\r\nエラーログ：%ls\r\n",
            L"\r\nerror log: %ls\r\n", L"\r\n错误日志：%ls\r\n"), errorLogPath);
    else AppendText(used, ReportText(language, nullptr,
        L"\r\nエラーログを保存できませんでした (Win32=%lu)\r\n",
        L"\r\ncould not save error log (Win32=%lu)\r\n", L"\r\n无法保存错误日志 (Win32=%lu)\r\n"), errorLogFailure);
    AppendText(used, ReportText(language, nullptr,
        L"最後の記録：\r\n", L"last messages:\r\n", L"最后记录：\r\n"));
    AppendRecentLines(used);
    AppendText(used, ReportText(language, nullptr,
        L"\r\n「OK」を押すとプログラムを終了します。\r\n(Ctrl+C でこの情報をコピーできます)\r\n",
        L"\r\nPress OK to close the program.\r\n(Ctrl+C copies this text)\r\n",
        L"\r\n点击确定后关闭程序。\r\n(Ctrl+C 复制以上信息)\r\n"));
    const auto* title = ReportText(language, nullptr, L"MikuMikuStudio - 致命的なエラー",
        L"MikuMikuStudio - Fatal error", L"MikuMikuStudio - 致命错误");

    const int result = MessageBoxW(nullptr, dialogText, title,
        MB_OK | MB_ICONERROR | MB_SETFOREGROUND | MB_TOPMOST | MB_TASKMODAL);
    if (result == 0) {
        // The box could not be created (no interactive desktop, exhausted
        // desktop heap).  Retry with the minimal flag set instead of losing
        // the report and letting the process vanish.
        MessageBoxW(nullptr, dialogText, title,
                    MB_OK | MB_ICONERROR);
    }
}

void AttemptRecovery(DWORD code) noexcept {
    auto backup = shuttingDown.load() ? shutdownBackup.load() : crashBackup.load();
    if (backup) backup(code);
    SaveRecoveryResult();
}

[[noreturn]] void Fail(const char* reason, DWORD code, void* address) noexcept {
    if (!reporting.exchange(true)) {
        Write("FATAL %s at %p phase=%s", reason, address,
              phase.load() != nullptr ? phase.load() : "unknown");
        EXCEPTION_RECORD record{};
        record.ExceptionCode = code;
        record.ExceptionAddress = address;
        SaveErrorLog(reason, &record);
        AttemptRecovery(code);
        // Teardown faults (after the close was confirmed) stay silent: the
        // settings are saved and the window is gone, so a modal error box
        // would only look like the program failed to close.
        if (!shuttingDown.load(std::memory_order_relaxed))
            ShowLastError(reason, &record);
    }
    // Reached after the user acknowledged the report (or directly when a
    // second fault arrived while the first report was still up).
    TerminateProcess(GetCurrentProcess(), code);
    std::_Exit(static_cast<int>(code));
}

void OnTerminate() noexcept {
    Fail("std::terminate (未捕获异常 / uncaught exception)", 0xE0000004, _ReturnAddress());
}
void OnAbort(int) {
    Fail("abort (SIGABRT)", 0xE0000004, _ReturnAddress());
}
void OnInvalidParameter(const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) {
    Fail("CRT invalid parameter (无效参数)", 0xE0000004, _ReturnAddress());
}
void OnPureCall() {
    Fail("pure virtual function call (纯虚函数调用)", 0xE0000004, _ReturnAddress());
}

LONG WINAPI OnCrash(EXCEPTION_POINTERS* pointers) noexcept {
    if (reporting.exchange(true)) return EXCEPTION_EXECUTE_HANDLER;
    EXCEPTION_RECORD record{};
    EXCEPTION_POINTERS captured{};
    if (ReadFaultMemory(&captured, reinterpret_cast<ULONG_PTR>(pointers), sizeof(captured)))
        ReadFaultMemory(&record, reinterpret_cast<ULONG_PTR>(captured.ExceptionRecord), sizeof(record));
    record.ExceptionRecord = nullptr;
    Write("CRASH code=0x%08lX address=%p phase=%s thread=%lu",
          static_cast<unsigned long>(record.ExceptionCode),
          record.ExceptionAddress,
          phase.load() != nullptr ? phase.load() : "unknown", GetCurrentThreadId());
    if ((record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION ||
         record.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) &&
        record.NumberParameters >= 2) {
        Write("ACCESS operation=%llu target=0x%llX (0=read,1=write,8=execute)",
              static_cast<unsigned long long>(record.ExceptionInformation[0]),
              static_cast<unsigned long long>(record.ExceptionInformation[1]));
    }
    // Same teardown rule as Fail(): a fault while the program is already
    // closing is recorded, not reported.
    const char* forwardedReason = nullptr;
    char forwardedReasonBuf[128]{};
    if (record.ExceptionCode == 0xE0000004u && record.NumberParameters >= 1 &&
        record.ExceptionInformation[0] != 0) {
        if (ReadFaultMemory(forwardedReasonBuf,
                            static_cast<ULONG_PTR>(record.ExceptionInformation[0]),
                            sizeof(forwardedReasonBuf) - 1)) {
            forwardedReasonBuf[sizeof(forwardedReasonBuf) - 1] = '\0';
            if (forwardedReasonBuf[0] >= 0x20 && forwardedReasonBuf[0] < 0x7F) {
                forwardedReason = forwardedReasonBuf;
                Write("CRASH_FORWARDED reason=%s", forwardedReason);
            }
        }
    }
    auto& evidence = faultScratch.evidence;
    CaptureFaultEvidence(evidence, record, captured.ContextRecord);
    if (evidence.contextAvailable) CaptureBacktraceSafely(&evidence.context);
    SaveErrorLog(forwardedReason, &record, &evidence);
    AttemptRecovery(record.ExceptionCode);
    if (!shuttingDown.load(std::memory_order_relaxed))
        ShowLastError(forwardedReason, &record, &evidence);
    // Returning EXCEPTION_EXECUTE_HANDLER lets the system finish the process
    // now that the user has seen (and can copy) the report.
    return EXCEPTION_EXECUTE_HANDLER;
}
}  // namespace

#if defined(MMS_RUNTIME_LOG_TESTS)
namespace testing {
// Test-target-only seam. It is absent from the application and public header.
void OnNextWriteClaimed(void (*probe)() noexcept) noexcept { writeClaimProbe.store(probe); }
bool ReadMemory(void* destination, ULONG_PTR address, size_t size) noexcept {
    return ReadFaultMemory(destination, address, size);
}
}
#endif

void DisableErrorDialogs() noexcept { errorDialogsEnabled.store(false, std::memory_order_relaxed); }
bool ErrorDialogsEnabled() noexcept { return errorDialogsEnabled.load(std::memory_order_relaxed); }

[[noreturn]] void ExitOnWindowInitFailure() noexcept {
    if (!reporting.exchange(true)) {
        Write("STARTUP_FAILURE CreateUIControls returned false; exit=1");
        SaveErrorLog("main window controls or Direct3D initialization failed", nullptr);
    }
    std::exit(1);
}

void SetCrashBackup(CrashBackup callback, CrashBackup duringShutdown) noexcept {
    shutdownBackup.store(duringShutdown);
    crashBackup.store(callback);
}
void SetErrorLogDirectory(const wchar_t* directory) noexcept {
    if (!directory || wcsnlen_s(directory, _countof(configuredErrorDirectory)) >= _countof(configuredErrorDirectory)) return;
    AcquireSRWLockExclusive(&errorDirectoryLock);
    wcscpy_s(configuredErrorDirectory, directory);
    ReleaseSRWLockExclusive(&errorDirectoryLock);
}

void Initialize() noexcept {
    SetUiLanguage(UiLanguageFromWindows(GetUserDefaultUILanguage()));
    // Resolve the real EXE before a crash, without creating a directory or file.
    PrepareCrashDirectory();
    ULONG reserve = 64 * 1024;
    SetThreadStackGuarantee(&reserve);
    SetUnhandledExceptionFilter(OnCrash);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    std::set_terminate(OnTerminate);
    _set_invalid_parameter_handler(OnInvalidParameter);
    _set_purecall_handler(OnPureCall);
    std::signal(SIGABRT, OnAbort);
    lastHeartbeat.store(GetTickCount64(), std::memory_order_relaxed);
    Write("START pid=%lu arch=%u build=%s %s image_base=%p",
          GetCurrentProcessId(), static_cast<unsigned>(sizeof(void*) * 8),
          __DATE__, __TIME__, GetModuleHandleW(nullptr));
    wchar_t executable[32768]{};
    if (GetModuleFileNameW(nullptr, executable, _countof(executable)))
        WritePath("executable", executable);
    wchar_t directory[32768]{};
    if (GetCurrentDirectoryW(_countof(directory), directory))
        WritePath("working_directory", directory);
}

void Write(const char* format, ...) noexcept {
    va_list args;
    va_start(args, format);
    Record(format, args);
    va_end(args);
}

void WritePath(const char* label, const wchar_t* path) noexcept {
    char utf8[1536]{};
    if (path && WideCharToMultiByte(CP_UTF8, 0, path, -1, utf8, sizeof(utf8), nullptr, nullptr))
        Write("%s=%s", label, utf8);
    else Write("%s=(unavailable or too long)", label);
}

void SetPhase(const char* value) noexcept { phase.store(value, std::memory_order_relaxed); }
void SetUiLanguage(unsigned char language) noexcept {
    uiLanguage.store(language <= kUiChinese ? language : kUiEnglish, std::memory_order_relaxed);
}

void TraceV(const char* format, va_list args) noexcept {
    // Opt-in outside fatal errors. The guards call
    // this so a field session can see what they rejected without a crash.
    const char* path = std::getenv("MIKUMIKUSTUDIO_TRACE_FILE");
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    if ((!path || !path[0]) && std::strncmp(format, "GESTURE ", 8) == 0)
        path = std::getenv("MIKUMIKUSTUDIO_GESTURE_TRACE_FILE");
#endif
    if (path == nullptr || path[0] == '\0')
        return;
    // The render thread and the sequence encoder can finish frames together.
    // Separate CRT append streams can otherwise write at the same file offset.
    static SRWLOCK traceLock = SRWLOCK_INIT;
    AcquireSRWLockExclusive(&traceLock);
    struct Unlock { ~Unlock() { ReleaseSRWLockExclusive(&traceLock); } } unlock;
    FILE* stream = std::fopen(path, "a");
    if (stream == nullptr)
        return;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    std::fprintf(stream, "%02u:%02u:%02u.%03u ", now.wHour, now.wMinute,
                 now.wSecond, now.wMilliseconds);
    std::vfprintf(stream, format, args);
    std::fputc('\n', stream);
    std::fflush(stream);
    std::fclose(stream);
}

void Trace(const char* format, ...) noexcept {
    va_list args;
    va_start(args, format);
    TraceV(format, args);
    va_end(args);
}

void Heartbeat(int frame) noexcept {
    const ULONGLONG now = GetTickCount64();
    auto previous = lastHeartbeat.load(std::memory_order_relaxed);
    if (now < previous || now - previous < 30000 ||
        !lastHeartbeat.compare_exchange_strong(previous, now, std::memory_order_relaxed)) return;
    Write("ALIVE frame=%d", frame);
}

void NormalExit(int code) noexcept {
    SetPhase("process teardown");
    Write("NORMAL_EXIT code=%d", code);
    Trace("NORMAL_EXIT code=%d", code);
}

void BeginShutdown() noexcept {
    Write("SHUTDOWN begin");
    SetPhase("process teardown");
    if (!shuttingDown.exchange(true, std::memory_order_relaxed))
        Trace("SHUTDOWN begin");
}

[[noreturn]] void Fatal(const char* reason) noexcept {
    Fail(reason != nullptr ? reason : "fatal error", 0xE0000004, _ReturnAddress());
}
}
