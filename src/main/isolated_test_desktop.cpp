#include "mikumikustudio/isolated_test_desktop.hpp"
#include <objbase.h>
#include <string>
#include <vector>

namespace mikumikustudio::isolated_test_desktop {
namespace {
struct Handle {
    HANDLE value{};
    ~Handle() { if (value) CloseHandle(value); }
};
struct Desktop {
    HDESK value{};
    ~Desktop() { if (value) CloseDesktop(value); }
};
struct Attributes {
    LPPROC_THREAD_ATTRIBUTE_LIST value{};
    ~Attributes() { if (value) DeleteProcThreadAttributeList(value); }
};

bool PrivateDesktopName(std::wstring& name) {
    const auto desktop = GetThreadDesktop(GetCurrentThreadId());
    BOOL input = TRUE;
    wchar_t buffer[256]{};
    if (!GetUserObjectInformationW(desktop, UOI_IO, &input, sizeof(input), nullptr) || input ||
        !GetUserObjectInformationW(desktop, UOI_NAME, buffer, sizeof(buffer), nullptr)) return false;
    // Default can temporarily stop receiving input while the session is locked.
    if (!_wcsicmp(buffer, L"Default") || !_wcsicmp(buffer, L"Winlogon") || !_wcsicmp(buffer, L"Screen-saver")) return false;
    name = buffer;
    return true;
}

DWORD WINAPI VerifyWorkerDesktop(void* context) {
    try {
        std::wstring name;
        return PrivateDesktopName(name) && name == *static_cast<const std::wstring*>(context)
            ? ERROR_SUCCESS : ERROR_INVALID_PARAMETER;
    } catch (...) { return ERROR_NOT_ENOUGH_MEMORY; }
}

void AppendArgument(std::wstring& command, const wchar_t* arg) {
    command += L" \"";
    size_t slashes = 0;
    for (; *arg; ++arg) {
        if (*arg == L'\\') { ++slashes; continue; }
        command.append(*arg == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        slashes = 0;
        command += *arg;
    }
    command.append(2 * slashes, L'\\');
    command += L'"';
}

DWORD Launch(int argc, wchar_t** argv) {
    GUID id{};
    wchar_t guid[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, guid, _countof(guid))) return ERROR_GEN_FAILURE;
    const std::wstring name = L"MMS_Isolated_" + std::wstring(guid);
    std::wstring image(32768, L'\0');
    DWORD length = GetModuleFileNameW(nullptr, image.data(), static_cast<DWORD>(image.size()));
    if (!length || length >= image.size()) return ERROR_BAD_PATHNAME;
    image.resize(length);
    std::wstring command = L"\"" + image + L"\"";
    AppendArgument(command, (childOption + name).c_str());
    for (int i = 1; i < argc; ++i) AppendArgument(command, argv[i]);

    SECURITY_ATTRIBUTES inherit{sizeof(inherit), nullptr, TRUE};
    Desktop desktop{CreateDesktopW(name.c_str(), nullptr, nullptr, 0, GENERIC_ALL, &inherit)};
    if (!desktop.value) return GetLastError();
    Handle job{CreateJobObjectW(nullptr, nullptr)};
    if (!job.value) return GetLastError();
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return GetLastError();

    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    if (!size) return GetLastError();
    std::vector<BYTE> storage(size);
    auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return GetLastError();
    Attributes attributes{list};
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    wchar_t empty[] = L"";
    start.StartupInfo.lpDesktop = empty;
    start.lpAttributeList = list;
    // Pass only the chosen desktop and explicitly redirected standard streams.
    // A named lpDesktop can fail during early USER32 initialization on Windows.
    HANDLE selected[4]{desktop.value};
    unsigned count = 1;
    Handle streams[3];
    STARTUPINFOW parent{sizeof(parent)};
    GetStartupInfoW(&parent);
    if (parent.dwFlags & STARTF_USESTDHANDLES) {
        HANDLE from[] = {parent.hStdInput, parent.hStdOutput, parent.hStdError};
        for (unsigned i = 0; i < 3; ++i) {
            if (!from[i] || from[i] == INVALID_HANDLE_VALUE) continue;
            if (!DuplicateHandle(GetCurrentProcess(), from[i], GetCurrentProcess(), &streams[i].value,
                                 0, TRUE, DUPLICATE_SAME_ACCESS)) return GetLastError();
            selected[count++] = streams[i].value;
        }
        start.StartupInfo.dwFlags |= STARTF_USESTDHANDLES;
        start.StartupInfo.hStdInput = streams[0].value;
        start.StartupInfo.hStdOutput = streams[1].value;
        start.StartupInfo.hStdError = streams[2].value;
    }
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, selected,
                                   count * sizeof(HANDLE), nullptr, nullptr)) return GetLastError();
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(image.c_str(), command.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED, nullptr, nullptr,
                        &start.StartupInfo, &pi)) return GetLastError();
    Handle process{pi.hProcess}, thread{pi.hThread};
    if (!AssignProcessToJobObject(job.value, process.value) || ResumeThread(thread.value) == DWORD(-1)) {
        DWORD error = GetLastError();
        TerminateProcess(process.value, error);
        WaitForSingleObject(process.value, INFINITE);
        return error;
    }
    DWORD result = ERROR_GEN_FAILURE;
    if (WaitForSingleObject(process.value, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(process.value, &result)) return GetLastError();
    return result;
}
}

Startup Start(const wchar_t* expected, int argc, wchar_t** argv) {
    std::wstring current;
    const bool privateDesktop = PrivateDesktopName(current);
    if (expected && (!privateDesktop || current != expected)) return {false, ERROR_INVALID_PARAMETER};
    if (!privateDesktop) return {false, Launch(argc, argv)};
    // SetThreadDesktop on the main thread alone does not bind future plugin
    // threads. Reject a mismatched process before creating the first window.
    Handle worker{CreateThread(nullptr, 0, VerifyWorkerDesktop, &current, 0, nullptr)};
    DWORD result = ERROR_GEN_FAILURE;
    if (!worker.value || WaitForSingleObject(worker.value, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeThread(worker.value, &result)) return {false, GetLastError()};
    if (result != ERROR_SUCCESS) return {false, result};
    active = true;
    return {true, ERROR_SUCCESS};
}
}
