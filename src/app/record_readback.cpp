#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/ui_translation.hpp"
// ===========================================================================
// VA 0x0046E787..0x0046EFB7 - frame-step recording readback / push pass
// (inline section of the original FrameDriver sub_46B090)
// ===========================================================================
// Entered right after the scene render's EndScene when the frame-step mode
// byte app+0x9ED90 is set (AVI recording AND manual frame stepping): the
// non-recording path jumps straight to the catch-up section at 0x46EFBE.
// This block is what actually feeds the DirectShow graph - without it the
// MMDxShow push pin's FillBuffer never sees a frame and the AVI file never
// grows past its headers (the ③-C "stuck at 64KB" root cause).
//
// Per-pass flow (0x46E79A..0x46EFB7, non-stereo addresses):
//   one-time (first pass):
//     [0x9EB88] = CreateRenderTarget(capW, capH, backbuffer fmt, 0, 0,
//                                   Lockable=FALSE, &, 0)          0x46E79A
//       FAILED -> recording epilogue 0x464A00 + return from the driver
//     [0x9EB8C] = CreateOffscreenPlainSurface(capW, capH, fmt,
//                                   D3DPOOL_SYSTEMMEM, &, 0)       0x46E82D
//       FAILED -> epilogue + return
//     [0x9F334] = operator new(capW * capH * 4)                    0x46E88D
//   every pass:
//     ack wait: GetStreamingState(rec+0x68, &flag[0x9EDD4]) once,
//     then while (*flag == 0) { null-interface break; E_FAIL (stream
//     ended) break; Sleep(1) } - paces the push to the pin's FillBuffer
//     consumption (SetBitmapInfo seeds the ack, each push clears it,
//     FillBuffer re-sets it); vtable slot 4, x64 call [vt+0x20] at
//     0x7FF7CB44B1EF / 轮询循环头 0x7FF7CB44B200                 0x46E8D9
//     lazy GetBackBuffer (sub+0x1D538) + Present(NULL, NULL, NULL,
//     NULL) + D3DERR_DEVICELOST recovery (message pump + 0x440DB0)
//                                                                   0x46E92C
//     stereo enable (0x407470 -> nvapi 0x4CC0F0; -3 no-op without
//     nvapi)                                                       0x46EA49
//     3D Vision side-by-side branch (A0D61 && A0D64 == 2):
//       Stage the stereo backbuffer at twice its width. Copy one outputW
//       crop from each half into the two halves of the capW-wide target.
//                                                                   0x46EA93
//     StretchRect(bb, {0,0,capW,capH}, [9EB88], same, LINEAR, then
//     NONE on failure); still FAILED -> epilogue + return          0x46ED5D
//     GetRenderTargetData([0x9EB88] -> [0x9EB8C]); FAILED -> ditto
//                                                                   0x46EDF1
//     LockRect([0x9EB8C], &locked, NULL, D3DLOCK_READONLY); FAILED
//     -> ditto;  bottom-up row copy locked.pBits -> [0x9F334]
//     (dst walks down from (capH-1)*capW*4, src up by Pitch)       0x46EE16
//     push: rec+0x68 vtable slot 5 fn(push, [0x9F334]) - the
//     per-frame bits handoff to MMDxShow (x64 call [vt+0x28] at
//     0x7FF7CB44B836; x86 原版同一槽的字节偏移是 +0x14)         0x46EEB0
//     UnlockRect([0x9EB8C])                                        0x46EECC
//   then falls into the catch-up counter/display (0x46EFBE, already
//   ported as PlaybackCatchup section 1).
//
// capW = 0xA08D4 render width (x 0xA0D64 when 0xA0D61 is set), capH =
// 0xA08D8.  Vtable slots used: device 0x44 Present, 0x48 GetBackBuffer,
// 0x70 CreateRenderTarget, 0x88 StretchRect, 0x80 GetRenderTargetData,
// 0x90 CreateOffscreenPlainSurface, 0x0C TestCooperativeLevel; surface
// 0x34 LockRect / 0x38 UnlockRect (all read off the disassembly; the
// interface pointers travel as explicit cdecl stack arguments in the
// original, e.g. fn(push, flag) at 0x46E8EE).
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/recording_preview.hpp"
#include "mikumikustudio/transparent_capture.hpp"
#include "mikumikustudio/wic_mov_recorder.hpp"
#include <Windows.h>
#include <d3d9.h>

#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include <cstring>

#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/mf_h264_recorder.hpp"
#include "device_lost_wait.hpp"
#include "recording_ack_wait.hpp"
#include "mikumikustudio/recording_state.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include <wrl/client.h>

namespace mikumikustudio {

// VA 0x00407470 - stereo activation toggle on the 0x1D574 wrapper
// (src/io/io_gaps.cpp).
int StereoActivationToggle(unsigned char* wrapper, std::uint8_t enable);

namespace {

// MIKUMIKUSTUDIO_TRACE_REC diagnostic (CMake option MIKUMIKUSTUDIO_DIAG,
// default OFF): one line per pass (throttled), plus one line per early-out
// with the failing stage.  The OFF stub keeps the call sites valid and
// inlines away to nothing.
#ifdef MIKUMIKUSTUDIO_DIAG
void TraceRec(const char* fmt, ...) {
    if (getenv("MIKUMIKUSTUDIO_TRACE_REC") == nullptr)
        return;
    if (FILE* tf = fopen(getenv("MIKUMIKUSTUDIO_TRACE_REC"), "a")) {
        va_list ap;
        va_start(ap, fmt);
        vfprintf(tf, fmt, ap);
        va_end(ap);
        fclose(tf);
    }
}
#else
inline void TraceRec(const char*, ...) {}
#endif

HRESULT PackStereoFrame(IDirect3DDevice9* device, IDirect3DSurface9* backbuffer,
                        IDirect3DSurface9* capture, LONG eyeWidth, LONG eyeHeight,
                        D3DFORMAT format) {
    if (!backbuffer) return E_FAIL;
    D3DSURFACE_DESC desc{};
    HRESULT result = backbuffer->GetDesc(&desc);
    if (FAILED(result)) return result;
    if (eyeWidth <= 0 || eyeHeight <= 0 ||
        static_cast<UINT>(eyeWidth) > desc.Width || static_cast<UINT>(eyeHeight) > desc.Height)
        return E_INVALIDARG;

    Microsoft::WRL::ComPtr<IDirect3DSurface9> staged;
    result = device->CreateRenderTarget(2 * desc.Width, desc.Height, format,
        D3DMULTISAMPLE_NONE, 0, FALSE, &staged, nullptr);
    if (FAILED(result)) return result;
    const auto copy = [&](IDirect3DSurface9* src, const RECT* srcRect,
                          IDirect3DSurface9* dst, const RECT* dstRect) {
        const HRESULT filtered = device->StretchRect(src, srcRect, dst, dstRect, D3DTEXF_LINEAR);
        return SUCCEEDED(filtered) ? filtered : device->StretchRect(src, srcRect, dst, dstRect, D3DTEXF_NONE);
    };
    const RECT backbufferRect{0, 0, static_cast<LONG>(desc.Width), static_cast<LONG>(desc.Height)};
    const RECT stagedRect{0, 0, 2 * backbufferRect.right, backbufferRect.bottom};
    result = copy(backbuffer, &backbufferRect, staged.Get(), &stagedRect);
    if (FAILED(result)) return result;

    const RECT left{0, 0, eyeWidth, eyeHeight};
    result = copy(staged.Get(), &left, capture, &left);
    if (FAILED(result)) return result;

    const LONG rightOrigin = backbufferRect.right;
    const RECT rightSource{rightOrigin, 0, rightOrigin + eyeWidth, eyeHeight};
    const RECT rightTarget{eyeWidth, 0, 2 * eyeWidth, eyeHeight};
    return copy(staged.Get(), &rightSource, capture, &rightTarget);
}

bool PushVideoFrame(MMDApp* app, IPushSource* push, DShowRecorder* recorder, size_t bytes) {
    auto* pixels = app->CaptureReadbackPixels();
    if (push && FAILED(push->StartStreaming(reinterpret_cast<DWORD_PTR>(pixels)))) {
        FinishAviRecord(app);
        return false;
    }
    if (!push && IsPngMovRecording(recorder) && !WritePngMovFrame(recorder, pixels, bytes)) {
        std::wstring error;
        FinishPngMovRecording(recorder, 0, error);
        FinishAviRecord(app);
        MessageBoxW(app->MainWindow(), error.c_str(),
                    UiText3(app, L"MOV 出力", L"MOV export", L"MOV 导出"), MB_OK | MB_ICONERROR);
        return false;
    }
    if (!push && IsBuiltInH264Recording(recorder) && !WriteBuiltInH264Frame(recorder, pixels, bytes)) {
        FinishAviRecord(app);
        return false;
    }
    return true;
}

bool RevealNativeRecordingPreview(MMDApp* app, HWND window) noexcept {
    if (!window || !IsWindow(window)) return false;
    if (RemovePropW(window, recording_preview::kPendingFirstShow)) {
        ShowWindow(window, SW_SHOW);
        // Showing a window dispatches messages synchronously.
        if (!app || app->RecordingWindow() != window || !IsWindow(window))
            return false;
    }
    return true;
}

void PresentNativeVideoFrame(MMDApp* app, HWND window, const void* pixels, int width, int height, LONG topDownPitch = 0) {
    if (topDownPitch % 4) return;
    if (!D3D12VideoPreviewFallbackDue(app)) return;
    RECT rect{};
    if (!GetClientRect(window, &rect)) return;
    HDC dc = GetDC(window);
    if (!dc) return;
    SetStretchBltMode(dc, COLORONCOLOR);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = topDownPitch ? topDownPitch / 4 : width;
    info.bmiHeader.biHeight = topDownPitch ? -height : height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    StretchDIBits(dc, 0, 0, rect.right, rect.bottom, 0, 0, width, height,
                  pixels, &info, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(window, dc);
}

}  // namespace

bool ReadD3D12CaptureSurface(MMDApp* app, IDirect3DSurface9* surface, int width, int height, bool showPreview) {
    // Reveal the hidden recording preview before LockRect so ShowWindow never
    // pumps messages while a D3D9 surface lock is held.
    if (showPreview && app && app->RecordingWindow() &&
        !RevealNativeRecordingPreview(app, app->RecordingWindow()))
        return false;
    D3DLOCKED_RECT lock{};
    if (FAILED(surface->LockRect(&lock, nullptr, 0))) return false;
    const auto pitch = lock.Pitch > 0 ? static_cast<std::size_t>(lock.Pitch) : 0;
    const bool read = pitch && ReadD3D12VideoFrame(app, lock.pBits, pitch * height, pitch);
    if (read && showPreview) PresentNativeVideoFrame(app, app->RecordingWindow(), lock.pBits, width, height, lock.Pitch);
    const auto unlocked = surface->UnlockRect();
    return read && SUCCEEDED(unlocked);
}

namespace {
void ReportNativeReadFailure(MMDApp* app) {
    FinishAviRecord(app);
    MessageBoxW(app->MainWindow(), image_sequence::Text(app,
        L"无法读取 DX12 输出帧，导出已停止。", L"Cannot read the DX12 output frame. Export stopped.",
        L"DX12 出力フレームを読み取れなかったため、出力を中止しました。"), L"MMS", MB_OK | MB_ICONERROR);
}

#if !MMD_ORIGINAL_PROFILE
enum class NativeSink { Sequence, H264, Mov };

struct NativeFrameWriter {
    MMDApp* app;
    NativeSink sink;
    unsigned width, height;
    std::wstring error;
    bool writeFailed = false;
    const recording_state::Guard* guard = nullptr;

    static bool Write(void* context, const D3D12VideoFrame& frame) {
        auto& writer = *static_cast<NativeFrameWriter*>(context);
        if (frame.width != writer.width || frame.height != writer.height) return false;
        auto* app = writer.app;
        auto* recorder = app->Recorder();
        if (writer.sink == NativeSink::Sequence) {
            writer.writeFailed = !image_sequence::QueueFrame(app, frame.pixels, frame.pitch, frame.bytes, writer.error);
        } else {
            writer.writeFailed = writer.sink == NativeSink::H264
                ? !WriteBuiltInH264FrameTopDown(recorder, frame.pixels, frame.pitch, frame.bytes)
                : !WritePngMovFrameTopDown(recorder, frame.pixels, frame.pitch, frame.bytes);
            if (!writer.writeFailed)
                runtime_log::Trace("DX12 video encoded output=%u size=%ux%u", frame.output, frame.width, frame.height);
        }
        if (writer.writeFailed || writer.guard->DeferredFinish()) return false;
        PresentNativeVideoFrame(app, app->RecordingWindow(), frame.pixels, frame.width, frame.height, LONG(frame.pitch));
        return true;
    }

    bool Submit() {
        // PlaybackCatchup increments the counter immediately after this pass.
        // Flush all remaining samples before it can finalize the muxer.
        const auto count = recording_state::OutputFrameCount(app->AviRecordStartFrame(), app->AviRecordEndFrame(),
            app->AviRecordFps(), app->PlaybackTiming().playbackFps);
        const bool drain = std::uint64_t(app->state.recordedFrameCount) + 1 >= count;
        bool cancelled;
        {
            recording_state::Guard writing(app, recording_state::Operation::FrameWrite);
            if (!writing) return false;
            guard = &writing;
            const auto ok = ConsumeD3D12VideoFrames(app, drain, Write, this);
            cancelled = writing.DeferredFinish();
            if (ok && !cancelled) return true;
        }
        if (!writeFailed && !cancelled) {
            ReportNativeReadFailure(app);
            return false;
        }
        if (writeFailed && sink == NativeSink::Mov) FinishPngMovRecording(app->Recorder(), 0, error);
        FinishAviRecord(app);
        if (!error.empty()) MessageBoxW(app->MainWindow(), error.c_str(), sink == NativeSink::Mov ?
            UiText3(app, L"MOV 出力", L"MOV export", L"MOV 导出") : image_sequence::Text(app,
            L"导出图片序列", L"Image sequence export", L"連番画像出力"), MB_OK | MB_ICONERROR);
        return false;
    }
};
#endif

bool WriteSequenceFrame(MMDApp* app, IDirect3DSurface9* surface) {
    std::wstring error;
    if (image_sequence::WriteFrame(app, surface, error)) return true;
    FinishAviRecord(app);
    MessageBoxW(app->MainWindow(), error.c_str(), image_sequence::Text(app,
        L"导出图片序列", L"Image sequence export", L"連番画像出力"), MB_OK | MB_ICONERROR);
    return false;
}

}  // namespace

// Returns false when the original aborts the whole FrameDriver pass
// (failure epilogue at 0x46E80B); true to continue into the catch-up.
bool RecordingReadbackPass(MMDApp* app) {
    if (!app || recording_state::Stopping(app) ||
        recording_state::Guard::Active(app->Recorder(), recording_state::Operation::GraphTeardown)) return false;
    if (device_lost_wait::Active() || !device_lost_wait::Resume(app, true)) return false;
    auto& s = *app;
    D3DRenderer* wrapper = s.Renderer();
    if (wrapper == nullptr)
        return true;  // nothing the original could act on either
    IDirect3DDevice9* device = wrapper->device;  // +0x1D4E0
    if (device == nullptr)
        return true;

    const bool stereo3d = s.AviStereoOutput() != 0;
    const std::int32_t outputW = s.AviOutputWidth() > 0
        ? s.AviOutputWidth() : s.RenderWidth();
    const std::int32_t outputH = s.AviOutputHeight() > 0
        ? s.AviOutputHeight() : s.RenderHeight();
    const std::int32_t capW = stereo3d
        ? s.AviStereoWidthMultiplier() * outputW
        : outputW;                                               // 0x46E86A
    const std::int32_t capH = outputH;
    const bool transparent = TransparentExportActive(app);
    const bool imageSequence = image_sequence::Active(app);
    const bool nativeVideo = D3D12VideoExportActive(app);
    const size_t frameBytes = static_cast<size_t>(capW) * capH * 4;
    const D3DFORMAT fmt = transparent ? D3DFMT_A8R8G8B8 : wrapper->backbufferFormat;
    if (nativeVideo) {
        // ShowWindow can dispatch cancellation. Never hold a mapped buffer or
        // a borrowed encoder while revealing the recording window.
        if (!RevealNativeRecordingPreview(app, s.RecordingWindow()) || !D3D12VideoExportActive(app)) return false;
#if !MMD_ORIGINAL_PROFILE
        auto* target = s.Recorder();
        if (imageSequence && image_sequence::SupportsAsyncWrite(app))
            return NativeFrameWriter{app, NativeSink::Sequence, unsigned(capW), unsigned(capH)}.Submit();
        if (!imageSequence && target && !target->framePush) {
            if (IsBuiltInH264Recording(target))
                return NativeFrameWriter{app, NativeSink::H264, unsigned(capW), unsigned(capH)}.Submit();
            if (IsPngMovRecording(target))
                return NativeFrameWriter{app, NativeSink::Mov, unsigned(capW), unsigned(capH)}.Submit();
        }
#endif
    }

    // ---- one-time surfaces + bits buffer ------------------------------
    IDirect3DSurface9** rtSlot = &s.CaptureRenderTarget();
    if (!nativeVideo && *rtSlot == nullptr) {                     // 0x46E79A
        IDirect3DSurface9* surf = nullptr;
        const HRESULT hr = device->CreateRenderTarget(
            capW, capH, fmt, D3DMULTISAMPLE_NONE, 0, FALSE, &surf,
            nullptr);
        *rtSlot = surf;
        if (FAILED(hr) || surf == nullptr) {
            TraceRec("readback: CreateRenderTarget hr=%ld\n", (long)hr);
            FinishAviRecord(app);                                      // 0x46E80B
            return false;
        }
    }
    IDirect3DSurface9** sysSlot = &s.CaptureSystemSurface();
    const bool needsSystemSurface = imageSequence ? nativeVideo : !nativeVideo;
    if (needsSystemSurface && *sysSlot == nullptr) {             // 0x46E82D
        IDirect3DSurface9* surf = nullptr;
        const auto surfaceFormat = nativeVideo && !transparent ? D3DFMT_X8R8G8B8 : fmt;
        const HRESULT hr = device->CreateOffscreenPlainSurface(
            capW, capH, surfaceFormat, D3DPOOL_SYSTEMMEM, &surf, nullptr);
        *sysSlot = surf;
        if (FAILED(hr)) {
            TraceRec("readback: sysmem hr=%ld\n", (long)hr);
            FinishAviRecord(app);
            return false;
        }
    }
    if (!imageSequence && s.CaptureReadbackPixels() == nullptr) { // 0x46E88D
        s.CaptureReadbackPixels() = ::operator new(frameBytes);
    }

    // ---- previous-frame ack wait ---------------------------------------
    // DIAGNOSTIC ONLY: pace the recording passes to a wall-clock rate
    // (the original's pin-consumption ack paces it to ~60/s; the port runs
    // at ~200/s) to test for residual wall-clock coupling in the physics.
#ifdef MIKUMIKUSTUDIO_DIAG
    if (const char* pace = getenv("MIKUMIKUSTUDIO_REC_PACE_MS"))
        Sleep(atoi(pace));
#endif
    DShowRecorder* recorder = s.Recorder();
    Microsoft::WRL::ComPtr<IPushSource> pushOwner = recorder != nullptr
        ? static_cast<IPushSource*>(recorder->framePush)
        : nullptr;
    IPushSource* push = pushOwner.Get();
    unsigned char* flagPtr = s.RecordingCompletionFlag();
    if (push) {
        const auto window = s.RecordingWindow();
        const auto frameStep = s.FrameStepPlayback();
        const auto* target = s.CaptureRenderTarget();
        const auto* system = s.CaptureSystemSurface();
        const auto* pixels = s.CaptureReadbackPixels();
        const auto current = [&] {
            return !recording_state::Stopping(app) && s.Recorder() == recorder &&
                recorder->framePush == push && s.RecordingWindow() == window &&
                s.FrameStepPlayback() == frameStep && s.RecordingCompletionFlag() == flagPtr &&
                s.Renderer() == wrapper && wrapper->device == device &&
                s.CaptureRenderTarget() == target && s.CaptureSystemSurface() == system &&
                s.CaptureReadbackPixels() == pixels;
        };
        const auto result = recording_state::WaitForAck(push, flagPtr, current,
            [&] { return recording_state::PumpRecordingMessages(current); });
        if (result != recording_state::AckResult::Ready) {
            if (result != recording_state::AckResult::Cancelled && current()) {
                runtime_log::Write("RECORDING frame acknowledgement failed result=%d", static_cast<int>(result));
                FinishAviRecord(app);
            }
            return false;
        }
    }

    if (nativeVideo) {
        const bool read = imageSequence ? ReadD3D12CaptureSurface(app, *sysSlot, capW, capH, true) :
            ReadD3D12VideoFrame(app, s.CaptureReadbackPixels(), frameBytes);
        if (!read) {
            ReportNativeReadFailure(app);
            return false;
        }
        if (imageSequence) {
            if (!WriteSequenceFrame(app, *sysSlot)) return false;
            runtime_log::Trace("DX12 image sequence saved output=%d size=%dx%d", s.state.recordedFrameCount, capW, capH);
            return true;
        }
        if (!PushVideoFrame(app, push, recorder, frameBytes)) return false;
        PresentNativeVideoFrame(app, s.RecordingWindow(), s.CaptureReadbackPixels(), capW, capH);
        runtime_log::Trace("DX12 video encoded output=%d size=%dx%d", s.state.recordedFrameCount, capW, capH);
        return true;
    }

    // ---- Present + device-lost recovery (0x46E92C) ---------------------
    IDirect3DSurface9** backBuffer = &wrapper->backbufferSurface;  // +0x1D538
    if (*backBuffer == nullptr)
        device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO,
                              backBuffer);
    // TransparentFrameScope renders the export sample into an alpha target.
    // Copy that frame to the window back buffer before Present so the live
    // recording preview remains visible while PNG/MOV frames are captured.
    if (transparent && *backBuffer) {
        if (auto* preview = TransparentCaptureSurface(app)) {
            const HRESULT previewCopy = device->StretchRect(preview, nullptr,
                                                              *backBuffer, nullptr,
                                                              D3DTEXF_NONE);
            if (FAILED(previewCopy)) {
                s.frameRate.Begin();
                TraceRec("readback: preview StretchRect hr=%ld\n", static_cast<long>(previewCopy));
            }
        }
    }
    // The windowed preview is presented after readback. Presenting to the
    // default window here discards the rendered backbuffer and makes On12
    // switch away from the preview's swap chain on every sample.
    const HRESULT status = stereo3d || !s.RecordingWindow()
        ? legacy_mmd_plugin::Present(device, nullptr, nullptr, nullptr, nullptr)
        : device->TestCooperativeLevel();
    if (status == D3DERR_DEVICELOST || status == D3DERR_DEVICENOTRESET) {
        device_lost_wait::Wait(app, device, true);
        // Reset/cancel/resize can invalidate the surfaces and the rendered
        // sample. Do not advance recording; the next frame renders it again.
        return false;
    }
    // StereoActivationToggle (io_gaps.cpp) still works on the raw wrapper
    // bytes - hand it the object address unchanged.
    StereoActivationToggle(
        reinterpret_cast<unsigned char*>(wrapper), 1);           // 0x46EA49

    HRESULT stretch = 0;                                         // 0x46ED5D
    if (transparent) {
        auto* source = TransparentCaptureSurface(app);
        RECT rect{0, 0, capW, capH};
        stretch = source ? device->StretchRect(source, &rect, *rtSlot, &rect, D3DTEXF_NONE) : E_FAIL;
    } else if (stereo3d && s.AviStereoWidthMultiplier() == 2) {
        stretch = PackStereoFrame(device, *backBuffer, *rtSlot, outputW, outputH, fmt);
    } else {
        RECT rect{0, 0, capW, capH};
        stretch = device->StretchRect(*backBuffer, &rect, *rtSlot, &rect,
                                      D3DTEXF_LINEAR);
        if (stretch != 0)
            stretch = device->StretchRect(*backBuffer, &rect, *rtSlot,
                                          &rect, D3DTEXF_NONE);
    }
    if (stereo3d)
        StereoActivationToggle(
            reinterpret_cast<unsigned char*>(wrapper), 0);       // 0x46EDE4
    if (stretch != 0) {
        TraceRec("readback: StretchRect hr=%ld\n", (long)stretch);
        FinishAviRecord(app);                                          // 0x46EDEB
        return false;
    }

    if (imageSequence) return WriteSequenceFrame(app, *rtSlot);

    // ---- GPU -> system memory -> push buffer -> MMDxShow ----------------
    const HRESULT grtdHr = device->GetRenderTargetData(*rtSlot, *sysSlot);
    if (FAILED(grtdHr)) {
        TraceRec("readback: GetRenderTargetData hr=%ld\n",
                 (long)grtdHr);
        FinishAviRecord(app);                                          // 0x46EE2F
        return false;
    }
    D3DLOCKED_RECT locked;
    if (FAILED((*sysSlot)->LockRect(&locked, nullptr,
                                    D3DLOCK_READONLY))) {        // 0x46EE16
        TraceRec("readback: LockRect failed\n");
        FinishAviRecord(app);
        return false;
    }
    {
        const std::size_t rowBytes =
            static_cast<std::size_t>(capW) * 4;
        unsigned char* dst = static_cast<unsigned char*>(
                                 s.CaptureReadbackPixels()) +
                             (static_cast<std::size_t>(capH) - 1) *
                                 rowBytes;
        const unsigned char* src =
            static_cast<const unsigned char*>(locked.pBits);
        for (std::int32_t y = 0; y < capH; ++y) {                // 0x46EE81
            std::memcpy(dst, src, rowBytes);
            src += locked.Pitch;
            dst -= rowBytes;                                     // flip
        }
    }
    static LONG passCount = 0;
    if (++passCount <= 5 || passCount % 60 == 0)
        TraceRec("readback pass#%ld push=%p capW=%d capH=%d" "\n",
                 passCount, (void*)push, (int)capW, (int)capH);
    (*sysSlot)->UnlockRect();                                    // 0x46EECC
    return PushVideoFrame(app, push, recorder, frameBytes);
}

}  // namespace mikumikustudio
