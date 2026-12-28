// ===========================================================================
// AVI record starters and the fullscreen-window helper they depend on.
//
//   VA 0x0045E820 - StartAviRecordWindow: windowed AVI dump (menu 0xDF,
//                   app+0xA0D61 == 0 path).  Probes the output file with
//                   a non-truncating write check, grows the render target and resets the
//                   device when the output size exceeds the current RT,
//                   creates the "RecWindow" recording window at app+0xA0D24,
//                   lazily creates the recording render-target surface
//                   (render-sub+0x1D534, flag 0x1D4F8), hands the recording
//                   config to the DirectShow graph builder 0x409A80 and then
//                   parks the UI: frame 0x198 disabled, main/aux windows
//                   hidden, timeline seek to app+0xA0B00, 9EDD8 armed and
//                   timeBeginPeriod(1).
//   VA 0x00464760 - StartAviRecordFullscreen: the 3D Vision-safe variant
//                   (app+0xA0D61 != 0).  Rejects outputs larger than the
//                   screen, flips app+0xA0274 + 0x4629D0 (borderless main
//                   window), resets the device, reuses the main window as
//                   the record window and runs the same 0x409A80 tail.
//   VA 0x004629D0 - fullscreen enter/restore window manager.
//   VA 0x00401BD0 - Sub048-object physics kick (vtable slot 4 of the object
//                   at obj+0x3C); runs once recording starts.
//
// NOTE: the shared stubs.cpp still exports the names Sub45E820/Sub464760;
// the 0xDF dispatch (command_file_menu.cpp case 223) calls these
// implementations instead.  ApplyFullscreenWindowState previously lived as an inline stub in
// command_view_menu.cpp; the real body replaces it here.
// ===========================================================================
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/test_window_mode.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/default_effect.hpp"
#include "mikumikustudio/wic_mov_recorder.hpp"
#include "../render/mme_effect_clock.hpp"
#include <Windows.h>
#include <d3d9.h>
#include <mmsystem.h>

#include <algorithm>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <limits>
#include <utility>
#include <vector>

#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/window_dpi_scope.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/recording_preview.hpp"
#include "mikumikustudio/recording_output_path.hpp"
#include "mikumikustudio/mf_h264_recorder.hpp"
#include "mikumikustudio/recording_state.hpp"
#include "recording_ack_wait.hpp"

namespace mikumikustudio {

namespace {

bool SameSceneObjectIdentity(const MmsObjectRef& lhs,
                            const MmsObjectRef& rhs) noexcept {
    return lhs.id.lo == rhs.id.lo && lhs.id.hi == rhs.id.hi &&
        lhs.generation == rhs.generation;
}

D3DMATRIX IdentityAttachmentBasis() {
    D3DMATRIX value{};
    value.m[0][0] = value.m[1][1] = value.m[2][2] = value.m[3][3] = 1.0f;
    return value;
}

}  // namespace

// A new start attempt clears any unconsumed snapshot and takes a fresh token.
// A synchronous finish zeroes the token, so the outer start cannot continue.
std::uint64_t MMDApp::BeginRecordingStartAttempt() {
    // The active token is cleared on cancellation and teardown. Keep the
    // allocator separate so a later export cannot reuse that session's ID.
    static std::atomic<std::uint64_t> lastSession{0};
    HostMmeOutputEffectClock() = {};
    m_recordingEditorView = RecordingEditorView{};
    m_recordingPlaybackEntered = false;
    m_recordingStartScene = SceneGeneration();
    m_recordingStartGeneration = lastSession.fetch_add(1, std::memory_order_relaxed) + 1;
    return m_recordingStartGeneration;
}

void MMDApp::InvalidateRecordingStartAttempt() {
    RecordingPhysicsPrerollActive() = false;
    m_recordingStartGeneration = 0;
    m_recordingStartScene = 0;
}

// Snapshot the free model-editing view. Camera playback shares the camera fields
// with the viewport, so the export start preserves them and the finish restores
// them. The parent binding is only recorded when the slot still holds a model
// with a bone table; the identity and bone table let Restore reject a reused
// slot without dereferencing the remembered pointer.
void MMDApp::CaptureRecordingEditorView() {
    auto& view = m_recordingEditorView;
    if (view.active) {
        if (view.scene == SceneGeneration()) return;
        view = RecordingEditorView{};
    }
    if (CameraMode() != 0 || state.followCameraEnabled != 0) return;
    view = RecordingEditorView{};
    view.active = true;
    view.scene = SceneGeneration();
    for (int axis = 0; axis < 3; ++axis) {
        view.position[axis] = CameraPositionAxis(static_cast<std::size_t>(axis));
        view.rotation[axis] = CameraRotation()[axis];
    }
    view.offset[0] = ViewOffsetX();
    view.offset[1] = ViewOffsetY();
    view.distance = CameraDistance();
    view.fov = CameraFov();
    view.perspective = CameraPerspective();
    view.parentModel = CameraParentModel();
    view.parentBone = CameraParentBone();
    view.reference = CameraReferenceMode();
    view.basis = CameraAttachmentBasis();
    view.suppressed = CameraAttachmentTransformSuppressed();

    if (view.parentModel < 0 || view.parentModel >= kModelSlotCount) return;
    unsigned char* raw = ModelSlot(view.parentModel);
    if (raw == nullptr) return;
    const auto* record = mdl::Mdl(raw);
    if (record->boneTable == nullptr || record->boneCount == 0) return;
    view.parentBound = true;
    view.parentRaw = raw;
    view.parentBones = record->boneTable;
    view.parentBoneCount = record->boneCount;
    MmsObjectRef identity{};
    if (!plugins::FindSceneObjectIdentity(raw, identity)) {
        try {
            identity = plugins::SceneObjectIdentity(raw);
        } catch (...) {
            // Registration may allocate; a failed identity only disables the
            // bound restore below, it never escapes the snapshot.
            identity = MmsObjectRef{};
        }
    }
    view.parentIdentityLo = identity.id.lo;
    view.parentIdentityHi = identity.id.hi;
    view.parentIdentityGeneration = identity.generation;
}

void MMDApp::RestoreRecordingEditorView() {
    auto& view = m_recordingEditorView;
    if (!view.active) return;
    view.active = false;
    if (view.scene != SceneGeneration()) return;

    bool parentValid = false;
    if (view.parentBound && view.parentModel >= 0 &&
        view.parentModel < kModelSlotCount && view.parentBones != nullptr &&
        view.parentBoneCount != 0 && view.parentBone >= 0 &&
        static_cast<std::uint32_t>(view.parentBone) < view.parentBoneCount) {
        unsigned char* raw = ModelSlot(view.parentModel);
        if (raw != nullptr && raw == view.parentRaw) {
            const MmsObjectRef identity{{view.parentIdentityLo, view.parentIdentityHi},
                                        view.parentIdentityGeneration};
            MmsObjectRef current{};
            if (plugins::FindSceneObjectIdentity(raw, current) &&
                SameSceneObjectIdentity(current, identity) &&
                plugins::SceneObjectPresent(raw, identity.id)) {
                const auto* record = mdl::Mdl(raw);
                parentValid = record->boneTable == view.parentBones &&
                    record->boneCount == view.parentBoneCount;
            }
        }
    }

    for (int axis = 0; axis < 3; ++axis) {
        CameraPositionAxis(static_cast<std::size_t>(axis)) = view.position[axis];
        CameraRotation()[axis] = view.rotation[axis];
    }
    ViewOffsetX() = view.offset[0];
    ViewOffsetY() = view.offset[1];
    CameraDistance() = view.distance;
    CameraFov() = view.fov;
    CameraPerspective() = view.perspective;
    CameraReferenceMode() = view.reference;
    if (view.parentModel < 0) {
        CameraParentModel() = -1;
        CameraParentBone() = view.parentBone;
        CameraAttachmentBasis() = view.basis;
        CameraAttachmentTransformSuppressed() = view.suppressed;
    } else if (parentValid) {
        CameraParentModel() = view.parentModel;
        CameraParentBone() = view.parentBone;
        CameraAttachmentBasis() = view.basis;
        CameraAttachmentTransformSuppressed() = view.suppressed;
    } else {
        // The bound object was deleted or its slot now holds another object:
        // restore the free view, but drop the stale binding instead of using
        // the remembered pointer.
        CameraParentModel() = -1;
        CameraParentBone() = 0;
        CameraAttachmentBasis() = IdentityAttachmentBasis();
        CameraAttachmentTransformSuppressed() = 0;
    }
    antialias::ResetHistory(this);
}

// Bodies live in other translation units (see ported_funcs.hpp / their TUs).
void RefreshAfterFrameApply(MMDApp* app);          // VA 0x00432FA0, was Sub432FA0
void DisablePlaybackMenus(HWND hwnd);              // VA 0x00429790
void RestorePlaybackMenus(MMDApp* app);            // VA 0x004298E0

// VA 0x00401BD0 - "physics kick" through the Sub048 object (app+0x9EDB0).
// The original is a four-instruction TAIL JUMP:
//   ecx = [ecx+0x3C]; eax = [ecx]; edx = [eax+0x10]; jmp edx
// - a thiscall tail-jump into vtable slot 4 (offset 0x10) of the
// scene+0x3C object (the btSequentialImpulseConstraintSolver).  With the
// vendored bullet 2.75 header layout (dtor, dtor, prepareSolve,
// solveGroup, allSolved, reset) offset 0x10 is btConstraintSolver::
// allSolved - an EMPTY default implementation ({};), so the original's
// kick is observably a no-op.  Calling the slot with a guessed signature
// crashed recording right after record start whenever the runtime
// vtable did not match (AVI output stuck at 0 bytes, AV at
// RecordStartTail 0x41C1ED).  Skip the dispatch entirely - the
// observable behaviour (nothing) is identical.
void KickRecordPhysics(MMDApp* app) {  // was Sub401BD0
    (void)app;
}

// VA 0x00409A80 - DirectShow recording graph builder (thiscall on the
// app+0xA06C0 object); defined in src/app/dshow_record_graph.cpp.
bool BuildRecordingGraph(DShowRecorder* recorder, HWND hwnd,
                         unsigned char english,
                         void* recStruct, void* config, float fps,
                         std::uint32_t one,
                         std::uint32_t averageBitrate,
                         std::uint64_t audioStartSample, std::uint64_t audioSampleCount,
                         const WaveAudioContext* audio,
                         unsigned char uiLanguage,
                         const recording_output_path::Selection* approved);  // was Sub409A80

namespace {

// 0x52E040: "録画中…" / 0x52E04C: "Recording..."
const char kRecTitleJp[] = "\x98\x5E\x89\xE6\x92\x86\x81\x63";
const char kRecTitleEn[] = "Recording...";
// 0x52DFF8: "録画ウィンドウ作成" (caption), text 0x52E00C "CreateWindow failed"
const char kCaptionRecWndJp[] =
    "\x98\x5E\x89\xE6\x83\x45\x83\x42\x83\x93\x83\x68\x83\x45\x8D\xEC\x90\xAC";
// 0x52E690: "3D Vision出力時は、画面解像度以上のサイズのAVIは出力できません"
const char kMsg3dVisionJp[] =
    "\x33\x44\x20\x56\x69\x73\x69\x6F\x6E\x8F\x6F\x97\xCD\x8E\x9E\x82\xCD\x81"
    "\x41\x89\x66\x96\xCA\x89\xF0\x91\xFC\x93\x78\x88\xC8\x8F\xE3\x82\xCC\x83"
    "\x54\x83\x43\x83\x59\x82\xCC\x41\x56\x49\x82\xCD\x8F\x6F\x97\xCD\x82\xC5"
    "\x82\xAB\x82\xDC\x82\xB9\x82\xF1";

// Recording config block handed to the 0x409A80 DirectShow builder.  The
// field order is fixed by the MMDxShow.dll source-filter protocol.
struct RecConfig {
    std::uint32_t size;    // 0x28
    std::int32_t width;
    std::int32_t height;
    std::uint16_t flag1;   // 1
    std::uint16_t bpp;     // 0x20
    std::uint32_t zero;
    std::uint32_t bytes;   // w*h*4
    std::uint32_t zero2[4];
};
static_assert(sizeof(RecConfig) == 0x28);

bool CheckRecordingOutputPath(MMDApp* app, const recording_output_path::Selection* approved) {
    if (image_sequence::Active(app)) return true;
    if (!recording_output_path::ProtectBackgroundVideo(app->MainWindow(), app->AviOutputPath(),
            app->AviBackgroundPath(), app->EnglishUI())) return false;
    const auto* recorder = app->Recorder();
    const bool staged = recorder && (recorder->selectedCodec == kBuiltInH264Codec ||
                                     recorder->selectedCodec == kSystemH264Codec ||
                                     recorder->selectedCodec == kNativePngMovCodec);
    DWORD error = ERROR_SUCCESS;
    if (staged && approved) {
        recording_output_path::Selection current;
        error = recording_output_path::ReadSelection(app->AviOutputPath(), current);
        if (error == ERROR_SUCCESS && !recording_output_path::SameSelection(*approved, current)) {
            recording_output_path::ReportChangedSelection(app->MainWindow(), approved->path.c_str(), app->EnglishUI());
            return false;
        }
    }
    if (error == ERROR_SUCCESS) error = recording_output_path::ProbeWritable(app->AviOutputPath(), !staged);
    if (error == ERROR_SUCCESS) return true;
    const auto message = recording_output_path::FailureMessage(
        app->AviOutputPath(), error, app->EnglishUI());
    MessageBoxW(app->MainWindow(), message.c_str(),
        recording_output_path::FailureCaption(app->EnglishUI()), MB_OK | MB_ICONERROR);
    return false;
}

// Resizes the render target to the requested export dimensions when they do
// not match the preview target (shared by 0x45E820 and the 0x114 picture
// renderer).
bool GrowRenderTarget(MMDApp* app, std::int32_t w, std::int32_t h) {
    auto& s = *app;
    D3DRenderer* r = s.Renderer();
    if (r == nullptr)
        return false;
    s.state.recRTW = r->screenWidth;
    s.state.recRTH = r->screenHeight;
    if (w != s.state.recRTW ||
        h != s.state.recRTH) {
        const auto previousParameters = r->presentParameters;
        r->presentParameters.BackBufferWidth = w;
        r->presentParameters.BackBufferHeight = h;
        r->screenWidth = w;
        r->screenHeight = h;
        if (PostDeviceReset(app))    // 0x440DB0 (0x45E94E)
            return true;
        // Restore the preview size so another export attempt cannot mistake
        // a failed resize for an already available render target.
        r->presentParameters = previousParameters;
        r->screenWidth = s.state.recRTW;
        r->screenHeight = s.state.recRTH;
        PostDeviceReset(app);
        return false;
    }
    return true;
}

bool EnsureRecordRenderTarget(MMDApp* app) {
    const auto* renderer = app->Renderer();
    if (!renderer || !renderer->device) return false;
    if (renderer->multisampleAvailable != 0) return true;
    const auto* recorder = app->Recorder();
    const bool transparent = image_sequence::Active(app)
        ? image_sequence::Transparent(app)
        : recorder && recorder->selectedCodec == kNativePngMovCodec;
    // TransparentFrameScope prepares the alpha surface before the first frame.
    return transparent || EnsureCaptureRenderTarget(app, true);
}

// 0x409A80 - DirectShow recording graph builder (thiscall on the app+0xA06C0
// object).  Still a documented stub: see src/app/dshow_record_graph.cpp.

// Common tail after a successful 0x409A80 handshake: timeline seek to the
// record start frame, arm 9EDD8 and hand control to the physics kick
// (0x45EC27..0x45EC67 / 0x4649AE..0x4649EB).
bool RecordStartTail(MMDApp* app, std::uint64_t expectedToken,
                     std::uint64_t expectedScene, HWND expectedWindow) {
    if (app == nullptr) return false;
    auto& s = *app;
    const auto current = [&]() noexcept {
        return expectedToken != 0 &&
            s.RecordingStartGeneration() == expectedToken &&
            s.SceneGeneration() == expectedScene &&
            s.RecordingWindow() == expectedWindow;
    };
    if (!current()) return false;
#ifdef MIKUMIKUSTUDIO_DIAG
    if (getenv("MIKUMIKUSTUDIO_TRACE_REC")) {
        FILE* tf = fopen(getenv("MIKUMIKUSTUDIO_TRACE_REC"), "a");
        if (tf) {
            fputs("RecordStartTail enter\n", tf);
            fclose(tf);
        }
    }
#endif
    s.state.recordSavedFrame =
        s.state.currentFrame;               // 0x45EC35
    s.EnterRecordingPlayback();
    if (s.AviRecordStartFrame() !=
        s.state.currentFrame) {
        s.state.currentFrame =
            s.AviRecordStartFrame();                            // 0x45EC3D
        RefreshAfterFrameApply(app);                           // 0x432FA0
        if (!current()) return false;
        PostViewRefresh(app);                                  // 0x40D130
        if (!current()) return false;
    }
    if (!current()) return false;
    s.state.recordedFrameCount = 0;
    s.state.recordPlaybackStartPending = 1;              // 0x45EC52
    timeBeginPeriod(1);                                        // 0x45EC58
    KickRecordPhysics(app);                                            // 0x401BD0
#ifdef MIKUMIKUSTUDIO_DIAG
    if (getenv("MIKUMIKUSTUDIO_TRACE_REC")) {
        FILE* tf = fopen(getenv("MIKUMIKUSTUDIO_TRACE_REC"), "a");
        if (tf) {
            fputs("RecordStartTail done\n", tf);
            fclose(tf);
        }
    }
#endif
    return true;
}

// Shared config/seconds computation and 0x409A80 invocation
// (0x45EB7E..0x45EBCA and 0x46493D..0x464976).
bool StartRecordGraphImpl(MMDApp* app, std::int32_t outW, std::int32_t outH,
                          const recording_output_path::Selection* approved) {
    auto& s = *app;
    if (image_sequence::Active(app)) {
        TeardownDShowGraph(s.Recorder());
        return true;
    }
    RecConfig config;
    std::memset(&config, 0, sizeof config);
    config.size = 0x28;
    config.width = outW;
    config.height = outH;
    config.flag1 = 1;
    config.bpp = 0x20;
    config.bytes =
        static_cast<std::uint32_t>(outW) * outH * 4;

    const std::int32_t frameStart = s.AviRecordStartFrame();
    const std::int32_t frameEnd = s.AviRecordEndFrame();
    const int playbackFps = s.PlaybackTiming().playbackFps;

    float fpsF;
    std::memcpy(&fpsF, &s.AviRecordFps(), sizeof fpsF);
    DShowRecorder* recorder = s.Recorder();
    if (recorder == nullptr)
        return false;  // port-side guard: 0x466D20 allocation

    const WaveAudioContext* wave = s.AviIncludeWave() && s.WaveEnabled() ? s.Audio() : nullptr;
    const WaveAudioContext* audio = nullptr;
    std::uint64_t firstSample = 0;
    std::uint64_t leadingSilenceSamples = 0;
    std::uint64_t audioSampleCount = 0;
    WaveAudioContext slice{};
    if (wave && frameStart >= 0 && recorder->selectedCodec != kNativePngMovCodec) {
        const auto sampleRate = wave->format.nSamplesPerSec;
        const auto blockAlign = wave->format.nBlockAlign;
        if (sampleRate == 0 || blockAlign == 0 || playbackFps <= 0 ||
            wave->dataOffset < 0 || wave->dataSize <= 0)
            return false;

        // Match editor playback at the first authored frame, including any
        // timeline audio offset (AudioStartFrame). The output FPS determines
        // the duration of the encoded frames, including the last one.
#if MMD_ORIGINAL_PROFILE
        const std::int32_t audioStartFrame = 0;
#else
        const std::int32_t audioStartFrame = s.AudioStartFrame();
#endif
        const std::int64_t relFrame = static_cast<std::int64_t>(frameStart) -
                                      static_cast<std::int64_t>(audioStartFrame);
        const auto samples = static_cast<std::uint64_t>(wave->dataSize) / blockAlign;
        const auto frames = recording_state::OutputFrameCount(frameStart, frameEnd, fpsF, playbackFps);
        const std::uint64_t maxOutputSamples = frames != 0
            ? static_cast<std::uint64_t>(static_cast<double>(frames) * sampleRate / fpsF)
            : 0;

        if (relFrame >= 0) {
            firstSample = static_cast<std::uint64_t>(relFrame) * sampleRate / playbackFps;
            if (firstSample < samples) {
                audio = wave;
                if (frames != 0)
                    audioSampleCount = static_cast<std::uint64_t>(std::min(
                        static_cast<double>(samples - firstSample),
                        static_cast<double>(frames) * sampleRate / fpsF));
                if (firstSample > 0 && (recorder->selectedCodec == kBuiltInH264Codec ||
                                        recorder->selectedCodec == kSystemH264Codec)) {
                    const auto skippedBytes = firstSample * blockAlign;
                    const auto dataOffset = static_cast<std::uint64_t>(wave->dataOffset) + skippedBytes;
                    if (dataOffset > std::numeric_limits<std::int32_t>::max())
                        return false;

                    slice.format = wave->format;
                    std::copy_n(wave->path, std::size(wave->path), slice.path);
                    slice.dataOffset = static_cast<std::int32_t>(dataOffset);
                    slice.dataSize = static_cast<std::int32_t>((samples - firstSample) * blockAlign);
                    audio = &slice;
                }
            }
        } else {
            const std::uint64_t silenceSamples =
                static_cast<std::uint64_t>(-relFrame) * sampleRate / playbackFps;
            if (frames != 0 && silenceSamples < maxOutputSamples) {
                const std::uint64_t activeSamples = std::min<std::uint64_t>(
                    samples, maxOutputSamples - silenceSamples);
                audio = wave;
                firstSample = 0;
                leadingSilenceSamples = silenceSamples;
                audioSampleCount = silenceSamples + activeSamples;
            }
        }
    }
    SetPendingRecordingAudioDelay(recorder, leadingSilenceSamples);
    const bool started = BuildRecordingGraph(recorder,
                     static_cast<HWND>(s.state.hwnd),
                     static_cast<unsigned char>(s.EnglishUI() != 0),
                     s.AviOutputPath(), &config, fpsF, 1,
                     s.H264AverageBitrate(), firstSample, audioSampleCount,
                     audio,
                     s.EnglishUI(), approved);
    SetPendingRecordingAudioDelay(recorder, 0);
    return started;
}

bool StartRecordGraph(MMDApp* app, std::int32_t outW, std::int32_t outH,
                      const recording_output_path::Selection* approved) {
    bool graphStarted = false;
    bool finishRequested = false;
    {
        recording_state::Guard building(app, recording_state::Operation::GraphBuild);
        if (!building) return false;
        graphStarted = StartRecordGraphImpl(app, outW, outH, approved);
        finishRequested = building.DeferredFinish();
    }
    if (finishRequested) {
        FinishAviRecord(app);
        return false;
    }
    return graphStarted;
}

}  // namespace

// VA 0x0045E820 - windowed AVI record start.
int recording_state::ResolvePhysicsStart(const MMDApp* app, int requested) {
    const int earliest = negative_frames::Earliest(app);
    return earliest < 0 ? (std::min)(requested, earliest) : requested;
}

bool recording_state::CheckEffectReady(MMDApp* app, bool stillImage) {
    if (DefaultEffectReadyForCapture(app)) return true;
    if (stillImage && test_window_mode::LogStillFailure("self-shadow shader pending", E_PENDING)) return false;
    MessageBoxW(app->MainWindow(), image_sequence::Text(app,
        L"自阴影着色器正在编译，导出尚未开始。请稍后重试。",
        L"The self-shadow shader is compiling. Please try exporting again shortly.",
        L"セルフシャドウのシェーダーをコンパイル中です。しばらくしてから出力をやり直してください。"),
        L"MMS", MB_OK | MB_ICONINFORMATION);
    return false;
}

void StartAviRecordWindow(MMDApp* app, const recording_output_path::Selection* approved) {
    if (app == nullptr) return;
    auto& s = *app;
    if (s.RecordingWindow() != nullptr || recording_state::Stopping(app) ||
        recording_state::Guard::Active(s.Recorder(), recording_state::Operation::GraphTeardown))
        return;
    recording_state::WindowStopGuard starting(app, recording_state::Operation::Start);
    if (!starting) return;

    const auto startGeneration = s.BeginRecordingStartAttempt();
    const auto startScene = s.SceneGeneration();
    const auto stillCurrent = [&]() noexcept {
        return s.RecordingStartGeneration() == startGeneration &&
            s.SceneGeneration() == startScene;
    };
    const auto abandon = [&]() noexcept {
        if (s.RecordingStartGeneration() == startGeneration)
            s.InvalidateRecordingStartAttempt();
    };
    const auto discardWindow = [&](HWND window) noexcept {
        if (s.RecordingWindow() == window) s.RecordingWindow() = nullptr;
        if (window != nullptr && IsWindow(window)) DestroyWindow(window);
    };
    const auto abortStartAttempt = [&]() {
        // A finish already consumed the attempt when the token is gone; do not
        // repeat it. Otherwise the scene-guarded finish releases every resource
        // this attempt can still own.
        if (s.RecordingStartGeneration() == startGeneration)
            FinishAviRecord(app);
    };

    if (!recording_state::CheckEffectReady(app) || !CheckRecordingOutputPath(app, approved)) {
        abandon();
        return;
    }
    if (!stillCurrent()) {
        abortStartAttempt();
        return;
    }

    const std::int32_t outW = s.AviOutputWidth() > 0 ? s.AviOutputWidth() : s.RenderWidth();
    const std::int32_t outH = s.AviOutputHeight() > 0 ? s.AviOutputHeight() : s.RenderHeight();
    if (!GrowRenderTarget(app, outW, outH)) {
        MessageBoxW(s.MainWindow(), UiText3(app,
            L"描画デバイスをリセットできないため、動画出力を開始できませんでした。",
            L"Could not reset the render device; video export was not started.",
            L"无法重置渲染设备，视频导出未开始。"),
            UiText3(app, L"AVI 出力", L"AVI export", L"视频导出"), MB_OK | MB_ICONERROR);
        abortStartAttempt();
        return;
    }
    if (!stillCurrent() || s.RecordingWindow() != nullptr) {
        abortStartAttempt();
        return;
    }
    const RECT rc = recording_preview::WindowRect(s.MainWindow(), outW, outH, true);
    char title[0x32];
    strcpy_s(title, 0x32, s.EnglishUI() != 0 ? kRecTitleEn : kRecTitleJp);
    HINSTANCE hInst = static_cast<HINSTANCE>(s.HInstance());  // this+0
    HWND recWnd = CreateWindowExA(                             // 0x45E9C6
        0, "RecWindow", title,
        recording_preview::kStyle,
        rc.left, rc.top,
        rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hInst,
        nullptr);
    if (!stillCurrent()) {
        discardWindow(recWnd);
        abortStartAttempt();
        return;
    }
    s.RecordingWindow() = recWnd;                              // 0xA0D24
    if (recWnd == nullptr) {
        const HWND main = s.MainWindow();
        if (D3DRenderer* renderer = s.Renderer(); renderer != nullptr &&
            (renderer->screenWidth != s.state.recRTW ||
             renderer->screenHeight != s.state.recRTH)) {
            renderer->presentParameters.BackBufferWidth = s.state.recRTW;
            renderer->presentParameters.BackBufferHeight = s.state.recRTH;
            renderer->screenWidth = s.state.recRTW;
            renderer->screenHeight = s.state.recRTH;
            PostDeviceReset(app);
        }
        MessageBoxW(main,
            UiText3(s.EnglishUI(),
                L"ウィンドウの作成に失敗しました。",
                L"CreateWindow failed",
                L"创建窗口失败。"),
            UiText3(s.EnglishUI(),
                L"録画ウィンドウ作成",
                L"create main window",
                L"创建录制窗口"),
            0);                                         // 0x45EA14
        abortStartAttempt();
        return;
    }
    if (!stillCurrent() || s.RecordingWindow() != recWnd) {
        abortStartAttempt();
        return;
    }
    s.CaptureRecordingEditorView();
    if (image_sequence::Active(app))
        SetWindowTextW(recWnd, image_sequence::Text(app, L"正在导出图片序列…",
            L"Exporting image sequence…", L"連番画像を出力中…"));
    // Mesh proxies and effects may need rebuilding after the export resize.
    // Keep the preview hidden until the frame driver has a frame to present.
    if (!SetPropW(recWnd, recording_preview::kPendingFirstShow,
                  reinterpret_cast<HANDLE>(1))) {
        abortStartAttempt();
        return;
    }
    if (!stillCurrent() || s.RecordingWindow() != recWnd) {
        abortStartAttempt();
        return;
    }

    s.AviSavedRenderWidth() = s.RenderWidth();
    s.AviSavedRenderHeight() = s.RenderHeight();
    s.AviRenderResolutionOverridden() = true;
    s.RenderWidth() = outW;
    s.RenderHeight() = outH;
    if (!EnsureRecordRenderTarget(app)) {
        CancelExportAfterCaptureTargetFailure(app);
        return;
    }
    RefreshMainWindowViewport(app);                                            // 0x45EACC
    InvalidateRect(s.MainWindow(), &s.ViewportRect(), FALSE);   // 0x45EAE9
    if (!stillCurrent() || s.RecordingWindow() != recWnd) {
        abortStartAttempt();
        return;
    }

    const bool graphStarted = StartRecordGraph(app, outW, outH, approved);
    if (!graphStarted) {
        abortStartAttempt();
        return;  // 0x45EC69: original leaves the window parked
    }
    if (!stillCurrent() || s.RecordingWindow() != recWnd) {
        abortStartAttempt();
        return;
    }
    if (s.state.pictureBackgroundEnabled != 0) {
        PicBgOverlayRefresh(app);                              // 0x45EBE0
    }
    if (!stillCurrent() || s.RecordingWindow() != recWnd) {
        abortStartAttempt();
        return;
    }
    HWND main = static_cast<HWND>(s.state.hwnd);
    EnableWindow(GetDlgItem(main, panel::kPlayButton), FALSE);             // 0x45EBFB
    if (!stillCurrent() || s.RecordingWindow() != recWnd) {
        abortStartAttempt();
        return;
    }
    ShowWindow(main, SW_HIDE);                                // 0x45EC0B
    if (!stillCurrent() || s.RecordingWindow() != recWnd) {
        abortStartAttempt();
        return;
    }
    ShowWindow(main, SW_HIDE);                                // 0x45EC18
    if (!stillCurrent() || s.RecordingWindow() != recWnd) {
        abortStartAttempt();
        return;
    }
    if (s.state.floatingWindow != 0) {
        ShowWindow(
            static_cast<HWND>(s.state.floatingWindow),
            SW_HIDE);                                          // 0x45EC25
        if (!stillCurrent() || s.RecordingWindow() != recWnd) {
            abortStartAttempt();
            return;
        }
    }
    if (!RecordStartTail(app, startGeneration, startScene, recWnd))
        abortStartAttempt();
}

namespace {

struct RecordingDisplay {
    D3DDISPLAYMODE mode{};
    HMONITOR monitor = nullptr;
};

bool ReadRecordingDisplay(MMDApp& app, RecordingDisplay& display) {
    const D3DRenderer* renderer = app.Renderer();
    if (!renderer || !renderer->device || !renderer->d3d9) return false;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    if (FAILED(renderer->device->GetCreationParameters(&creation)) ||
        FAILED(renderer->d3d9->GetAdapterDisplayMode(creation.AdapterOrdinal, &display.mode)) ||
        display.mode.Width == 0 || display.mode.Height == 0) return false;
    display.monitor = renderer->d3d9->GetAdapterMonitor(creation.AdapterOrdinal);
    return true;
}

void ApplyFullscreenWindowStateForMode(MMDApp* app, const RecordingDisplay* display,
                                       bool resetOnRestore = false);

}  // namespace

// VA 0x00464760 - fullscreen (3D Vision) AVI record start.
void StartAviRecordFullscreen(MMDApp* app, const recording_output_path::Selection* approved) {
    if (app == nullptr) return;
    auto& s = *app;
    if (s.RecordingWindow() != nullptr || recording_state::Stopping(app) ||
        recording_state::Guard::Active(s.Recorder(), recording_state::Operation::GraphTeardown))
        return;
    recording_state::WindowStopGuard starting(app, recording_state::Operation::Start);
    if (!starting) return;

    const auto startGeneration = s.BeginRecordingStartAttempt();
    const auto startScene = s.SceneGeneration();
    const auto stillCurrent = [&]() noexcept {
        return s.RecordingStartGeneration() == startGeneration &&
            s.SceneGeneration() == startScene;
    };
    const auto abandon = [&]() noexcept {
        if (s.RecordingStartGeneration() == startGeneration)
            s.InvalidateRecordingStartAttempt();
    };
    const auto abortStartAttempt = [&]() {
        // A finish already consumed the attempt when the token is gone; do not
        // repeat it. Otherwise the scene-guarded finish releases the graph, the
        // sequence, the export override and the fullscreen entry.
        if (s.RecordingStartGeneration() == startGeneration)
            FinishAviRecord(app);
    };

    const std::int32_t w = s.AviOutputWidth() > 0
        ? s.AviOutputWidth() : s.RenderWidth();
    const std::int32_t h = s.AviOutputHeight() > 0
        ? s.AviOutputHeight() : s.RenderHeight();
    const HWND main = static_cast<HWND>(s.state.hwnd);
    RecordingDisplay display;
    if (!ReadRecordingDisplay(s, display)) {
        MessageBoxW(main, UiText3(app,
            L"現在の画面モードを取得できないため、動画出力を開始できませんでした。",
            L"Could not read the current display mode; video export was not started.",
            L"无法读取当前显示模式，视频导出未开始。"),
            UiText3(app, L"AVI 出力", L"AVI export", L"视频导出"), MB_OK | MB_ICONERROR);
        abandon();
        return;
    }
    if (w <= 0 || h <= 0 || static_cast<UINT>(w) > display.mode.Width ||
        static_cast<UINT>(h) > display.mode.Height) {
        LegacyUiMessageBoxA(main, s.EnglishUI() != 0
                              ? "output size must less than screen "
                                "resolution in 3D Vision."
                              : kMsg3dVisionJp,
                    s.EnglishUI() != 0 ? "over size" : "3D Vision",
                    0);                                         // 0x4647B9
        abandon();
        return;
    }
    if (!stillCurrent()) {
        abandon();
        return;
    }

    if (!recording_state::CheckEffectReady(app) || !CheckRecordingOutputPath(app, approved)) {
        abandon();
        return;
    }
    if (!stillCurrent()) {
        abortStartAttempt();
        return;
    }

    s.FullscreenMode() = 1;
    ApplyFullscreenWindowStateForMode(app, &display);                                  // 0x4629D0
    if (!PostDeviceReset(app)) {
        recording_state::RestoreFullscreenEditor(app);
        MessageBoxW(main, UiText3(app,
            L"描画デバイスをリセットできないため、動画出力を開始できませんでした。",
            L"Could not reset the render device; video export was not started.",
            L"无法重置渲染设备，视频导出未开始。"),
            UiText3(app, L"AVI 出力", L"AVI export", L"视频导出"), MB_OK | MB_ICONERROR);
        abandon();
        return;
    }
    if (!stillCurrent()) {
        abortStartAttempt();
        return;
    }
    s.AviSavedRenderWidth() = s.RenderWidth();
    s.AviSavedRenderHeight() = s.RenderHeight();
    s.AviRenderResolutionOverridden() = true;
    s.RenderWidth() = w;
    s.RenderHeight() = h;
    s.RecordingWindow() = main;                                // 0xA0D24
    if (!stillCurrent() || s.RecordingWindow() != main) {
        abortStartAttempt();
        return;
    }
    s.CaptureRecordingEditorView();

    if (!EnsureRecordRenderTarget(app)) {
        CancelExportAfterCaptureTargetFailure(app);
        return;
    }
    RefreshMainWindowViewport(app);                                            // 0x464889
    if (!stillCurrent() || s.RecordingWindow() != main) {
        abortStartAttempt();
        return;
    }

    const std::int32_t scale = s.AviStereoWidthMultiplier();
    const std::int32_t scaledW = w * scale;
    const bool graphStarted = StartRecordGraph(app, scaledW, h, approved);
    if (!graphStarted) {
        abortStartAttempt();
        return;
    }
    if (!stillCurrent() || s.RecordingWindow() != main) {
        abortStartAttempt();
        return;
    }
    if (!stillCurrent() || s.RecordingWindow() != main) {
        abortStartAttempt();
        return;
    }
    if (s.state.pictureBackgroundEnabled != 0) {
        PicBgOverlayRefresh(app);                              // 0x4649A7
        if (!stillCurrent() || s.RecordingWindow() != main) {
            abortStartAttempt();
            return;
        }
    }
    if (!RecordStartTail(app, startGeneration, startScene, main))
        abortStartAttempt();
}

namespace {

// VA 0x004629D0 - fullscreen enter/restore window manager (app method).
// Enter (app+0xA0274 != 0): remembers the window placement/menu, strips the
// frame, sizes to the screen, hides the control band and mirrors the client
// size into the present parameters.  Restore: reapplies the saved style,
// placement and menu, shows the control band and restores the RT dimensions.
void ApplyFullscreenWindowStateForMode(MMDApp* app, const RecordingDisplay* display,
                                       bool resetOnRestore) {
    struct Snapshot {
        HWND window = nullptr;
        LONG_PTR style = 0;
        LONG_PTR exStyle = 0;
        int sidebar = 0;
        RECT bounds{};
        bool hasBounds = false;
        D3DPRESENT_PARAMETERS presentation{};
        std::vector<HWND> visibleChildren;
    };
    static Snapshot saved;
    auto& s = *app;
    const HWND main = static_cast<HWND>(s.state.hwnd);
    if (main == nullptr)
        return;
    const WindowDpiScope dpi(main);

    if (s.FullscreenMode() != 0) {
        if (saved.window == main)
            return;
        saved = Snapshot{};
        saved.window = main;
        saved.style = GetWindowLongPtrW(main, GWL_STYLE);
        saved.exStyle = GetWindowLongPtrW(main, GWL_EXSTYLE);
        saved.hasBounds = GetWindowRect(main, &saved.bounds) != FALSE;
        saved.sidebar = s.FloatingWindow() ? s.SeparateWindowSidebarWidth() : s.SidebarWidth();
        if (D3DRenderer* r = s.Renderer())
            saved.presentation = r->presentParameters;
        s.SavedPlacement().length = sizeof(WINDOWPLACEMENT);
        GetWindowPlacement(main, &s.SavedPlacement());
        s.state.savedMenu = GetMenu(main);
        if (s.FloatingWindow() != nullptr) {
            SaveFlagSubsystem(app);                              // 0x461FA0
            s.state.fullscreenFlagsSaved = 1;
        }
        // Include the viewport toolbar and plugin controls, and remember
        // which controls were hidden before entry. IDs 400..531 were incomplete.
        for (HWND child = GetWindow(main, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            if ((GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0) {
                saved.visibleChildren.push_back(child);
                ShowWindow(child, SW_HIDE);
            }
        }
        MONITORINFO monitor{};
        monitor.cbSize = sizeof(monitor);
        const HMONITOR targetMonitor = display && display->monitor
            ? display->monitor : MonitorFromWindow(main, MONITOR_DEFAULTTONEAREST);
        const bool hasMonitor = targetMonitor != nullptr &&
            GetMonitorInfoW(targetMonitor, &monitor) != FALSE;
        const RECT bounds = hasMonitor
            ? monitor.rcMonitor
            : RECT{0, 0, GetSystemMetrics(SM_CXSCREEN),
                         GetSystemMetrics(SM_CYSCREEN)};
        SetWindowLongPtrW(main, GWL_STYLE,
            WS_POPUP | WS_CLIPCHILDREN | (saved.style & WS_VISIBLE));
        SetMenu(main, nullptr);
        SetWindowPos(main, HWND_NOTOPMOST,
                     bounds.left, bounds.top, bounds.right - bounds.left,
                     bounds.bottom - bounds.top,
                     SWP_NOACTIVATE | SWP_FRAMECHANGED);
        if ((saved.style & WS_VISIBLE) != 0)
            SetFocus(main);
        ValidateRect(main, nullptr);
        RECT rc;
        GetClientRect(main, &rc);                                // 0x462AD0
        if (D3DRenderer* r = s.Renderer()) {
            // Window placement uses Win32 coordinates. Exclusive Reset uses
            // physical pixels from the adapter that owns the D3D device.
            r->presentParameters.BackBufferWidth = display ? display->mode.Width : rc.right;
            r->presentParameters.BackBufferHeight = display ? display->mode.Height : rc.bottom;
            r->presentParameters.Windowed = display ? FALSE : TRUE;
            r->presentParameters.FullScreen_RefreshRateInHz = 0;
        }
        s.state.recordFullscreenActive = display ? 1 : 0;
        return;
    }

    if (saved.window != main) {
        if (resetOnRestore) PostDeviceReset(app);
        return;
    }
    const Snapshot restoring = std::move(saved);
    saved = Snapshot{};
    const HMENU menu = s.state.savedMenu;
    WINDOWPLACEMENT placement = s.SavedPlacement();
    if ((restoring.style & WS_VISIBLE) == 0) placement.showCmd = SW_HIDE;
    s.SidebarWidth() = restoring.sidebar;
    if (D3DRenderer* r = s.Renderer())
        r->presentParameters = restoring.presentation;
    // D3D9 can update the focus window's style and bounds when leaving
    // exclusive mode. Restore the editor chrome after that transition.
    s.state.stereoActivated = 0;
    s.state.recordFullscreenActive = 0;
    if (resetOnRestore) PostDeviceReset(app);
    const WindowDpiScope placementDpi(main);
    SetWindowLongPtrW(main, GWL_STYLE, restoring.style);
    SetWindowLongPtrW(main, GWL_EXSTYLE, restoring.exStyle);
    SetMenu(main, menu);
    SetWindowPlacement(main, &placement);
    const UINT frameFlags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED;
    if (resetOnRestore && restoring.hasBounds &&
        (restoring.style & (WS_MAXIMIZE | WS_MINIMIZE)) == 0) {
        const RECT& bounds = restoring.bounds;
        SetWindowPos(main, nullptr, bounds.left, bounds.top,
                     bounds.right - bounds.left, bounds.bottom - bounds.top, frameFlags);
    } else {
        SetWindowPos(main, nullptr, 0, 0, 0, 0, frameFlags | SWP_NOSIZE | SWP_NOMOVE);
    }
    for (HWND child : restoring.visibleChildren) {
        if (IsWindow(child)) ShowWindow(child, SW_SHOWNA);
    }
    if (s.state.fullscreenFlagsSaved != 0) {
        s.state.fullscreenFlagsSaved = 0;
        InitFlagSubsystem(app);
    }
    HandleWindowSize(app);
    if (s.PlaybackActive() == 0) {
        RestorePlaybackMenus(app);                               // 0x4298E0
    } else {
        DisablePlaybackMenus(main);                              // 0x429790
    }
    InvalidateRect(main, nullptr, FALSE);
}

}  // namespace

void recording_state::RestoreFullscreenEditor(MMDApp* app) {
    app->FullscreenMode() = 0;
    ApplyFullscreenWindowStateForMode(app, nullptr, true);
}

void ApplyFullscreenWindowState(MMDApp* app, bool exclusive) {
    if (!exclusive || app->FullscreenMode() == 0) {
        ApplyFullscreenWindowStateForMode(app, nullptr);
        return;
    }
    RecordingDisplay display;
    if (ReadRecordingDisplay(*app, display))
        ApplyFullscreenWindowStateForMode(app, &display);
}

}  // namespace mikumikustudio
