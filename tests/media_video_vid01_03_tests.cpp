// MAINTENANCE: regression-keep
// VID-01 + VID-03 targeted regression:
// 1. Unified-budget video raw capture through SourceAdmission (no duplicate quota,
//    budget refusal leaves zero orphans).
// 2. Explicit pre-cancel and mid-copy cancellation leave zero orphan files and
//    clean ledger operations.
// 3. Production TryReplaceBackgroundVideo -> delete original files -> SharedHistory
//    Undo/Redo decodes real frames from pinned Video/raw leases.
// 4. Independent child process PMM LoadAviFile reopens deleted video from Video/raw.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <MinHook.h>
#include "mikumikustudio/cache_manager.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/native_media.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "../src/io/cache_source_admission.hpp"
#include "../src/io/cache_source_capture.hpp"
#include "../src/plugins/background_identity.hpp"
#include "../src/plugins/history_runtime.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace fs = std::filesystem;
namespace cm = mikumikustudio::cache_manager;
namespace cb = mikumikustudio::cache_business;
namespace cf = mikumikustudio::cache_files;
namespace media = mikumikustudio::media;
namespace plugins = mikumikustudio::plugins;

namespace {
unsigned checks = 0;
void Check(bool ok, const char* label) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL [%u] %s (lastError=%lu)\n", checks, label, GetLastError());
        throw std::runtime_error(label);
    }
}

void SelectCache(const fs::path& cacheRoot) {
    Check(SetEnvironmentVariableW(L"MMS_CACHE_MANAGER_DIR", cacheRoot.c_str()) != FALSE,
          "set MMS_CACHE_MANAGER_DIR");
    const auto settings = cacheRoot.parent_path() / L"settings.json";
    Check(SetEnvironmentVariableW(L"MMS_CACHE_MANAGER_SETTINGS", settings.c_str()) != FALSE,
          "set MMS_CACHE_MANAGER_SETTINGS");
}

void ConfigurePolicy(const fs::path& cacheRoot, std::uint64_t limitBytes, bool enabled = true) {
    SelectCache(cacheRoot);
    cm::Settings s;
    s.enabled = enabled;
    s.automaticCleanup = false;
    s.limitBytes = limitBytes;
    std::wstring err;
    Check(cm::Configure(s, err), "configure unified cache policy");
}

std::size_t CountFiles(const fs::path& dir) {
    if (!fs::exists(dir)) return 0;
    std::size_t count = 0;
    for (const auto& entry : fs::directory_iterator(dir)) {
        if (entry.is_regular_file()) ++count;
    }
    return count;
}

void VerifyFrameColors(const media::VideoFrameLease& lease, bool expectGreenTop, const char* label) {
    Check(lease.IsValid() && lease.Width() == 64 && lease.Height() == 48, label);
    const auto* pixels = lease.Pixels();
    const auto* top = pixels + ((48 - 1 - 8) * 64 + 8) * 4;
    const auto* bottom = pixels + (8 * 64 + 8) * 4;
    const unsigned ch = expectGreenTop ? 1u : 2u;
    Check(top[ch] > 235 && top[0] < 20 && top[ch == 1 ? 2 : 1] < 20, label);
    Check(bottom[0] > 235 && bottom[1] < 20 && bottom[2] < 20, label);
}

// Mid-copy cancel hook on ReadFile
using ReadFileFn = BOOL(WINAPI*)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
ReadFileFn realReadFile = nullptr;
std::atomic<std::atomic_bool*> midCopyCancelTarget{nullptr};
std::atomic<unsigned> readCallsTriggered{0};

BOOL WINAPI HookReadFile(HANDLE h, LPVOID buf, DWORD toRead, LPDWORD bytesRead, LPOVERLAPPED ov) {
    const BOOL ok = realReadFile(h, buf, toRead, bytesRead, ov);
    if (ok && toRead >= 65536) {
        if (auto* flag = midCopyCancelTarget.load(std::memory_order_acquire)) {
            if (readCallsTriggered.fetch_add(1, std::memory_order_acq_rel) == 0) {
                flag->store(true, std::memory_order_release);
            }
        }
    }
    return ok;
}

struct ReadHookGuard {
    ReadHookGuard() {
        Check(MH_Initialize() == MH_OK, "MH_Initialize");
        Check(MH_CreateHook(reinterpret_cast<void*>(&ReadFile), reinterpret_cast<void*>(&HookReadFile),
            reinterpret_cast<void**>(&realReadFile)) == MH_OK, "hook ReadFile");
        Check(MH_EnableHook(reinterpret_cast<void*>(&ReadFile)) == MH_OK, "enable ReadFile hook");
    }
    ~ReadHookGuard() {
        midCopyCancelTarget.store(nullptr, std::memory_order_release);
        MH_DisableHook(reinterpret_cast<void*>(&ReadFile));
        MH_Uninitialize();
    }
};

struct HiddenHostApp {
    HWND hwnd = nullptr;
    std::unique_ptr<mikumikustudio::MMDApp> app;
    HiddenHostApp() {
        hwnd = CreateWindowExW(0, L"STATIC", L"VID01_03_HOST", 0, 0, 0, 16, 16,
            HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(hwnd != nullptr, "create hidden message-only host window");
        app = std::make_unique<mikumikustudio::MMDApp>();
        app->Hwnd() = hwnd;
        plugins::background_identity::Register(app.get());
    }
    ~HiddenHostApp() {
        if (app) {
            media::ReleaseVideo(app.get());
            plugins::background_identity::Forget(app.get());
            app.reset();
        }
        if (hwnd) DestroyWindow(hwnd);
    }
};

int RunChildReopen(const fs::path& cacheRoot, const fs::path& deletedClipPath) {
    SelectCache(cacheRoot);
    Check(!fs::exists(deletedClipPath), "child confirms original video file is deleted");

    HiddenHostApp host;
    mikumikustudio::CopyPathW(host.app->AviBackgroundPath(), deletedClipPath.c_str());
    mikumikustudio::LoadAviFile(host.app.get());

    Check(media::HasVideo(host.app.get()), "independent process LoadAviFile reopened deleted video from Video/raw");
    std::wstring err;
    auto f0 = media::AcquireVideoFrame(host.app.get(), 0.0, err, true);
    auto f1 = media::AcquireVideoFrame(host.app.get(), 1.1, err, true);
    VerifyFrameColors(f0, false, "child reopened frame 0 red top / blue bottom");
    VerifyFrameColors(f1, true, "child reopened frame 1.1 green top / blue bottom");
    media::ReleaseVideo(host.app.get());
    std::printf("PASS child independent PMM reopen checks=%u\n", checks);
    return 0;
}

void RunParent(const fs::path& root, const fs::path& fixtures) {
    Check(fixtures.is_absolute() && fs::is_directory(fixtures), "fixtures directory exists");
    Check(root.is_absolute() && CreateDirectoryW(root.c_str(), nullptr) != FALSE, "create fresh VID-01/03 store");

    const auto cacheRoot = root / L"Cache";
    const auto rawDir = cacheRoot / L"Video" / L"raw";
    constexpr std::uint64_t MiB = 1024ull * 1024;
    ConfigurePolicy(cacheRoot, 64 * MiB, true);

    const auto clip1 = root / L"clip1.mp4";
    const auto clip2 = root / L"clip2.mov";
    const auto clipCancel = root / L"clip_cancel.mp4";
    Check(CopyFileW((fixtures / L"corners.mp4").c_str(), clip1.c_str(), TRUE) != FALSE, "copy clip1");
    Check(CopyFileW((fixtures / L"corners.mov").c_str(), clip2.c_str(), TRUE) != FALSE, "copy clip2");
    Check(CopyFileW((fixtures / L"h264-4k.mp4").c_str(), clipCancel.c_str(), TRUE) != FALSE, "copy large clip for mid-copy cancel");

    // =========================================================================
    // Part 1: VID-01 unified budget capture, no duplicate quota, budget refusal
    // =========================================================================
    {
        cm::CapturedVideoSource cap;
        Check(cm::CaptureApprovedVideoSource(clip1.c_str(), cap) == cm::VideoCaptureResult::Ok && cap.lease.IsValid(),
              "VID-01 unified capture succeeds");
        Check(CountFiles(rawDir) == 1, "exactly 1 raw file persisted in Video/raw");

        std::unique_ptr<cm::SourceAdmission> adm;
        Check(cm::SourceAdmission::Open(adm) == cm::SourceAdmissionResult::Ok && adm, "open SourceAdmission after capture");
        const auto& sources = adm->Current().Business().Sources();
        Check(sources.operations.empty(), "no lingering unfinished operations after publish");
        Check(sources.sources.size() == 1 && sources.sources[0].id == cap.sourceId &&
              sources.sources[0].state == cb::SourceState::Published,
              "published SourceRecord recorded in unified ledger");
        Check(adm->Current().Credit().rawReservedBytes == 0,
              "published source carries zero duplicate rawReservedBytes");
        adm.reset();

        // Budget refusal (policy disabled) -> zero orphan files!
        ConfigurePolicy(cacheRoot, 64 * MiB, false);
        cm::CapturedVideoSource refused;
        Check(cm::CaptureApprovedVideoSource(clip2.c_str(), refused) == cm::VideoCaptureResult::Limit &&
              !refused.lease.IsValid(),
              "disabled/over-limit policy refuses capture with Limit");
        Check(CountFiles(rawDir) == 1, "budget refusal leaves zero orphan files in Video/raw");
        ConfigurePolicy(cacheRoot, 64 * MiB, true);
        std::puts("PASS Part 1: VID-01 unified budget capture, no duplicate quota & limit refusal");
    }

    // =========================================================================
    // Part 2: VID-01 explicit pre-cancel and mid-copy cancel leave zero orphans
    // =========================================================================
    {
        std::atomic_bool preCancel{true};
        cm::CapturedVideoSource outPre;
        Check(cm::CaptureApprovedVideoSource(clipCancel.c_str(), outPre, &preCancel) == cm::VideoCaptureResult::Cancelled,
              "pre-cancelled capture returns Cancelled");
        Check(CountFiles(rawDir) == 1, "pre-cancel leaves zero orphan files");

        ReadHookGuard hook;
        std::atomic_bool midCancel{false};
        readCallsTriggered.store(0, std::memory_order_release);
        midCopyCancelTarget.store(&midCancel, std::memory_order_release);
        cm::CapturedVideoSource outMid;
        const auto midRes = cm::CaptureApprovedVideoSource(clipCancel.c_str(), outMid, &midCancel);
        midCopyCancelTarget.store(nullptr, std::memory_order_release);
        Check(midRes == cm::VideoCaptureResult::Cancelled && !outMid.lease.IsValid(),
              "mid-copy cancel aborts chunked copy and returns Cancelled");
        Check(CountFiles(rawDir) == 1, "mid-copy cancel removes partial raw file with zero orphans");

        std::unique_ptr<cm::SourceAdmission> adm;
        Check(cm::SourceAdmission::Open(adm) == cm::SourceAdmissionResult::Ok && adm, "open SourceAdmission after cancel");
        Check(adm->Current().Business().Sources().operations.empty(),
              "mid-copy cancel rolled back operation record in unified ledger");
        std::puts("PASS Part 2: VID-01 pre-cancel & mid-copy cancel leave zero orphans");
    }

    // =========================================================================
    // Part 3: VID-03 production TryReplaceBackgroundVideo -> delete originals
    //         -> SharedHistory Undo/Redo decodes real frames from Video/raw
    // =========================================================================
    {
        HiddenHostApp host;
        Check(plugins::InitializeHistoryTestRuntime(host.app.get()), "initialize SharedHistory test runtime");
        auto* history = plugins::NativeHistory(host.app.get());
        Check(history != nullptr, "NativeHistory bound to host app");

        Check(mikumikustudio::TryReplaceBackgroundVideo(host.app.get(), clip1.c_str()),
              "production TryReplaceBackgroundVideo loads clip1 via SourceAdmission");
        Check(media::HasVideo(host.app.get()) && history->UndoCount() == 1,
              "clip1 active and recorded in SharedHistory (undo=1)");
        std::wstring err;
        VerifyFrameColors(media::AcquireVideoFrame(host.app.get(), 0.0, err, true), false,
            "clip1 frame 0 valid");

        Check(mikumikustudio::TryReplaceBackgroundVideo(host.app.get(), clip2.c_str()),
              "production TryReplaceBackgroundVideo loads clip2 via SourceAdmission");
        Check(media::HasVideo(host.app.get()) && history->UndoCount() == 2,
              "clip2 active and recorded in SharedHistory (undo=2)");

        // Delete BOTH original user video files!
        Check(DeleteFileW(clip1.c_str()) != FALSE && !fs::exists(clip1), "delete original clip1");
        Check(DeleteFileW(clip2.c_str()) != FALSE && !fs::exists(clip2), "delete original clip2");

        // Undo clip2 -> clip1 (original clip1 is deleted!)
        Check(history->History(false) == MMS_OK, "SharedHistory Undo to deleted clip1 succeeds");
        Check(media::HasVideo(host.app.get()) && std::wcscmp(host.app->AviBackgroundPath(), clip1.c_str()) == 0,
              "Undo restored clip1 path and active decoder");
        VerifyFrameColors(media::AcquireVideoFrame(host.app.get(), 0.0, err, true), false,
            "Undo clip1 decodes frame 0 after original file deletion");
        VerifyFrameColors(media::AcquireVideoFrame(host.app.get(), 1.1, err, true), true,
            "Undo clip1 decodes frame 1.1 after original file deletion");

        // Undo clip1 -> empty
        Check(history->History(false) == MMS_OK, "SharedHistory Undo to empty background succeeds");
        Check(!media::HasVideo(host.app.get()) && host.app->AviBackgroundEnabled() == 0,
              "Undo cleared background video cleanly");

        // Redo empty -> clip1 -> clip2 (both originals still deleted!)
        Check(history->History(true) == MMS_OK && media::HasVideo(host.app.get()),
              "SharedHistory Redo to deleted clip1 succeeds");
        VerifyFrameColors(media::AcquireVideoFrame(host.app.get(), 0.0, err, true), false,
            "Redo clip1 decodes valid frame after original deletion");

        Check(history->History(true) == MMS_OK && media::HasVideo(host.app.get()) &&
              std::wcscmp(host.app->AviBackgroundPath(), clip2.c_str()) == 0,
              "SharedHistory Redo to deleted clip2 succeeds");
        VerifyFrameColors(media::AcquireVideoFrame(host.app.get(), 1.1, err, true), true,
            "Redo clip2 decodes valid frame after original deletion");

        media::ReleaseVideo(host.app.get());
        plugins::Shutdown();
        std::puts("PASS Part 3: VID-03 production load -> delete source -> SharedHistory Undo/Redo");
    }

    // =========================================================================
    // Part 4: VID-03 independent child process PMM LoadAviFile reopen after
    //         original file deletion
    // =========================================================================
    {
        wchar_t exe[32768]{};
        const DWORD len = GetModuleFileNameW(nullptr, exe, 32768);
        Check(len > 0 && len < 32768, "resolve own test executable");
        std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --child-reopen \"" +
            cacheRoot.wstring() + L"\" \"" + clip1.wstring() + L"\"";
        STARTUPINFOW si{}; si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        Check(CreateProcessW(exe, cmd.data(), nullptr, nullptr, TRUE, 0,
            nullptr, nullptr, &si, &pi) != FALSE, "spawn independent child process for PMM reopen");
        const DWORD wait = WaitForSingleObject(pi.hProcess, 30000);
        DWORD exitCode = 1;
        GetExitCodeProcess(pi.hProcess, &exitCode);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (wait != WAIT_OBJECT_0 || exitCode != 0) {
            std::fprintf(stderr, "DIAG child wait=%lu exitCode=%lu (0x%08lX)\n", wait, exitCode, exitCode);
        }
        Check(wait == WAIT_OBJECT_0 && exitCode == 0,
              "independent child process PMM LoadAviFile reopened deleted video and exited 0");
        std::puts("PASS Part 4: VID-03 independent child process PMM reopen after source deletion");
    }
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    try {
        if (argc == 4 && std::wcscmp(argv[1], L"--child-reopen") == 0) {
            return RunChildReopen(argv[2], argv[3]);
        }
        Check(argc == 5 && std::wcscmp(argv[1], L"--store") == 0 && std::wcscmp(argv[3], L"--fixtures") == 0,
              "usage: --store NEW_ABSOLUTE_DIR --fixtures ABSOLUTE_FIXTURES_DIR");
        RunParent(argv[2], argv[4]);
        std::printf("PASS media_video_vid01_03_tests checks=%u\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL media_video_vid01_03_tests checks=%u: %s\n", checks, e.what());
        return 1;
    } catch (...) {
        std::fprintf(stderr, "FAIL media_video_vid01_03_tests unexpected exception\n");
        return 2;
    }
}
