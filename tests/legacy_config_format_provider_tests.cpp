#include "../src/io/legacy_config_format_provider.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
using namespace mikumikustudio::legacy_config;

int checks = 0;

void Check(bool ok, const char* label) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

MmsString Str(const std::string& s) noexcept {
    return {s.data(), s.size()};
}

struct SinkState {
    bool failNext = false;
    int calls = 0;
    ConfigFormat lastFormat = ConfigFormat::Unknown;
};

MmsResult Sink(void* user, const ImportCandidate& candidate) {
    auto& s = *static_cast<SinkState*>(user);
    ++s.calls;
    s.lastFormat = candidate.format;
    return s.failNext ? MMS_E_FAILED : MMS_OK;
}
}  // namespace

int main() {
    ProviderState provider{};
    SinkState sink{};
    provider.onCommit = &Sink;
    provider.userContext = &sink;

    const MmsFormatProviderDescV1 desc = MakeLegacyConfigFormatDescriptor(provider, 10);
    Check(desc.h.size == sizeof(MmsFormatProviderDescV1), "desc size");
    Check(desc.h.major == 1 && desc.h.minor == 0, "desc version 1.0");
    Check(desc.priority == 10, "desc priority");
    Check(desc.probe && desc.prepare && desc.commit && desc.cancel, "callbacks wired");

    // Version and argument validation on Probe.
    MmsFormatProbeResultV1 probe{};
    probe.h = {sizeof(probe), 1, 1};
    const std::string emmName = "test.emm";
    Check(desc.probe(desc.context, Str(emmName), &probe) == MMS_E_VERSION, "probe rejects minor != 0");
    probe.h = {sizeof(probe), 1, 0};
    Check(desc.probe(desc.context, Str(emmName), &probe) == MMS_OK && probe.supported == 1,
          "probe accepts .emm");
    const std::string badName = "test.pmx";
    Check(desc.probe(desc.context, Str(badName), &probe) == MMS_OK && probe.supported == 0,
          "probe rejects .pmx");

    // Create a temporary UTF-8 directory with CJK characters to test Windows UTF-8 opening.
    const std::filesystem::path dir =
        std::filesystem::temp_directory_path() / L"mms_cfg01_测试目录_ミク";
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    Check(std::filesystem::create_directories(dir, ec) || !ec, "create unicode temp dir");

    const std::filesystem::path vmmPath = dir / L"变形器配置.vmm";
    {
        std::ofstream out(vmmPath, std::ios::binary | std::ios::trunc);
        Check(out.is_open(), "write temp .vmm");
        out << "[MMV.Deformer]\nVersion=4\nLayer=0\nTarget=miku\n";
    }

#ifdef _WIN32
    const std::wstring wpath = vmmPath.wstring();
    const int needed = WideCharToMultiByte(CP_UTF8, 0, wpath.data(), static_cast<int>(wpath.size()),
                                           nullptr, 0, nullptr, nullptr);
    Check(needed > 0, "utf8 path size");
    std::string utf8Path(static_cast<std::size_t>(needed), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wpath.data(), static_cast<int>(wpath.size()),
                        utf8Path.data(), needed, nullptr, nullptr);
#else
    const std::string utf8Path = vmmPath.string();
#endif

    // Prepare -> failing commit preserves candidate -> retry commit succeeds -> double commit fails.
    MmsHandle candidate = 0;
    Check(desc.prepare(desc.context, Str(utf8Path), 0, &candidate) == MMS_OK && candidate != 0,
          "prepare unicode .vmm path");
    Check(provider.pending.size() == 1, "pending count 1");

    sink.failNext = true;
    Check(desc.commit(desc.context, candidate) == MMS_E_FAILED, "commit failure propagates");
    Check(provider.pending.size() == 1 && provider.commitCount == 0,
          "failed commit preserves candidate");

    sink.failNext = false;
    Check(desc.commit(desc.context, candidate) == MMS_OK, "retry commit succeeds");
    Check(provider.pending.empty() && provider.commitCount == 1 &&
              sink.lastFormat == ConfigFormat::Vmm,
          "retry commit consumes candidate");
    Check(desc.commit(desc.context, candidate) == MMS_E_NOT_FOUND, "double commit rejected");

    // Prepare -> cancel cleans up candidate without invoking commit sink.
    MmsHandle cancelHandle = 0;
    const int callsBefore = sink.calls;
    Check(desc.prepare(desc.context, Str(utf8Path), 0, &cancelHandle) == MMS_OK && cancelHandle != 0,
          "prepare for cancel");
    desc.cancel(desc.context, cancelHandle);
    Check(provider.pending.empty() && provider.cancelCount == 1 && sink.calls == callsBefore,
          "cancel removes candidate without commit");

    // Unknown extension rejected.
    MmsHandle ignored = 0;
    Check(desc.prepare(desc.context, Str(badName), 0, &ignored) == MMS_E_UNSUPPORTED,
          "prepare rejects unknown format");

#ifdef _WIN32
    // Invalid UTF-8 bytes rejected cleanly.
    const std::string invalidUtf8("\xFF\xFE.vmm", 6);
    Check(desc.prepare(desc.context, Str(invalidUtf8), 0, &ignored) == MMS_E_FAILED,
          "prepare rejects invalid utf8 path");
#endif

    std::filesystem::remove_all(dir, ec);
    std::printf("PASS legacy_config_format_provider_tests: %d checks\n", checks);
    return 0;
}
