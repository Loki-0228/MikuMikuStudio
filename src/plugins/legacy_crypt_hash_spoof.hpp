#pragma once
// Compatibility shim for legacy plugins that hash the host executable to pick
// their MMD version. Inside MikuMikuStudio the file on disk can never match a
// byte-for-byte original MMD executable, so the legacy IAT hooks forward the
// full-host SHA-256 result to the digest of the original 9.26 / 9.32 EXE while
// every other hash stays on the real CryptoAPI path.

#include "legacy_main_data_binding.hpp"
#include <windows.h>
#include <wincrypt.h>
#include <intrin.h>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace mikumikustudio::plugins {
namespace detail {

inline constexpr std::size_t kLegacyHostHashPrefixBytes = 32;
inline constexpr DWORD kLegacyHostHashBytes = 32;

// SHA-256 of the unmodified MikuMikudance.exe for MMD 9.26 CHS (1,727,488 B)
// and MMD 9.32 x64 (1,722,368 B).
inline const std::array<unsigned char, kLegacyHostHashBytes>& LegacyHostSha256ForVersion(double mmdVersion) noexcept {
    static constexpr std::array<unsigned char, kLegacyHostHashBytes> k926 = {
        0x72, 0xC3, 0x4B, 0x7A, 0xB6, 0x07, 0xAE, 0xF7,
        0xB1, 0x89, 0x74, 0x74, 0x2A, 0xE1, 0x8C, 0xE6,
        0x2F, 0x11, 0x5F, 0x6A, 0x61, 0x4B, 0xBE, 0xDC,
        0x1A, 0x43, 0x10, 0xE4, 0xA5, 0x40, 0x6F, 0x72};
    static constexpr std::array<unsigned char, kLegacyHostHashBytes> k932 = {
        0x07, 0x51, 0x6F, 0xD3, 0xBF, 0x1E, 0x6B, 0x13,
        0x39, 0x83, 0x6B, 0x67, 0x73, 0xA1, 0x56, 0xF6,
        0x1B, 0xDD, 0x6F, 0x84, 0x8E, 0xEB, 0x62, 0x1F,
        0xDD, 0xA0, 0x12, 0x37, 0x5D, 0xF3, 0x13, 0xA1};
    return mmdVersion < 9.30 ? k926 : k932;
}

struct LegacyHostExeFingerprint {
    ULONGLONG size = 0;
    std::array<unsigned char, kLegacyHostHashPrefixBytes> prefix{};
    bool valid = false;
};

inline const LegacyHostExeFingerprint& LegacyHostExeFingerprintCache() noexcept {
    static const LegacyHostExeFingerprint fingerprint = []() noexcept {
        LegacyHostExeFingerprint out;
        wchar_t path[32768] = {};
        const DWORD length = ::GetModuleFileNameW(nullptr, path, 32768);
        if (!length || length >= 32768) return out;
        HANDLE file = ::CreateFileW(path, GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) return out;
        LARGE_INTEGER size = {};
        DWORD read = 0;
        if (::GetFileSizeEx(file, &size) && size.QuadPart >= static_cast<LONGLONG>(out.prefix.size()) &&
            ::ReadFile(file, out.prefix.data(), static_cast<DWORD>(out.prefix.size()), &read, nullptr) &&
            read == out.prefix.size()) {
            out.size = static_cast<ULONGLONG>(size.QuadPart);
            out.valid = true;
        }
        ::CloseHandle(file);
        return out;
    }();
    return fingerprint;
}

struct LegacyTrackedCryptHash {
    ALG_ID algorithm = 0;
    unsigned long long hashedBytes = 0;
    std::array<unsigned char, kLegacyHostHashPrefixBytes> prefix{};
    std::size_t prefixBytes = 0;
    double mmdVersion = 0.0;
};

inline std::mutex& LegacyCryptHashMutex() noexcept {
    static auto* mutex = new std::mutex();
    return *mutex;
}
inline std::unordered_map<HCRYPTHASH, LegacyTrackedCryptHash>& LegacyCryptHashes() noexcept {
    static auto* hashes = new std::unordered_map<HCRYPTHASH, LegacyTrackedCryptHash>();
    return *hashes;
}

inline HMODULE LegacyCryptLoadedModule() noexcept {
    static const wchar_t* const names[] = {L"advapi32.dll", L"cryptsp.dll", L"cryptbase.dll"};
    for (const auto* name : names) {
        if (HMODULE module = ::GetModuleHandleW(name)) return module;
    }
    return nullptr;
}

using LegacyCryptCreateHashFn = BOOL(WINAPI*)(HCRYPTPROV, ALG_ID, HCRYPTKEY, DWORD, HCRYPTHASH*);
using LegacyCryptHashDataFn = BOOL(WINAPI*)(HCRYPTHASH, const BYTE*, DWORD, DWORD);
using LegacyCryptGetHashParamFn = BOOL(WINAPI*)(HCRYPTHASH, DWORD, BYTE*, DWORD*, DWORD);
using LegacyCryptDestroyHashFn = BOOL(WINAPI*)(HCRYPTHASH);

template<class Fn>
inline Fn LegacyCryptResolveLoaded(const char* exportName) noexcept {
    // Never load a DLL here: legacy GetProcAddress hooks run inside DllMain
    // on some plugins, where LoadLibrary can deadlock under the loader lock.
    HMODULE module = LegacyCryptLoadedModule();
    if (!module) return nullptr;
    return reinterpret_cast<Fn>(::GetProcAddress(module, exportName));
}

inline LegacyCryptCreateHashFn RealLegacyCryptCreateHash() noexcept {
    static std::atomic<LegacyCryptCreateHashFn> fn{nullptr};
    auto cached = fn.load(std::memory_order_acquire);
    if (!cached) {
        cached = LegacyCryptResolveLoaded<LegacyCryptCreateHashFn>("CryptCreateHash");
        if (cached) fn.store(cached, std::memory_order_release);
    }
    return cached;
}
inline LegacyCryptHashDataFn RealLegacyCryptHashData() noexcept {
    static std::atomic<LegacyCryptHashDataFn> fn{nullptr};
    auto cached = fn.load(std::memory_order_acquire);
    if (!cached) {
        cached = LegacyCryptResolveLoaded<LegacyCryptHashDataFn>("CryptHashData");
        if (cached) fn.store(cached, std::memory_order_release);
    }
    return cached;
}
inline LegacyCryptGetHashParamFn RealLegacyCryptGetHashParam() noexcept {
    static std::atomic<LegacyCryptGetHashParamFn> fn{nullptr};
    auto cached = fn.load(std::memory_order_acquire);
    if (!cached) {
        cached = LegacyCryptResolveLoaded<LegacyCryptGetHashParamFn>("CryptGetHashParam");
        if (cached) fn.store(cached, std::memory_order_release);
    }
    return cached;
}
inline LegacyCryptDestroyHashFn RealLegacyCryptDestroyHash() noexcept {
    static std::atomic<LegacyCryptDestroyHashFn> fn{nullptr};
    auto cached = fn.load(std::memory_order_acquire);
    if (!cached) {
        cached = LegacyCryptResolveLoaded<LegacyCryptDestroyHashFn>("CryptDestroyHash");
        if (cached) fn.store(cached, std::memory_order_release);
    }
    return cached;
}

}  // namespace detail

inline BOOL WINAPI LegacyCryptCreateHash(HCRYPTPROV hProv, ALG_ID algId, HCRYPTKEY hKey,
                                         DWORD flags, HCRYPTHASH* out) noexcept {
    const auto real = detail::RealLegacyCryptCreateHash();
    if (!real) return FALSE;
    const BOOL ok = real(hProv, algId, hKey, flags, out);
    if (ok && out && *out && algId == CALG_SHA_256) {
        try {
            detail::LegacyTrackedCryptHash tracked;
            tracked.algorithm = algId;
            tracked.mmdVersion = QueryLegacyVersionForCaller(_ReturnAddress());
            const std::lock_guard<std::mutex> lock(detail::LegacyCryptHashMutex());
            detail::LegacyCryptHashes()[*out] = tracked;
        } catch (...) {
        }
    }
    return ok;
}

inline BOOL WINAPI LegacyCryptHashData(HCRYPTHASH hash, const BYTE* data, DWORD bytes,
                                       DWORD flags) noexcept {
    const auto real = detail::RealLegacyCryptHashData();
    if (!real) return FALSE;
    const BOOL ok = real(hash, data, bytes, flags);
    if (ok && hash && data && bytes > 0) {
        try {
            const std::lock_guard<std::mutex> lock(detail::LegacyCryptHashMutex());
            auto& hashes = detail::LegacyCryptHashes();
            const auto it = hashes.find(hash);
            if (it != hashes.end()) {
                auto& tracked = it->second;
                if (tracked.hashedBytes > (~0ULL) - bytes) tracked.hashedBytes = ~0ULL;
                else tracked.hashedBytes += bytes;
                if (tracked.prefixBytes < tracked.prefix.size()) {
                    const std::size_t take = (std::min<std::size_t>)(
                        bytes, tracked.prefix.size() - tracked.prefixBytes);
                    std::memcpy(tracked.prefix.data() + tracked.prefixBytes, data, take);
                    tracked.prefixBytes += take;
                }
            }
        } catch (...) {
        }
    }
    return ok;
}

inline BOOL WINAPI LegacyCryptGetHashParam(HCRYPTHASH hash, DWORD param, BYTE* data,
                                           DWORD* length, DWORD flags) noexcept {
    const auto real = detail::RealLegacyCryptGetHashParam();
    if (!real) return FALSE;
    if (param == HP_HASHVAL && hash && length) {
        bool matchesHost = false;
        double trackedVersion = 0.0;
        try {
            const auto& fingerprint = detail::LegacyHostExeFingerprintCache();
            const std::lock_guard<std::mutex> lock(detail::LegacyCryptHashMutex());
            const auto& hashes = detail::LegacyCryptHashes();
            const auto it = hashes.find(hash);
            if (fingerprint.valid && it != hashes.end()) {
                const auto& tracked = it->second;
                matchesHost = tracked.algorithm == CALG_SHA_256 &&
                              tracked.hashedBytes == fingerprint.size &&
                              tracked.prefixBytes == tracked.prefix.size() &&
                              std::memcmp(tracked.prefix.data(), fingerprint.prefix.data(),
                                          tracked.prefix.size()) == 0;
                trackedVersion = tracked.mmdVersion;
            }
        } catch (...) {
            matchesHost = false;
        }
        if (matchesHost) {
            const double mmdVersion = trackedVersion > 0.0
                ? trackedVersion : QueryLegacyVersionForCaller(_ReturnAddress());
            const auto& expected = detail::LegacyHostSha256ForVersion(mmdVersion);
            if (!data) {
                *length = static_cast<DWORD>(expected.size());
                return TRUE;
            }
            if (*length < expected.size()) {
                *length = static_cast<DWORD>(expected.size());
                ::SetLastError(ERROR_MORE_DATA);
                return FALSE;
            }
            std::memcpy(data, expected.data(), expected.size());
            *length = static_cast<DWORD>(expected.size());
            return TRUE;
        }
    }
    return real(hash, param, data, length, flags);
}

inline BOOL WINAPI LegacyCryptDestroyHash(HCRYPTHASH hash) noexcept {
    if (hash) {
        try {
            const std::lock_guard<std::mutex> lock(detail::LegacyCryptHashMutex());
            detail::LegacyCryptHashes().erase(hash);
        } catch (...) {
        }
    }
    const auto real = detail::RealLegacyCryptDestroyHash();
    return real ? real(hash) : FALSE;
}

namespace detail {
inline FARPROC LegacyCryptExportReplacement(FARPROC resolved) noexcept {
    if (!resolved || !LegacyCryptLoadedModule()) return nullptr;
    if (resolved == reinterpret_cast<FARPROC>(RealLegacyCryptCreateHash()))
        return reinterpret_cast<FARPROC>(&LegacyCryptCreateHash);
    if (resolved == reinterpret_cast<FARPROC>(RealLegacyCryptHashData()))
        return reinterpret_cast<FARPROC>(&LegacyCryptHashData);
    if (resolved == reinterpret_cast<FARPROC>(RealLegacyCryptGetHashParam()))
        return reinterpret_cast<FARPROC>(&LegacyCryptGetHashParam);
    if (resolved == reinterpret_cast<FARPROC>(RealLegacyCryptDestroyHash()))
        return reinterpret_cast<FARPROC>(&LegacyCryptDestroyHash);
    return nullptr;
}
}  // namespace detail

}  // namespace mikumikustudio::plugins
