#include "mikumikustudio/original_import.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "media_diagnostic_text.hpp"
// ===========================================================================
// VA 0x00418500 - LoadWaveFile       (original: sub_418500, 0x241 bytes)
// VA 0x004C2660 - WaveCtxReset       (original: sub_4C2660)
// VA 0x004C26F0 - WaveFindDataChunk  (original: sub_4C26F0)
// VA 0x004C2760 - WaveStartPlayback  (original: sub_4C2760)
// VA 0x004C2960 - WaveStreamRead     (original: sub_4C2960)
// VA 0x004C2C90 - WaveStreamFeed     (original: sub_4C2C90)
// VA 0x004C2F70 - WaveLoadFile       (original: sub_4C2F70)
// Playback runtime trio, NOT in this TU (see the note below the field map):
// 0x4C2CE0 WaveFeedThread / 0x4C34A0 WaveSeekAndFeed / 0x4C3530 WaveRestartAt.
// ===========================================================================
// The WAV open/play chain behind menu 0xCE ("load WAV file").
//
// 0x025C audio/timeline context object (reached as app+0xCC,
// app+0xCC (audioContext); ctor 0x4C2450, DirectSound init 0x4C2470 =
// now deferred until WaveStartPlayback below). Field map recovered from
// sub_4C2660/4C26F0/4C2760/4C2960/4C2F70:
//   +0x00/+0x04  waveform max/min byte arrays (malloc'd, +0x250 entries;
//                drawn by TimelineDrawTicks 0x4C2A00)
//   +0x08        timeline strip HDC
//   +0x0C        main HWND
//   +0x10        IDirectSound*
//   +0x14        IDirectSoundBuffer* (streaming buffer)
//   +0x18..+0x28 WAVEFORMATEX (tag@18, channels@1a, rate@1c, avgBytes@20,
//                blockAlign@24, bits@26, cbSize@28 = 0x12)
//   +0x2C        FILE* header-parse stream
//   +0x30        resolved wave path wchar_t[256]
//   +0x230       streaming buffer bytes (2 * nAvgBytesPerSec)
//   +0x234       _beginthread handle of the feed thread (0x4C34A0)
//   +0x238       'data' chunk size in bytes
//   +0x23C       write cursor (bytes fed from the data chunk)
//   +0x240       'data' chunk file offset (ftell after the size dword)
//   +0x244       CreateFileW read handle
//   +0x248       feed-thread stop flag (0 idle / 1 stop / 2 done)
//   +0x24C       feed-failure counter
//   +0x250       waveform column count
//   +0x254       English UI flag copy
//
// 0x418500 is __thiscall(app); the wave path is NOT a parameter - it reads
// app+0xD0 (kWcsWavpath), so this overload supersedes the old path-taking
// stub declaration (that twin has since been deleted from stubs.cpp; this
// file holds the only definition).
//
// Playback runtime trio - PORTED, but in src/app/subsystem_init.cpp (phase
// scaffolding cleanup TU), not here; do not re-port in this file or the link
// will see duplicate WaveSeekAndFeed/WaveRestartAt symbols:
//   0x4C2CE0  WaveFeedThread(void*) - the _beginthread proc: per-half Lock/
//             WaveStreamFeed/Unlock loop (half = 1 s = nAvgBytesPerSec) with
//             DSERR_BUFFERLOST -> Restore -> single Lock retry, a play-cursor
//             chase (GetCurrentPosition + Sleep(10) x10), stop-flag checks
//             and the Stop/Release/ctx+0x14=0/stopFlag=2/_endthread epilogue.
//   0x4C34A0  WaveSeekAndFeed(this, double t) - guard on the streaming buffer,
//             stopFlag/failureCount = 0, SetFilePointer(fileHandle,
//             dataOffset + (int)(avg*t) - (int)(avg*t)%nBlockAlign,
//             FILE_BEGIN), _beginthread(WaveFeedThread, 0, this) -> +0x234.
//   0x4C3530  WaveRestartAt(this, double t) (was Sub4C3530) - KillTimer(hwnd, 100),
//             CloseDataFile, WaveStartPlayback, buffer->SetVolume(ctx+0x258)
//             [IDirectSoundBuffer vtable slot 15; the 2026-09 audit note
//             "SetCurrentPosition" was wrong - confirmed against both the
//             x86 vtable offset 0x3C and the x64 twin slot +120], then
//             WaveSeekAndFeed(this, t), SetTimer(hwnd, 100, 33 ms, null).
// x64 twins (behavior basis): 0x7FF7CB4FAD40 / 0x7FF7CB4FAB80 /
// 0x7FF7CB4FAC20.  Call sites (already wired): WaveSeekAndFeed from
// src/app/playback_catchup.cpp and src/window/command_control_400.cpp
// (x86 0x46F383 / 0x4876CA, time = the +0x9E654 start-seconds float);
// WaveRestartAt (was Sub4C3530) from ui_frame_step.cpp StepFrame (covers x86
// 0x431296/0x431666),
// ui_editor_click.cpp (0x44A834) and ui_mouse_misc.cpp (0x44AEA8).
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/native_media.hpp"
#include <Windows.h>
#include <mmsystem.h>   // WAVEFORMATEX for dsound.h
#include <dsound.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <filesystem>

#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/ui_message.hpp"
#include "mikumikustudio/wave_audio_context.hpp"

namespace mikumikustudio {
namespace {

// Waveform-column constants.  x86 0x4C2F70 ran these as x87 doubles
// (0x531720 ~ 1/30, 0x52EAB0 = 13.0, 0x531718 = -390.0); the x64 twin
// sub_7FF7CB4FA380 uses .rdata FLOAT slots with the same magnitudes:
// 0x7FF7CB552C18 = 0x3D088889 (1/30f), 0x7FF7CB552C14 = 13.0f,
// 0x7FF7CB552C10 = 390.0f.  The port follows the x64 single-precision
// chain (behavior basis); 1.0f/30.0f folds to 0x3D088889 exactly.

// Diagnostic-only file trace under MIKUMIKUSTUDIO_TRACE_WAVE (CMake
// option MIKUMIKUSTUDIO_DIAG, default OFF); the OFF stubs keep the call
// sites valid and inline away to nothing.
#ifdef MIKUMIKUSTUDIO_DIAG
bool MIKUMIKUSTUDIO_WAVE_TRACE() { return getenv("MIKUMIKUSTUDIO_TRACE_WAVE") != nullptr; }
void WaveTrace(const char* fmt, ...) {
    FILE* tf = fopen(getenv("MIKUMIKUSTUDIO_TRACE_WAVE"), "a");
    if (!tf) return;
    va_list ap; va_start(ap, fmt);
    vfprintf(tf, fmt, ap);
    va_end(ap);
    fclose(tf);
}
#else
inline bool MIKUMIKUSTUDIO_WAVE_TRACE() { return false; }
inline void WaveTrace(const char*, ...) {}
#endif

bool EnsureAudioDevice(WaveAudioContext* audio) {
    if (audio->directSound != nullptr)
        return true;
#ifdef MIKUMIKUSTUDIO_DIAG
    // Preserve the sanitizer escape hatch for the DirectSound worker thread.
    if (std::getenv("MIKUMIKUSTUDIO_SKIP_DSOUND") != nullptr)
        return false;
#endif
    IDirectSound* device = nullptr;
    if (FAILED(DirectSoundCreate(nullptr, &device, nullptr)))
        return false;
    if (FAILED(device->SetCooperativeLevel(audio->mainWindow, DSSCL_PRIORITY))) {
        device->Release();
        return false;
    }
    // Publish only a usable device, so a failed import can retry later.
    audio->directSound = device;
    return true;
}

}  // namespace

// ---------------------------------------------------------------------------
// VA 0x004C2660 - WaveCtxReset: zero the four read-context fields.
// __thiscall(ctx); the tail (jmp) target of CloseDataFile (0x4C2680).
// ---------------------------------------------------------------------------
void WaveCtxReset(void* obj) {
    auto* audio = static_cast<WaveAudioContext*>(obj);
    // Deliberate hardening: the original's inline reset (0x14006B484..0x14006B4A4 in the
    // app-level LoadWaveFile) merely clears these four fields and closes nothing: the previous
    // WAV's FILE*, its CreateFileW handle, and its DirectSound streaming buffer are simply
    // dropped. CloseDataFile now closes all read resources and releases an idle
    // buffer, or waits for the active feed's own release. Cached PCM ownership
    // is retired only after those handles have closed.
    // Defect CB-07.
    if (audio->parseStream != nullptr || audio->feedThread != 0 ||
        audio->fileHandle != nullptr || audio->streamingBuffer != nullptr)
        CloseDataFile(audio);                   // 0x1400DA250 path: thread, FILE*, handle
    audio->parseStream = nullptr;               // 0x4C2662 (+0x2C)
    audio->feedThread = 0;                      // 0x4C2665 (+0x234)
    audio->streamingBuffer = nullptr;           // 0x4C266B (+0x14)
    audio->fileHandle = nullptr;                // 0x4C266E (+0x244)
    media::ReleaseAudio(audio);
}

void ClearWaveAudio(MMDApp* app) {
    auto* audio = app->Audio();
    if (audio != nullptr) {
        KillTimer(audio->mainWindow, 100);
        WaveCtxReset(audio);
        std::free(audio->waveformMax);
        std::free(audio->waveformMin);
        audio->waveformMax = audio->waveformMin = nullptr;
        audio->waveformColumns = 0;
        audio->path[0] = L'\0';
        if (audio->directSound != nullptr) {
            audio->directSound->Release();
            audio->directSound = nullptr;
        }
    }
    app->WavePath()[0] = L'\0';
    app->WaveEnabled() = 0;
    app->DirectSoundAvailable() = 0;
}

// ---------------------------------------------------------------------------
// VA 0x004C26F0 - WaveFindDataChunk(this, FILE*): scan the RIFF stream with
// getc() until the literal bytes 'd','a','t','a' are consumed, then fread
// the chunk size into ctx+0x238, reset the write cursor and record ftell()
// (the data-chunk file offset) in ctx+0x240.  No error checking in the
// original: a stream without a 'data' chunk spins forever on EOF (-1).
// ---------------------------------------------------------------------------
void WaveFindDataChunk(void* obj, FILE* stream) {
    auto* audio = static_cast<WaveAudioContext*>(obj);
    for (;;) {
        do {
        } while (getc(stream) != 'd');          // 0x4C26F8
        if (getc(stream) != 'a') continue;      // 0x4C2701
        if (getc(stream) != 't') continue;      // 0x4C270F
        if (getc(stream) != 'a') continue;      // 0x4C271D
        break;
    }
    std::fread(&audio->dataSize, 4, 1, stream);                    // 0x4C273C
    audio->readCursor = 0;                                        // 0x4C2742
    audio->dataOffset = static_cast<std::int32_t>(std::ftell(stream));
}

// ---------------------------------------------------------------------------
// VA 0x004C2960 - WaveStreamRead(this, buf, bytes): ReadFile at most `bytes`
// (clamped to the remaining data-chunk bytes) into buf, advance the write
// cursor and zero-fill the tail (0 for 16-bit, 0x80 for 8-bit silence).
// Returns 1 on a full read.
// ---------------------------------------------------------------------------
bool WaveStreamRead(void* obj, void* buf, int bytes) {
    auto* audio = static_cast<WaveAudioContext*>(obj);
    if (bytes <= 0)
        return true;
    const unsigned short bits = audio->format.wBitsPerSample;
    const unsigned char silenceByte = bits == 8 ? 0x80u : 0x00u;
    auto* dst = static_cast<unsigned char*>(buf);
    int remaining = bytes;
    if (audio->readCursor < 0) {
        const std::int64_t lead = -static_cast<std::int64_t>(audio->readCursor);
        const int pad = lead < remaining ? static_cast<int>(lead) : remaining;
        std::memset(dst, silenceByte, static_cast<size_t>(pad));
        audio->readCursor += pad;
        dst += pad;
        remaining -= pad;
        if (remaining == 0)
            return true;
    }
    const std::int32_t cursor = audio->readCursor;
    const std::int32_t size = audio->dataSize;
    std::int32_t toRead;                                   // 0x4C2975..0x4C2982
    if (cursor >= size)
        toRead = 0;
    else if (cursor + remaining < size)
        toRead = remaining;
    else
        toRead = size - cursor;
    DWORD got = 0;
    if (toRead > 0 && !ReadFile(audio->fileHandle, dst,
                                static_cast<DWORD>(toRead), &got, nullptr))       // 0x4C2996
        got = 0;
    audio->readCursor += static_cast<std::int32_t>(got);           // 0x4C29A0
    if (static_cast<std::int32_t>(got) >= remaining)
        return true;                                               // 0x4C29ED
    if (bits == 16 || bits == 8)                                   // 0x4C29B2
        std::memset(dst + got, silenceByte,
                    static_cast<size_t>(remaining - got));
    return false;
}

// ---------------------------------------------------------------------------
// VA 0x004C2C90 - WaveStreamFeed(this, buf, bytes, buf2, bytes2): read
// (buf, bytes) and then, when buf2 != 0, (buf2, bytes2); returns 0 on any
// short read.  注意：x64 sub_7FF7CB4FAC90 里并不自增 failureCount——计数统一
// 由调用方完成（装载循环 0x7FF7CB4FA755/0x7FF7CB4FA770、推流线程
// 0x7FF7CB4FAE1A/0x7FF7CB4FAF35，每回合至多 +1），这里保持纯读。
// ---------------------------------------------------------------------------
bool WaveStreamFeed(void* obj, void* buf, int bytes, void* buf2,
                    int bytes2) {
    auto* audio = static_cast<WaveAudioContext*>(obj);
    if (!WaveStreamRead(audio, buf, bytes))                        // 0x4C29C1
        return false;
    if (buf2 != nullptr) {                                         // 0x4C2CBB
        if (!WaveStreamRead(audio, buf2, bytes2))                  // 0x4C2CC5
            return false;
    }
    return true;                                                   // 0x4C2CCE
}

// ---------------------------------------------------------------------------
// VA 0x004C2F70 - WaveLoadFile(this, path, paths): the actual WAV load.
//   1. CloseDataFile if a parse stream is open; zero the format block.
//   2. ResolveUserFilePath(paths, path) -> wcscpy_s into ctx+0x30.
//   3. fopen(path, "r"); RIFF/'PCM tag == 1' checks; WAVEFORMATEX field
//      reads; WaveFindDataChunk; CreateFileW + SetFilePointer(data offset);
//      fclose.
//   4. Build the waveform min/max display arrays (ctx+0x00/+0x04,
//      ctx+0x250 entries) by streaming the whole file through the scratch
//      buffer, one column per `colBytes` bytes.
// Returns 1 on success (the message boxes report the failure paths).
// ---------------------------------------------------------------------------
bool WaveLoadFile(void* obj, const wchar_t* path,
                  PathResolutionWorkspace& paths) {
    auto* audio = static_cast<WaveAudioContext*>(obj);
    HWND hwnd = audio->mainWindow;
    const unsigned char language = audio->englishUI;

#if MMD_ORIGINAL_PROFILE
    if (!original_import::Reference(path, hwnd, language)) return false;
    ResolveUserFilePath(paths, path);
    if (!original_import::Reference(paths.resolvedPath, hwnd, language)) return false;
#endif

    if (audio->parseStream != nullptr || audio->fileHandle != nullptr ||
        audio->feedThread != 0 || audio->streamingBuffer != nullptr)
        CloseDataFile(audio);                                      // 0x4C2680
    std::memset(&audio->format, 0, sizeof audio->format);           // 0x4C2FA0

#if !MMD_ORIGINAL_PROFILE
    // A PMM may already have resolved this file through its own directory
    // or a confirmed relocation. Do not substitute an installation copy
    // merely because the absolute name contains "UserFile".
    if (std::filesystem::path(path).is_absolute() &&
        GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) {
        if (wcslen(path) >= kPathFieldCapacity) return false;
        if (path != paths.resolvedPath)
            wcscpy_s(paths.resolvedPath, kPathFieldCapacity, path);
    } else {
        ResolveUserFilePath(paths, path);
    }
#endif
    std::wstring playable, error;
    if (!media::PrepareAudio(audio, paths.resolvedPath, playable, error)) {
        const auto message = media_diagnostic::Text(language, error);
        ShowUiMessageBox(g_Block, hwnd, message.c_str(),
            UiText3(language, L"音声読込", L"Audio import", L"音频导入"), MB_OK | MB_ICONERROR);
        return false;
    }
    if (playable.size() >= 0x100) {
        media::ReleaseAudio(audio);
        ShowUiMessageBox(g_Block, hwnd, UiText3(language,
            L"音声キャッシュのパスが長すぎます。",
            L"Audio cache path is too long.",
            L"音频缓存路径过长。"),
            UiText3(language, L"音声読込", L"Audio import", L"音频导入"), MB_OK | MB_ICONERROR);
        return false;
    }
    wcscpy_s(audio->path, 0x100, playable.c_str());

    FILE*& stream = audio->parseStream;
    _wfopen_s(&stream, audio->path, L"rb");                         // 0x50801A
    if (stream == nullptr) {                                       // 0x4C2FDE
        ShowUiMessageBox(g_Block, hwnd,
            UiText3(language, L"WAVEファイルが見つかりません", L"Cannot find Wave file!!", L"找不到 WAVE 音频文件。"),
            UiText3(language, L"WAVE読込", L"open wave", L"打开音频文件"), MB_OK);
        return false;                                              // 0x4C3489
    }

    char riff[4] = {};
    std::fread(riff, 4, 1, stream);                                // 0x4C3017
    bool pcm = riff[0] == 'R' && riff[1] == 'I' &&                 // 0x4C301F
               riff[2] == 'F' && riff[3] == 'F';
    if (pcm) {
        std::fseek(stream, 0x10, SEEK_CUR);                        // 0x4C3052
        unsigned short tag = 0;
        std::fread(&tag, 2, 1, stream);                            // 0x4C3063
        pcm = tag == 1;                                            // 0x4C306B
    }
    if (!pcm) {
        // 0x4C3455: "This is not WAVE(PCM) file" (0x5316F0/0x5316D0),
        // caption "WAVE" (0x53170C)
        ShowUiMessageBox(g_Block, hwnd,
            UiText3(language, L"WAVE(PCM)ファイルではありません", L"This is not WAVE(PCM) file",
                L"此文件不是有效的 WAVE (PCM) 音频文件。"), L"WAVE", MB_OK);
        return false;                                              // 0x4C3489
    }

    std::memset(&audio->format, 0, sizeof audio->format);           // 0x4C3081
    audio->format.wFormatTag = WAVE_FORMAT_PCM;                     // 0x4C309A
    audio->format.cbSize = 0x12;                                    // 0x4C30A0
    std::fread(&audio->format.nChannels, 2, 1, stream);             // 0x4C30A6
    std::fread(&audio->format.nSamplesPerSec, 4, 1, stream);        // 0x4C30B6
    std::fread(&audio->format.nAvgBytesPerSec, 4, 1, stream);
    std::fread(&audio->format.nBlockAlign, 2, 1, stream);
    std::fread(&audio->format.wBitsPerSample, 2, 1, stream);        // 0x4C30EE
    WaveFindDataChunk(audio, stream);                               // 0x4C30F6

    audio->bufferBytes = static_cast<std::int32_t>(
        audio->format.nAvgBytesPerSec * 2);                         // 0x4C310C
    // Deliberate hardening: the original compares the CreateFileW result against zero
    // at 0x1400DA595 and again at 0x1400DAAE3, meaning the failure value
    // INVALID_HANDLE_VALUE (-1) is treated as success, and SetFilePointer then runs on
    // the invalid handle.  This port tests INVALID_HANDLE_VALUE and skips
    // SetFilePointer on failure; the parse stream is still closed, and the function
    // still returns false, as the original intended.
    // Defect CB-09.
    HANDLE file = CreateFileW(audio->path,
                              GENERIC_READ, 1, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                              nullptr);                            // 0x4C311C
    audio->fileHandle = file;                                      // 0x4C312E
    if (file != INVALID_HANDLE_VALUE)
        SetFilePointer(file, audio->dataOffset, nullptr,
                       FILE_BEGIN);                                    // 0x4C3134
    std::fclose(stream);                                           // 0x4C313D
    stream = nullptr;
    if (file == INVALID_HANDLE_VALUE)                                           // 0x4C3145
        return false;                                              // 0x4C347F

    free(audio->waveformMax);                                      // 0x4C3158
    free(audio->waveformMin);                                      // 0x4C3167

    // bytes per waveform column: (int)(avgBytes * (1/30) / 13 / blockAlign)
    // then * blockAlign.  x64 0x7FF7CB4FA61E..0x7FF7CB4FA64A: avg is read
    // as a dword, ZERO-extended into rax and cvtsi2ss'd (the x86 fild +
    // 2^32 fixup collapses to the zero extension), then mulss 1/30f,
    // divss 13.0f, divss (float)blockAlign, cvttss2si, integer imul.
    const float avgF = static_cast<float>(
        static_cast<std::uint32_t>(audio->format.nAvgBytesPerSec));
    const int blockAlign = audio->format.nBlockAlign;
    const int colUnits = static_cast<int>(
        avgF * (1.0f / 30.0f) / 13.0f / static_cast<float>(blockAlign));
    const int colBytes = colUnits * blockAlign;

    // Deliberate hardening: the original computes colBytes at 0x1400DA61A..0x1400DA64A
    // and divides by it at 0x1400DA671 without a zero test, so a header whose
    // nAvgBytesPerSec and nBlockAlign combine to colBytes == 0 triggers an integer
    // divide-by-zero; the same header also makes the column loop divide by
    // nBlockAlign. The port abandons the waveform build for that input and leaves
    // the display arrays empty. Input with a non-zero colBytes is unaffected.
    // Defect CB-03.
    if (colBytes == 0) {
        audio->waveformColumns = 0;
        audio->waveformMax = nullptr;
        audio->waveformMin = nullptr;
        return true;
    }

    unsigned char* scratch = static_cast<unsigned char*>(malloc(colBytes));
    memset(scratch, 0, static_cast<size_t>(colBytes));              // 0x4C31BE

    std::int32_t columns =
        audio->dataSize / colBytes + 1;                             // 0x4C31C5
    // Deliberate hardening: the original sign-extends this quotient (movsxd at
    // 0x1400DA676) and passes it directly to malloc/memset. The only range check,
    // cmp [rsi+0x280], 0 with jle at 0x1400DA6E0, guards the loop entry after both
    // allocations. A data-chunk size with the high bit set therefore reaches malloc
    // as a negative count and memset as a huge size, and neither allocation result is
    // checked. The port clamps the count to zero and drops both display arrays when
    // an allocation fails.
    // Defect CB-04.
    if (columns < 0)
        columns = 0;
    audio->waveformColumns = columns;                              // 0x4C31CB
    unsigned char* arrMax = nullptr;
    unsigned char* arrMin = nullptr;
    if (columns > 0) {
        arrMax = static_cast<unsigned char*>(malloc(static_cast<size_t>(columns)));
        arrMin = static_cast<unsigned char*>(malloc(static_cast<size_t>(columns)));
        if (arrMax == nullptr || arrMin == nullptr) {
            free(arrMax);
            free(arrMin);
            arrMax = nullptr;
            arrMin = nullptr;
            columns = 0;
            audio->waveformColumns = 0;
        } else {
            memset(arrMax, 0, static_cast<size_t>(columns));
            memset(arrMin, 0, static_cast<size_t>(columns));
        }
    }
    audio->waveformMax = arrMax;                                   // 0x4C31E0
    audio->waveformMin = arrMin;                                   // 0x4C31FD

    // channel stride 0x4C3208: mono -> (blockAlign != 1), else
    // (blockAlign != 2) + 2  (0/1 = 8/16-bit mono, 2/3 = 8/16-bit stereo).
    const unsigned short channels = audio->format.nChannels;
    const int k = channels == 1 ? (blockAlign != 1 ? 1 : 0)
                                : (blockAlign != 2 ? 3 : 2);

    if (columns > 0) {                                             // 0x4C323C
        int i = 0;                                                 // 0x4C3238
        int bytesSoFar = 0;                                        // ebp
        do {
            // x64 0x7FF7CB4FA715..0x7FF7CB4FA745, all single precision:
            // t = (int)((i / 390.0f) * avgF)  [movd/cvtdq2ss i, divss
            // 390.0f, cvtsi2ss zero-extended avg, mulss, cvttss2si r64];
            // skip = (unsigned)(t - bytesSoFar) / (unsigned)blockAlign.
            // (x86 computed avg * (i / -390.0) in double and negated -
            // algebraically identical, IEEE sign-symmetric.)
            const float d = static_cast<float>(
                static_cast<std::uint32_t>(audio->format.nAvgBytesPerSec));
            const int t = static_cast<int>(
                (static_cast<float>(i) / 390.0f) * d);
            const unsigned skipBlocks =
                static_cast<unsigned>(t - bytesSoFar) /
                static_cast<unsigned>(blockAlign);                 // 0x4C32AA
            if (static_cast<int>(skipBlocks) > 0) {                // 0x4C32B0
                const int skip = blockAlign * static_cast<int>(skipBlocks);
                // x64 0x7FF7CB4FA74C/0x7FF7CB4FA755：skip 段读失败同样
                // 自增 failureCount，不因是跳过段而不计。
                if (!WaveStreamFeed(audio, scratch, skip, nullptr, 0))  // 0x4C32C1
                    ++audio->failureCount;                         // 0x7FF7CB4FA755
                bytesSoFar += skip;                                // 0x4C32C6
            }
            const bool ok =
                WaveStreamFeed(audio, scratch, colBytes, nullptr, 0); // 0x4C32D4
            if (!ok)                                               // 0x7FF7CB4FA770
                ++audio->failureCount;
            bytesSoFar += colBytes;                                // 0x4C32D9

            int maxV = 0, minV = 0;                                // 0x4C32DF
            for (int off = 0; off < colBytes; off += blockAlign) { // 0x4C3300
                int sampleL, sampleR;
                if (k == 3) {          // 16-bit stereo 0x4C3309
                    sampleL = (static_cast<signed char>(scratch[off + 1]) << 8) +
                         static_cast<signed char>(scratch[off]);
                    sampleR = (static_cast<signed char>(scratch[off + 3]) << 8) +
                         static_cast<signed char>(scratch[off + 2]);
                } else if (k == 2) {   // 8-bit stereo 0x4C334D
                    sampleL = static_cast<signed char>(scratch[off]);
                    sampleR = static_cast<signed char>(scratch[off + 1]);
                } else if (k == 1) {   // 16-bit mono 0x4C3379
                    sampleL = (static_cast<signed char>(scratch[off + 1]) << 8) +
                         static_cast<signed char>(scratch[off]);
                    sampleR = sampleL;
                } else {               // 8-bit mono 0x4C3389
                    sampleL = static_cast<signed char>(scratch[off]);
                    sampleR = sampleL;
                }
                if (maxV < sampleL) maxV = sampleL;                          // 0x4C33260x4C3326
                if (minV > sampleL) minV = sampleL;
                if (maxV < sampleR) maxV = sampleR;
                if (minV > sampleR) minV = sampleR;
            }
            // 0x4C33AF..0x4C33F6: value*25, >>7 (8-bit modes k==0/k==2) or
            // >>15 (16-bit k==1/k==3), + 25; max -> ctx+0x00 array, min ->
            // ctx+0x04 array.  The 0x4C3242 flag is (k==2)|(k==0), NOT a
            // blockAlign test.
            const int shift = (k == 0 || k == 2) ? 7 : 15;
            arrMax[i] = static_cast<unsigned char>(
                (maxV * 0x19 >> shift) + 0x19);
            arrMin[i] = static_cast<unsigned char>(
                (minV * 0x19 >> shift) + 0x19);
            if (!ok)                                                // 0x4C33F9
                break;
            ++i;                                                    // 0x4C3400
        } while (i < audio->waveformColumns);
    }
    free(scratch);                                                  // 0x4C3413
    return true;                                                    // 0x4C341F
}

// ---------------------------------------------------------------------------
// VA 0x004C2760 - WaveStartPlayback(this): re-parse the header from the
// path at ctx+0x30 and (re)create the 2-second streaming DirectSound
// buffer.  The feed thread itself is spawned by WaveSeekAndFeed (real body in
// src/app/subsystem_init.cpp); neither the x86 original (ret at 0x4C2955)
// nor the x64 twin 0x7FF7CB4FA930 spawns it from here.
// ---------------------------------------------------------------------------
bool WaveStartPlayback(void* obj) {
    auto* audio = static_cast<WaveAudioContext*>(obj);
    if (audio->path[0] == L'\0')
        return false;
    FILE*& stream = audio->parseStream;
    if (stream != nullptr || audio->fileHandle != nullptr ||
        audio->feedThread != 0 || audio->streamingBuffer != nullptr)
        CloseDataFile(audio);

    std::memset(&audio->format, 0, sizeof audio->format);            // 0x4C2782
    _wfopen_s(&stream, audio->path, L"rb");                          // 0x4C27DC
    if (stream == nullptr)                                          // 0x4C27E6
        return false;
    {
        char riff[8] = {};                                          // 0x4C27F8
        std::fread(riff, 4, 1, stream);                             // result unchecked
        std::fseek(stream, 0x10, SEEK_CUR);                         // 0x4C2804
        std::fread(riff, 2, 1, stream);   // dummy: consume wFormatTag
        std::memset(&audio->format, 0, sizeof audio->format);        // 0x4C281A
        audio->format.wFormatTag = WAVE_FORMAT_PCM;                 // 0x4C2836
        audio->format.cbSize = 0x12;                                // 0x4C283B
        std::fread(&audio->format.nChannels, 2, 1, stream);
        std::fread(&audio->format.nSamplesPerSec, 4, 1, stream);
        std::fread(&audio->format.nAvgBytesPerSec, 4, 1, stream);
        std::fread(&audio->format.nBlockAlign, 2, 1, stream);
        std::fread(&audio->format.wBitsPerSample, 2, 1, stream);
    }
    WaveFindDataChunk(audio, stream);                               // 0x4C2895

    const std::int32_t bufBytes = static_cast<std::int32_t>(
        audio->format.nAvgBytesPerSec * 2);                         // 0x4C28A8
    audio->bufferBytes = bufBytes;                                  // 0x4C28B0
    // Deliberate hardening: the original compares the CreateFileW result against zero
    // at 0x1400DA595 and again at 0x1400DAAE3, meaning the failure value
    // INVALID_HANDLE_VALUE (-1) is treated as success, and SetFilePointer then runs on
    // the invalid handle.  This port tests INVALID_HANDLE_VALUE and skips
    // SetFilePointer on failure; the parse stream is still closed, and the function
    // still returns false, as the original intended.
    // Defect CB-09.
    HANDLE file = CreateFileW(audio->path,
                              GENERIC_READ, 1, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL,
                              nullptr);                             // 0x4C28BF
    audio->fileHandle = file;                                      // 0x4C28D1
    if (file != INVALID_HANDLE_VALUE)
        SetFilePointer(file, audio->dataOffset, nullptr,
                       FILE_BEGIN);                                     // 0x4C28D7
    std::fclose(stream);                                            // 0x4C28E0
    stream = nullptr;                                               // 0x4C28EF
    if (file == INVALID_HANDLE_VALUE)                                            // 0x4C28E8
        return false;

    if (!EnsureAudioDevice(audio)) {
        CloseHandle(audio->fileHandle);
        audio->fileHandle = nullptr;
        return false;
    }

    DSBUFFERDESC desc = {};                                         // 0x4C27C4..
    desc.dwSize = sizeof(desc);                                     // 0x24
    desc.dwFlags = 0x81E0;
    desc.dwBufferBytes = static_cast<DWORD>(bufBytes);
    desc.lpwfxFormat = &audio->format;                              // ctx+0x18
    IDirectSound*& dsound = audio->directSound;
    IDirectSoundBuffer*& buffer = audio->streamingBuffer;
    const HRESULT csbHr = dsound->CreateSoundBuffer(&desc, &buffer,
                                                     nullptr);      // 0x4C290B
    if (MIKUMIKUSTUDIO_WAVE_TRACE())
        WaveTrace("CSB hr=%08lx ds=%p tag=%02x%02x ch=%02x%02x "
                  "rate=%08lx avg=%08lx align=%04x bits=%04x cb=%04x "
                  "bytes=%lu\n",
                  (unsigned long)csbHr, (void*)dsound,
                  reinterpret_cast<unsigned char*>(&audio->format)[0],
                  reinterpret_cast<unsigned char*>(&audio->format)[1],
                  reinterpret_cast<unsigned char*>(&audio->format)[2],
                  reinterpret_cast<unsigned char*>(&audio->format)[3],
                  (unsigned long)audio->format.nSamplesPerSec,
                  (unsigned long)audio->format.nAvgBytesPerSec,
                  (unsigned)audio->format.nBlockAlign,
                  (unsigned)audio->format.wBitsPerSample,
                  (unsigned)audio->format.cbSize,
                  (unsigned long)desc.dwBufferBytes);
    if (FAILED(csbHr)) {  // 0x4C290B
        buffer = nullptr;                                           // 0x4C2915
        if (stream != nullptr) {                                    // 0x4C2911
            std::fclose(stream);
            stream = nullptr;
        }
        return false;                                               // 0x4C292F
    }
    return true;                                                    // 0x4C294B
}

// ---------------------------------------------------------------------------
// VA 0x00418500 - LoadWaveFile(this=app).  Menu 0xCE tail (0x487890) and
// the PMM v2 loader (0x456C5F) / drop-file flow reach it after storing the
// chosen path at app+0xD0.
// ---------------------------------------------------------------------------
void LoadWaveFile(MMDApp* app) {
    auto& s = *app;
    HWND hwnd = static_cast<HWND>(s.Hwnd());

    auto* audio = s.Audio();                                      // app+0xCC
    unsigned char* ctx = reinterpret_cast<unsigned char*>(audio);
    WaveCtxReset(ctx);                                              // 0x4C2660
    // Menu, drop-file and PMM imports converge here. Empty projects never
    // create a device, and malformed/missing files fail before doing so.
    bool ok = s.WavePath()[0] != L'\0' &&
        WaveLoadFile(ctx, s.WavePath(), app->PathWorkspace());
    if (ok) {
        ok = WaveStartPlayback(ctx);
        s.DirectSoundAvailable() = audio->directSound != nullptr ? 1 : 0;
        if (!ok)
            ShowUiMessage(app, hwnd, UiMessage::DirectSoundError, MB_OK);
    }

    if (!ok) {                                                      // 0x41857F
        WaveCtxReset(audio);
        audio->path[0] = L'\0';
        s.WaveEnabled() = 0;                                        // 0x41858C
#if !MMD_ORIGINAL_PROFILE
        s.AudioStartFrame() = 0;
#endif
        swprintf_s(s.WavePath(), 0x100, L"");                       // 0x507499
        // blank the timeline strip (hdc = app+0x2E0) 0x41859A..0x418667
        HDC hdc = s.TimelineDC();
        HPEN white = CreatePen(PS_SOLID, 1, 0xFFFFFF);
        HBRUSH brush = CreateSolidBrush(0xFFFFFF);
        HGDIOBJ oldPen = SelectObject(hdc, white);
        HGDIOBJ oldBrush = SelectObject(hdc, brush);
        Rectangle(hdc, 0, 0, 0xEF, 0x31);
        SelectObject(hdc, oldPen);
        SelectObject(hdc, oldBrush);
        DeleteObject(white);
        DeleteObject(brush);
        HPEN black = CreatePen(PS_SOLID, 1, 0);
        HGDIOBJ oldPen2 = SelectObject(hdc, black);
        MoveToEx(hdc, 0, 0x19, nullptr);
        LineTo(hdc, 0xEF, 0x19);
        SelectObject(hdc, oldPen2);
        DeleteObject(black);
        RECT rect = TimelineRulerDamage(app);
        InvalidateRect(hwnd, &rect, FALSE);
        return;
    }

    wcscpy_s(s.WavePath(), 0x100, media::AudioSource(audio));
    s.WaveEnabled() = 1;                                            // 0x4186DD
    TimelineDrawTicks(s.TimelineStartFrame(), s.SidebarWidth());
    RECT rect = TimelineRulerDamage(app);
    InvalidateRect(hwnd, &rect, FALSE);
    PanelPaint(app);                                                // 0x414610
    SetFrameNormalized(s.FrameNormalization());                     // 0x4C2B80
}

}  // namespace mikumikustudio
