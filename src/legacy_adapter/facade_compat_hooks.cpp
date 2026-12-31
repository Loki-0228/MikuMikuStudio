#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WINVER
#define WINVER 0x0601
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif

#include "facade_compat_hooks.hpp"
#include "native_scene.hpp"
#include <CommCtrl.h>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <string_view>

extern "C" {
int __cdecl ExpGetPmdNum();
int __cdecl ExpGetPmdID(int index);
int __cdecl ExpGetPmdBoneNum(int index);
char* __cdecl ExpGetPmdBoneName(int index, int boneIndex);
bool __cdecl ExpGetEnglishMode();
float __cdecl ExpGetFrameTime();
}

namespace mikumikustudio::plugins {

struct LegacyAnchorInfo {
    HMODULE base = nullptr;
    std::size_t sizeOfImage = 0;
    std::size_t entryRva = 0;
    double version = 0.0;
};

namespace {
std::mutex g_hostBridgeMutex;
MmsFacadeHostBridgeV1 g_hostBridge{};
}  // namespace

inline double QueryLegacyVersionForCaller(const void* caller) noexcept {
    MmsFacadeHostBridgeV1 copy{};
    {
        const std::lock_guard<std::mutex> lock(g_hostBridgeMutex);
        copy = g_hostBridge;
    }
    return copy.queryVersionForCaller ? copy.queryVersionForCaller(caller) : 9.32;
}

inline double QueryActiveLegacyVersion() noexcept {
    MmsFacadeHostBridgeV1 copy{};
    {
        const std::lock_guard<std::mutex> lock(g_hostBridgeMutex);
        copy = g_hostBridge;
    }
    return copy.queryActiveVersion ? copy.queryActiveVersion() : 9.32;
}

inline bool QueryLegacyAnchor(HMODULE module, LegacyAnchorInfo& out) noexcept {
    MmsFacadeHostBridgeV1 copy{};
    {
        const std::lock_guard<std::mutex> lock(g_hostBridgeMutex);
        copy = g_hostBridge;
    }
    if (!copy.queryAnchor) return false;
    MmsFacadeAnchorInfoV1 raw{};
    if (!copy.queryAnchor(module, &raw)) return false;
    out.base = raw.base;
    out.sizeOfImage = raw.sizeOfImage;
    out.entryRva = raw.entryRva;
    out.version = raw.version;
    return true;
}

inline bool QueryLegacyAnchorByAddress(LPCVOID address, LegacyAnchorInfo& out) noexcept {
    MmsFacadeHostBridgeV1 copy{};
    {
        const std::lock_guard<std::mutex> lock(g_hostBridgeMutex);
        copy = g_hostBridge;
    }
    if (!copy.queryAnchorByAddress) return false;
    MmsFacadeAnchorInfoV1 raw{};
    if (!copy.queryAnchorByAddress(address, &raw)) return false;
    out.base = raw.base;
    out.sizeOfImage = raw.sizeOfImage;
    out.entryRva = raw.entryRva;
    out.version = raw.version;
    return true;
}

inline void FacadeReportExportFailure(const void* retAddr, HMODULE module, LPCSTR procName, DWORD error) noexcept {
    MmsFacadeHostBridgeV1 copy{};
    {
        const std::lock_guard<std::mutex> lock(g_hostBridgeMutex);
        copy = g_hostBridge;
    }
    if (copy.reportExportFailure) copy.reportExportFailure(retAddr, module, procName, error);
}

}  // namespace mikumikustudio::plugins

#define MMS_FACADE_COMPAT_STANDALONE 1
#include "../plugins/legacy_module_redirect.hpp"

namespace {

std::mutex g_mcpServerMutex;
mikumikustudio::plugins::LegacyMcpPipeServer g_mcpPipeServer;
HWND g_mcpSubclassedWindow = nullptr;

UINT FacadeMcpQueryMessage() noexcept {
    static const UINT msg = ::RegisterWindowMessageW(L"MikuMikuStudio.FacadeMcpQuery");
    return msg;
}

std::string FacadeSjisToUtf8(const char* raw) {
    if (!raw || !*raw) return {};
    const int wlen = ::MultiByteToWideChar(932, 0, raw, -1, nullptr, 0);
    if (wlen <= 1) return {};
    std::wstring wide(static_cast<std::size_t>(wlen - 1), L'\0');
    ::MultiByteToWideChar(932, 0, raw, -1, wide.data(), wlen);
    const int ulen = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return {};
    std::string out(static_cast<std::size_t>(ulen), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), ulen, nullptr, nullptr);
    return out;
}

std::string FacadeWideToUtf8(const wchar_t* wide, std::size_t len) {
    if (!wide || !len) return {};
    const int ulen = ::WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(len), nullptr, 0, nullptr, nullptr);
    if (ulen <= 0) return {};
    std::string out(static_cast<std::size_t>(ulen), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide, static_cast<int>(len), out.data(), ulen, nullptr, nullptr);
    return out;
}

int QuerySelectedModelViaAbi() noexcept {
    MmsTimelineViewV1 view{};
    view.h.size = sizeof(view);
    view.h.major = 1;
    view.h.minor = 0;
    if (MMSFacadeReadTimeline(&view, nullptr, 0) == MMS_OK) {
        return static_cast<int>(view.modelSlot);
    }
    return 0;
}

int QueryCurrentFrameViaExp() noexcept {
    const float sec = ExpGetFrameTime();
    return std::isfinite(sec) ? static_cast<int>(std::lround(sec * 30.0f)) : 0;
}

std::string BuildFacadeMcpSceneJson(HWND hwnd, std::string_view op) {
    const DWORD pid = ::GetCurrentProcessId();
    const auto hwndVal = reinterpret_cast<std::uintptr_t>(hwnd);
    const bool english = ExpGetEnglishMode();
    const int frame = QueryCurrentFrameViaExp();
    if (op == "ping") {
        return "{\"ok\":true,\"pid\":" + std::to_string(pid) +
               ",\"hwnd\":" + std::to_string(hwndVal) +
               ",\"english\":" + (english ? "true" : "false") +
               ",\"frame\":" + std::to_string(frame) + "}\n";
    }
    std::string json;
    json.reserve(4096);
    json += "{\"ok\":true,\"pid\":";
    json += std::to_string(pid);
    json += ",\"hwnd\":";
    json += std::to_string(hwndVal);
    json += ",\"english\":";
    json += english ? "true" : "false";
    json += ",\"frame\":";
    json += std::to_string(frame);
    json += ",\"selected_model\":";
    json += std::to_string(QuerySelectedModelViaAbi());
    json += ",\"operation_mode\":0,\"models\":[";

    const int modelCount = ExpGetPmdNum();
    bool firstModel = true;
    wchar_t nameBuf[256]{};
    for (int i = 0; i < modelCount && i < 256; ++i) {
        const std::uint32_t alias = static_cast<std::uint32_t>(ExpGetPmdID(i));
        std::string nameJa, nameEn;
        if (alias != 0) {
            const std::uint32_t nJa = MMSFacadeReadObjectNameW(
                alias, MMS_SCENE_NAME_OBJECT, 0, MMS_SCENE_NAME_PRIMARY, MMS_SCENE_NAME_RAW, nameBuf, 256);
            if (nJa > 1 && nJa <= 256) nameJa = FacadeWideToUtf8(nameBuf, nJa - 1);
            const std::uint32_t nEn = MMSFacadeReadObjectNameW(
                alias, MMS_SCENE_NAME_OBJECT, 0, MMS_SCENE_NAME_ALTERNATE, MMS_SCENE_NAME_RAW, nameBuf, 256);
            if (nEn > 1 && nEn <= 256) nameEn = FacadeWideToUtf8(nameBuf, nEn - 1);
        }
        if (!firstModel) json += ',';
        firstModel = false;
        json += "{\"index\":";
        json += std::to_string(i);
        json += ",\"name_ja\":\"";
        json += mikumikustudio::plugins::detail::JsonEscapeMcp(nameJa);
        json += "\",\"name_en\":\"";
        json += mikumikustudio::plugins::detail::JsonEscapeMcp(nameEn.empty() ? nameJa : nameEn);
        json += "\",\"selected_bone\":-1,\"bones\":[";
        const int boneCount = ExpGetPmdBoneNum(i);
        for (int b = 0; b < boneCount && b < 65535; ++b) {
            if (b) json += ',';
            const char* rawBone = ExpGetPmdBoneName(i, b);
            json += '"';
            json += mikumikustudio::plugins::detail::JsonEscapeMcp(FacadeSjisToUtf8(rawBone));
            json += '"';
        }
        json += "]}";
    }
    json += "]}\n";
    return json;
}

struct FacadeMcpQueryPacket {
    std::string_view op;
    std::string response;
};

LRESULT CALLBACK FacadeMcpSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                       UINT_PTR id, DWORD_PTR) {
    if (msg == FacadeMcpQueryMessage()) {
        if (auto* packet = reinterpret_cast<FacadeMcpQueryPacket*>(lp)) {
            try { packet->response = BuildFacadeMcpSceneJson(hwnd, packet->op); }
            catch (...) { packet->response = "{\"ok\":false}\n"; }
            return 1;
        }
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        ::RemoveWindowSubclass(hwnd, FacadeMcpSubclassProc, id);
        if (g_mcpSubclassedWindow == hwnd) g_mcpSubclassedWindow = nullptr;
    }
    return ::DefSubclassProc(hwnd, msg, wp, lp);
}

}  // namespace

extern "C" {

__declspec(dllexport) BOOL __cdecl MMSFacadeSetHostBridgeV1(const MmsFacadeHostBridgeV1* bridge) noexcept {
    if (!bridge || bridge->size < sizeof(MmsFacadeHostBridgeV1)) return FALSE;
    const std::lock_guard<std::mutex> lock(mikumikustudio::plugins::g_hostBridgeMutex);
    mikumikustudio::plugins::g_hostBridge = *bridge;
    return TRUE;
}

__declspec(dllexport) BOOL __cdecl MMSFacadeQueryCompatHooksV1(MmsFacadeCompatHooksV1* out) noexcept {
    if (!out || out->size < sizeof(MmsFacadeCompatHooksV1)) return FALSE;
    out->getModuleHandleW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleHandleW);
    out->getModuleHandleA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleHandleA);
    out->getModuleHandleExW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleHandleExW);
    out->getModuleHandleExA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleHandleExA);
    out->getProcAddress = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetProcAddress);

    out->getModuleFileNameW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleFileNameW);
    out->getModuleFileNameA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleFileNameA);
    out->getModuleInformation = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleInformation);
    out->getModuleBaseNameW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleBaseNameW);
    out->getModuleBaseNameA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleBaseNameA);
    out->getModuleFileNameExW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleFileNameExW);
    out->getModuleFileNameExA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetModuleFileNameExA);

    out->virtualQuery = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyVirtualQuery);
    out->virtualQueryEx = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyVirtualQueryEx);

    out->getFileVersionInfoSizeW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetFileVersionInfoSizeW);
    out->getFileVersionInfoSizeA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetFileVersionInfoSizeA);
    out->getFileVersionInfoSizeExW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetFileVersionInfoSizeExW);
    out->getFileVersionInfoSizeExA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetFileVersionInfoSizeExA);
    out->getFileVersionInfoW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetFileVersionInfoW);
    out->getFileVersionInfoA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetFileVersionInfoA);
    out->getFileVersionInfoExW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetFileVersionInfoExW);
    out->getFileVersionInfoExA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetFileVersionInfoExA);
    out->verQueryValueW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyVerQueryValueW);
    out->verQueryValueA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyVerQueryValueA);

    out->cryptExportReplacement = &mikumikustudio::plugins::detail::LegacyCryptExportReplacement;
    out->cryptCreateHash = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyCryptCreateHash);
    out->cryptHashData = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyCryptHashData);
    out->cryptGetHashParam = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyCryptGetHashParam);
    out->cryptDestroyHash = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyCryptDestroyHash);
    out->bcryptOpenAlgorithmProvider = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyBCryptOpenAlgorithmProvider);
    out->bcryptCloseAlgorithmProvider = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyBCryptCloseAlgorithmProvider);
    out->bcryptCreateHash = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyBCryptCreateHash);
    out->bcryptHashData = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyBCryptHashData);
    out->bcryptFinishHash = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyBCryptFinishHash);
    out->bcryptDestroyHash = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyBCryptDestroyHash);
    out->bcryptHash = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyBCryptHash);

    out->createProcessW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyCreateProcessW);
    out->createProcessA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyCreateProcessA);
    out->getWindowTextW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetWindowTextW);
    out->getWindowTextA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyGetWindowTextA);
    out->findWindowW = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyFindWindowW);
    out->findWindowA = reinterpret_cast<void*>(&mikumikustudio::plugins::LegacyFindWindowA);
    return TRUE;
}

__declspec(dllexport) BOOL __cdecl MMSFacadeStartMcpBridge(
    HWND hostHwnd, const wchar_t* shimDir, const wchar_t* pipeName) noexcept {
    if (!hostHwnd || !::IsWindow(hostHwnd) || !shimDir || !*shimDir || !pipeName || !*pipeName) return FALSE;
    try {
        const std::lock_guard<std::mutex> lock(g_mcpServerMutex);
        if (g_mcpSubclassedWindow && g_mcpSubclassedWindow != hostHwnd) {
            ::RemoveWindowSubclass(g_mcpSubclassedWindow, FacadeMcpSubclassProc,
                                   reinterpret_cast<UINT_PTR>(&FacadeMcpSubclassProc));
            g_mcpSubclassedWindow = nullptr;
        }
        if (!g_mcpSubclassedWindow) {
            if (!::SetWindowSubclass(hostHwnd, FacadeMcpSubclassProc,
                                     reinterpret_cast<UINT_PTR>(&FacadeMcpSubclassProc), 0)) {
                return FALSE;
            }
            g_mcpSubclassedWindow = hostHwnd;
        }
        g_mcpPipeServer.Start(pipeName, [hostHwnd](std::string_view op) -> std::string {
            FacadeMcpQueryPacket packet{op, "{\"ok\":false}\n"};
            DWORD_PTR ignored = 0;
            if (::IsWindow(hostHwnd) &&
                ::SendMessageTimeoutW(hostHwnd, FacadeMcpQueryMessage(), 0,
                                      reinterpret_cast<LPARAM>(&packet),
                                      SMTO_ABORTIFHUNG | SMTO_BLOCK, 1500, &ignored) != 0) {
                return packet.response;
            }
            return "{\"ok\":false}\n";
        });
        mikumikustudio::plugins::SetLegacyMcpBridgeActive(hostHwnd, std::filesystem::path(shimDir), pipeName);
        return TRUE;
    } catch (...) {
        return FALSE;
    }
}

__declspec(dllexport) void __cdecl MMSFacadeStopMcpBridge() noexcept {
    mikumikustudio::plugins::ClearLegacyMcpBridgeActive();
    const std::lock_guard<std::mutex> lock(g_mcpServerMutex);
    g_mcpPipeServer.Stop();
    if (g_mcpSubclassedWindow) {
        if (::IsWindow(g_mcpSubclassedWindow)) {
            ::RemoveWindowSubclass(g_mcpSubclassedWindow, FacadeMcpSubclassProc,
                                   reinterpret_cast<UINT_PTR>(&FacadeMcpSubclassProc));
        }
        g_mcpSubclassedWindow = nullptr;
    }
}

}  // extern "C"
