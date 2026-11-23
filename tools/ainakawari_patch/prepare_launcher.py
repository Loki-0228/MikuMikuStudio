"""Stage the audited upstream launcher with MMS Chinese menu recognition."""
import argparse
from pathlib import Path
import shutil

parser = argparse.ArgumentParser()
parser.add_argument("source", type=Path)
parser.add_argument("output", type=Path)
options = parser.parse_args()
source = options.source / "mmd_plugin"
text = (source / "nakawari_plugin.cpp").read_text(encoding="utf-8")
before = '_wcsnicmp(text, L"help", 4) == 0) return i;'
if text.count(before) != 1:
    raise RuntimeError("Unexpected launcher source; expected AINakawari 0.6.0")
text = text.replace(before, '_wcsnicmp(text, L"help", 4) == 0 || std::wcsncmp(text, L"\\u5e2e\\u52a9", 2) == 0) return i;')
text = text.replace('#include <windows.h>', '#include <windows.h>\n#include <mmsystem.h>')
hub = 'constexpr wchar_t kHubClass[] = L"AINakawari.Hub";'
if text.count(hub) != 1:
    raise RuntimeError("Unexpected launcher hub declaration")
text = text.replace(hub, '''const wchar_t* hub_class() {
    static const std::wstring value = [] {
        wchar_t instance[128]{};
        const DWORD size = GetEnvironmentVariableW(L"AINAKAWARI_INSTANCE", instance, 128);
        return std::wstring(L"AINakawari.Hub.") +
            (size && size < 128 ? instance : L"mms");
    }();
    return value.c_str();
}''')
text = text.replace('kHubClass', 'hub_class()')
call = 'CreateProcessW(python.c_str(), &command[0], nullptr, nullptr, FALSE, 0, nullptr, home.c_str(), &startup, &process)'
if text.count(call) != 1:
    raise RuntimeError("Unexpected launcher process creation")
helper = r'''static BOOL launch_on_host_desktop(const wchar_t* python, wchar_t* command,
                                   const wchar_t* home, PROCESS_INFORMATION* process) {
    HANDLE desktop = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), GetThreadDesktop(GetCurrentThreadId()),
                         GetCurrentProcess(), &desktop, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
        log_line("desktop duplication failed %lu", GetLastError());
        return FALSE;
    }

    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    auto list = static_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(HeapAlloc(GetProcessHeap(), 0, bytes));
    BOOL launched = FALSE;
    DWORD error = ERROR_NOT_ENOUGH_MEMORY;
    if (list) {
        if (InitializeProcThreadAttributeList(list, 1, 0, &bytes)) {
            STARTUPINFOEXW startup{};
            startup.StartupInfo.cb = sizeof(startup);
            wchar_t inherited[] = L"";
            startup.StartupInfo.lpDesktop = inherited;
            startup.lpAttributeList = list;
            if (UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                          &desktop, sizeof(desktop), nullptr, nullptr))
                launched = CreateProcessW(python, command, nullptr, nullptr, TRUE,
                                          EXTENDED_STARTUPINFO_PRESENT, nullptr, home,
                                          &startup.StartupInfo, process);
            error = GetLastError();
            DeleteProcThreadAttributeList(list);
        } else {
            error = GetLastError();
        }
        HeapFree(GetProcessHeap(), 0, list);
    }
    CloseHandle(desktop);
    if (!launched) SetLastError(error);
    return launched;
}

'''
text = text.replace('class NakawariPlugin;', helper + 'class NakawariPlugin;', 1)
text = text.replace('        STARTUPINFOW startup{};\n        startup.cb = sizeof(startup);\n', '')
text = text.replace(call, 'launch_on_host_desktop(python.c_str(), &command[0], home.c_str(), &process)')
options.output.mkdir(parents=True, exist_ok=True)
(options.output / "nakawari_plugin.cpp").write_text(text, encoding="utf-8")
for name in ("nakawari_panel.cpp", "nakawari_panel.h"):
    shutil.copy2(source / name, options.output / name)
shutil.copy2(options.source / "LICENSE", options.output / "AINakawari-LICENSE.txt")
