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
options.output.mkdir(parents=True, exist_ok=True)
(options.output / "nakawari_plugin.cpp").write_text(text, encoding="utf-8")
for name in ("nakawari_panel.cpp", "nakawari_panel.h"):
    shutil.copy2(source / name, options.output / name)
shutil.copy2(options.source / "LICENSE", options.output / "AINakawari-LICENSE.txt")
