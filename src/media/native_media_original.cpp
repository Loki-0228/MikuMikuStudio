#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/native_media.hpp"
#include "mikumikustudio/cache_files.hpp"
#include "mikumikustudio/wave_audio_context.hpp"
#include "mikumikustudio/mf_h264_recorder.hpp"
#include "mikumikustudio/wic_mov_recorder.hpp"
#include <atomic>
#include <cwchar>

static_assert(MMD_ORIGINAL_PROFILE, "Original media provider must not enter the full build");

namespace mikumikustudio {
namespace {
constexpr const wchar_t* kUnavailable =
    L"This MMD 9.32 profile supports WAV audio and AVI video only.";
bool Extension(const wchar_t* path, const wchar_t* extension) {
    if (!path) return false;
    const wchar_t* dot = std::wcsrchr(path, L'.');
    return dot && _wcsicmp(dot, extension) == 0;
}
}

namespace media {
struct VideoCancelToken::State {
    std::atomic<bool> cancelled{false};
};
struct PreparedVideo::Impl {};

VideoCancelToken::VideoCancelToken() : state_(std::make_shared<State>()) {}
VideoCancelToken::VideoCancelToken(std::shared_ptr<State> state) noexcept : state_(std::move(state)) {}
VideoCancelToken VideoCancelToken::None() noexcept { return VideoCancelToken(nullptr); }
void VideoCancelToken::Cancel() noexcept {
    if (state_) state_->cancelled.store(true, std::memory_order_release);
}
bool VideoCancelToken::IsCancelled() const noexcept {
    return state_ && state_->cancelled.load(std::memory_order_acquire);
}
bool VideoCancelToken::IsValid() const noexcept { return state_ != nullptr; }

PreparedVideo::PreparedVideo() noexcept = default;
PreparedVideo::~PreparedVideo() noexcept = default;
PreparedVideo::PreparedVideo(PreparedVideo&&) noexcept = default;
PreparedVideo& PreparedVideo::operator=(PreparedVideo&&) noexcept = default;
bool PreparedVideo::IsReady() const noexcept { return false; }
int PreparedVideo::Width() const noexcept { return 0; }
int PreparedVideo::Height() const noexcept { return 0; }
double PreparedVideo::Duration() const noexcept { return 0; }
unsigned long long PreparedVideo::InitialRevision() const noexcept { return 0; }
unsigned long long PreparedVideo::InstanceId() const noexcept { return 0; }
bool PreparedVideo::AttachResourceLease(std::shared_ptr<const void>) noexcept { return false; }
void PreparedVideo::Reset() noexcept { impl_.reset(); }

bool PrepareVideo(const wchar_t*, PreparedVideo&, std::wstring& error, int, VideoCancelToken, bool* cancelled, std::shared_ptr<const void>) {
    if (cancelled) *cancelled = false;
    error = kUnavailable;
    return false;
}
bool PrepareVideoFromSource(cache_files::RawSourceLease, PreparedVideo&, std::wstring& error, int, VideoCancelToken, bool* cancelled, std::shared_ptr<const void>) {
    if (cancelled) *cancelled = false;
    error = kUnavailable;
    return false;
}
bool ActivatePreparedVideo(MMDApp*, PreparedVideo&, int&, int&, double&, std::wstring& error) noexcept {
    try { error = kUnavailable; } catch (...) {}
    return false;
}
bool AttachVideoResourceLease(MMDApp*, std::shared_ptr<const void>) noexcept { return false; }
unsigned long long CurrentVideoInstanceId(MMDApp*) noexcept { return 0; }
VideoRetirementSnapshot VideoRetirementStatus() noexcept { return {}; }

bool IsAudioPath(const wchar_t* path) { return Extension(path, L".wav"); }
bool IsVideoPath(const wchar_t* path) { return Extension(path, L".avi"); }
bool IsModernVideoPath(const wchar_t*) { return false; }
bool PrepareAudio(WaveAudioContext*, const wchar_t* source, std::wstring& playable, std::wstring& error, std::uint64_t, bool* byteLimitExceeded) {
    playable.clear();
    error.clear();
    if(byteLimitExceeded)*byteLimitExceeded=false;
    if (!IsAudioPath(source)) { error = kUnavailable; return false; }
    // The existing RIFF/WAV loader still validates and opens the actual file.
    playable = source;
    return true;
}
const wchar_t* AudioSource(WaveAudioContext* audio) { return audio ? audio->path : L""; }
void ReleaseAudio(WaveAudioContext*) {}
void SwapAudioCaches(WaveAudioContext*, WaveAudioContext*) noexcept {}
bool OpenVideo(MMDApp*, const wchar_t*, int& width, int& height, double& duration, std::wstring& error, int) {
    width = height = 0;
    duration = 0;
    error = kUnavailable;
    return false;
}
bool HasVideo(MMDApp*) { return false; }
bool OpenVideoFromSource(MMDApp*, cache_files::RawSourceLease, int&, int&, double&, std::wstring& error, int) {
    error = kUnavailable;
    return false;
}
VideoFrameLease AcquireVideoFrame(MMDApp*, double, std::wstring& error, bool, VideoCancelToken, bool* cancelled) {
    if (cancelled) *cancelled = false;
    error = kUnavailable;
    return {};
}
BITMAPINFOHEADER* VideoFrame(MMDApp*, double, std::wstring& error, bool) { error = kUnavailable; return nullptr; }
VideoFrameLease DisplayedVideoFrame(MMDApp*) noexcept { return {}; }
unsigned long long VideoFrameRevision(MMDApp*) { return 0; }
void ReleaseVideo(MMDApp*) {}
void SetVideoTimingMap(MMDApp*, const VideoTimingMap&) noexcept {}
VideoTimingMap GetVideoTimingMap(MMDApp*) noexcept { return {}; }
}

// Recording lifecycle callers remain shared with the native AVI graph. No
// encoder, decoded file, COM object or capture session is owned here.
std::vector<std::wstring> EnumerateH264Encoders() { return {}; }
void ResetH264HardwareEncoderState() {}
void SetPendingH264AudioLeadingSilenceSamples(DShowRecorder*, std::uint64_t) {}
bool ShowH264EncoderSettingsDialog(void*, bool, std::uint32_t&, int, int, float, unsigned char, void*) { return false; }
bool StartBuiltInH264Recording(DShowRecorder*, const wchar_t*, std::int32_t, std::int32_t,
    float, const WaveAudioContext*, bool, std::uint32_t, void*, unsigned char,
    const recording_output_path::Selection*, bool* destinationChanged) {
    if (destinationChanged) *destinationChanged = false;
    return false;
}
bool IsBuiltInH264Recording(const DShowRecorder*) { return false; }
bool WriteBuiltInH264Frame(DShowRecorder*, const void*, std::size_t) { return false; }
bool FinishBuiltInH264Recording(DShowRecorder*, std::uint64_t, std::int32_t* failure, std::wstring* retainedPrevious) {
    if (retainedPrevious) retainedPrevious->clear();
    if (failure) *failure = 0;
    return false;
}
bool StartPngMovRecording(DShowRecorder*, const wchar_t*, int, int, float, std::wstring& error,
                          const recording_output_path::Selection*, bool* destinationChanged) {
    if (destinationChanged) *destinationChanged = false;
    error = kUnavailable;
    return false;
}
bool IsPngMovRecording(const DShowRecorder*) { return false; }
bool WritePngMovFrame(DShowRecorder*, const void*, std::size_t) { return false; }
bool FinishPngMovRecording(DShowRecorder*, std::uint64_t, std::wstring& error, unsigned char) {
    error = kUnavailable;
    return false;
}
void AbortPngMovRecording(DShowRecorder*) {}
}
