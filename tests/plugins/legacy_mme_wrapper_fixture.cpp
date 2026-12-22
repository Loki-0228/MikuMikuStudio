// Build twice. Neither DLL exports an MMDPlugin factory or imports the host.
#include <windows.h>
#include <d3d9.h>
#include <cstdint>
#include <cstdio>
#include <string>

namespace {
struct Observations {
    int versionA, versionW, imageVersion;
    bool rootA, rootW, ordinary;
};
struct PanelObservations {
    int versionA, versionW;
    bool contextA, contextW;
    int imageVersion, helperVersion;
    bool exports;
    HWND window;
};
constexpr wchar_t panelClass[] = L"MMS.LegacyMme.PanelProbe";

// Keep the same call sites as the reference x64 SDK getters. The two DLLs
// must each run their own imports, even though they share this source file.
__declspec(noinline) double VersionA() {
    const auto base = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
    return base ? *reinterpret_cast<const double*>(base + 0x132EA8) : 0;
}
__declspec(noinline) double VersionW() {
    return *reinterpret_cast<const double*>(reinterpret_cast<const char*>(GetModuleHandleW(nullptr)) + 0x132EA8);
}
__declspec(noinline) void* RootA() {
    return *reinterpret_cast<void* const*>(reinterpret_cast<const char*>(GetModuleHandleA(nullptr)) + 0x1445F8);
}
__declspec(noinline) void* RootW() {
    return *reinterpret_cast<void* const*>(reinterpret_cast<const char*>(GetModuleHandleW(nullptr)) + 0x1445F8);
}
__declspec(noinline) int ImageVersion() {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(GetModuleHandleW(nullptr));
    if (!dos || dos->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<const char*>(dos) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_AMD64) return 0;
    if (nt->FileHeader.TimeDateStamp == 0x549168F1 && nt->OptionalHeader.SizeOfImage == 0x1A9000) return 926;
    if (nt->FileHeader.TimeDateStamp == 0x5DEC0538 && nt->OptionalHeader.SizeOfImage == 0x1A8000) return 932;
    return 0;
}
int VersionNumber(double value) {
    return value == 9.26 ? 926 : value == 9.32 ? 932 : 0;
}
bool ReadableRoot(void* root) {
    MEMORY_BASIC_INFORMATION info{};
    return root && VirtualQuery(root, &info, sizeof(info)) && info.State == MEM_COMMIT &&
           !(info.Protect & (PAGE_NOACCESS | PAGE_GUARD)) && info.Type == MEM_PRIVATE;
}
void Observe(Observations& data) {
    const HMODULE host = GetModuleHandleW(L"MikuMikuStudio.exe");
    const HMODULE kernel = GetModuleHandleW(L"kernel32.dll");
    data.ordinary = host && host == GetModuleHandleA(nullptr) && host == GetModuleHandleW(nullptr) &&
                    kernel && kernel == GetModuleHandleA("kernel32.dll");
    data.versionA = VersionNumber(VersionA());
    data.versionW = VersionNumber(VersionW());
    data.imageVersion = ImageVersion();
    data.rootA = ReadableRoot(RootA());
    data.rootW = ReadableRoot(RootW());
}
} // namespace

#ifdef MMS_TEST_MME_CHILD
extern "C" __declspec(dllexport) void WINAPI Query(Observations* data) {
    Observe(*data);
}

namespace {
struct WindowContext {
    HMODULE module;
    HWND owner;
};

// A window extension can validate the module before asking for any scene
// data, or pass the handle straight to a separate SDK version function.
__declspec(noinline) int PanelImageVersion() {
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(GetModuleHandleW(nullptr));
    if (!dos) return 0;
    const unsigned signature = reinterpret_cast<const volatile IMAGE_DOS_HEADER*>(dos)->e_magic;
    if (signature != IMAGE_DOS_SIGNATURE) return 0;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(reinterpret_cast<const char*>(dos) + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return 0;
    if (nt->FileHeader.TimeDateStamp == 0x549168F1 && nt->OptionalHeader.SizeOfImage == 0x1A9000) return 926;
    if (nt->FileHeader.TimeDateStamp == 0x5DEC0538 && nt->OptionalHeader.SizeOfImage == 0x1A8000) return 932;
    return 0;
}
__declspec(noinline) double VersionFromModule(HMODULE module) {
    return *reinterpret_cast<const volatile double*>(reinterpret_cast<const char*>(module) + 0x132EA8);
}
__declspec(noinline) double PanelHelperVersion() {
    return VersionFromModule(GetModuleHandleA(nullptr));
}
__declspec(noinline) bool MissingExport(HMODULE module, LPCSTR symbol) {
    if (GetProcAddress(module, symbol)) return false;
    const DWORD error = GetLastError();
    return error == ERROR_PROC_NOT_FOUND || (IS_INTRESOURCE(symbol) && error == ERROR_INVALID_ORDINAL);
}
__declspec(noinline) bool CheckExportQueries() {
    const auto host = GetModuleHandleW(nullptr);
    const auto facade = GetModuleHandleA("MikuMikuDance.exe");
    if (!host || host != GetModuleHandleW(L"MikuMikuStudio.exe") || !facade ||
        facade != GetModuleHandleW(L"MikuMikuDance") || !GetProcAddress(facade, "MMSInitializeBuiltinMme")) return false;
    for (int i = 0; i < 3; ++i) {
        if (!MissingExport(host, "MissingPanelSymbol") || !MissingExport(facade, MAKEINTRESOURCEA(65535)) ||
            !MissingExport(GetModuleHandleW(L"kernel32.dll"), "UnrelatedPanelSymbol")) return false;
    }
    return true;
}

template<bool Wide>
__declspec(noinline) bool ReadWindowContext(int& version, WindowContext& context) {
    // One module query must serve both reads. In particular the version
    // check must not consume an anchor that lacks the scene pointer.
    const auto base = reinterpret_cast<const char*>(Wide ? GetModuleHandleW(nullptr) : GetModuleHandleA(nullptr));
    const double number = *reinterpret_cast<const volatile double*>(base + 0x132EA8);
    const auto root = *reinterpret_cast<char* const volatile*>(base + 0x1445F8);
    version = VersionNumber(number);
    if (!version || !ReadableRoot(root)) return false;

    // Both fields precede the first layout difference at 0xA16E8.
    context.module = *reinterpret_cast<HMODULE const*>(root);
    context.owner = *reinterpret_cast<HWND const*>(root + 0xA16C8);
    if (!context.module || context.module != GetModuleHandleW(L"MikuMikuStudio.exe") ||
        GetWindowThreadProcessId(context.owner, nullptr) != GetCurrentThreadId()) return false;
    const HWND edit = GetDlgItem(context.owner, 0x1A1);
    wchar_t name[32]{};
    return edit && GetClassNameW(edit, name, 32) && lstrcmpiW(name, L"Edit") == 0;
}
} // namespace

extern "C" __declspec(dllexport) void WINAPI QueryPanel(PanelObservations* data) {
    data->imageVersion = PanelImageVersion();
    data->helperVersion = VersionNumber(PanelHelperVersion());
    data->exports = CheckExportQueries();
    if (!data->imageVersion || data->imageVersion != data->helperVersion || !data->exports) return;
    WindowContext ansi{}, wide{};
    data->contextA = ReadWindowContext<false>(data->versionA, ansi);
    data->contextW = ReadWindowContext<true>(data->versionW, wide);
    if (!data->contextA || !data->contextW || ansi.owner != wide.owner || ansi.module != wide.module) return;
    WNDCLASSW cls{};
    cls.lpfnWndProc = DefWindowProcW;
    cls.hInstance = wide.module;
    cls.lpszClassName = panelClass;
    if (!RegisterClassW(&cls)) return;
    data->window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, panelClass, L"MME panel probe",
        WS_OVERLAPPED | WS_CAPTION | WS_VISIBLE, 40, 40, 320, 120, wide.owner, nullptr, wide.module, nullptr);
    if (!data->window) UnregisterClassW(panelClass, wide.module);
}
#else
#include "../../src/legacy_mmhack/callbacks.hpp"
extern "C" IMAGE_DOS_HEADER __ImageBase;
namespace {
HMODULE child = nullptr;
HMODULE panel = nullptr;
HWND panelWindow = nullptr;
HMODULE original = nullptr;
mme_re::mmhack::Callbacks callbacks;
std::wstring cleanupLog;
void RecordCleanup(const char* step) {
    FILE* file = nullptr;
    if (!_wfopen_s(&file, cleanupLog.c_str(), L"ab")) {
        std::fprintf(file, "%s\n", step);
        std::fclose(file);
    }
}

void WriteObservation(FILE* file, const Observations& value) {
    std::fprintf(file, R"({"versionA":%d,"versionW":%d,"imageVersion":%d,"rootA":%d,"rootW":%d,"ordinary":%d})",
        value.versionA, value.versionW, value.imageVersion, value.rootA, value.rootW, value.ordinary);
}
} // namespace

extern "C" {
__declspec(dllexport) int WINAPI Initialize(IDirect3DDevice9* device) {
    std::wstring path(32768, L'\0');
    const auto length = GetModuleFileNameW(reinterpret_cast<HMODULE>(&__ImageBase), path.data(), DWORD(path.size()));
    if (!length || length >= path.size()) return 1;
    path.resize(length);
    path.resize(path.find_last_of(L"\\/") + 1);
    cleanupLog = path + L"wrapper-cleanup.log";
    const auto effect = path + L"MMEffect.original.dll";
    if (GetFileAttributesW(effect.c_str()) != INVALID_FILE_ATTRIBUTES) {
        original = LoadLibraryW(effect.c_str());
        std::string missing;
        if (!callbacks.bind(original, missing) || callbacks.initialize(device)) return 3;
    }
    Observations outer{}, inner{};
    Observe(outer);
    const auto extension = path + L"Extensions\\probe.dll";
    child = LoadLibraryW(extension.c_str());
    const auto second = LoadLibraryW(extension.c_str());
    const bool retained = child && second == child && FreeLibrary(second) && GetModuleHandleW(extension.c_str()) == child;
    const bool unloaded = child && FreeLibrary(child) && !GetModuleHandleW(extension.c_str());
    child = LoadLibraryExW(extension.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    using QueryFn = void (WINAPI*)(Observations*);
    const auto query = child ? reinterpret_cast<QueryFn>(GetProcAddress(child, "Query")) : nullptr;
    const DWORD error = query ? ERROR_SUCCESS : GetLastError();
    if (query) query(&inner);

    PanelObservations panelData{};
    panel = LoadLibraryW((path + L"Extensions\\panel.dll").c_str());
    using QueryPanelFn = void (WINAPI*)(PanelObservations*);
    const auto queryPanel = panel && panel != child ?
        reinterpret_cast<QueryPanelFn>(GetProcAddress(panel, "QueryPanel")) : nullptr;
    if (queryPanel) queryPanel(&panelData);
    panelWindow = panelData.window;

    // Keep the outer effect running even on a child rejection, just like a
    // wrapper that treats its extensions as optional. The runner checks both.
    FILE* file = nullptr;
    if (_wfopen_s(&file, (path + L"wrapper-probe.json").c_str(), L"wb") != 0) return 2;
    std::fprintf(file, R"({"original":%d,"retained":%d,"unloaded":%d,"loaded":%d,"queried":%d,"error":%lu,"wrapper":)",
        original != nullptr, retained, unloaded, child != nullptr, query != nullptr, error);
    WriteObservation(file, outer);
    std::fputs(R"(,"child":)", file);
    WriteObservation(file, inner);
    std::fprintf(file, R"(,"panel":{"imageVersion":%d,"helperVersion":%d,"exports":%d,)",
        panelData.imageVersion, panelData.helperVersion, panelData.exports);
    std::fprintf(file, R"("loaded":%d,"queried":%d,"versionA":%d,"versionW":%d,"contextA":%d,"contextW":%d,"hwnd":%llu}})" "\n",
        panel != nullptr, queryPanel != nullptr, panelData.versionA, panelData.versionW,
        panelData.contextA, panelData.contextW, static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(panelWindow)));
    std::fclose(file);
    return 0;
}
__declspec(dllexport) void WINAPI Cleanup(IDirect3DDevice9* device) {
    RecordCleanup("begin");
    // Windows may already have destroyed an owned window with its owner.
    if (panelWindow && (!IsWindow(panelWindow) || DestroyWindow(panelWindow)) &&
        UnregisterClassW(panelClass, GetModuleHandleW(L"MikuMikuStudio.exe"))) RecordCleanup("panel closed");
    panelWindow = nullptr;
    if (panel && FreeLibrary(panel)) RecordCleanup("panel released");
    panel = nullptr;
    if (child && FreeLibrary(child)) RecordCleanup("child released");
    child = nullptr;
    if (original) {
        callbacks.cleanup(device);
        RecordCleanup("effect cleaned");
        callbacks = {};
        FreeLibrary(original);
        original = nullptr;
    }
    RecordCleanup("done");
}
__declspec(dllexport) void WINAPI OnBeginScene(IDirect3DDevice9* device) { if (original) callbacks.begin_scene(device); }
__declspec(dllexport) void WINAPI OnEndScene(IDirect3DDevice9* device) { if (original) callbacks.end_scene(device); }
__declspec(dllexport) void WINAPI OnCreateModel(IDirect3DDevice9* device, std::uint64_t id, const char* name,
    std::uint32_t order, std::uint32_t kind, std::uintptr_t data, IUnknown* resource) {
    if (original) callbacks.create_model(device, id, name, order, kind, data, resource);
}
__declspec(dllexport) void WINAPI OnDeleteModel(IDirect3DDevice9* device, std::uint64_t id) {
    if (original) callbacks.delete_model(device, id);
}
__declspec(dllexport) void WINAPI OnLostDevice(IDirect3DDevice9* device) { if (original) callbacks.lost_device(device); }
__declspec(dllexport) HRESULT WINAPI OnResetDevice(IDirect3DDevice9* device) {
    return original ? callbacks.reset_device(device) : S_OK;
}
__declspec(dllexport) HRESULT WINAPI OnDrawPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type, UINT first, UINT count) {
    return original ? callbacks.draw_primitive(device, type, first, count) : device->DrawPrimitive(type, first, count);
}
__declspec(dllexport) HRESULT WINAPI OnDrawIndexedPrimitive(IDirect3DDevice9* device, D3DPRIMITIVETYPE type,
                                                          INT base, UINT minimum, UINT vertices, UINT first, UINT count) {
    if (original) return callbacks.draw_indexed_primitive(device, type, base, minimum, vertices, first, count);
    return device->DrawIndexedPrimitive(type, base, minimum, vertices, first, count);
}
__declspec(dllexport) HRESULT WINAPI OnClear(IDirect3DDevice9* device, DWORD count, const D3DRECT* rects, DWORD flags,
                                           D3DCOLOR color, float z, DWORD stencil, BOOL flag) {
    if (original) return callbacks.clear(device, count, rects, flags, color, z, stencil, flag);
    return device->Clear(count, rects, flags, color, z, stencil);
}
}
#endif
