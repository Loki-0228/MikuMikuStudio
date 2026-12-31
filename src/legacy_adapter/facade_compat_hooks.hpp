#pragma once
// Shared C contract for Win32 compatibility hooks hosted inside MMDFacade.dll.
// Keeps module/export lookup redirects, PSAPI/VirtualQuery anchor shims,
// version.dll synthesis, CryptoAPI/CNG SHA-256 spoofing, and external Python /
// mmd_mcp CreateProcessW + Named Pipe bridging inside MMDFacade.dll so they
// evolve independently from MikuMikuStudio.exe.

#include <Windows.h>
#include <cstddef>
#include <cstdint>

extern "C" {

struct MmsFacadeAnchorInfoV1 {
    HMODULE base;
    std::size_t sizeOfImage;
    std::size_t entryRva;
    double version;
};

struct MmsFacadeHostBridgeV1 {
    std::uint32_t size;
    double (__cdecl* queryVersionForCaller)(const void* caller) noexcept;
    double (__cdecl* queryActiveVersion)() noexcept;
    BOOL (__cdecl* queryAnchor)(HMODULE module, MmsFacadeAnchorInfoV1* out) noexcept;
    BOOL (__cdecl* queryAnchorByAddress)(const void* address, MmsFacadeAnchorInfoV1* out) noexcept;
    void (__cdecl* reportExportFailure)(const void* returnAddress, HMODULE module, LPCSTR procName, DWORD error) noexcept;
};

struct MmsFacadeCompatHooksV1 {
    std::uint32_t size;
    // Module & export lookups
    void* getModuleHandleW;
    void* getModuleHandleA;
    void* getModuleHandleExW;
    void* getModuleHandleExA;
    void* getProcAddress;
    // Module identity & PSAPI
    void* getModuleFileNameW;
    void* getModuleFileNameA;
    void* getModuleInformation;
    void* getModuleBaseNameW;
    void* getModuleBaseNameA;
    void* getModuleFileNameExW;
    void* getModuleFileNameExA;
    // Memory queries
    void* virtualQuery;
    void* virtualQueryEx;
    // Version queries
    void* getFileVersionInfoSizeW;
    void* getFileVersionInfoSizeA;
    void* getFileVersionInfoSizeExW;
    void* getFileVersionInfoSizeExA;
    void* getFileVersionInfoW;
    void* getFileVersionInfoA;
    void* getFileVersionInfoExW;
    void* getFileVersionInfoExA;
    void* verQueryValueW;
    void* verQueryValueA;
    // CryptoAPI & CNG SHA-256
    FARPROC (WINAPI* cryptExportReplacement)(FARPROC resolved) noexcept;
    void* cryptCreateHash;
    void* cryptHashData;
    void* cryptGetHashParam;
    void* cryptDestroyHash;
    void* bcryptOpenAlgorithmProvider;
    void* bcryptCloseAlgorithmProvider;
    void* bcryptCreateHash;
    void* bcryptHashData;
    void* bcryptFinishHash;
    void* bcryptDestroyHash;
    void* bcryptHash;
    // Process / mmd_mcp bridge
    void* createProcessW;
    void* createProcessA;
    // Main window title / lookup compatibility
    void* getWindowTextW;
    void* getWindowTextA;
    void* findWindowW;
    void* findWindowA;
};

using MMSFacadeSetHostBridgeV1Fn = BOOL(__cdecl*)(const MmsFacadeHostBridgeV1* bridge) noexcept;
using MMSFacadeQueryCompatHooksV1Fn = BOOL(__cdecl*)(MmsFacadeCompatHooksV1* out) noexcept;
using MMSFacadeStartMcpBridgeFn = BOOL(__cdecl*)(HWND hostHwnd, const wchar_t* shimDir, const wchar_t* pipeName) noexcept;
using MMSFacadeStopMcpBridgeFn = void(__cdecl*)() noexcept;

}  // extern "C"
