// MAINTENANCE: regression-keep
// VID-02 targeted regression: preparable activation, open/read cancellation,
// non-blocking worker thread retirement (MF + FFmpeg) with source/texture lease
// retention until real OS thread/process exit, and deterministic VideoFrameLease.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <MinHook.h>
#include "mikumikustudio/native_media.hpp"
#include "mikumikustudio/cache_files.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
namespace media = mikumikustudio::media;
namespace files = mikumikustudio::cache_files;
using files::Result;

namespace {
unsigned checks = 0;
void Check(bool ok, const char* label) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL [%u] %s (lastError=%lu)\n", checks, label, GetLastError());
        throw std::runtime_error(label);
    }
}
void CheckVideo(bool ok, const std::wstring& error, const char* label) {
    if (!ok) std::fwprintf(stderr, L"video error: %ls\n", error.c_str());
    Check(ok, label);
}

struct LeaseProbe {
    std::atomic<bool> alive{true};
    std::atomic<unsigned long long> destroyedTick{0};
    struct Token {
        std::shared_ptr<LeaseProbe> probe;
        explicit Token(std::shared_ptr<LeaseProbe> p) : probe(std::move(p)) {}
        Token(const Token&) = delete;
        Token& operator=(const Token&) = delete;
        ~Token() {
            if (probe) {
                probe->destroyedTick.store(GetTickCount64(), std::memory_order_release);
                probe->alive.store(false, std::memory_order_release);
            }
        }
    };
    static std::pair<std::shared_ptr<LeaseProbe>, std::shared_ptr<const void>> Create() {
        auto probe = std::make_shared<LeaseProbe>();
        std::shared_ptr<const void> token = std::make_shared<Token>(probe);
        return {probe, std::move(token)};
    }
};

template<class Predicate>
bool Eventually(Predicate&& predicate, unsigned timeoutMs = 10000) {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    do {
        if (predicate()) return true;
        Sleep(10);
    } while (GetTickCount64() < deadline);
    return predicate();
}

// --- Scoped MinHook probes for MF open/read blocking, worker thread & FFmpeg process handles ---
using CreateReaderFn = HRESULT(STDAPICALLTYPE*)(LPCWSTR, IMFAttributes*, IMFSourceReader**);
using ReadSampleFn = HRESULT(STDMETHODCALLTYPE*)(IMFSourceReader*, DWORD, DWORD, DWORD*, DWORD*, LONGLONG*, IMFSample**);
using CreateThreadFn = HANDLE(WINAPI*)(LPSECURITY_ATTRIBUTES, SIZE_T, LPTHREAD_START_ROUTINE, LPVOID, DWORD, LPDWORD);
using CreateProcessFn = BOOL(WINAPI*)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
    BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW, LPPROCESS_INFORMATION);

CreateReaderFn realCreateReader = nullptr;
ReadSampleFn realReadSample = nullptr;
CreateThreadFn realCreateThread = nullptr;
CreateProcessFn realCreateProcess = nullptr;
std::atomic<bool> readSampleHookInstalled{false};

std::mutex hookMutex;
std::wstring blockOpenPath;
HANDLE openEnteredEvent = nullptr;
HANDLE openGateEvent = nullptr;

std::atomic<IMFSourceReader*> targetBlockedReader{nullptr};
std::atomic<bool> armCaptureNextReader{false};
std::atomic<bool> blockReadSampleActive{false};
HANDLE readEnteredEvent = nullptr;
HANDLE readGateEvent = nullptr;

std::atomic<DWORD> mainThreadId{0};
std::atomic<bool> captureNextWorkerThread{false};
std::atomic<HANDLE> capturedWorkerObserver{nullptr};

std::atomic<bool> captureNextFFmpegProcess{false};
std::atomic<HANDLE> capturedFFmpegObserver{nullptr};
std::atomic<unsigned> ffmpegLaunchCount{0};

HRESULT STDMETHODCALLTYPE HookReadSample(IMFSourceReader* self, DWORD streamIndex, DWORD controlFlags,
    DWORD* actualStreamIndex, DWORD* streamFlags, LONGLONG* timestamp, IMFSample** sample) {
    if (blockReadSampleActive.load(std::memory_order_acquire) &&
        self == targetBlockedReader.load(std::memory_order_acquire)) {
        if (readEnteredEvent) SetEvent(readEnteredEvent);
        if (readGateEvent) WaitForSingleObject(readGateEvent, 15000);
    }
    return realReadSample(self, streamIndex, controlFlags, actualStreamIndex, streamFlags, timestamp, sample);
}

void EnsureReadSampleHook(IMFSourceReader* reader) {
    if (!reader || readSampleHookInstalled.load(std::memory_order_acquire)) return;
    std::lock_guard<std::mutex> lock(hookMutex);
    if (readSampleHookInstalled.load(std::memory_order_acquire)) return;
    // IMFSourceReader vtable: IUnknown(0,1,2), GetStreamSelection(3), SetStreamSelection(4),
    // GetNativeMediaType(5), GetCurrentMediaType(6), SetCurrentMediaType(7),
    // SetCurrentPosition(8), ReadSample(9).
    void** vtable = *reinterpret_cast<void***>(reader);
    void* readSampleAddr = vtable[9];
    if (MH_CreateHook(readSampleAddr, reinterpret_cast<void*>(&HookReadSample),
            reinterpret_cast<void**>(&realReadSample)) == MH_OK &&
        MH_EnableHook(readSampleAddr) == MH_OK) {
        readSampleHookInstalled.store(true, std::memory_order_release);
    }
}

HRESULT STDAPICALLTYPE HookCreateReader(LPCWSTR url, IMFAttributes* attrs, IMFSourceReader** outReader) {
    bool shouldBlock = false;
    HANDLE entered = nullptr, gate = nullptr;
    {
        std::lock_guard<std::mutex> lock(hookMutex);
        if (url && !blockOpenPath.empty() && _wcsicmp(url, blockOpenPath.c_str()) == 0) {
            shouldBlock = true;
            entered = openEnteredEvent;
            gate = openGateEvent;
        }
    }
    if (shouldBlock) {
        if (entered) SetEvent(entered);
        if (gate) WaitForSingleObject(gate, 15000);
    }
    const HRESULT hr = realCreateReader(url, attrs, outReader);
    if (SUCCEEDED(hr) && outReader && *outReader) {
        EnsureReadSampleHook(*outReader);
        if (armCaptureNextReader.load(std::memory_order_acquire)) {
            targetBlockedReader.store(*outReader, std::memory_order_release);
        }
    }
    return hr;
}

HANDLE WINAPI HookCreateThread(LPSECURITY_ATTRIBUTES sec, SIZE_T stack, LPTHREAD_START_ROUTINE start,
    LPVOID param, DWORD flags, LPDWORD tid) {
    HANDLE handle = realCreateThread(sec, stack, start, param, flags, tid);
    const DWORD err = GetLastError();
    if (handle && GetCurrentThreadId() == mainThreadId.load(std::memory_order_acquire)) {
        bool expected = true;
        if (captureNextWorkerThread.compare_exchange_strong(expected, false, std::memory_order_acq_rel)) {
            HANDLE dup = nullptr;
            if (DuplicateHandle(GetCurrentProcess(), handle, GetCurrentProcess(), &dup,
                    SYNCHRONIZE, FALSE, 0)) {
                HANDLE prev = capturedWorkerObserver.exchange(dup, std::memory_order_acq_rel);
                if (prev) CloseHandle(prev);
            }
        }
    }
    SetLastError(err);
    return handle;
}

BOOL WINAPI HookCreateProcess(LPCWSTR app, LPWSTR cmd, LPSECURITY_ATTRIBUTES psec, LPSECURITY_ATTRIBUTES tsec,
    BOOL inherit, DWORD flags, LPVOID env, LPCWSTR dir, LPSTARTUPINFOW si, LPPROCESS_INFORMATION pi) {
    const BOOL ok = realCreateProcess(app, cmd, psec, tsec, inherit, flags, env, dir, si, pi);
    const DWORD err = GetLastError();
    if (ok && pi && pi->hProcess && app) {
        const wchar_t* name = app;
        for (const auto* p = app; *p; ++p) if (*p == L'\\' || *p == L'/') name = p + 1;
        if (_wcsicmp(name, L"ffmpeg.exe") == 0) {
            ffmpegLaunchCount.fetch_add(1, std::memory_order_acq_rel);
            bool expected = true;
            if (captureNextFFmpegProcess.compare_exchange_strong(expected, false, std::memory_order_acq_rel)) {
                HANDLE dup = nullptr;
                if (DuplicateHandle(GetCurrentProcess(), pi->hProcess, GetCurrentProcess(), &dup,
                        SYNCHRONIZE, FALSE, 0)) {
                    HANDLE prev = capturedFFmpegObserver.exchange(dup, std::memory_order_acq_rel);
                    if (prev) CloseHandle(prev);
                }
            }
        }
    }
    SetLastError(err);
    return ok;
}

struct HookGuard {
    HookGuard() {
        Check(MH_Initialize() == MH_OK, "initialize MinHook for VID-02 tests");
        Check(MH_CreateHook(reinterpret_cast<void*>(&MFCreateSourceReaderFromURL),
            reinterpret_cast<void*>(&HookCreateReader), reinterpret_cast<void**>(&realCreateReader)) == MH_OK,
            "create MFCreateSourceReaderFromURL hook");
        Check(MH_CreateHook(reinterpret_cast<void*>(&CreateThread),
            reinterpret_cast<void*>(&HookCreateThread), reinterpret_cast<void**>(&realCreateThread)) == MH_OK,
            "create CreateThread hook");
        Check(MH_CreateHook(reinterpret_cast<void*>(&CreateProcessW),
            reinterpret_cast<void*>(&HookCreateProcess), reinterpret_cast<void**>(&realCreateProcess)) == MH_OK,
            "create CreateProcessW hook");
        Check(MH_EnableHook(MH_ALL_HOOKS) == MH_OK, "enable VID-02 hooks");
    }
    ~HookGuard() {
        blockReadSampleActive.store(false, std::memory_order_release);
        if (openGateEvent) SetEvent(openGateEvent);
        if (readGateEvent) SetEvent(readGateEvent);
        MH_DisableHook(MH_ALL_HOOKS);
        MH_Uninitialize();
        HANDLE h1 = capturedWorkerObserver.exchange(nullptr);
        if (h1) CloseHandle(h1);
        HANDLE h2 = capturedFFmpegObserver.exchange(nullptr);
        if (h2) CloseHandle(h2);
    }
};

struct EventHandle {
    HANDLE value = nullptr;
    explicit EventHandle(bool manualReset = true) {
        value = CreateEventW(nullptr, manualReset ? TRUE : FALSE, FALSE, nullptr);
        Check(value != nullptr, "create Win32 event");
    }
    ~EventHandle() { if (value) CloseHandle(value); }
};

files::RawSourceLease Capture(files::Directory& cache, const fs::path& source) {
    const auto size = fs::file_size(source);
    files::RawSourceWrite write;
    files::RawSourceCleanup cleanup;
    files::RawSourceLease lease;
    const auto prepared = cache.PrepareRawSource(source.c_str(), size, write, cleanup);
    Check(prepared == Result::Ok && !cleanup.IsValid() && write.IsValid(), "prepare raw source capture");
    const auto completed = write.Complete(lease);
    Check(completed == Result::Ok && lease.IsValid() && !write.IsValid(), "complete raw source capture");
    return lease;
}

void Reclaim(files::Directory& cache, const files::RawSourceInfo& info, const fs::path& root) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    bool accepted = false;
    Result last = Result::Invalid;
    do {
        if (!accepted) {
            last = cache.RemoveRawSource(info);
            if (last == Result::DeletePending) accepted = true;
            else if (last != Result::Busy) Check(false, "remove retired raw source only waits for busy readers");
        }
        if (accepted) {
            const auto attrs = GetFileAttributesW((root / info.name).c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES && GetLastError() == ERROR_FILE_NOT_FOUND) {
                Check(true, "retired raw source reclaimed and absent from namespace");
                return;
            }
        }
        Sleep(15);
    } while (std::chrono::steady_clock::now() < deadline);
    std::fprintf(stderr, "reclaim timeout last=%u accepted=%u\n", unsigned(last), unsigned(accepted));
    Check(false, "retired raw source reclaimed within bounded wait");
}

void VerifyFrameColors(const media::VideoFrameLease& lease, bool expectGreenTop, const char* label) {
    Check(lease.IsValid() && lease.Width() == 64 && lease.Height() == 48 &&
          lease.ByteSize() == sizeof(BITMAPINFOHEADER) + 64u * 48u * 4u, label);
    const auto* pixels = lease.Pixels();
    const auto* top = pixels + ((48 - 1 - 8) * 64 + 8) * 4;
    const auto* bottom = pixels + (8 * 64 + 8) * 4;
    const unsigned ch = expectGreenTop ? 1u : 2u;
    Check(top[ch] > 235 && top[0] < 20 && top[ch == 1 ? 2 : 1] < 20, label);
    Check(bottom[0] > 235 && bottom[1] < 20 && bottom[2] < 20, label);
}

std::vector<unsigned char> SnapshotLeaseBytes(const media::VideoFrameLease& lease) {
    const auto* begin = reinterpret_cast<const unsigned char*>(lease.Header());
    return {begin, begin + lease.ByteSize()};
}

struct VideoOwner {
    mikumikustudio::MMDApp* app = reinterpret_cast<mikumikustudio::MMDApp*>(std::uintptr_t(0x102));
    ~VideoOwner() { media::ReleaseVideo(app); }
};

void RunAll(const fs::path& root, const fs::path& fixtures) {
    Check(fixtures.is_absolute() && fs::is_directory(fixtures), "fixtures directory must exist");
    Check(root.is_absolute() && CreateDirectoryW(root.c_str(), nullptr) != FALSE, "create fresh store directory");

    constexpr const wchar_t* names[]{L"corners.mp4", L"corners.mov", L"h264-high10.mp4"};
    for (const auto* name : names) {
        Check(CopyFileW((fixtures / name).c_str(), (root / name).c_str(), TRUE) != FALSE, "copy fixture");
    }
    const auto corrupt = root / L"corrupt.mp4";
    { std::ofstream out(corrupt, std::ios::binary); out << "not a valid video file\n"; Check(bool(out), "write corrupt fixture"); }

    const auto cacheRoot = root / L"video-cache";
    files::Directory cache;
    Check(files::Directory::Open(cacheRoot, true, cache) == Result::Ok, "open cache directory");

    VideoOwner owner;
    std::wstring error;

    // =========================================================================
    // Part A: Preparable activation, prepare failure & mid-open cancellation
    //         preserve the active video, displayed frame, and texture lease.
    // =========================================================================
    {
        auto leaseA = Capture(cache, root / L"corners.mp4");
        const auto infoA = leaseA.Info();
        auto [probeA, tokenA] = LeaseProbe::Create();

        media::PreparedVideo prepA;
        bool cancelled = true;
        CheckVideo(media::PrepareVideoFromSource(std::move(leaseA), prepA, error, 0,
            media::VideoCancelToken::None(), &cancelled, tokenA), error, "prepare candidate A");
        tokenA.reset();
        Check(!cancelled && prepA.IsReady() && prepA.Width() == 64 && prepA.Height() == 48 &&
              prepA.Duration() >= 7.99 && prepA.Duration() <= 8.01 && prepA.InstanceId() != 0,
              "prepared candidate A has valid metadata");
        Check(!media::HasVideo(owner.app), "preparing candidate does not prematurely publish active video");
        Check(probeA->alive.load(), "prepared candidate retains texture lease before activation");

        int w = -1, h = -1; double d = -1.0;
        const auto instanceA = prepA.InstanceId();
        const auto initialRevA = prepA.InitialRevision();
        CheckVideo(media::ActivatePreparedVideo(owner.app, prepA, w, h, d, error), error, "activate candidate A");
        Check(!prepA.IsReady() && media::HasVideo(owner.app) && w == 64 && h == 48 &&
              media::CurrentVideoInstanceId(owner.app) == instanceA &&
              media::VideoFrameRevision(owner.app) == initialRevA,
              "atomic activation publishes candidate A and consumes prepared handle");
        Check(probeA->alive.load() && cache.RemoveRawSource(infoA) == Result::Busy,
              "active video A pins both source and texture lease");

        auto frameBefore = media::AcquireVideoFrame(owner.app, 0.0, error, true);
        VerifyFrameColors(frameBefore, false, "active video A frame 0 is red top / blue bottom");
        const auto bytesBefore = SnapshotLeaseBytes(frameBefore);

        // A1: Failed preparation (corrupt video) preserves active video A + texture lease
        auto leaseBad = Capture(cache, corrupt);
        const auto infoBad = leaseBad.Info();
        auto [probeBad, tokenBad] = LeaseProbe::Create();
        media::PreparedVideo prepBad;
        bool badCancelled = true;
        Check(!media::PrepareVideoFromSource(std::move(leaseBad), prepBad, error, 0,
            media::VideoCancelToken::None(), &badCancelled, tokenBad),
            "corrupt candidate fails preparation");
        tokenBad.reset();
        Check(!badCancelled && !error.empty() && !prepBad.IsReady(), "corrupt failure leaves prepared handle empty");
        Check(media::HasVideo(owner.app) && media::CurrentVideoInstanceId(owner.app) == instanceA &&
              media::VideoFrameRevision(owner.app) == initialRevA && probeA->alive.load(),
              "corrupt prepare failure preserves active video A and texture lease");
        Check(Eventually([&] { return !probeBad->alive.load(); }),
              "failed candidate texture lease released after worker exit");
        Reclaim(cache, infoBad, cacheRoot);

        // A2: Mid-open explicit cancellation unblocks UI immediately, preserves video A,
        //     and holds candidate B's source & texture lease until blocked worker exits.
        auto leaseB = Capture(cache, root / L"corners.mov");
        const auto infoB = leaseB.Info();
        const std::wstring pathB = leaseB.Path();
        auto [probeB, tokenB] = LeaseProbe::Create();
        EventHandle entered(true), gate(true);
        {
            std::lock_guard<std::mutex> lock(hookMutex);
            blockOpenPath = pathB;
            openEnteredEvent = entered.value;
            openGateEvent = gate.value;
        }
        media::VideoCancelToken cancelOpen;
        std::atomic<ULONGLONG> cancelTick{0};
        std::thread canceller([&] {
            if (WaitForSingleObject(entered.value, 10000) == WAIT_OBJECT_0) {
                Sleep(25);
                cancelTick.store(GetTickCount64(), std::memory_order_release);
                cancelOpen.Cancel();
            }
        });
        media::PreparedVideo prepB;
        bool openCancelled = false;
        const bool okB = media::PrepareVideoFromSource(std::move(leaseB), prepB, error, 0,
            cancelOpen, &openCancelled, tokenB);
        const ULONGLONG returnTick = GetTickCount64();
        tokenB.reset();
        canceller.join();
        const ULONGLONG cTick = cancelTick.load(std::memory_order_acquire);
        Check(!okB && openCancelled && !prepB.IsReady(), "mid-open cancel returns false with cancelled=true");
        Check(cTick != 0 && (returnTick >= cTick ? returnTick - cTick : 0) < 500,
              "mid-open cancel unblocks UI immediately without waiting for blocked MF open");
        Check(media::HasVideo(owner.app) && media::CurrentVideoInstanceId(owner.app) == instanceA &&
              probeA->alive.load() && cache.RemoveRawSource(infoA) == Result::Busy,
              "mid-open cancel preserves active video A and its source/texture leases");
        auto frameAfterCancel = media::AcquireVideoFrame(owner.app, 0.0, error, true);
        Check(SnapshotLeaseBytes(frameAfterCancel) == bytesBefore,
              "mid-open cancel preserves exact active video A pixels");
        // While MFCreateSourceReaderFromURL is still blocked, retired candidate B's
        // worker has not exited, so its source & texture lease MUST remain alive.
        Check(probeB->alive.load() && cache.RemoveRawSource(infoB) == Result::Busy,
              "retired cancelled candidate retains source and texture lease while worker is still blocked");
        SetEvent(gate.value);
        {
            std::lock_guard<std::mutex> lock(hookMutex);
            blockOpenPath.clear();
            openEnteredEvent = nullptr;
            openGateEvent = nullptr;
        }
        Check(Eventually([&] { return !probeB->alive.load(); }),
              "cancelled candidate texture lease released after blocked worker exits");
        Reclaim(cache, infoB, cacheRoot);

        // A3: Prepare valid candidate C and atomically swap over A
        auto leaseC = Capture(cache, root / L"corners.mov");
        const auto infoC = leaseC.Info();
        auto [probeC, tokenC] = LeaseProbe::Create();
        media::PreparedVideo prepC;
        CheckVideo(media::PrepareVideoFromSource(std::move(leaseC), prepC, error, 0,
            media::VideoCancelToken::None(), nullptr, tokenC), error, "prepare valid candidate C");
        tokenC.reset();
        const auto instanceC = prepC.InstanceId();
        Check(media::CurrentVideoInstanceId(owner.app) == instanceA && probeA->alive.load(),
              "video A remains active until ActivatePreparedVideo");
        CheckVideo(media::ActivatePreparedVideo(owner.app, prepC, w, h, d, error), error, "activate candidate C");
        Check(media::CurrentVideoInstanceId(owner.app) == instanceC && instanceC != instanceA && probeC->alive.load(),
              "candidate C activated atomically");
        Check(Eventually([&] { return !probeA->alive.load(); }),
              "previous video A texture lease released after A worker retires");
        Reclaim(cache, infoA, cacheRoot);

        media::ReleaseVideo(owner.app);
        Check(!media::HasVideo(owner.app), "release video C");
        Check(Eventually([&] { return !probeC->alive.load(); }), "video C texture lease released");
        Reclaim(cache, infoC, cacheRoot);
        std::puts("PASS Part A: preparable activation, failure & mid-open cancel preserve old video and leases");
    }

    // =========================================================================
    // Part B: Blocking read cancellation + non-blocking switch/release +
    //         real OS thread & FFmpeg child process exit before lease release.
    // =========================================================================
    {
        // B1: MF blocking ReadSample cancel + non-blocking switch while worker blocked
        auto leaseM = Capture(cache, root / L"corners.mp4");
        const auto infoM = leaseM.Info();
        auto [probeM, tokenM] = LeaseProbe::Create();

        mainThreadId.store(GetCurrentThreadId(), std::memory_order_release);
        armCaptureNextReader.store(true, std::memory_order_release);
        captureNextWorkerThread.store(true, std::memory_order_release);
        media::PreparedVideo prepM;
        CheckVideo(media::PrepareVideoFromSource(std::move(leaseM), prepM, error, 0,
            media::VideoCancelToken::None(), nullptr, tokenM), error, "prepare MF video M");
        armCaptureNextReader.store(false, std::memory_order_release);
        tokenM.reset();
        int w = 0, h = 0; double d = 0;
        CheckVideo(media::ActivatePreparedVideo(owner.app, prepM, w, h, d, error), error, "activate MF video M");
        HANDLE workerM = capturedWorkerObserver.exchange(nullptr, std::memory_order_acq_rel);
        Check(workerM != nullptr && readSampleHookInstalled.load() && targetBlockedReader.load() != nullptr,
              "captured real worker thread handle and MF reader for video M");

        EventHandle rEntered(true), rGate(true);
        readEnteredEvent = rEntered.value;
        readGateEvent = rGate.value;
        blockReadSampleActive.store(true, std::memory_order_release);

        media::VideoCancelToken cancelRead;
        std::atomic<ULONGLONG> cancelTick{0};
        std::thread readCanceller([&] {
            if (WaitForSingleObject(rEntered.value, 10000) == WAIT_OBJECT_0) {
                Sleep(25);
                cancelTick.store(GetTickCount64(), std::memory_order_release);
                cancelRead.Cancel();
            }
        });
        bool readCancelled = false;
        auto cancelledLease = media::AcquireVideoFrame(owner.app, 3.1, error, true, cancelRead, &readCancelled);
        const ULONGLONG readRetTick = GetTickCount64();
        readCanceller.join();
        const ULONGLONG rcTick = cancelTick.load(std::memory_order_acquire);
        Check(!cancelledLease.IsValid() && readCancelled, "blocking ReadSample cancelled explicitly");
        Check(rcTick != 0 && (readRetTick >= rcTick ? readRetTick - rcTick : 0) < 500,
              "blocking read cancel returns to UI immediately while worker is still blocked");

        // Prepare replacement video N while video M is STILL blocked in ReadSample, then switch non-blockingly!
        auto leaseN = Capture(cache, root / L"corners.mov");
        const auto infoN = leaseN.Info();
        auto [probeN, tokenN] = LeaseProbe::Create();
        media::PreparedVideo prepN;
        CheckVideo(media::PrepareVideoFromSource(std::move(leaseN), prepN, error, 0,
            media::VideoCancelToken::None(), nullptr, tokenN), error, "prepare replacement video N");
        tokenN.reset();

        const ULONGLONG switchStart = GetTickCount64();
        CheckVideo(media::ActivatePreparedVideo(owner.app, prepN, w, h, d, error), error,
            "non-blocking switch from blocked video M to video N");
        const ULONGLONG switchElapsed = GetTickCount64() - switchStart;
        Check(switchElapsed < 300, "ActivatePreparedVideo does not block-join retired worker M");

        // Worker M is STILL blocked in ReadSample -> OS thread handle NOT signaled,
        // so both source lease and texture lease MUST still be held!
        Check(WaitForSingleObject(workerM, 0) == WAIT_TIMEOUT,
              "retired worker M OS thread handle is still running while ReadSample is blocked");
        Check(probeM->alive.load() && cache.RemoveRawSource(infoM) == Result::Busy,
              "source and texture lease remain pinned while retired worker M is alive");

        // Unblock ReadSample and verify real OS thread exit precedes lease release.
        blockReadSampleActive.store(false, std::memory_order_release);
        SetEvent(rGate.value);
        Check(WaitForSingleObject(workerM, 10000) == WAIT_OBJECT_0,
              "retired worker M OS thread exits cleanly after unblock");
        CloseHandle(workerM);
        targetBlockedReader.store(nullptr, std::memory_order_release);
        readEnteredEvent = nullptr;
        readGateEvent = nullptr;

        Check(Eventually([&] { return !probeM->alive.load(); }),
              "video M texture lease released after real worker thread exit");
        Reclaim(cache, infoM, cacheRoot);

        // Video N works cleanly and releases non-blockingly
        auto frameN = media::AcquireVideoFrame(owner.app, 1.1, error, true);
        VerifyFrameColors(frameN, true, "switched video N decodes green top / blue bottom");
        media::ReleaseVideo(owner.app);
        Check(Eventually([&] { return !probeN->alive.load(); }), "video N texture lease released");
        Reclaim(cache, infoN, cacheRoot);

        // B2: FFmpeg High10 child process + non-blocking ReleaseVideo -> real process exit before lease release
        auto leaseFF = Capture(cache, root / L"h264-high10.mp4");
        const auto infoFF = leaseFF.Info();
        auto [probeFF, tokenFF] = LeaseProbe::Create();
        ffmpegLaunchCount.store(0, std::memory_order_release);
        captureNextFFmpegProcess.store(true, std::memory_order_release);
        media::PreparedVideo prepFF;
        CheckVideo(media::PrepareVideoFromSource(std::move(leaseFF), prepFF, error, 0,
            media::VideoCancelToken::None(), nullptr, tokenFF), error, "prepare FFmpeg high10 video");
        tokenFF.reset();
        CheckVideo(media::ActivatePreparedVideo(owner.app, prepFF, w, h, d, error), error, "activate FFmpeg high10");
        Check(ffmpegLaunchCount.load() >= 1, "high10 actually launched FFmpeg child process");
        HANDLE ffProc = capturedFFmpegObserver.exchange(nullptr, std::memory_order_acq_rel);
        Check(ffProc != nullptr, "captured real FFmpeg child process handle");

        // Queue a distant seek to spawn a fresh FFmpeg seek child, then immediately ReleaseVideo non-blockingly
        captureNextFFmpegProcess.store(true, std::memory_order_release);
        auto previewFF = media::AcquireVideoFrame(owner.app, 6.1, error, false);
        Check(previewFF.IsValid(), "nonblocking preview frame valid while queuing FFmpeg seek");
        const ULONGLONG relStart = GetTickCount64();
        media::ReleaseVideo(owner.app);
        const ULONGLONG relElapsed = GetTickCount64() - relStart;
        Check(!media::HasVideo(owner.app) && relElapsed < 300,
              "ReleaseVideo returns non-blockingly for FFmpeg decoder");

        Check(WaitForSingleObject(ffProc, 10000) == WAIT_OBJECT_0, "first FFmpeg child process exits");
        CloseHandle(ffProc);
        captureNextFFmpegProcess.store(false, std::memory_order_release);
        if (HANDLE ffProc2 = capturedFFmpegObserver.exchange(nullptr, std::memory_order_acq_rel)) {
            Check(WaitForSingleObject(ffProc2, 10000) == WAIT_OBJECT_0, "seek FFmpeg child process exits");
            CloseHandle(ffProc2);
        }
        Check(Eventually([&] { return !probeFF->alive.load(); }),
              "FFmpeg video texture lease released after worker and child process exit");
        Reclaim(cache, infoFF, cacheRoot);
        std::puts("PASS Part B: blocking read cancel, non-blocking switch/release & real thread/FFmpeg exit ordering");
    }

    // =========================================================================
    // Part C: VideoFrameLease stays valid, immutable & non-dangling across
    //         consecutive reads, video replacement, release & concurrent upload.
    // =========================================================================
    {
        int w = 0, h = 0; double d = 0;
        CheckVideo(media::OpenVideo(owner.app, (root / L"corners.mp4").c_str(), w, h, d, error),
            error, "open video for frame lease test");
        const auto inst1 = media::CurrentVideoInstanceId(owner.app);
        Check(inst1 != 0, "active video has non-zero instance id");

        auto leaseRed = media::AcquireVideoFrame(owner.app, 0.0, error, true);
        auto leaseGreen = media::AcquireVideoFrame(owner.app, 1.1, error, true);
        VerifyFrameColors(leaseRed, false, "leaseRed valid");
        VerifyFrameColors(leaseGreen, true, "leaseGreen valid");
        Check(leaseRed.Revision() != leaseGreen.Revision() &&
              leaseRed.InstanceId() == inst1 && leaseGreen.InstanceId() == inst1,
              "frame leases carry distinct revisions and matching instance id");

        const auto goldenRed = SnapshotLeaseBytes(leaseRed);
        const auto goldenGreen = SnapshotLeaseBytes(leaseGreen);

        // Consecutive UI reads must not invalidate earlier leases
        for (int i = 0; i < 12; ++i) {
            auto next = media::AcquireVideoFrame(owner.app, double(i % 7) + 0.2, error, (i % 2) == 0);
            Check(next.IsValid(), "consecutive read succeeds");
        }
        Check(SnapshotLeaseBytes(leaseRed) == goldenRed && SnapshotLeaseBytes(leaseGreen) == goldenGreen,
              "leases remain byte-identical after consecutive reads");

        // Replace video, then release video completely
        CheckVideo(media::OpenVideo(owner.app, (root / L"corners.mov").c_str(), w, h, d, error),
            error, "replace active video while leases are held");
        const auto inst2 = media::CurrentVideoInstanceId(owner.app);
        Check(inst2 != 0 && inst2 != inst1, "replacement changes CurrentVideoInstanceId");
        media::ReleaseVideo(owner.app);
        Check(!media::HasVideo(owner.app) && media::CurrentVideoInstanceId(owner.app) == 0,
              "release clears active video and instance id");

        // Concurrent uploaders read both leases while main thread opens/reads/releases videos
        std::atomic<bool> uploadFailed{false};
        std::vector<std::thread> uploaders;
        for (int t = 0; t < 4; ++t) {
            uploaders.emplace_back([&, lr = leaseRed, lg = leaseGreen] {
                for (int iter = 0; iter < 200; ++iter) {
                    if (!lr.IsValid() || !lg.IsValid() ||
                        lr.ByteSize() != goldenRed.size() || lg.ByteSize() != goldenGreen.size() ||
                        std::memcmp(lr.Header(), goldenRed.data(), goldenRed.size()) != 0 ||
                        std::memcmp(lg.Header(), goldenGreen.data(), goldenGreen.size()) != 0) {
                        uploadFailed.store(true, std::memory_order_release);
                        return;
                    }
                    if ((iter & 31) == 0) Sleep(1);
                }
            });
        }
        for (int round = 0; round < 3; ++round) {
            CheckVideo(media::OpenVideo(owner.app, (root / L"corners.mp4").c_str(), w, h, d, error),
                error, "reopen video during concurrent upload");
            auto f = media::AcquireVideoFrame(owner.app, 1.1 * round, error, true);
            Check(f.IsValid(), "decode during concurrent upload");
            media::ReleaseVideo(owner.app);
        }
        for (auto& th : uploaders) th.join();
        Check(!uploadFailed.load(), "concurrent uploaders observed intact immutable frame leases");

        // Drain retirement queue cleanly
        Check(Eventually([] { return media::VideoRetirementStatus().pending == 0; }),
              "all retired video workers drain cleanly");
        std::puts("PASS Part C: VideoFrameLease deterministic lifetime across reads, switch, release & concurrent upload");
    }
}
}  // namespace

int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    try {
        Check(argc == 5 && std::wcscmp(argv[1], L"--store") == 0 && std::wcscmp(argv[3], L"--fixtures") == 0,
              "usage: --store NEW_ABSOLUTE_DIR --fixtures ABSOLUTE_FIXTURES_DIR");
        HookGuard hooks;
        RunAll(argv[2], argv[4]);
        std::printf("PASS media_video_vid02_tests checks=%u\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL media_video_vid02_tests checks=%u: %s\n", checks, e.what());
        return 1;
    } catch (...) {
        std::fprintf(stderr, "FAIL media_video_vid02_tests unexpected exception\n");
        return 2;
    }
}
