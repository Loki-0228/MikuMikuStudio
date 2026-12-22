#pragma once
#include <Windows.h>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>

namespace mikumikustudio {
class MMDApp;
struct WaveAudioContext;
namespace cache_files { class RawSourceLease; }
namespace media {
bool IsAudioPath(const wchar_t* path);
bool IsVideoPath(const wchar_t* path);
bool IsModernVideoPath(const wchar_t* path);
// The source path survives project save/reload; only playback uses the temporary PCM file.
bool PrepareAudio(WaveAudioContext*, const wchar_t* source, std::wstring& playable, std::wstring& error,
    std::uint64_t maximumBytes = 0x7fffffffull - 44, bool* byteLimitExceeded = nullptr);
const wchar_t* AudioSource(WaveAudioContext*);
void ReleaseAudio(WaveAudioContext*);
// UI-thread ownership transfer accompanying a prepared context resource swap.
// Both keys remain valid; no decoder, file access or allocation is performed.
void SwapAudioCaches(WaveAudioContext*, WaveAudioContext*) noexcept;

// Thread-safe explicit cancellation token for video open/prepare and blocking frame reads.
class VideoCancelToken final {
public:
    struct State;
    VideoCancelToken();
    static VideoCancelToken None() noexcept;
    void Cancel() noexcept;
    bool IsCancelled() const noexcept;
    bool IsValid() const noexcept;
private:
    explicit VideoCancelToken(std::shared_ptr<State> state) noexcept;
    std::shared_ptr<State> state_;
    friend struct VideoCancelTokenAccess;
};

// Deterministic, reference-counted frame lease. Remains valid and immutable
// across subsequent UI reads, video replacements, releases and concurrent uploads.
class VideoFrameLease final {
public:
    VideoFrameLease() noexcept = default;
    ~VideoFrameLease() noexcept = default;
    VideoFrameLease(const VideoFrameLease&) noexcept = default;
    VideoFrameLease& operator=(const VideoFrameLease&) noexcept = default;
    VideoFrameLease(VideoFrameLease&&) noexcept = default;
    VideoFrameLease& operator=(VideoFrameLease&&) noexcept = default;

    explicit operator bool() const noexcept { return IsValid(); }
    bool IsValid() const noexcept { return owner_ != nullptr && header_ != nullptr; }
    const BITMAPINFOHEADER* Header() const noexcept { return header_; }
    const unsigned char* Pixels() const noexcept {
        return header_ ? reinterpret_cast<const unsigned char*>(header_) + sizeof(BITMAPINFOHEADER) : nullptr;
    }
    int Width() const noexcept { return header_ ? header_->biWidth : 0; }
    int Height() const noexcept { return header_ ? header_->biHeight : 0; }
    std::size_t ByteSize() const noexcept { return byteSize_; }
    unsigned long long Revision() const noexcept { return revision_; }
    unsigned long long InstanceId() const noexcept { return instanceId_; }
    void Reset() noexcept {
        owner_.reset();
        header_ = nullptr;
        byteSize_ = 0;
        revision_ = 0;
        instanceId_ = 0;
    }
private:
    std::shared_ptr<const void> owner_;
    const BITMAPINFOHEADER* header_ = nullptr;
    std::size_t byteSize_ = 0;
    unsigned long long revision_ = 0;
    unsigned long long instanceId_ = 0;
    friend struct VideoFrameLeaseFactory;
};

// Off-line prepared video candidate. Failure or cancellation leaves any active
// video untouched; activation swaps atomically and retires the previous worker
// asynchronously without blocking the UI thread.
class PreparedVideo final {
public:
    struct Impl;
    PreparedVideo() noexcept;
    ~PreparedVideo() noexcept;
    PreparedVideo(PreparedVideo&&) noexcept;
    PreparedVideo& operator=(PreparedVideo&&) noexcept;
    PreparedVideo(const PreparedVideo&) = delete;
    PreparedVideo& operator=(const PreparedVideo&) = delete;

    bool IsReady() const noexcept;
    int Width() const noexcept;
    int Height() const noexcept;
    double Duration() const noexcept;
    unsigned long long InitialRevision() const noexcept;
    unsigned long long InstanceId() const noexcept;
    bool AttachResourceLease(std::shared_ptr<const void> lease) noexcept;
    void Reset() noexcept;
private:
    std::shared_ptr<Impl> impl_;
    friend struct PreparedVideoAccess;
};

struct VideoRetirementSnapshot {
    std::size_t reserved = 0;
    std::size_t pending = 0;
    DWORD lastError = ERROR_SUCCESS;
};

bool PrepareVideo(const wchar_t* path, PreparedVideo& out, std::wstring& error,
    int maxDimension = 0, VideoCancelToken cancel = VideoCancelToken::None(),
    bool* cancelled = nullptr, std::shared_ptr<const void> resourceLease = {});
bool PrepareVideoFromSource(cache_files::RawSourceLease source, PreparedVideo& out, std::wstring& error,
    int maxDimension = 0, VideoCancelToken cancel = VideoCancelToken::None(),
    bool* cancelled = nullptr, std::shared_ptr<const void> resourceLease = {});
bool ActivatePreparedVideo(MMDApp* app, PreparedVideo& prepared,
    int& width, int& height, double& duration, std::wstring& error) noexcept;
bool AttachVideoResourceLease(MMDApp* app, std::shared_ptr<const void> lease) noexcept;
unsigned long long CurrentVideoInstanceId(MMDApp* app) noexcept;
VideoRetirementSnapshot VideoRetirementStatus() noexcept;

bool OpenVideo(MMDApp*, const wchar_t* path, int& width, int& height, double& duration, std::wstring& error, int maxDimension = 0);
// Internal consuming entry point for a previously captured immutable source.
// The lease is consumed on success or failure. A successful decoder (including
// every FFmpeg restart) retains it independently of the caller. Failure leaves
// the current Video and width/height/duration unchanged. Capture, quota and
// durable ownership must be handled by the caller before this operation.
bool OpenVideoFromSource(MMDApp*, cache_files::RawSourceLease source,
    int& width, int& height, double& duration, std::wstring& error, int maxDimension = 0);
bool HasVideo(MMDApp*);
// UI-thread API returning a deterministic frame lease that stays valid across
// subsequent reads, video replacements, releases and concurrent uploads.
VideoFrameLease AcquireVideoFrame(MMDApp*, double seconds, std::wstring& error,
    bool waitForFrame = true, VideoCancelToken cancel = VideoCancelToken::None(), bool* cancelled = nullptr);
// Read the UI's already selected frame without changing the decoder request.
VideoFrameLease DisplayedVideoFrame(MMDApp*) noexcept;
// Legacy compatibility UI-thread API returning the bottom-up RGB32 DIB pointer
// backed by the current displayed frame lease until the next UI read/close.
BITMAPINFOHEADER* VideoFrame(MMDApp*, double seconds, std::wstring& error, bool waitForFrame = true);
// Changes only when a different decoded frame is published, including reloads.
unsigned long long VideoFrameRevision(MMDApp*);
void ReleaseVideo(MMDApp*);

// Maps timeline seconds/frames into source video seconds across project FPS
// changes and explicit playback-speed multipliers (e.g. 24/30/60 fps switching
// or matching 1 video frame per timeline frame).
struct VideoTimingMap {
    double speedScale = 1.0;
    double startOffset = 0.0;
    bool loop = false;
};

inline double MapVideoSampleSeconds(double timelineSeconds, double duration,
                                    const VideoTimingMap& timing = {}) noexcept {
    if (!(duration > 0.0) || !std::isfinite(duration)) return 0.0;
    const double safeTime = std::isfinite(timelineSeconds) ? timelineSeconds : 0.0;
    const double safeScale = (std::isfinite(timing.speedScale) && timing.speedScale > 0.0)
        ? timing.speedScale : 1.0;
    const double safeOffset = std::isfinite(timing.startOffset) ? timing.startOffset : 0.0;
    const double maxTime = duration > 1e-7 ? duration - 1e-7 : 0.0;
    double source = safeTime * safeScale + safeOffset;
    if (timing.loop) {
        source = std::fmod(source, duration);
        if (source < 0.0) source += duration;
        return source <= maxTime ? source : maxTime;
    }
    if (source < 0.0) return 0.0;
    return source > maxTime ? maxTime : source;
}

inline double MapVideoSampleSecondsForFps(double timelineFrame, double projectFps,
                                          double sourceVideoFps, double duration,
                                          bool matchFrameCount = false,
                                          const VideoTimingMap& timing = {}) noexcept {
    const double safeProjectFps = (std::isfinite(projectFps) && projectFps > 0.0) ? projectFps : 30.0;
    const double safeSourceFps = (std::isfinite(sourceVideoFps) && sourceVideoFps > 0.0) ? sourceVideoFps : safeProjectFps;
    const double baseSeconds = matchFrameCount
        ? (timelineFrame / safeSourceFps)
        : (timelineFrame / safeProjectFps);
    return MapVideoSampleSeconds(baseSeconds, duration, timing);
}

void SetVideoTimingMap(MMDApp*, const VideoTimingMap& timing) noexcept;
VideoTimingMap GetVideoTimingMap(MMDApp*) noexcept;
}
}
