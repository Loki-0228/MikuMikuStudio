#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/native_media.hpp"
#include "mikumikustudio/cache_files.hpp"
#include "mikumikustudio/media_process_retirement.hpp"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include "mikumikustudio/mf_optional.hpp"
#include <mferror.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <new>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mikumikustudio::media {

struct VideoCancelToken::State {
    struct Waiter {
        std::mutex* targetMutex = nullptr;
        std::condition_variable* targetCv = nullptr;
        std::atomic<bool>* targetStop = nullptr;
        std::atomic<unsigned long long>* targetCancelSerial = nullptr;
        unsigned long long serial = 0;
        Waiter* prev = nullptr;
        Waiter* next = nullptr;
    };
    std::mutex mutex;
    std::atomic<bool> cancelled{false};
    Waiter* head = nullptr;
};

struct VideoCancelTokenAccess {
    static const std::shared_ptr<VideoCancelToken::State>& Get(const VideoCancelToken& token) noexcept {
        return token.state_;
    }
};

struct VideoFrameLeaseFactory {
    static VideoFrameLease Make(std::shared_ptr<const void> owner, const BITMAPINFOHEADER* header,
        std::size_t byteSize, unsigned long long revision, unsigned long long instanceId) noexcept {
        VideoFrameLease lease;
        lease.owner_ = std::move(owner);
        lease.header_ = header;
        lease.byteSize_ = byteSize;
        lease.revision_ = revision;
        lease.instanceId_ = instanceId;
        return lease;
    }
};

namespace {
using Microsoft::WRL::ComPtr;
struct Failure { HRESULT hr; const wchar_t* operation; };
struct Cancelled {};
struct RequestAborted {};

void Check(HRESULT hr, const wchar_t* operation) { if (FAILED(hr)) throw Failure{hr, operation}; }
std::wstring Describe(const Failure& failure) {
    wchar_t code[32]{}; swprintf_s(code, L" (0x%08lX)", failure.hr);
    return std::wstring(failure.operation) + code;
}

void AtomicMax(std::atomic<unsigned long long>& target, unsigned long long value) noexcept {
    unsigned long long current = target.load(std::memory_order_acquire);
    while (current < value &&
           !target.compare_exchange_weak(current, value, std::memory_order_acq_rel, std::memory_order_acquire)) {}
}

class CancelWaitScope final {
public:
    CancelWaitScope(const VideoCancelToken& token, std::mutex* targetMutex, std::condition_variable* targetCv,
        std::atomic<bool>* targetStop, std::atomic<unsigned long long>* targetCancelSerial,
        unsigned long long serial) noexcept
        : state_(VideoCancelTokenAccess::Get(token)) {
        if (!state_) return;
        waiter_.targetMutex = targetMutex;
        waiter_.targetCv = targetCv;
        waiter_.targetStop = targetStop;
        waiter_.targetCancelSerial = targetCancelSerial;
        waiter_.serial = serial;
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->cancelled.load(std::memory_order_acquire)) return;
        waiter_.next = state_->head;
        if (state_->head) state_->head->prev = &waiter_;
        state_->head = &waiter_;
        linked_ = true;
    }
    ~CancelWaitScope() noexcept {
        if (!linked_ || !state_) return;
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (waiter_.prev) waiter_.prev->next = waiter_.next;
        else if (state_->head == &waiter_) state_->head = waiter_.next;
        if (waiter_.next) waiter_.next->prev = waiter_.prev;
        waiter_.prev = waiter_.next = nullptr;
        linked_ = false;
    }
    CancelWaitScope(const CancelWaitScope&) = delete;
    CancelWaitScope& operator=(const CancelWaitScope&) = delete;
private:
    std::shared_ptr<VideoCancelToken::State> state_;
    VideoCancelToken::State::Waiter waiter_{};
    bool linked_ = false;
};

struct Runtime {
    Runtime() {
        Check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), L"Video COM initialization");
        const HRESULT hr = MFStartup(MF_VERSION);
        if (FAILED(hr)) { CoUninitialize(); Check(hr, L"Media Foundation initialization"); }
    }
    ~Runtime() { MFShutdown(); CoUninitialize(); }
};
struct Handle {
    HANDLE value = nullptr;
    ~Handle() { Reset(); }
    void Reset(HANDLE next = nullptr) {
        if (value && value != INVALID_HANDLE_VALUE) CloseHandle(value);
        value = next;
    }
};

// Non-blocking worker thread retirement queue. Retiring a Video transfers its
// real Win32 thread handle and lifetime owner without allocation or UI join.
// Source and resource/texture leases are dropped only after WAIT_OBJECT_0.
struct ThreadRetirementNode {
    std::shared_ptr<const void> owner;
    HANDLE thread = nullptr;
    ThreadRetirementNode* next = nullptr;
};
struct ThreadRetirementState {
    SRWLOCK lock = SRWLOCK_INIT;
    HANDLE wake = nullptr, reaper = nullptr;
    ThreadRetirementNode* pending = nullptr;
    std::size_t reserved = 0, pendingCount = 0;
    DWORD lastError = ERROR_SUCCESS;
    bool closing = false;
    ~ThreadRetirementState() noexcept {
        if (reaper) CloseHandle(reaper);
        if (wake) CloseHandle(wake);
    }
};
struct SrwGuard {
    SRWLOCK& lock;
    explicit SrwGuard(SRWLOCK& value) noexcept : lock(value) { AcquireSRWLockExclusive(&lock); }
    ~SrwGuard() { ReleaseSRWLockExclusive(&lock); }
};
DWORD WINAPI ReapThreads(void* opaque) noexcept {
    std::unique_ptr<std::shared_ptr<ThreadRetirementState>> startup(
        static_cast<std::shared_ptr<ThreadRetirementState>*>(opaque));
    auto state = std::move(*startup);
    startup.reset();
    for (;;) {
        ThreadRetirementNode* batch = nullptr;
        {
            SrwGuard guard(state->lock);
            if (state->closing && state->reserved == 0) return 0;
            batch = state->pending;
            state->pending = nullptr;
        }
        bool stillRunning = false;
        while (batch) {
            auto* node = batch;
            batch = node->next;
            node->next = nullptr;
            const DWORD result = WaitForSingleObject(node->thread, 0);
            if (result == WAIT_FAILED) {
                SrwGuard guard(state->lock);
                state->lastError = GetLastError();
            }
            if (result == WAIT_OBJECT_0) {
                CloseHandle(node->thread);
                // Destroy owner (Video, sourcePin, resourceLeases) outside the lock.
                delete node;
                SrwGuard guard(state->lock);
                --state->reserved;
                --state->pendingCount;
            } else {
                stillRunning = true;
                SrwGuard guard(state->lock);
                node->next = state->pending;
                state->pending = node;
            }
        }
        {
            SrwGuard guard(state->lock);
            if (state->closing && state->reserved == 0) return 0;
            stillRunning = stillRunning || state->pending != nullptr;
        }
        const DWORD wait = WaitForSingleObject(state->wake, stillRunning ? 10 : INFINITE);
        if (wait == WAIT_FAILED) {
            {
                SrwGuard guard(state->lock);
                state->lastError = GetLastError();
            }
            Sleep(10);
        }
    }
}

class PreparedThread final {
public:
    PreparedThread() noexcept = default;
    ~PreparedThread() noexcept { Retire({}); }
    PreparedThread(PreparedThread&& other) noexcept
        : state_(std::move(other.state_)), node_(std::exchange(other.node_, nullptr)) {}
    PreparedThread& operator=(PreparedThread&& other) noexcept {
        if (this == &other) return *this;
        Retire({});
        state_ = std::move(other.state_);
        node_ = std::exchange(other.node_, nullptr);
        return *this;
    }
    PreparedThread(const PreparedThread&) = delete;
    PreparedThread& operator=(const PreparedThread&) = delete;

    void AdoptStarted(HANDLE thread) noexcept {
        assert(node_ && !node_->thread && thread && thread != INVALID_HANDLE_VALUE);
        node_->thread = thread;
    }
    void Retire(std::shared_ptr<const void> owner) noexcept {
        if (!node_) return;
        auto state = std::move(state_);
        auto* node = std::exchange(node_, nullptr);
        if (!node->thread) {
            delete node;
            {
                SrwGuard guard(state->lock);
                --state->reserved;
            }
            SetEvent(state->wake);
            return;
        }
        node->owner = std::move(owner);
        {
            SrwGuard guard(state->lock);
            node->next = state->pending;
            state->pending = node;
            ++state->pendingCount;
        }
        SetEvent(state->wake);
    }
private:
    std::shared_ptr<ThreadRetirementState> state_;
    ThreadRetirementNode* node_ = nullptr;
    friend class VideoThreadRetirementQueue;
};

class VideoThreadRetirementQueue final {
public:
    explicit VideoThreadRetirementQueue(std::size_t capacity = 256) noexcept : capacity_(capacity) {}
    ~VideoThreadRetirementQueue() noexcept {
        std::shared_ptr<ThreadRetirementState> state;
        {
            SrwGuard guard(lock_);
            state.swap(state_);
        }
        if (state) {
            {
                SrwGuard guard(state->lock);
                state->closing = true;
            }
            SetEvent(state->wake);
        }
    }
    bool Prepare(PreparedThread& out) noexcept {
        if (out.node_ || !capacity_) return false;
        try {
            std::shared_ptr<ThreadRetirementState> state;
            {
                SrwGuard guard(lock_);
                if (!state_) {
                    auto candidate = std::make_shared<ThreadRetirementState>();
                    candidate->wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
                    if (!candidate->wake) return false;
                    auto startup = std::make_unique<std::shared_ptr<ThreadRetirementState>>(candidate);
                    candidate->reaper = CreateThread(nullptr, 0, ReapThreads, startup.get(), 0, nullptr);
                    if (!candidate->reaper) return false;
                    startup.release();
                    state_.swap(candidate);
                }
                state = state_;
            }
            auto node = std::make_unique<ThreadRetirementNode>();
            {
                SrwGuard guard(state->lock);
                if (state->closing || state->reserved >= capacity_) return false;
                ++state->reserved;
            }
            out.state_ = std::move(state);
            out.node_ = node.release();
            return true;
        } catch (...) { return false; }
    }
    VideoRetirementSnapshot Snapshot() const noexcept {
        std::shared_ptr<ThreadRetirementState> state;
        {
            SrwGuard guard(lock_);
            state = state_;
        }
        if (!state) return {};
        SrwGuard guard(state->lock);
        return {state->reserved, state->pendingCount, state->lastError};
    }
private:
    const std::size_t capacity_;
    mutable SRWLOCK lock_ = SRWLOCK_INIT;
    std::shared_ptr<ThreadRetirementState> state_;
};

VideoThreadRetirementQueue& ThreadRetirement() noexcept {
    static VideoThreadRetirementQueue queue(256);
    return queue;
}

// CreateProcess arguments use the Windows CRT quoting rules, never a shell.
std::wstring Quote(const std::wstring& value) {
    std::wstring result = L"\"";
    size_t slashes = 0;
    for (wchar_t c : value) {
        if (c == L'\\') { ++slashes; continue; }
        result.append(c == L'"' ? slashes * 2 + 1 : slashes, L'\\');
        result += c; slashes = 0;
    }
    result.append(slashes * 2, L'\\');
    return result + L'"';
}
std::wstring FindFFmpeg() {
    wchar_t executable[32768]{};
    GetModuleFileNameW(nullptr, executable, DWORD(std::size(executable)));
    const auto folder = std::filesystem::path(executable).parent_path();
    for (const auto& candidate : {folder / L"tools" / L"ffmpeg.exe", folder / L"ffmpeg.exe"})
        if (GetFileAttributesW(candidate.c_str()) != INVALID_FILE_ATTRIBUTES) return candidate.wstring();
    // Search the configured PATH explicitly; do not search a project's current directory.
    const DWORD count = GetEnvironmentVariableW(L"PATH", nullptr, 0);
    std::vector<wchar_t> path(count ? count : 1);
    if (count && GetEnvironmentVariableW(L"PATH", path.data(), count) &&
        SearchPathW(path.data(), L"ffmpeg.exe", nullptr, DWORD(std::size(executable)), executable, nullptr))
        return executable;
    throw Failure{HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),
        L"Windows 无法解码该视频。10-bit H.264 等格式需要 FFmpeg；请将 ffmpeg.exe 放入程序的 tools 目录或 PATH"};
}

struct LifetimeBox {
    std::shared_ptr<const cache_files::RawSourceLease> sourcePin;
    std::mutex mutex;
    std::vector<std::shared_ptr<const void>> resourceLeases;
    bool Attach(std::shared_ptr<const void> lease) noexcept {
        if (!lease) return true;
        try {
            std::lock_guard<std::mutex> lock(mutex);
            resourceLeases.push_back(std::move(lease));
            return true;
        } catch (...) { return false; }
    }
};

struct PipeDecoder {
    // Owned by this decoder, not a late-created process-global static. Shutdown
    // cannot destroy a queue while a different static Video worker still uses it.
    ProcessRetirementQueue processes;
    PreparedProcess process;
    Handle output;
    ~PipeDecoder() { Close(); }
    void Close() noexcept {
        output.Reset();
        process.Retire();
    }
    void Start(const std::wstring& executable, const std::wstring& source,
               double seconds, UINT width, UINT height, UINT rate, UINT scale,
               std::shared_ptr<const void> lifetimePin) {
        // Preparation reserves all retirement resources before a child can
        // exist. A timeout/error never drops its process handle or source pin.
        PreparedProcess candidate;
        const auto prepared = processes.Prepare(std::move(lifetimePin), candidate);
        HRESULT retirementReady = S_OK;
        if (prepared == ProcessRetirementQueue::Result::NoMemory) retirementReady = E_OUTOFMEMORY;
        else if (prepared == ProcessRetirementQueue::Result::Busy) retirementReady = HRESULT_FROM_WIN32(ERROR_BUSY);
        else if (prepared != ProcessRetirementQueue::Result::Ok) retirementReady = E_FAIL;
        Check(retirementReady, L"Prepare video process lifetime");
        Close();
        SECURITY_ATTRIBUTES security{sizeof(security), nullptr, TRUE};
        Handle write, null;
        Check(CreatePipe(&output.value, &write.value, &security, 0) ? S_OK : HRESULT_FROM_WIN32(GetLastError()), L"Video pipe");
        Check(SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0) ? S_OK : HRESULT_FROM_WIN32(GetLastError()), L"Video pipe ownership");
        null.Reset(CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              &security, OPEN_EXISTING, 0, nullptr));
        Check(null.value != INVALID_HANDLE_VALUE ? S_OK : HRESULT_FROM_WIN32(GetLastError()), L"Video process streams");
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<unsigned char> storage(size);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
        Check(InitializeProcThreadAttributeList(attributes, 1, 0, &size) ? S_OK : HRESULT_FROM_WIN32(GetLastError()), L"Video process attributes");
        struct Cleanup { LPPROC_THREAD_ATTRIBUTE_LIST p; ~Cleanup() { DeleteProcThreadAttributeList(p); } } cleanup{attributes};
        HANDLE inherited[]{write.value, null.value};
        Check(UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherited,
                                        sizeof(inherited), nullptr, nullptr) ? S_OK : HRESULT_FROM_WIN32(GetLastError()), L"Video process handles");
        wchar_t seek[64]{}; swprintf_s(seek, L"%.9f", std::max(0.0, seconds - 0.0000001));
        const std::wstring filter = L"fps=" + std::to_wstring(rate) + L"/" + std::to_wstring(scale) +
            L",scale=" + std::to_wstring(width) + L":" + std::to_wstring(height);
        std::wstring command = Quote(executable) +
            L" -hide_banner -loglevel error -nostdin -threads 2 -filter_threads 1 -ss " + seek +
            L" -i " + Quote(source) + L" -map 0:v:0 -an -sn -dn -vf " + Quote(filter) +
            L" -pix_fmt bgra -f rawvideo pipe:1";
        STARTUPINFOEXW startup{}; startup.StartupInfo.cb = sizeof(startup);
        startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        startup.StartupInfo.wShowWindow = SW_HIDE;
        startup.StartupInfo.hStdInput = startup.StartupInfo.hStdError = null.value;
        startup.StartupInfo.hStdOutput = write.value;
        startup.lpAttributeList = attributes;
        PROCESS_INFORMATION child{};
        Check(CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | EXTENDED_STARTUPINFO_PRESENT,
            nullptr, nullptr, &startup.StartupInfo, &child) ? S_OK : HRESULT_FROM_WIN32(GetLastError()), L"Start FFmpeg video decoder");
        candidate.AdoptStarted(child.hProcess); CloseHandle(child.hThread);
        process = std::move(candidate);
    }
    template<class AbortCheck>
    bool Read(unsigned char* data, size_t count, const std::atomic<bool>& stop, AbortCheck&& isAborted) {
        size_t done = 0;
        auto progress = std::chrono::steady_clock::now();
        while (done < count) {
            if (stop.load(std::memory_order_acquire)) throw Cancelled{};
            if (isAborted()) throw RequestAborted{};
            DWORD available = 0;
            if (!PeekNamedPipe(output.value, nullptr, 0, nullptr, &available, nullptr)) {
                if (!done && GetLastError() == ERROR_BROKEN_PIPE) return false;
                throw Failure{E_FAIL, L"Incomplete FFmpeg video frame"};
            }
            if (!available) {
                if (std::chrono::steady_clock::now() - progress > std::chrono::seconds(30))
                    throw Failure{HRESULT_FROM_WIN32(ERROR_TIMEOUT), L"FFmpeg video decode timeout"};
                Sleep(2); continue;
            }
            DWORD read = 0;
            Check(ReadFile(output.value, data + done, DWORD(std::min<size_t>(available, count - done)),
                           &read, nullptr) && read ? S_OK : E_FAIL, L"Read FFmpeg video frame");
            done += read; progress = std::chrono::steady_clock::now();
        }
        return true;
    }
};

std::atomic<unsigned long long> nextRevision{0};
std::atomic<unsigned long long> nextInstanceId{0};
struct Frame {
    std::vector<unsigned char> dib;
    LONGLONG time = 0, end = 0;
    unsigned long long revision = 0;
    bool eos = false;
    bool Contains(LONGLONG target) const { return target >= time && (target < end || eos); }
};
struct Decoder {
    std::shared_ptr<LifetimeBox> lifetimeBox;
    Runtime runtime;
    ComPtr<IMFSourceReader> reader;
    UINT width = 0, height = 0, sourceWidth = 0, sourceHeight = 0;
    UINT rate = 30, scale = 1;
    LONG stride = 0;
    double duration = 0;
    LONGLONG origin = 0, frameDuration = 333333, pipeIndex = -1;
    bool originKnown = false;
    std::wstring path, ffmpeg;
    PipeDecoder pipe;
    std::shared_ptr<const Frame> frame;
    const std::atomic<bool>& stop;
    const std::atomic<unsigned long long>& latestRequest;
    const std::atomic<unsigned long long>& cancelledRequest;

    Decoder(const std::atomic<bool>& stopping,
        const std::atomic<unsigned long long>& latest,
        const std::atomic<unsigned long long>& cancelled,
        std::shared_ptr<LifetimeBox> box)
        : lifetimeBox(std::move(box)), stop(stopping), latestRequest(latest), cancelledRequest(cancelled) {}

    bool IsRequestAborted(unsigned long long serial) const noexcept {
        if (!serial) return false;
        return latestRequest.load(std::memory_order_acquire) != serial ||
               cancelledRequest.load(std::memory_order_acquire) >= serial;
    }
    void CheckNotStopped() const {
        if (stop.load(std::memory_order_acquire)) throw Cancelled{};
    }
    void ReadFormat() {
        ComPtr<IMFMediaType> type;
        Check(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &type), L"RGB32 media type");
        GUID subtype{}; Check(type->GetGUID(MF_MT_SUBTYPE, &subtype), L"Video pixel format");
        if (subtype != MFVideoFormat_RGB32) throw Failure{MF_E_INVALIDMEDIATYPE, L"Video must decode to RGB32"};
        Check(MFGetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, &sourceWidth, &sourceHeight), L"Video dimensions");
        if (!sourceWidth || !sourceHeight || sourceWidth > 16384 || sourceHeight > 16384)
            throw Failure{E_INVALIDARG, L"Invalid video dimensions"};
        UINT32 value = 0;
        if (SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE, &value))) stride = static_cast<LONG>(value);
        else Check(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, sourceWidth, &stride), L"Video stride");
    }
    std::shared_ptr<Frame> Allocate() const {
        auto result = std::make_shared<Frame>();
        result->dib.resize(sizeof(BITMAPINFOHEADER) + size_t(width) * height * 4);
        auto* header = reinterpret_cast<BITMAPINFOHEADER*>(result->dib.data());
        *header = {}; header->biSize = sizeof(*header); header->biWidth = width; header->biHeight = height;
        header->biPlanes = 1; header->biBitCount = 32; header->biCompression = BI_RGB;
        return result;
    }
    void Copy(IMFSample* sample, Frame& destination) {
        ComPtr<IMFMediaBuffer> buffer;
        Check(sample->ConvertToContiguousBuffer(&buffer), L"Video frame buffer");
        ComPtr<IMF2DBuffer> twoD;
        BYTE* data = nullptr; LONG pitch = stride; DWORD bytes = 0;
        const bool use2D = SUCCEEDED(buffer.As(&twoD));
        if (use2D) Check(twoD->Lock2D(&data, &pitch), L"Lock video frame");
        else Check(buffer->Lock(&data, nullptr, &bytes), L"Lock video frame");
        struct Unlock {
            IMFMediaBuffer* buffer; IMF2DBuffer* twoD;
            ~Unlock() { if (twoD) twoD->Unlock2D(); else buffer->Unlock(); }
        } unlock{buffer.Get(), use2D ? twoD.Get() : nullptr};
        if (std::abs(LONGLONG(pitch)) < LONGLONG(sourceWidth) * 4 ||
            (!use2D && bytes < std::uint64_t(std::abs(LONGLONG(pitch))) * sourceHeight))
            throw Failure{E_INVALIDARG, L"Truncated video frame or invalid stride"};
        if (!use2D && pitch < 0) data += size_t(-LONGLONG(pitch)) * (sourceHeight - 1);
        auto* pixels = destination.dib.data() + sizeof(BITMAPINFOHEADER);
        for (UINT y = 0; y < height; ++y) {
            auto* row = pixels + size_t(height - 1 - y) * width * 4;
            const auto* source = data + ptrdiff_t(std::uint64_t(y) * sourceHeight / height) * pitch;
            if (width == sourceWidth) std::memcpy(row, source, size_t(width) * 4);
            else for (UINT x = 0; x < width; ++x)
                std::memcpy(row + size_t(x) * 4, source + size_t(std::uint64_t(x) * sourceWidth / width) * 4, 4);
        }
    }
    void Open(const std::wstring& source, int maxDimension) {
        CheckNotStopped();
        path = source;
        ComPtr<IMFAttributes> attributes;
        Check(MFCreateAttributes(&attributes, 2), L"Video reader attributes");
        attributes->SetUINT32(media_compat::advancedVideoProcessing, TRUE);
        HRESULT opened = MFCreateSourceReaderFromURL(path.c_str(), attributes.Get(), &reader);
        CheckNotStopped();
        bool basicReader = false;
        if (FAILED(opened)) {
            basicReader = true;
            reader.Reset();
            attributes->DeleteItem(media_compat::advancedVideoProcessing);
            attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
            opened = MFCreateSourceReaderFromURL(path.c_str(), attributes.Get(), &reader);
            CheckNotStopped();
        }
        Check(opened, L"Open video");
        Check(reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE), L"Select video");
        Check(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE), L"Select video");
        ComPtr<IMFMediaType> native;
        Check(reader->GetNativeMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &native), L"Native video format");
        Check(MFGetAttributeSize(native.Get(), MF_MT_FRAME_SIZE, &width, &height), L"Native video dimensions");
        if (!width || !height || width > 16384 || height > 16384) throw Failure{E_INVALIDARG, L"Invalid video dimensions"};
        UINT numerator = 0, denominator = 0;
        if (SUCCEEDED(MFGetAttributeRatio(native.Get(), MF_MT_FRAME_RATE, &numerator, &denominator)) && numerator && denominator) {
            rate = numerator; scale = denominator;
            frameDuration = std::max<LONGLONG>(1, 10000000LL * scale / rate);
        }
        PROPVARIANT length{};
        if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &length)) && length.vt == VT_UI8)
            duration = length.uhVal.QuadPart / 10000000.0;
        PropVariantClear(&length);
        if (!std::isfinite(duration) || duration <= 0 || duration > 1e9) throw Failure{E_INVALIDARG, L"Video has no finite duration"};
        if (maxDimension > 0 && std::max(width, height) > UINT(maxDimension)) {
            const double ratio = double(maxDimension) / std::max(width, height);
            width = std::max(2u, UINT(width * ratio) & ~1u); height = std::max(2u, UINT(height * ratio) & ~1u);
        }
        const auto configure = [&] {
            CheckNotStopped();
            ComPtr<IMFMediaType> type;
            Check(MFCreateMediaType(&type), L"Video media type");
            type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
            MFSetAttributeSize(type.Get(), MF_MT_FRAME_SIZE, width, height);
            HRESULT format = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, type.Get());
            if (FAILED(format)) {
                type->DeleteItem(MF_MT_FRAME_SIZE);
                format = reader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, nullptr, type.Get());
            }
            Check(format, L"Decode RGB32 video");
            ReadFormat(); Decode(0, 0);
        };
        try {
            try { configure(); }
            catch (const Failure&) {
                CheckNotStopped();
                // An older reader may accept the unknown advanced attribute
                // but fail RGB32 negotiation. Retry its basic CPU processor
                // before requiring an external codec fallback.
                if (basicReader) throw;
                reader.Reset(); frame.reset(); origin = 0; originKnown = false;
                attributes->DeleteItem(media_compat::advancedVideoProcessing);
                attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE);
                Check(MFCreateSourceReaderFromURL(path.c_str(), attributes.Get(), &reader), L"Open basic video reader");
                CheckNotStopped();
                Check(reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE), L"Select video");
                Check(reader->SetStreamSelection(MF_SOURCE_READER_FIRST_VIDEO_STREAM, TRUE), L"Select video");
                configure();
            }
        } catch (const Failure&) {
            CheckNotStopped();
            // In particular Windows' H.264 MFT does not decode High 10. Keep
            // the native metadata and use a bounded, disk-free pipe fallback.
            ffmpeg = FindFFmpeg(); reader.Reset(); frame.reset(); Decode(0, 0);
        }
    }
    std::shared_ptr<const Frame> Decode(LONGLONG target, unsigned long long serial) {
        CheckNotStopped();
        if (IsRequestAborted(serial)) throw RequestAborted{};
        if (frame && frame->Contains(target)) return frame;
        if (!ffmpeg.empty()) return DecodePipe(target, serial);
        if (frame && (target < frame->time || target > frame->end + 10000000)) {
            PROPVARIANT position{}; position.vt = VT_I8;
            position.hVal.QuadPart = std::min(target + origin, LONGLONG(duration * 10000000) - 1);
            Check(reader->SetCurrentPosition(GUID_NULL, position), L"Seek video");
        }
        ComPtr<IMFSample> selected;
        LONGLONG time = 0, end = 0; bool eos = false;
        unsigned emptyReads = 0;
        for (;;) {
            CheckNotStopped();
            if (IsRequestAborted(serial)) throw RequestAborted{};
            ComPtr<IMFSample> sample; DWORD flags = 0; LONGLONG timestamp = 0;
            Check(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &timestamp, &sample), L"Read video frame");
            CheckNotStopped();
            if (IsRequestAborted(serial)) throw RequestAborted{};
            // H.264 commonly reports a new stride/aperture on its first sample.
            // Re-read and validate the RGB layout instead of rejecting the clip.
            if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) ReadFormat();
            if (sample) {
                if (!originKnown) { origin = timestamp; originKnown = true; }
                selected = sample; time = timestamp - origin;
                LONGLONG sampleDuration = frameDuration;
                sample->GetSampleDuration(&sampleDuration);
                end = time + std::max<LONGLONG>(sampleDuration, 1);
                emptyReads = 0;
            } else if (++emptyReads > 1024) throw Failure{E_FAIL, L"Video decoder returned no frames"};
            eos = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
            if ((sample && end > target) || eos) break;
        }
        if (!selected) {
            if (eos && frame) {
                auto last = std::make_shared<Frame>(*frame); last->eos = true; frame = last; return frame;
            }
            throw Failure{E_FAIL, L"Video has no frames"};
        }
        auto next = Allocate(); Copy(selected.Get(), *next);
        next->time = time; next->end = end; next->eos = eos; next->revision = ++nextRevision;
        frame = next; return frame;
    }
    std::shared_ptr<const Frame> DecodePipe(LONGLONG target, unsigned long long serial) {
        CheckNotStopped();
        if (IsRequestAborted(serial)) throw RequestAborted{};
        const LONGLONG wanted = LONGLONG(std::floor(target / 10000000.0 * rate / scale + 1e-7));
        if (frame && wanted == pipeIndex) return frame;
        if (!pipe.process.Handle() || wanted < pipeIndex || wanted > pipeIndex + 30) {
            pipe.Start(ffmpeg, path, double(wanted) * scale / rate, width, height, rate, scale, lifetimeBox);
            pipeIndex = wanted - 1;
        }
        auto next = Allocate();
        std::vector<unsigned char> pixels(size_t(width) * height * 4);
        bool readFrame = false;
        const auto aborted = [&]() noexcept { return IsRequestAborted(serial); };
        while (pipeIndex < wanted) {
            if (!pipe.Read(pixels.data(), pixels.size(), stop, aborted)) {
                if (readFrame) { next->eos = true; break; }
                if (frame) { auto last = std::make_shared<Frame>(*frame); last->eos = true; frame = last; return frame; }
                throw Failure{E_FAIL, L"FFmpeg could not decode the first video frame"};
            }
            ++pipeIndex; readFrame = true;
        }
        for (UINT y = 0; y < height; ++y)
            std::memcpy(next->dib.data() + sizeof(BITMAPINFOHEADER) + size_t(height - 1 - y) * width * 4,
                        pixels.data() + size_t(y) * width * 4, size_t(width) * 4);
        next->time = LONGLONG(double(pipeIndex) * scale / rate * 10000000);
        next->end = LONGLONG(std::ceil(double(pipeIndex + 1) * scale / rate * 10000000));
        next->revision = ++nextRevision; frame = next; return frame;
    }
};

struct Video {
    unsigned long long instanceId = ++nextInstanceId;
    // Outlives the worker and its MF objects; a retired FFmpeg child also owns
    // an independent copy until actual process exit is confirmed.
    std::shared_ptr<LifetimeBox> lifetimeBox = std::make_shared<LifetimeBox>();
    PreparedThread retirement;
    std::mutex mutex;
    std::condition_variable ready;
    std::atomic<bool> stop{false};
    std::atomic<unsigned long long> latestRequest{1};
    std::atomic<unsigned long long> cancelledRequest{0};
    std::shared_ptr<const Frame> latest, displayed;
    std::wstring error;
    VideoTimingMap timingMap{};
    double duration = 0;
    UINT width = 0, height = 0;
    LONGLONG requested = 0;
    unsigned long long request = 1, completed = 0;
    bool opened = false, failed = false;

    struct ThreadStart {
        std::shared_ptr<Video> video;
        std::wstring path;
        int maxDimension = 0;
    };
    static DWORD WINAPI ThreadProc(void* opaque) noexcept {
        std::unique_ptr<ThreadStart> start(static_cast<ThreadStart*>(opaque));
        auto video = std::move(start->video);
        auto path = std::move(start->path);
        const int maxDimension = start->maxDimension;
        start.reset();
        video->Run(std::move(path), maxDimension);
        video.reset();
        return 0;
    }

    void Run(std::wstring path, int maxDimension) noexcept {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        try {
            Decoder decoder(stop, latestRequest, cancelledRequest, lifetimeBox);
            decoder.Open(path, maxDimension);
            {
                std::lock_guard<std::mutex> lock(mutex);
                width = decoder.width; height = decoder.height; duration = decoder.duration;
                latest = decoder.frame; opened = true; completed = 1;
            }
            ready.notify_all();
            for (;;) {
                LONGLONG target; unsigned long long serial;
                {
                    std::unique_lock<std::mutex> lock(mutex);
                    ready.wait(lock, [&] { return stop.load(std::memory_order_acquire) || request != completed; });
                    if (stop.load(std::memory_order_acquire)) return;
                    target = requested; serial = request;
                }
                // No lock is held during seeking, decoding, conversion or IO.
                // There is one pending target; dragging never builds a queue.
                try {
                    auto next = decoder.Decode(target, serial);
                    std::shared_ptr<const Frame> previous;
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        previous = std::move(latest);
                        latest = std::move(next);
                        if (completed < serial) completed = serial;
                    }
                    ready.notify_all();
                } catch (const RequestAborted&) {
                    {
                        std::lock_guard<std::mutex> lock(mutex);
                        if (completed < serial) completed = serial;
                    }
                    ready.notify_all();
                }
            }
        } catch (const Cancelled&) {
            { std::lock_guard<std::mutex> lock(mutex); }
            ready.notify_all();
            return;
        } catch (const Failure& failure) {
            std::lock_guard<std::mutex> lock(mutex);
            error = Describe(failure);
            failed = true;
        } catch (const std::exception&) {
            std::lock_guard<std::mutex> lock(mutex);
            error = L"视频解码资源不足。";
            failed = true;
        }
        ready.notify_all();
    }
};

void RetireVideo(std::shared_ptr<Video> video) noexcept {
    if (!video) return;
    video->stop.store(true, std::memory_order_release);
    {
        std::lock_guard<std::mutex> lock(video->mutex);
    }
    video->ready.notify_all();
    PreparedThread token = std::move(video->retirement);
    token.Retire(std::move(video));
}

// The map and displayed snapshots belong to the UI thread. Only the worker's
// mailbox crosses threads; COM objects are created and destroyed on that worker.
std::unordered_map<MMDApp*, std::shared_ptr<Video>> videos;

bool PrepareVideoImpl(const wchar_t* path,
    std::shared_ptr<const cache_files::RawSourceLease> sourcePin,
    PreparedVideo& out, std::wstring& error, int maxDimension,
    VideoCancelToken cancel, bool* cancelled,
    std::shared_ptr<const void> resourceLease);
}

struct PreparedVideo::Impl {
    std::shared_ptr<Video> video;
    ~Impl() noexcept { RetireVideo(std::move(video)); }
};

struct PreparedVideoAccess {
    static std::shared_ptr<PreparedVideo::Impl>& Get(PreparedVideo& prepared) noexcept {
        return prepared.impl_;
    }
    static const std::shared_ptr<PreparedVideo::Impl>& Get(const PreparedVideo& prepared) noexcept {
        return prepared.impl_;
    }
};

VideoCancelToken::VideoCancelToken() : state_(std::make_shared<State>()) {}
VideoCancelToken::VideoCancelToken(std::shared_ptr<State> state) noexcept : state_(std::move(state)) {}
VideoCancelToken VideoCancelToken::None() noexcept { return VideoCancelToken(nullptr); }
void VideoCancelToken::Cancel() noexcept {
    if (!state_) return;
    state_->cancelled.store(true, std::memory_order_release);
    std::lock_guard<std::mutex> lock(state_->mutex);
    for (auto* w = state_->head; w; w = w->next) {
        if (w->targetStop) w->targetStop->store(true, std::memory_order_release);
        if (w->targetCancelSerial) AtomicMax(*w->targetCancelSerial, w->serial);
        if (w->targetMutex && w->targetCv) {
            { std::lock_guard<std::mutex> targetLock(*w->targetMutex); }
            w->targetCv->notify_all();
        }
    }
}
bool VideoCancelToken::IsCancelled() const noexcept {
    return state_ && state_->cancelled.load(std::memory_order_acquire);
}
bool VideoCancelToken::IsValid() const noexcept { return state_ != nullptr; }

PreparedVideo::PreparedVideo() noexcept = default;
PreparedVideo::~PreparedVideo() noexcept = default;
PreparedVideo::PreparedVideo(PreparedVideo&&) noexcept = default;
PreparedVideo& PreparedVideo::operator=(PreparedVideo&&) noexcept = default;
bool PreparedVideo::IsReady() const noexcept {
    return impl_ && impl_->video && impl_->video->opened && !impl_->video->failed &&
           !impl_->video->stop.load(std::memory_order_acquire);
}
int PreparedVideo::Width() const noexcept { return IsReady() ? int(impl_->video->width) : 0; }
int PreparedVideo::Height() const noexcept { return IsReady() ? int(impl_->video->height) : 0; }
double PreparedVideo::Duration() const noexcept { return IsReady() ? impl_->video->duration : 0.0; }
unsigned long long PreparedVideo::InitialRevision() const noexcept {
    return IsReady() && impl_->video->displayed ? impl_->video->displayed->revision : 0;
}
unsigned long long PreparedVideo::InstanceId() const noexcept {
    return IsReady() ? impl_->video->instanceId : 0;
}
bool PreparedVideo::AttachResourceLease(std::shared_ptr<const void> lease) noexcept {
    if (!IsReady()) return false;
    return impl_->video->lifetimeBox->Attach(std::move(lease));
}
void PreparedVideo::Reset() noexcept { impl_.reset(); }

namespace {
bool PrepareVideoImpl(const wchar_t* path,
    std::shared_ptr<const cache_files::RawSourceLease> sourcePin,
    PreparedVideo& out, std::wstring& error, int maxDimension,
    VideoCancelToken cancel, bool* cancelled,
    std::shared_ptr<const void> resourceLease) {
    error.clear();
    if (cancelled) *cancelled = false;
    try {
        if (!path || !*path) { error = L"视频来源无效。"; return false; }
        if (cancel.IsCancelled()) {
            if (cancelled) *cancelled = true;
            error = L"视频打开已取消。";
            return false;
        }
        auto video = std::make_shared<Video>();
        auto candidateImpl = std::make_shared<PreparedVideo::Impl>();
        video->lifetimeBox->sourcePin = std::move(sourcePin);
        if (!video->lifetimeBox->Attach(std::move(resourceLease))) {
            error = L"无法保留视频资源租约。";
            return false;
        }
        if (!ThreadRetirement().Prepare(video->retirement)) {
            error = L"无法预留视频线程退休槽位。";
            return false;
        }
        auto start = std::make_unique<Video::ThreadStart>();
        start->video = video;
        start->path = path;
        start->maxDimension = maxDimension;
        HANDLE thread = CreateThread(nullptr, 0, &Video::ThreadProc, start.get(), 0, nullptr);
        if (!thread) {
            error = L"无法启动视频解码线程。";
            return false;
        }
        video->retirement.AdoptStarted(thread);
        start.release();

        bool wasCancelled = false;
        bool wasFailed = false;
        std::wstring localError;
        {
            CancelWaitScope cancelScope(cancel, &video->mutex, &video->ready, &video->stop, nullptr, 0);
            std::unique_lock<std::mutex> lock(video->mutex);
            video->ready.wait(lock, [&] {
                return video->opened || video->failed ||
                       video->stop.load(std::memory_order_acquire) || cancel.IsCancelled();
            });
            if (cancel.IsCancelled() || (!video->opened && !video->failed && video->stop.load(std::memory_order_acquire))) {
                wasCancelled = true;
            } else if (video->failed) {
                wasFailed = true;
                localError = video->error;
            } else {
                video->displayed = video->latest;
            }
        }
        if (wasCancelled) {
            RetireVideo(std::move(video));
            if (cancelled) *cancelled = true;
            error = L"视频打开已取消。";
            return false;
        }
        if (wasFailed) {
            RetireVideo(std::move(video));
            error = std::move(localError);
            return false;
        }
        candidateImpl->video = std::move(video);
        PreparedVideoAccess::Get(out) = std::move(candidateImpl);
        return true;
    } catch (const std::exception&) {
        error = L"无法启动视频解码线程。";
        return false;
    }
}
}

bool PrepareVideo(const wchar_t* path, PreparedVideo& out, std::wstring& error,
    int maxDimension, VideoCancelToken cancel, bool* cancelled, std::shared_ptr<const void> resourceLease) {
    return PrepareVideoImpl(path, {}, out, error, maxDimension, std::move(cancel), cancelled, std::move(resourceLease));
}

bool PrepareVideoFromSource(cache_files::RawSourceLease source, PreparedVideo& out, std::wstring& error,
    int maxDimension, VideoCancelToken cancel, bool* cancelled, std::shared_ptr<const void> resourceLease) {
    error.clear();
    if (cancelled) *cancelled = false;
    try {
        if (!source.IsValid()) { error = L"视频来源租约无效。"; return false; }
        auto pin = std::make_shared<const cache_files::RawSourceLease>(std::move(source));
        return PrepareVideoImpl(pin->Path().c_str(), pin, out, error, maxDimension,
            std::move(cancel), cancelled, std::move(resourceLease));
    } catch (const std::exception&) {
        error = L"无法保留视频来源。";
        return false;
    }
}

bool ActivatePreparedVideo(MMDApp* app, PreparedVideo& prepared,
    int& width, int& height, double& duration, std::wstring& error) noexcept {
    error.clear();
    if (!app || !prepared.IsReady()) {
        try { error = L"视频候选未准备就绪。"; } catch (...) {}
        return false;
    }
    try {
        // The map insertion can allocate. Do it before changing public outputs
        // or retiring an existing decoder, then publish only with noexcept moves.
        auto insertion = videos.try_emplace(app);
        auto& preparedImpl = PreparedVideoAccess::Get(prepared);
        auto candidate = std::move(preparedImpl->video);
        preparedImpl.reset();
        auto previous = std::move(insertion.first->second);
        insertion.first->second = std::move(candidate);
        const auto& published = *insertion.first->second;
        width = published.width;
        height = published.height;
        duration = published.duration;
        RetireVideo(std::move(previous));
        return true;
    } catch (const std::exception&) {
        try { error = L"无法激活视频实例。"; } catch (...) {}
        return false;
    }
}

bool AttachVideoResourceLease(MMDApp* app, std::shared_ptr<const void> lease) noexcept {
    const auto found = videos.find(app);
    if (found == videos.end() || !found->second) return false;
    return found->second->lifetimeBox->Attach(std::move(lease));
}

unsigned long long CurrentVideoInstanceId(MMDApp* app) noexcept {
    const auto found = videos.find(app);
    return found != videos.end() && found->second ? found->second->instanceId : 0;
}

VideoRetirementSnapshot VideoRetirementStatus() noexcept {
    return ThreadRetirement().Snapshot();
}

bool HasVideo(MMDApp* app) { return videos.find(app) != videos.end(); }

void ReleaseVideo(MMDApp* app) {
    const auto found = videos.find(app);
    if (found == videos.end()) return;
    auto retired = std::move(found->second);
    videos.erase(found);
    RetireVideo(std::move(retired));
}

VideoFrameLease DisplayedVideoFrame(MMDApp* app) noexcept {
    const auto found = videos.find(app);
    if (found == videos.end() || !found->second->displayed) return {};
    const auto& frame = found->second->displayed;
    return VideoFrameLeaseFactory::Make(frame, reinterpret_cast<const BITMAPINFOHEADER*>(frame->dib.data()),
        frame->dib.size(), frame->revision, found->second->instanceId);
}

unsigned long long VideoFrameRevision(MMDApp* app) {
    const auto found = videos.find(app);
    return found != videos.end() && found->second->displayed ? found->second->displayed->revision : 0;
}

bool OpenVideo(MMDApp* app, const wchar_t* path, int& width, int& height, double& duration, std::wstring& error, int maxDimension) {
    error.clear();
    if (!app || !path || !*path) { error = L"视频来源无效。"; return false; }
    PreparedVideo prepared;
    if (!PrepareVideo(path, prepared, error, maxDimension)) return false;
    return ActivatePreparedVideo(app, prepared, width, height, duration, error);
}

bool OpenVideoFromSource(MMDApp* app, cache_files::RawSourceLease source,
    int& width, int& height, double& duration, std::wstring& error, int maxDimension) {
    error.clear();
    if (!app) { error = L"视频来源无效。"; return false; }
    PreparedVideo prepared;
    if (!PrepareVideoFromSource(std::move(source), prepared, error, maxDimension)) return false;
    return ActivatePreparedVideo(app, prepared, width, height, duration, error);
}

VideoFrameLease AcquireVideoFrame(MMDApp* app, double seconds, std::wstring& error,
    bool waitForFrame, VideoCancelToken cancel, bool* cancelled) {
    error.clear();
    if (cancelled) *cancelled = false;
    const auto found = videos.find(app);
    if (found == videos.end() || !found->second) return {};
    auto video = found->second;
    if (waitForFrame && cancel.IsCancelled()) {
        if (cancelled) *cancelled = true;
        error = L"视频读取已取消。";
        return {};
    }
    if (!std::isfinite(seconds)) seconds = 0;
    VideoTimingMap timing{};
    {
        std::unique_lock<std::mutex> lock(video->mutex);
        timing = video->timingMap;
    }
    const double mappedSeconds = MapVideoSampleSeconds(seconds, video->duration, timing);
    const auto target = LONGLONG(mappedSeconds * 10000000.0);
    unsigned long long serial = 0;
    bool needWait = false;
    std::shared_ptr<const Frame> next;
    {
        std::unique_lock<std::mutex> lock(video->mutex);
        if (target != video->requested ||
            video->cancelledRequest.load(std::memory_order_acquire) >= video->request) {
            video->requested = target;
            ++video->request;
            video->latestRequest.store(video->request, std::memory_order_release);
            video->ready.notify_all();
        }
        serial = video->request;
        if (waitForFrame && !video->failed && !video->stop.load(std::memory_order_acquire) && video->completed < serial) {
            needWait = true;
        } else {
            if (video->failed) { error = video->error; return {}; }
            if (video->stop.load(std::memory_order_acquire)) {
                if (cancelled) *cancelled = true;
                error = L"视频读取已取消。";
                return {};
            }
            next = video->latest;
        }
    }
    if (needWait) {
        CancelWaitScope cancelScope(cancel, &video->mutex, &video->ready, nullptr, &video->cancelledRequest, serial);
        std::unique_lock<std::mutex> lock(video->mutex);
        video->ready.wait(lock, [&] {
            return video->failed || video->stop.load(std::memory_order_acquire) ||
                   video->completed >= serial || cancel.IsCancelled();
        });
        if (cancel.IsCancelled() || video->stop.load(std::memory_order_acquire)) {
            AtomicMax(video->cancelledRequest, serial);
            if (cancelled) *cancelled = true;
            error = L"视频读取已取消。";
            return {};
        }
        if (video->failed) { error = video->error; return {}; }
        next = video->latest;
    }
    if (!next || next->dib.size() < sizeof(BITMAPINFOHEADER)) return {};
    // Destroy old bitmaps outside the mailbox lock while keeping the returned
    // VideoFrameLease independently alive across subsequent reads and releases.
    video->displayed = next;
    const auto* header = reinterpret_cast<const BITMAPINFOHEADER*>(next->dib.data());
    const std::size_t byteSize = next->dib.size();
    const unsigned long long revision = next->revision;
    return VideoFrameLeaseFactory::Make(std::move(next), header, byteSize, revision, video->instanceId);
}

BITMAPINFOHEADER* VideoFrame(MMDApp* app, double seconds, std::wstring& error, bool waitForFrame) {
    auto lease = AcquireVideoFrame(app, seconds, error, waitForFrame);
    return const_cast<BITMAPINFOHEADER*>(lease.Header());
}

void SetVideoTimingMap(MMDApp* app, const VideoTimingMap& timing) noexcept {
    try {
        const auto found = videos.find(app);
        if (found == videos.end() || !found->second) return;
        std::lock_guard<std::mutex> lock(found->second->mutex);
        found->second->timingMap = timing;
    } catch (...) {}
}

VideoTimingMap GetVideoTimingMap(MMDApp* app) noexcept {
    try {
        const auto found = videos.find(app);
        if (found == videos.end() || !found->second) return {};
        std::lock_guard<std::mutex> lock(found->second->mutex);
        return found->second->timingMap;
    } catch (...) {
        return {};
    }
}
}
