#pragma once

#include "legacy_config_import.hpp"
#include <mms/format_provider.h>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#endif

namespace mikumikustudio::legacy_config {

// Optional transactional sink invoked only on explicit commit().
// Must return MMS_OK only after the caller atomically accepts the candidate.
using CommitCallback = MmsResult (*)(void* userContext, const ImportCandidate& candidate);

struct ProviderState {
    CommitCallback onCommit = nullptr;
    void* userContext = nullptr;
    std::uint64_t nextHandle = 1;
    std::unordered_map<MmsHandle, std::unique_ptr<ImportCandidate>> pending;
    std::uint64_t commitCount = 0;
    std::uint64_t cancelCount = 0;
};

namespace provider_detail {

inline std::string_view ToView(MmsString value) noexcept {
    if (!value.data || !value.bytes) return {};
    return {value.data, value.bytes};
}

inline MmsString ToMmsString(const char* literal) noexcept {
    return {literal, std::strlen(literal)};
}

inline bool Utf8ToPath(const std::string& utf8, std::filesystem::path& outPath) noexcept {
    try {
        if (utf8.empty()) return false;
#ifdef _WIN32
        const int needed = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                               static_cast<int>(utf8.size()), nullptr, 0);
        if (needed <= 0) return false;
        std::wstring wide(static_cast<std::size_t>(needed), L'\0');
        const int written = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(),
                                                static_cast<int>(utf8.size()), wide.data(), needed);
        if (written != needed) return false;
        outPath = std::filesystem::path(std::move(wide));
#else
        outPath = std::filesystem::path(utf8);
#endif
        return true;
    } catch (...) {
        return false;
    }
}

inline bool ReadFileBounded(const std::string& path, std::size_t maxBytes, std::string& outBytes) noexcept {
    try {
        std::filesystem::path fsPath;
        if (!Utf8ToPath(path, fsPath)) return false;
        std::ifstream file(fsPath, std::ios::binary | std::ios::ate);
        if (!file.is_open()) return false;
        const auto size = file.tellg();
        if (size < 0 || static_cast<std::uint64_t>(size) > static_cast<std::uint64_t>(maxBytes)) return false;
        file.seekg(0, std::ios::beg);
        outBytes.resize(static_cast<std::size_t>(size));
        if (!outBytes.empty() && !file.read(outBytes.data(), static_cast<std::streamsize>(outBytes.size()))) {
            outBytes.clear();
            return false;
        }
        return true;
    } catch (...) {
        outBytes.clear();
        return false;
    }
}

inline MmsResult MMS_CALL Probe(void*, MmsString path, MmsFormatProbeResultV1* outResult) noexcept {
    try {
        if (!outResult || outResult->h.size != sizeof(MmsFormatProbeResultV1)) return MMS_E_ARGUMENT;
        if (outResult->h.major != 1 || outResult->h.minor != 0) return MMS_E_VERSION;
        if (!path.data || !path.bytes) return MMS_E_ARGUMENT;
        const auto probed = ProbePath(ToView(path));
        outResult->supported = probed.supported ? 1u : 0u;
        outResult->confidence = probed.confidence;
        outResult->lossFlags = probed.lossFlags;
        outResult->reserved = 0u;
        return MMS_OK;
    } catch (...) {
        return MMS_E_FAILED;
    }
}

inline MmsResult MMS_CALL Prepare(void* ctx, MmsString path, uint32_t /*mode*/, MmsHandle* outCandidate) noexcept {
    try {
        if (!ctx || !outCandidate || !path.data || !path.bytes) return MMS_E_ARGUMENT;
        auto& state = *static_cast<ProviderState*>(ctx);
        const std::string pathStr(ToView(path));
        if (IdentifyFormat(pathStr) == ConfigFormat::Unknown) return MMS_E_UNSUPPORTED;

        std::string raw;
        if (!ReadFileBounded(pathStr, kMaxConfigBytes, raw)) return MMS_E_FAILED;

        auto candidate = std::make_unique<ImportCandidate>(PrepareFromBytes(pathStr, raw));
        if (candidate->status == ImportStatus::UnsupportedFormat) return MMS_E_UNSUPPORTED;
        if (candidate->status == ImportStatus::UnsupportedVersion) return MMS_E_VERSION;
        if (candidate->status == ImportStatus::TooLarge) return MMS_E_FAILED;
        if (candidate->status != ImportStatus::Ok) return MMS_E_FAILED;

        const MmsHandle handle = state.nextHandle++;
        state.pending.emplace(handle, std::move(candidate));
        *outCandidate = handle;
        return MMS_OK;
    } catch (...) {
        return MMS_E_FAILED;
    }
}

inline MmsResult MMS_CALL Commit(void* ctx, MmsHandle candidate) noexcept {
    try {
        if (!ctx || !candidate) return MMS_E_ARGUMENT;
        auto& state = *static_cast<ProviderState*>(ctx);
        const auto it = state.pending.find(candidate);
        if (it == state.pending.end()) return MMS_E_NOT_FOUND;
        if (!state.onCommit) return MMS_E_NOT_READY;

        const MmsResult result = state.onCommit(state.userContext, *it->second);
        if (result != MMS_OK) {
            // Preserve the candidate on commit failure so the caller may inspect or retry/cancel.
            return result;
        }
        state.pending.erase(it);
        ++state.commitCount;
        return MMS_OK;
    } catch (...) {
        return MMS_E_FAILED;
    }
}

inline void MMS_CALL Cancel(void* ctx, MmsHandle candidate) noexcept {
    if (!ctx || !candidate) return;
    auto& state = *static_cast<ProviderState*>(ctx);
    if (state.pending.erase(candidate) > 0) ++state.cancelCount;
}

} // namespace provider_detail

inline MmsFormatProviderDescV1 MakeLegacyConfigFormatDescriptor(ProviderState& state,
                                                                 int32_t priority = 0) noexcept {
    MmsFormatProviderDescV1 desc{};
    desc.h = {sizeof(MmsFormatProviderDescV1), 1u, 0u};
    desc.formatId = provider_detail::ToMmsString("org.mmd-next.legacy-config");
    desc.displayName = provider_detail::ToMmsString("Legacy MME/MMV Config (.emm/.emd/.vmm/.vem)");
    desc.extensions = provider_detail::ToMmsString(".emm;.emd;.vmm;.vem");
    desc.capabilities = MMS_FORMAT_CAP_READ | MMS_FORMAT_CAP_PREVIEW;
    desc.priority = priority;
    desc.context = &state;
    desc.probe = &provider_detail::Probe;
    desc.prepare = &provider_detail::Prepare;
    desc.commit = &provider_detail::Commit;
    desc.cancel = &provider_detail::Cancel;
    return desc;
}

} // namespace mikumikustudio::legacy_config
