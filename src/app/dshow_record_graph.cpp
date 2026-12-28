// ===========================================================================
// DirectShow AVI recording cluster (originals 0x00408F20..0x00409A80).
// ===========================================================================
// All of these are methods of the 0x6C-byte recorder object allocated by
// 0x466D20 and stored at app+0xA06C0 (kPtrSub06c).  Member map (dword index /
// byte offset), reconstructed from 0x409A80/0x409730/0x409320:
//
//   [0]  /0x00  selected compressor IBaseFilter (bound from the video-
//               compressor category by 0x409170/0x409730 via IMoniker)
//   [1]  /0x04  IAMVfwCompressDialogs on the compressor
//               (IID D8D715A3-6E5E-11D0-B3F0-00AA003761C5 @0x53CDC0)
//   [2]  /0x08  compressor state blob (malloc'd by 0x4092A0)
//   [3]  /0x0C  IGraphBuilder
//   [4]  /0x10  MMDxShow source filter (CLSID 2F1713B8-... @0x529848)
//   [5]  /0x14  SampleGrabber filter
//   [6]  /0x18  AVI mux (from ICaptureGraphBuilder2::SetOutputFileName)
//   [7]  /0x1C  file writer (same call)
//   [8]  /0x20  source output pin      [9]  /0x24 grabber input pin
//   [10] /0x28  grabber output pin     [11] /0x2C compressor input pin
//   [12] /0x30  compressor output pin  [13] /0x34 mux video input pin
//   [16] /0x40  mux audio input pin (2nd free pin)
//   [17] /0x44  IMediaControl (IID 56A868B1 @0x53CE80)
//   [18] /0x48  wave source filter     [19] /0x4C wave source output pin
//   [20] /0x50  audio SampleGrabber    [21] /0x54 its input pin
//   [22] /0x58  its output pin
//   [23] /0x5C  IMediaEvent (IID 56A868B6 @0x53CE70)
//   [24] /0x60  compressor state size (bytes)
//   [25] /0x64  selected codec index (combo row minus the "AVI Raw" row)
//   [26] /0x68  MMDxShow frame-push interface (IID ECFAB031-... @0x529980)
//
// Bodies in this file:
//   0x004095D0 FindPinDShow      - enum-pins finder (dir match, skip count)
//   0x004096D0 FindInputPin      - wrapper, PINDIR_INPUT
//   0x00409700 FindOutputPin     - wrapper, PINDIR_OUTPUT
//   0x00409170 BindSelectedCompressor - moniker walk + BindToObject +
//                                      IAMVfwCompressDialogs QI
//   0x00408F20 FillCodecCombo    - codec combo fill (FriendlyName, SJIS)
//   0x00409730 RebindCodecOnComboChange - codec bind on combo change
//   0x004092A0 ShowCodecConfigDialog - codec config dialog + state capture
//   0x00409A80 BuildRecordingGraph - full recording graph build
//
// Vtable-slot notes pinned against the original disassembly:
//   * IMoniker is IPersistStream-derived, so BindToObject lands at slot 8
//     (+0x20) and BindToStorage at slot 9 (+0x24) - 0x409279 / 0x408F20.
//   * IAMVfwCompressDialogs: slot 3 ShowDialog, slot 6 SendDriverMessage
//     (+0x18).  The codec state travels as SendDriverMessage(0x5000=GET,
//     buf, size) / (0x5001=SET, buf, size) - 0x4092A0 and the 0x409A80 tail
//     at 0x40A4E8.
//   * IAMStreamControl (36B73881 @0x53CDF0): StartAt slot 3, StopAt slot 4 -
//     the audio branch bounds the recording with StopAt(seconds*1e7).
//   * IMediaEvent (IDispatch-derived): GetEvent slot 8, FreeEventParams
//     slot 12; IMediaControl: Run slot 7, Stop slot 9 (see 0x409320 in
//     shutdown_cleanup.cpp).
// =========================================================================//
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "mikumikustudio/wic_mov_recorder.hpp"
#include <Windows.h>
#include <objbase.h>
#include <dshow.h>   // strmif/control/uuids: graph, capture builder, mux cfg
#include <ocidl.h>   // IPropertyBag (moniker BindToStorage for FriendlyName)

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/recording_output_path.hpp"
#include "mikumikustudio/dshow_recorder.hpp"
#include "mikumikustudio/mf_h264_recorder.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/wave_audio_context.hpp"
#include "mmdxshow.hpp"
#include "video_pixels.hpp"

namespace mikumikustudio {

namespace {

std::mutex gAudioDelayMutex;
std::unordered_map<DShowRecorder*, std::uint64_t> gPendingAudioDelay;
std::unordered_map<DShowRecorder*, std::wstring> gAudioTempFiles;

std::uint64_t TakePendingRecordingAudioDelay(DShowRecorder* rec) {
    if (rec == nullptr) return 0;
    std::lock_guard<std::mutex> lock(gAudioDelayMutex);
    const auto found = gPendingAudioDelay.find(rec);
    if (found == gPendingAudioDelay.end()) return 0;
    const std::uint64_t samples = found->second;
    gPendingAudioDelay.erase(found);
    return samples;
}

bool WriteAll(HANDLE file, const void* data, DWORD bytes) {
    const auto* ptr = static_cast<const BYTE*>(data);
    DWORD remaining = bytes;
    while (remaining > 0) {
        DWORD written = 0;
        if (!WriteFile(file, ptr, remaining, &written, nullptr) || written == 0)
            return false;
        ptr += written;
        remaining -= written;
    }
    return true;
}

bool CreateSilencePrependedWavTempFile(const WaveAudioContext& audio,
                                       std::uint64_t leadingSilenceSamples,
                                       std::uint64_t activeSamples,
                                       std::wstring& outPath) {
    outPath.clear();
    if (audio.format.wFormatTag != WAVE_FORMAT_PCM ||
        audio.format.nChannels == 0 || audio.format.nSamplesPerSec == 0 ||
        audio.format.nBlockAlign == 0 || audio.format.wBitsPerSample == 0 ||
        audio.path[0] == L'\0' || audio.dataOffset < 0 || audio.dataSize < 0)
        return false;

    const std::uint64_t blockAlign = audio.format.nBlockAlign;
    const std::uint64_t availableSamples =
        static_cast<std::uint64_t>(audio.dataSize) / blockAlign;
    const std::uint64_t copySamples = std::min(activeSamples, availableSamples);
    if (leadingSilenceSamples > (std::numeric_limits<std::uint64_t>::max)() / blockAlign ||
        copySamples > (std::numeric_limits<std::uint64_t>::max)() / blockAlign)
        return false;
    const std::uint64_t silenceBytes = leadingSilenceSamples * blockAlign;
    const std::uint64_t copyBytes = copySamples * blockAlign;
    if (silenceBytes > (std::numeric_limits<std::uint32_t>::max)() ||
        copyBytes > (std::numeric_limits<std::uint32_t>::max)() - silenceBytes)
        return false;
    const std::uint32_t dataBytes = static_cast<std::uint32_t>(silenceBytes + copyBytes);
    if (dataBytes > (std::numeric_limits<std::uint32_t>::max)() - 36u)
        return false;
    const std::uint32_t riffSize = 36u + dataBytes;

    wchar_t tempDir[MAX_PATH] = {};
    const DWORD dirLen = GetTempPathW(MAX_PATH, tempDir);
    if (dirLen == 0 || dirLen >= MAX_PATH)
        return false;
    wchar_t tempFile[MAX_PATH] = {};
    if (GetTempFileNameW(tempDir, L"mma", 0, tempFile) == 0)
        return false;

    HANDLE src = CreateFileW(audio.path, GENERIC_READ, FILE_SHARE_READ, nullptr,
                             OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (src == INVALID_HANDLE_VALUE) {
        DeleteFileW(tempFile);
        return false;
    }
    LARGE_INTEGER offset{};
    offset.QuadPart = audio.dataOffset;
    if (!SetFilePointerEx(src, offset, nullptr, FILE_BEGIN)) {
        CloseHandle(src);
        DeleteFileW(tempFile);
        return false;
    }

    HANDLE dst = CreateFileW(tempFile, GENERIC_WRITE, 0, nullptr,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (dst == INVALID_HANDLE_VALUE) {
        CloseHandle(src);
        DeleteFileW(tempFile);
        return false;
    }

    bool ok = true;
    const std::uint32_t fmtSize = 16u;
    const PCMWAVEFORMAT pcm = {
        {audio.format.wFormatTag, audio.format.nChannels,
         audio.format.nSamplesPerSec, audio.format.nAvgBytesPerSec,
         audio.format.nBlockAlign},
        audio.format.wBitsPerSample
    };
    ok = ok && WriteAll(dst, "RIFF", 4) && WriteAll(dst, &riffSize, 4) &&
         WriteAll(dst, "WAVE", 4) && WriteAll(dst, "fmt ", 4) &&
         WriteAll(dst, &fmtSize, 4) && WriteAll(dst, &pcm, 16) &&
         WriteAll(dst, "data", 4) && WriteAll(dst, &dataBytes, 4);

    if (ok) {
        constexpr DWORD kChunkBytes = 65536u;
        std::unique_ptr<BYTE[]> buf(new (std::nothrow) BYTE[kChunkBytes]);
        if (!buf) {
            ok = false;
        } else {
            const BYTE silenceByte = audio.format.wBitsPerSample == 8 ? 0x80 : 0x00;
            std::memset(buf.get(), silenceByte, kChunkBytes);
            std::uint64_t remainingSilence = silenceBytes;
            while (ok && remainingSilence > 0) {
                const DWORD chunk = static_cast<DWORD>(
                    std::min<std::uint64_t>(remainingSilence, kChunkBytes));
                ok = WriteAll(dst, buf.get(), chunk);
                remainingSilence -= chunk;
            }
            std::uint64_t remainingCopy = copyBytes;
            while (ok && remainingCopy > 0) {
                const DWORD chunk = static_cast<DWORD>(
                    std::min<std::uint64_t>(remainingCopy, kChunkBytes));
                DWORD read = 0;
                if (!ReadFile(src, buf.get(), chunk, &read, nullptr) || read == 0) {
                    ok = false;
                    break;
                }
                ok = WriteAll(dst, buf.get(), read);
                remainingCopy -= read;
            }
        }
    }

    CloseHandle(src);
    CloseHandle(dst);
    if (!ok) {
        DeleteFileW(tempFile);
        return false;
    }
    outPath = tempFile;
    return true;
}

HRESULT CreateEmbeddedPushSource(IBaseFilter** filter) {
    if (filter == nullptr)
        return E_POINTER;
    *filter = nullptr;
    HRESULT hr = E_FAIL;
    CUnknown* object = MMDxShow_NewPushSourceDIBSq(nullptr, &hr);
    if (object == nullptr || FAILED(hr))
        return FAILED(hr) ? hr : E_OUTOFMEMORY;
    auto* unknown = static_cast<INonDelegatingUnknown*>(object);
    unknown->NonDelegatingAddRef();
    hr = unknown->NonDelegatingQueryInterface(IID_IBaseFilter,
                                               reinterpret_cast<void**>(filter));
    unknown->NonDelegatingRelease();
    return hr;
}

// ---- GUIDs pinned from the original .rdata -------------------------------
// 0x529980: MMDxShow frame-push interface (ECFAB031-...)
const GUID kIidPushSource = {
    0xecfab031, 0x72ba, 0x4120, {0xb9, 0xf7, 0x8a, 0x3d, 0x5f, 0xd3, 0x8d, 0xec}};
// 0x53CEE0: preferred capture subtype, including for codecs that preserve alpha.
const GUID kSubtypeArgb32 = {
    0x773c9ac0, 0x3274, 0x11d0, {0xb7, 0x24, 0x00, 0xaa, 0x00, 0x6c, 0x1a, 0x01}};
// 0x53CE50: SampleGrabber CLSID (qedit.h is not shipped with modern SDKs,
// so the CLSID/IID are pinned here instead).
const GUID kClsidSampleGrabber = {
    0xc1f400a0, 0x3f08, 0x11d3, {0x9f, 0x0b, 0x00, 0x60, 0x08, 0x03, 0x9e, 0x37}};
const IID kIidISampleGrabber = {
    0x6b652fff, 0x11fe, 0x4fce, {0x92, 0xad, 0x02, 0x66, 0xb5, 0xd7, 0xc7, 0x8f}};

// ---- helpers (same conventions as shutdown_cleanup.cpp) -------------------
template <typename T>
void ReleaseCom(T*& object) {
    if (object != nullptr) {
        object->Release();
        object = nullptr;
    }
}

// Port-added message for an AVI compressor that cannot be bound.  The original
// build fell back to raw AVI here and replaced the previous output, so the
// export now stops before the mux and the writer exist.  Columns follow
// kUiJapanese / kUiEnglish / kUiChinese like the other recording messages; the
// English sentence is the fixed regression-contract text.
const wchar_t* SelectedCompressorUnavailableText(unsigned char uiLanguage) {
    if (uiLanguage == kUiChinese)
        return L"所选的 AVI 编码器不可用。请选择其他编码器后重试。";
    if (uiLanguage == kUiJapanese)
        return L"選択した AVI コンプレッサーは使用できません。"
               L"別のコーデックを選択して、もう一度お試しください。";
    return L"The selected AVI compressor is unavailable. "
           L"Select another codec and retry.";
}

void DeleteEnumeratedMediaType(AM_MEDIA_TYPE* type) {
    MMDxShow_FreeMediaType(type);
    CoTaskMemFree(type);
}

using EnumeratedMediaType = std::unique_ptr<AM_MEDIA_TYPE, decltype(&DeleteEnumeratedMediaType)>;

EnumeratedMediaType SelectCompressorInput(IPin* source, IPin* compressor) {
    EnumeratedMediaType type(nullptr, DeleteEnumeratedMediaType);
    IEnumMediaTypes* types = nullptr;
    if (!source || !compressor || FAILED(source->EnumMediaTypes(&types)))
        return type;
    AM_MEDIA_TYPE* preferred = nullptr;
    const HRESULT hr = types->Next(1, &preferred, nullptr);
    types->Release();
    type.reset(preferred);
    if (hr == S_OK && type && type->subtype == kSubtypeArgb32 &&
        type->pbFormat && type->cbFormat == sizeof(VIDEOINFOHEADER)) {
        if (compressor->QueryAccept(type.get()) == S_OK) return type;
        auto& header = *reinterpret_cast<VIDEOINFOHEADER*>(type->pbFormat);
        const auto original = header;
        const GUID choices[] = {MEDIASUBTYPE_RGB32, MEDIASUBTYPE_RGB24,
            dshow_pixels::Subtype(dshow_pixels::yuy2), dshow_pixels::Subtype(dshow_pixels::nv12),
            dshow_pixels::Subtype(dshow_pixels::yv24), dshow_pixels::Subtype(dshow_pixels::p210),
            dshow_pixels::Subtype(dshow_pixels::p010),dshow_pixels::Subtype(dshow_pixels::b64a)};
        for (const auto& choice : choices) {
            header = original;
            if (dshow_pixels::Format(*type,choice) && compressor->QueryAccept(type.get()) == S_OK)
                return type;
        }
    }
    type.reset();
    return type;
}

// IAMVfwCompressDialogs raw slots (slot 3 / slot 6).
// qedit.h is not shipped with modern SDKs (see the CLSID pin above), so the
// SampleGrabber interface is declared here in the canonical qedit.h slot
// order (SetMediaType = slot 4, exactly the slot the original hits).
struct ISampleGrabberCB;
MIDL_INTERFACE("6B652FFF-11FE-4FCE-92AD-0266B5D7C78F")
ISampleGrabber : public IUnknown {
public:
    virtual HRESULT STDMETHODCALLTYPE SetOneShot(BOOL bOneShot) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetMediaType(
        const AM_MEDIA_TYPE* pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetConnectedMediaType(
        AM_MEDIA_TYPE* pType) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetBufferSamples(BOOL bBufferThem) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentBuffer(LONG* pBufferSize,
                                                       LONG* pBuffer) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetCurrentSample(
        IMediaSample** ppSample) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetCallback(
        ISampleGrabberCB* pCallback, LONG WhichMethodToCallback) = 0;
};

// ---- JP message strings (byte-exact Shift-JIS from .rdata) ----------------
#include "dshow_record_graph_jp.inc"

}  // namespace

// ===========================================================================
// VA 0x004095D0 - FindPinDShow  (original: sub_4095D0, __stdcall)
// ===========================================================================
// HRESULT FindPin(IBaseFilter* filter, PIN_DIRECTION dir, int skip, IPin** out)
// Enumerates the filter's pins; the pin whose QueryDirection matches `dir`
// after skipping `skip` matches lands in *out (AddRef'ed by Next, NOT
// released on success).  *out is pre-nulled; E_POINTER for a null filter,
// E_FAIL when the enumeration runs dry (the original returns the failure
// through EBX across the release tail - the port spells it out).
// =========================================================================//
HRESULT FindPinDShow(IBaseFilter* filter, int dir, int skip, IPin** outPin) {
    if (filter == nullptr)
        return 0x80004003;                                       // E_POINTER
    *outPin = nullptr;
    IEnumPins* enumPins = nullptr;
    HRESULT hr = filter->EnumPins(&enumPins);
    if (hr < 0)
        return hr;
    HRESULT result = 0x80004005;                                 // E_FAIL
    IPin* pin = nullptr;
    ULONG fetched = 0;
    if (enumPins->Next(1, &pin, &fetched) == 0) {
        for (;;) {
            PIN_DIRECTION d = static_cast<PIN_DIRECTION>(3);
            pin->QueryDirection(&d);                            // 0x409640
            if (d == dir) {
                if (skip == 0) {
                    *outPin = pin;                               // 0x409698
                    result = 0;
                    break;
                }
                --skip;
            }
            pin->Release();                                      // 0x409666
            if (enumPins->Next(1, &pin, &fetched) != 0)
                break;
        }
    }
    enumPins->Release();
    return result;
}

// ===========================================================================
// VA 0x004096D0 - FindInputPin / VA 0x00409700 - FindOutputPin
// (originals: sub_4096D0 / sub_409700, __thiscall - `this` unused)
// ===========================================================================
// Wrappers returning the pin directly (the original's EAX carries the out
// slot, not the HRESULT; callers store it unconditionally).
// =========================================================================//
IPin* FindInputPin(DShowRecorder* /*rec*/, IBaseFilter* filter, int skip) {
    IPin* pin = nullptr;
    FindPinDShow(filter, 0 /*PINDIR_INPUT*/, skip, &pin);
    return pin;
}

IPin* FindOutputPin(DShowRecorder* /*rec*/, IBaseFilter* filter, int skip) {
    IPin* pin = nullptr;
    FindPinDShow(filter, 1 /*PINDIR_OUTPUT*/, skip, &pin);
    return pin;
}

// ===========================================================================
// VA 0x00409170 - BindSelectedCompressor  (original: sub_409170, __thiscall)
// ===========================================================================
// Releases this[0]/this[1], walks the video-compressor moniker enumeration
// skipping this[25] entries, BindToObject's the moniker into this[0]
// (IID_IBaseFilter) and QIs IAMVfwCompressDialogs into this[1].  Every path
// releases the moniker/enumerator/devEnum and leaves this[0] null when the
// bind fails; the success path releases them too (the original left them
// dangling, see "port-added" below).
// =========================================================================//
static void BindCompressor(DShowRecorder* rec, bool* bt709) {
    ReleaseCom(rec->compressor);
    ReleaseCom(rec->compressorDialogs);
    int idx = rec->selectedCodec;

    ICreateDevEnum* devEnum = nullptr;
    if (CoCreateInstance(CLSID_SystemDeviceEnum, nullptr,
                         CLSCTX_INPROC_SERVER, IID_ICreateDevEnum,
                         reinterpret_cast<void**>(&devEnum)) < 0 ||
        devEnum == nullptr)
        return;
    IEnumMoniker* enumMon = nullptr;
    // Port-added hardening: the original never checks the CreateClassEnumerator
    // HRESULT (0x14000A92D falls straight through to the Reset at 0x14000A930),
    // so it has no failure branch and releases nothing here. This null check and
    // the devEnum->Release() just below it both deviate from the original
    // intentionally.
    // Defect AB-01.
    if (devEnum->CreateClassEnumerator(CLSID_VideoCompressorCategory,
                                       &enumMon, 0) < 0 ||
        enumMon == nullptr) {
        devEnum->Release();
        return;
    }
    enumMon->Reset();                                            // 0x4091E0
    IMoniker* mon = nullptr;
    ULONG fetched = 0;
    enumMon->Next(1, &mon, &fetched);
    while (mon != nullptr) {                                     // 0x40920C
        if (idx == 0)
            break;                                               // 0x409210
        --idx;
        mon->Release();
        mon = nullptr;
        enumMon->Next(1, &mon, &fetched);
    }
    if (mon != nullptr) {
        // Port-added: a failed BindToObject must leave this[0] null so the
        // caller can report the missing encoder instead of recording raw AVI.
        if (bt709) {
            IPropertyBag* bag = nullptr;
            if (SUCCEEDED(mon->BindToStorage(nullptr,nullptr,IID_IPropertyBag,reinterpret_cast<void**>(&bag)))) {
                VARIANT name{}; name.vt=VT_BSTR;
                if (SUCCEEDED(bag->Read(L"FriendlyName",&name,nullptr)) && name.vt==VT_BSTR && name.bstrVal)
                    *bt709 = wcsstr(name.bstrVal,L"709") != nullptr;
                VariantClear(&name);
                bag->Release();
            }
        }
        const HRESULT hr = mon->BindToObject(
            nullptr, nullptr, IID_IBaseFilter,
            reinterpret_cast<void**>(&rec->compressor));
        if (SUCCEEDED(hr) && rec->compressor != nullptr)
            rec->compressor->QueryInterface(
                IID_IAMVfwCompressDialogs,
                reinterpret_cast<void**>(&rec->compressorDialogs));
        else
            ReleaseCom(rec->compressor);
        mon->Release();
    }
    enumMon->Release();
    devEnum->Release();
}

// ===========================================================================
// VA 0x00408F20 - FillCodecCombo: codec combo fill
// (was Sub408F20; original: sub_408F20, method of the recorder object)
// ===========================================================================
// Clears the combo (CB_RESETCONTENT), walks the video-compressor category,
// BindToStorage -> IPropertyBag -> Read(L"FriendlyName"), converts the BSTR
// to Shift-JIS (WideCharToMultiByte CP 3) and CB_ADDSTRINGs it, then appends
// the uncompressed row ("AVI Raw" EN / the odd wide literal "*g'W.~" JP -
// byte-exact from 0x529880) and CB_SETCURSELs it.  Returns the "AVI Raw"
// row index (saved by the dialog to app+0xA0CD8).
// =========================================================================//
void BindSelectedCompressor(DShowRecorder* rec) { BindCompressor(rec,nullptr); }

int FillCodecCombo(DShowRecorder* rec, HWND hCombo, char english) {
    SendMessageA(hCombo, CB_RESETCONTENT, 0, 0);
#if MMD_ORIGINAL_PROFILE
    const auto selectRaw = [&]() {
        const LRESULT row = SendMessageW(hCombo, CB_ADDSTRING, 0,
            reinterpret_cast<LPARAM>(L"AVI Raw"));
        SendMessageW(hCombo, CB_SETITEMDATA, row, -1);
        SendMessageW(hCombo, CB_SETCURSEL, row, 0);
        if (rec) rec->selectedCodec = -1;
        return static_cast<int>(row);
    };
#else
    const int builtInRow = static_cast<int>(SendMessageW(
        hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(english
            ? L"Windows Media Foundation H.264 (MP4)"
            : L"Windows Media Foundation H.264（MP4）")));
    SendMessageW(hCombo, CB_SETITEMDATA, builtInRow, kBuiltInH264Codec);
    SendMessageW(hCombo, CB_SETCURSEL, builtInRow, 0);
    if (rec != nullptr)
        rec->selectedCodec = kBuiltInH264Codec;
    const std::vector<std::wstring> mfEncoders = EnumerateH264Encoders();
    std::wstring systemRowName = english
        ? L"System H.264 auto (MP4, " : L"系统自动 H.264（MP4，";
    systemRowName += std::to_wstring(mfEncoders.size());
    systemRowName += english ? L" encoders: " : L" 个编码器：";
    for (std::size_t i = 0; i < mfEncoders.size(); ++i) {
        if (i != 0) systemRowName += L", ";
        systemRowName += mfEncoders[i];
    }
    systemRowName += L")";
    const int systemRow = static_cast<int>(SendMessageW(
        hCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(systemRowName.c_str())));
    SendMessageW(hCombo, CB_SETITEMDATA, systemRow, kSystemH264Codec);
    const int pngRow = static_cast<int>(SendMessageW(hCombo, CB_ADDSTRING, 0,
        reinterpret_cast<LPARAM>(english == 1 ? L"PNG (transparent MOV)" : L"PNG（透明 MOV）")));
    SendMessageW(hCombo, CB_SETITEMDATA, pngRow, kNativePngMovCodec);
#endif
    ICreateDevEnum* devEnum = nullptr;
    if (CoCreateInstance(CLSID_SystemDeviceEnum, nullptr,
                         CLSCTX_INPROC_SERVER, IID_ICreateDevEnum,
                         reinterpret_cast<void**>(&devEnum)) < 0) {
        MessageBoxW(hCombo,
            UiText3(static_cast<unsigned char>(english),
                L"システム列挙子の作成に失敗しました。",
                L"Failed to create system enumerator",
                L"创建系统设备枚举器失败。"),
            L"DirectShow", 0);
#if MMD_ORIGINAL_PROFILE
        return selectRaw();
#else
        return builtInRow;
#endif
    }
    IEnumMoniker* enumMon = nullptr;
    // Deliberate hardening: the original checks only the HRESULT (0x14000A1AE
    // test eax, eax with the 0x14000A1B0 jns) and reaches the Reset at
    // 0x14000A1DD using whatever the out-parameter holds, so an empty
    // compressor category (S_FALSE with a NULL enumerator) dereferences null.
    // The original's own null check lies after the walk (0x14000A3C9) and
    // cannot prevent it. The port folds the NULL case into the failure path
    // and skips the walk.
    // Defect AB-01.
    if (devEnum->CreateClassEnumerator(CLSID_VideoCompressorCategory,
                                       &enumMon, 0) < 0 ||
        enumMon == nullptr) {
        MessageBoxW(hCombo,
            UiText3(static_cast<unsigned char>(english),
                L"クラス列挙子の作成に失敗しました。",
                L"Failed to create class enumerator",
                L"创建类别枚举器失败。"),
            L"DirectShow", 0);
        devEnum->Release();
#if MMD_ORIGINAL_PROFILE
        return selectRaw();
#else
        return builtInRow;
#endif
    }
    enumMon->Reset();                                            // 0x4091E4 tail
    IMoniker* mon = nullptr;
    ULONG fetched = 0;
    int monikerIndex = 0;
    enumMon->Next(1, &mon, &fetched);
    while (mon != nullptr) {
        IPropertyBag* bag = nullptr;
        if (mon->BindToStorage(nullptr, nullptr, IID_IPropertyBag,
                               reinterpret_cast<void**>(&bag)) >= 0) {
            VARIANT var;
            var.vt = VT_BSTR;
            var.bstrVal = nullptr;                               // v22[0]=8
            if (bag->Read(L"FriendlyName", &var, nullptr) == 0) {
                const int len = WideCharToMultiByte(
                    3 /*CP_SHIFT_JIS*/, 0, var.bstrVal, -1, nullptr, 0,
                    nullptr, nullptr);
                char* name = static_cast<char*>(std::malloc(len));
                WideCharToMultiByte(
                    3, 0, var.bstrVal, lstrlenW(var.bstrVal) + 1, name, len,
                    nullptr, nullptr);
                const LRESULT row = SendMessageA(hCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(name));
                SendMessageW(hCombo, CB_SETITEMDATA, row,
                             static_cast<LPARAM>(monikerIndex));
                std::free(name);
                SysFreeString(var.bstrVal);
            }
            if (bag != nullptr)
                bag->Release();
        }
        mon->Release();
        ++monikerIndex;
        mon = nullptr;
        enumMon->Next(1, &mon, &fetched);
    }
#if MMD_ORIGINAL_PROFILE
    enumMon->Release();
    devEnum->Release();
    return selectRaw();
#else
    LRESULT index;
    if (english)
        index = SendMessageA(hCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>("AVI Raw"));
    else
        index = SendMessageW(hCombo, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(L"*g'W.~"));
    SendMessageW(hCombo, CB_SETITEMDATA, index, -1);
    SendMessageW(hCombo, CB_SETCURSEL, builtInRow, 0);
    if (rec != nullptr)
        rec->selectedCodec = kBuiltInH264Codec;
    enumMon->Release();
    devEnum->Release();
    return builtInRow;
#endif
}

// ===========================================================================
// VA 0x00409730 - RebindCodecOnComboChange: codec bind on combo change
// (was Sub409730; original: sub_409730, __thiscall)
// ===========================================================================
// sel = new combo row.  Tears down [0]/[11]/[1]/[8]/[4]/[3], rebuilds a bare
// graph + MMDxShow source, seeds the source with a 10x10 ARGB config, then
// re-walks the compressor monikers to `sel`.  BindToObject must succeed and
// ShowDialog(4, hButton) (the codec's own test dialog) must return 0; on
// success the "test" button is enabled, the compressor joins the graph as
// "Compressor" and a trial source->compressor connection runs.  Failure
// disables the button (bind failure also shows the EN/JP message).
// =========================================================================//
void RebindCodecOnComboChange(DShowRecorder* rec, int sel, HWND hButton,
                              char english) {
#if MMD_ORIGINAL_PROFILE
    if (sel < -1) sel = -1;
#endif
    if (sel < 0 || sel == kNativePngMovCodec) {
        if (rec->compressorState != nullptr) {
            std::free(rec->compressorState);
            rec->compressorState = nullptr;
        }
        ReleaseCom(rec->compressor);
        ReleaseCom(rec->compressorInput);
        ReleaseCom(rec->compressorDialogs);
        ReleaseCom(rec->sourceOutput);
        ReleaseCom(rec->videoSource);
        ReleaseCom(rec->graph);
        rec->selectedCodec = sel;
        // The MF encoders share one real setting: average H.264 bitrate.
        // AVI Raw (-1) has no encoder controls.
        EnableWindow(hButton, sel == kBuiltInH264Codec ||
                               sel == kSystemH264Codec);
        return;
    }
    rec->selectedCodec = sel;
    rec->compressorStateSize = 0;
    ReleaseCom(rec->compressor);
    ReleaseCom(rec->compressorInput);
    ReleaseCom(rec->compressorDialogs);
    ReleaseCom(rec->sourceOutput);
    ReleaseCom(rec->videoSource);
    ReleaseCom(rec->graph);

    CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
                     IID_IGraphBuilder, reinterpret_cast<void**>(&rec->graph));
    CreateEmbeddedPushSource(&rec->videoSource);
    IGraphBuilder* graph = rec->graph;
    IBaseFilter* source = rec->videoSource;
    if (graph != nullptr && source != nullptr)
        graph->AddFilter(source, L"File Source");
    rec->sourceOutput = FindOutputPin(rec, source, 0);

    IPushSource* push = nullptr;
    if (source != nullptr)
        source->QueryInterface(kIidPushSource,
                               reinterpret_cast<void**>(&push));   // 0x409FE3
    if (push != nullptr) {
        // 0x409730's 10x10 ARGB probe config (40 bytes: 0x28/10/10/
        // 0x00200001/0/400) at a nominal 30 fps.
        BITMAPINFOHEADER cfg = {};
        cfg.biSize = sizeof(cfg);        // 40 (0x28)
        cfg.biWidth = 10;
        cfg.biHeight = 10;
        cfg.biPlanes = 1;                // packed: 0x00200001
        cfg.biBitCount = 32;             // (BI_RGB ARGB)
        cfg.biCompression = BI_RGB;      // 0
        cfg.biSizeImage = 400;           // 10*10*4
        push->SetBitmapInfo(&cfg, sizeof(cfg), 30.0f);             // SetBitmapInfo
        push->Release();
    }

    // ---- compressor moniker walk to `sel` (shared shape with 0x409170) ----
    ICreateDevEnum* devEnum = nullptr;
    CoCreateInstance(CLSID_SystemDeviceEnum, nullptr, CLSCTX_INPROC_SERVER,
                     IID_ICreateDevEnum, reinterpret_cast<void**>(&devEnum));
    IEnumMoniker* enumMon = nullptr;
    if (devEnum != nullptr)
        devEnum->CreateClassEnumerator(CLSID_VideoCompressorCategory,
                                       &enumMon, 0);
    IMoniker* mon = nullptr;
    ULONG fetched = 0;
    if (enumMon != nullptr) {
        enumMon->Reset();
        enumMon->Next(1, &mon, &fetched);
    }
    while (mon != nullptr && sel != 0) {
        --sel;
        mon->Release();
        mon = nullptr;
        enumMon->Next(1, &mon, &fetched);
    }
    if (mon != nullptr) {
        if (mon->BindToObject(nullptr, nullptr, IID_IBaseFilter,
                              reinterpret_cast<void**>(&rec->compressor)) >= 0) {
            IBaseFilter* comp = rec->compressor;
            IAMVfwCompressDialogs* vfw = nullptr;
            if (comp != nullptr &&
                comp->QueryInterface(IID_IAMVfwCompressDialogs,
                                     reinterpret_cast<void**>(&vfw)) >= 0 &&
                vfw != nullptr) {
                rec->compressorDialogs = vfw;
                if (vfw->ShowDialog(4, hButton) == 0) {
                    EnableWindow(hButton, TRUE);
                    if (graph != nullptr && comp != nullptr)
                        graph->AddFilter(comp, L"Compressor");
                    rec->compressorInput = FindInputPin(rec, comp, 0);
                    if (graph != nullptr)
                        graph->Connect(
                            rec->sourceOutput, rec->compressorInput);
                    if (enumMon != nullptr)
                        enumMon->Release();
                    if (devEnum != nullptr)
                        devEnum->Release();
                    return;
                }
                vfw->Release();
                rec->compressorDialogs = nullptr;
            }
        } else {
            MessageBoxW(hButton,
                UiText3(static_cast<unsigned char>(english),
                    L"このコーデックは DirectShow では使用できません。",
                    L"This codec cannot be used in DirectShow.",
                    L"此编解码器无法在 DirectShow 中使用。"),
                L"DirectShow", 0);
        }
    }
    EnableWindow(hButton, FALSE);                                // 0x4092D0
    if (enumMon != nullptr)
        enumMon->Release();
    if (devEnum != nullptr)
        devEnum->Release();
}

// ===========================================================================
// VA 0x004092A0 - ShowCodecConfigDialog: codec config dialog + state capture
// (was Sub4092A0; original: sub_4092A0, __thiscall)
// ===========================================================================
// Frees the previous state blob, shows the codec's own config dialog
// (ShowDialog(1, hDlg)), then queries the driver for its settings blob via
// SendDriverMessage(0x5000, ...) - size first (kept in this[24]), then the
// zero-initialized buffer (kept in this[2]).  0x409A80 re-applies it with
// SendDriverMessage(0x5001, ...) before recording.
// =========================================================================//
void ShowCodecConfigDialog(DShowRecorder* rec, HWND hDlg) {
    if (rec->compressorState != nullptr) {
        std::free(rec->compressorState);
        rec->compressorState = nullptr;
    }
    IAMVfwCompressDialogs* vfw = rec->compressorDialogs;
    if (vfw == nullptr)
        return;  // port-side guard (original would fault)
    vfw->ShowDialog(1, hDlg);                                    // 0x4092A9
    long size = vfw->SendDriverMessage(0x5000, 0, 0);
    rec->compressorStateSize = static_cast<std::int32_t>(size);
    if (size > 0) {
        void* blob = std::malloc(static_cast<std::size_t>(size));
        rec->compressorState = blob;
        std::memset(blob, 0, static_cast<std::size_t>(size));
        vfw->SendDriverMessage(
            0x5000,
            static_cast<long>(reinterpret_cast<UINT_PTR>(blob)),
            size);
    }
}

// ===========================================================================
// VA 0x00409A80 - BuildRecordingGraph: the recording graph builder
// (was Sub409A80; original: sub_409A80, __thiscall)
// ===========================================================================
// Full build order (each failure shows its EN/JP "DirectShow" MessageBox,
// tears the graph down through 0x409320 and returns false):
//   1. release [11]/[8]/[4]/[3]; a non-negative selectedCodec re-binds the
//      compressor (0x409170) and a failed bind stops the export; the raw row
//      (-1) drops any stale compressor
//   2. FilterGraph -> [3]; MMDxShow source -> [4]; AddFilter "File Source"
//   3. IPushSource QI -> [26]; GetRate must be >= 1.02 or "dll is too old";
//      SetBitmapInfo(recStruct, 40, fps)
//   4. Add the compressor, then configure the SampleGrabber for the capture
//      subtype accepted by the compressor (ARGB32 preferred)
//   5. CaptureGraphBuilder2: SetFiltergraph + SetOutputFileName(Avi,
//      outPath, -> [6] mux, [7] writer)
//   6. pin web through 0x4096D0/0x409700;
//      Connect source->grabber(+->compressor)->mux; re-apply the codec state
//      blob (SendDriverMessage 0x5001) when this[24] > 0
//   7. wave branch: AddSourceFilter "Source" -> [18], audio grabber -> [20],
//      mux 2nd input [16]; IAMStreamControl StartAt/StopAt(seconds*1e7);
//      IConfigAviMux::SetMasterStream(1)
//   8. IMediaFilter::SetSyncSource(NULL); IConfigInterleaving put_Mode(2) +
//      put_InterleaveTimes(1s/0.75s)
//   9. IMediaEvent -> [23], IMediaControl -> [17], Run
// =========================================================================//
void SetPendingRecordingAudioDelay(DShowRecorder* rec,
                                   std::uint64_t leadingSilenceSamples) {
    if (rec == nullptr) return;
    std::lock_guard<std::mutex> lock(gAudioDelayMutex);
    if (leadingSilenceSamples == 0)
        gPendingAudioDelay.erase(rec);
    else
        gPendingAudioDelay[rec] = leadingSilenceSamples;
}

void CleanupPendingRecordingAudioTempFile(DShowRecorder* rec) {
    if (rec == nullptr) return;
    std::wstring path;
    {
        std::lock_guard<std::mutex> lock(gAudioDelayMutex);
        const auto found = gAudioTempFiles.find(rec);
        if (found == gAudioTempFiles.end()) return;
        path = std::move(found->second);
        gAudioTempFiles.erase(found);
    }
    if (!path.empty())
        DeleteFileW(path.c_str());
}

bool BuildRecordingGraph(DShowRecorder* rec, HWND hwnd, unsigned char english,
                         void* outPath,
               void* config, float fps, std::uint32_t forceArgb,
               std::uint32_t averageBitrate,
               std::uint64_t audioStartSample, std::uint64_t audioSampleCount,
               const WaveAudioContext* audio,
               unsigned char uiLanguage, const recording_output_path::Selection* approved) {
    const std::uint64_t leadingSilenceSamples = TakePendingRecordingAudioDelay(rec);
    CleanupPendingRecordingAudioTempFile(rec);
#if MMD_ORIGINAL_PROFILE
    if (rec->selectedCodec < -1) {
        MessageBoxW(hwnd, UiText3(uiLanguage,
            L"この MMD 9.32 プロファイルは AVI 出力のみ対応しています。",
            L"This MMD 9.32 profile supports AVI output only.",
            L"当前 MMD 9.32 配置仅支持 AVI 输出。"),
            UiText3(uiLanguage, L"AVI 出力", L"AVI export", L"AVI 导出"), MB_OK | MB_ICONERROR);
        return false;
    }
#else
    if (rec->selectedCodec == kNativePngMovCodec) {
        const auto* output = static_cast<const std::int32_t*>(config);
        std::wstring error;
        bool destinationChanged = false;
        if (StartPngMovRecording(rec, static_cast<const wchar_t*>(outPath), output[1], output[2], fps,
                                 error, approved, &destinationChanged))
            return true;
        if (destinationChanged) {
            recording_output_path::ReportChangedSelection(hwnd, approved->path.c_str(), uiLanguage);
            return false;
        }
        MessageBoxW(hwnd, error.c_str(),
                    UiText3(uiLanguage, L"MOV 出力", L"MOV export", L"MOV 导出"), MB_OK | MB_ICONERROR);
        return false;
    }
    if (rec->selectedCodec == kBuiltInH264Codec ||
        rec->selectedCodec == kSystemH264Codec) {
        const auto* output = static_cast<const std::int32_t*>(config);
        const auto width = output[1];
        const auto height = output[2];
        bool destinationChanged = false;
        SetPendingH264AudioLeadingSilenceSamples(rec, leadingSilenceSamples);
        const bool started = StartBuiltInH264Recording(rec, static_cast<const wchar_t*>(outPath),
                                      width, height, fps, audio,
                                      rec->selectedCodec == kSystemH264Codec,
                                      averageBitrate,
                                      hwnd, uiLanguage, approved, &destinationChanged);
        SetPendingH264AudioLeadingSilenceSamples(rec, 0);
        if (started)
            return true;
        if (destinationChanged) {
            recording_output_path::ReportChangedSelection(hwnd, approved->path.c_str(), uiLanguage);
            return false;
        }
        MessageBoxW(hwnd, UiText3(uiLanguage,
            L"MP4/H.264 エンコードを開始できません。Media Foundation エンコーダー、音声形式、出力先パスを確認してください。",
            L"Could not start MP4/H.264 encoding. Check the installed Media Foundation encoders, audio format, and output path.",
            L"无法启动 MP4/H.264 编码。请检查 Media Foundation 编码器、音轨格式和输出路径。"),
            UiText3(uiLanguage, L"MP4 出力", L"MP4 export", L"MP4 导出"), MB_OK | MB_ICONERROR);
        return false;
    }
#endif
    ReleaseCom(rec->compressorInput);
    ReleaseCom(rec->sourceOutput);
    ReleaseCom(rec->videoSource);
    ReleaseCom(rec->graph);
    // Only the raw row (selectedCodec == -1) is uncompressed output here;
    // every non-negative value names a video-compressor moniker.  Bind it
    // before the mux and the writer create the output file, so an encoder
    // that is missing or can no longer be bound fails the export instead of
    // silently replacing the previous file with a raw AVI.
    bool bt709 = false;
    if (rec->selectedCodec >= 0) {
        BindCompressor(rec,&bt709);                             // 0x409B3E
        if (rec->compressor == nullptr) {
            MessageBoxW(hwnd, SelectedCompressorUnavailableText(uiLanguage),
                        L"DirectShow", MB_OK | MB_ICONERROR);
            return false;
        }
    } else {
        // A compressor left over from an earlier selection must never take
        // part in a raw recording.
        ReleaseCom(rec->compressor);
        ReleaseCom(rec->compressorDialogs);
    }

    // 1: filter graph + MMDxShow source
    CoCreateInstance(CLSID_FilterGraph, nullptr, CLSCTX_INPROC_SERVER,
                     IID_IGraphBuilder, reinterpret_cast<void**>(&rec->graph));
    IGraphBuilder* graph = rec->graph;
    if (graph == nullptr) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"フィルターグラフの作成に失敗しました。",
                L"failed create a filter graph",
                L"创建滤镜图失败。"),
            L"DirectShow", 0);
        return false;
    }
    CreateEmbeddedPushSource(&rec->videoSource);
    IBaseFilter* source = rec->videoSource;
    if (source == nullptr) {
        MessageBoxW(hwnd, UiText3(uiLanguage,
            L"内蔵映像フレームソースを作成できませんでした。",
            L"Failed to create the embedded video capture source.",
            L"无法创建内置视频帧源。"),
            UiText3(uiLanguage, L"動画出力", L"Video export", L"视频导出"), MB_OK | MB_ICONERROR);
        TeardownDShowGraph(rec);
        return false;
    }
    if (graph->AddFilter(source, L"File Source") < 0) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"DIB Sequential ソースフィルターをグラフに追加できませんでした。",
                L"Could not add DIB Sequential source filter to the graph.",
                L"无法将 DIB Sequential 源滤镜添加到滤镜图。"),
            L"DirectShow", 0);
        TeardownDShowGraph(rec);
        return false;
    }

    // 2: frame-push handshake
    IPushSource* push = nullptr;
    if (source->QueryInterface(kIidPushSource,
                               reinterpret_cast<void**>(&push)) < 0) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"DIB Sequential ソースフィルターインターフェースを取得できませんでした。",
                L"Could not get DIB Sequential source filter interface.",
                L"无法获取 DIB Sequential 源滤镜接口。"),
            L"DirectShow", 0);
        TeardownDShowGraph(rec);
        return false;
    }
    static_cast<CPushSourceDIBSq*>(source)->m_pPin->m_yuvBt709 = bt709;
    rec->framePush = push;
    float ver = 0.0f;
    HRESULT hr = push->GetRate(&ver);                            // GetRate
    if (ver < 1.02f || hr < 0) {
        MessageBoxW(hwnd, UiText3(uiLanguage,
            L"内蔵映像キャプチャインターフェースを使用できません。",
            L"The embedded video capture interface is unavailable.",
            L"内置视频帧源接口不可用。"),
            UiText3(uiLanguage, L"動画出力", L"Video export", L"视频导出"), MB_OK | MB_ICONERROR);
        TeardownDShowGraph(rec);
        return false;
    }
    hr = push->SetBitmapInfo(config, 40, fps);
    if (FAILED(hr)) {
        MessageBoxW(hwnd, UiText3(uiLanguage,
            L"映像フレームソースを設定できません。フレームレートと空きメモリを確認してください。",
            L"Could not configure the video frame source. Check the frame rate and available memory.",
            L"无法配置视频帧源，请检查帧率和可用内存。"),
            UiText3(uiLanguage, L"動画出力", L"Video export", L"视频导出"), MB_OK | MB_ICONERROR);
        TeardownDShowGraph(rec);
        return false;
    }

    IBaseFilter* comp = rec->compressor;
    if (comp != nullptr && graph->AddFilter(comp, L"Compressor") < 0) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"選択した圧縮フィルターをグラフに追加できませんでした。",
                L"Could not add selected compressor to the graph.",
                L"无法将所选压缩器添加到滤镜图。"),
            L"DirectShow", 0);
        TeardownDShowGraph(rec);
        return false;
    }
    rec->sourceOutput = FindOutputPin(rec, source, 0);
    if (comp != nullptr)
        rec->compressorInput = FindInputPin(rec, comp, 0);
    const auto compressorType = SelectCompressorInput(rec->sourceOutput, rec->compressorInput);

    // 3: SampleGrabber with the video media type
    if (CoCreateInstance(kClsidSampleGrabber, nullptr, CLSCTX_INPROC_SERVER,
                         IID_IBaseFilter, reinterpret_cast<void**>(&rec->videoGrabber)) < 0) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"SampleGrabber フィルターの作成に失敗しました。",
                L"Failed create a SampleGrabber filter",
                L"创建 SampleGrabber 滤镜失败。"),
            L"DirectShow", 0);
        TeardownDShowGraph(rec);
        return false;
    }
    IBaseFilter* grabber = rec->videoGrabber;
    ISampleGrabber* sg = nullptr;
    if (grabber->QueryInterface(kIidISampleGrabber,
                                reinterpret_cast<void**>(&sg)) < 0) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"SampleGrabber インターフェースの作成に失敗しました。",
                L"Failed create a SampleGrabber Interface",
                L"创建 SampleGrabber 接口失败。"),
            L"DirectShow", 0);
        TeardownDShowGraph(rec);
        return false;
    }
    {
        // CMediaType() default ctor (0x522DB0): zeroed, bFixedSizeSamples
        // TRUE, lSampleSize 1; SetType(MEDIATYPE_Video) / SetSubtype(...)
        AM_MEDIA_TYPE mt = {};
        mt.bFixedSizeSamples = TRUE;
        mt.lSampleSize = 1;
        mt.majortype = MEDIATYPE_Video;                          // "vids"
        if (compressorType)
            mt.subtype = compressorType->subtype;
        else if (comp != nullptr || forceArgb != 0)
            mt.subtype = kSubtypeArgb32;                         // 0x53CEE0
        else
            mt.subtype = MEDIASUBTYPE_RGB24;                     // 0x53CEF0
        if (sg->SetMediaType(&mt) < 0) {                         // SetMediaType
            MessageBoxW(hwnd,
                UiText3(uiLanguage,
                    L"SampleGrabber の設定に失敗しました。",
                    L"Failed insert a SampleGrabber",
                    L"插入 SampleGrabber 失败。"),
                L"DirectShow", 0);
            TeardownDShowGraph(rec);
            sg->Release();
            return false;
        }
    }
    if (graph->AddFilter(grabber, L"Sample Grabber") < 0) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"Sample Grabber フィルターをグラフに追加できませんでした。",
                L"Could not add Sample Grabber filter to the graph.",
                L"无法将 Sample Grabber 滤镜添加到滤镜图。"),
            L"DirectShow", 0);
        TeardownDShowGraph(rec);
        if (sg != nullptr)
            sg->Release();
        return false;
    }
    if (sg != nullptr)
        sg->Release();

    // 4: capture builder - mux + file writer
    ICaptureGraphBuilder2* builder = nullptr;
    if (CoCreateInstance(CLSID_CaptureGraphBuilder2, nullptr,
                         CLSCTX_INPROC_SERVER, IID_ICaptureGraphBuilder2,
                         reinterpret_cast<void**>(&builder)) < 0 ||
        builder == nullptr) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"CaptureGraphBuilder の作成に失敗しました。",
                L"failed create a CaptureGraphBuilder",
                L"创建 CaptureGraphBuilder 失败。"),
            L"DirectShow", 0);
        TeardownDShowGraph(rec);
        return false;
    }
    if (builder->SetFiltergraph(graph) < 0) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"フィルターグラフの設定に失敗しました。",
                L"failed set a filter graph",
                L"设置滤镜图失败。"),
            L"DirectShow", 0);
        builder->Release();
        TeardownDShowGraph(rec);
        return false;
    }
    if (builder->SetOutputFileName(
            &MEDIASUBTYPE_Avi, static_cast<LPCOLESTR>(outPath),
            &rec->aviMux, &rec->fileWriter) < 0) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"MUX およびファイルライターを設定できません。",
                L"Cannot set up MUX and File Writer",
                L"无法设置 MUX 和文件写入器。"),
            L"DirectShow", 0);
        builder->Release();
        TeardownDShowGraph(rec);
        return false;
    }
    builder->Release();
    IBaseFilter* mux = rec->aviMux;

    // 5: pin web
    rec->grabberInput = FindInputPin(rec, grabber, 0);
    rec->grabberOutput = FindOutputPin(rec, grabber, 0);
    if (comp != nullptr)
        rec->compressorOutput = FindOutputPin(rec, comp, 0);
    rec->muxVideoInput = FindInputPin(rec, mux, 0);
    IPin* srcOut = rec->sourceOutput;
    IPin* grabIn = rec->grabberInput;
    IPin* grabOut = rec->grabberOutput;
    IPin* compIn = rec->compressorInput;
    IPin* compOut = rec->compressorOutput;
    IPin* muxIn = rec->muxVideoInput;

    hr = compressorType ? graph->ConnectDirect(srcOut, grabIn, compressorType.get())
               : graph->Connect(srcOut, grabIn);
    if (FAILED(hr)) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"SourcePin を pVideoIn に接続できませんでした。",
                L"Could not connect SourcePin to pVideoIn.",
                L"无法将 SourcePin 连接到 pVideoIn。"),
            L"DirectShow", 0);
        TeardownDShowGraph(rec);
        return false;
    }
    if (comp != nullptr) {
        hr = compressorType ? graph->ConnectDirect(grabOut, compIn, compressorType.get())
                   : graph->Connect(grabOut, compIn);
        if (FAILED(hr)) {
            const auto* bitmap = static_cast<const BITMAPINFOHEADER*>(config);
            const wchar_t* format = uiLanguage == kUiChinese
                ? L"所选视频编码器未能连接输入流（%ld × %ld）。\nDirectShow HRESULT 0x%08lX"
                : english ? L"Could not connect the input stream to the selected video encoder (%ld × %ld).\nDirectShow HRESULT 0x%08lX"
                          : L"選択した映像エンコーダーに入力ストリームを接続できません（%ld × %ld）。\nDirectShow HRESULT 0x%08lX";
            wchar_t message[256];
            swprintf_s(message, format, bitmap->biWidth, bitmap->biHeight, static_cast<unsigned long>(hr));
            MessageBoxW(hwnd, message, L"DirectShow", MB_OK | MB_ICONERROR);
            TeardownDShowGraph(rec);
            return false;
        }
        if (graph->Connect(compOut, muxIn) < 0) {
            MessageBoxW(hwnd,
                UiText3(uiLanguage,
                    L"選択した圧縮フィルターを使用できません。",
                    L"Could not use selected compressor",
                    L"无法使用所选压缩器。"),
                L"DirectShow", 0);
            TeardownDShowGraph(rec);
            return false;
        }
        IAMVfwCompressDialogs* vfw = rec->compressorDialogs;
        if (rec->compressorStateSize > 0 &&
            vfw != nullptr) {
            // 0x40A4E8: re-apply the codec state blob captured by 0x4092A0
            vfw->SendDriverMessage(
                0x5001,
                static_cast<long>(
                    reinterpret_cast<UINT_PTR>(rec->compressorState)),
                rec->compressorStateSize);
        }
    } else if (graph->Connect(grabOut, muxIn) < 0) {
        MessageBoxW(hwnd,
            UiText3(uiLanguage,
                L"pVideoOut を pMuxIn1 に接続できませんでした。",
                L"Could not connect pVideoOut to pMuxIn1.",
                L"无法将 pVideoOut 连接到 pMuxIn1。"),
            L"DirectShow", 0);
        TeardownDShowGraph(rec);
        return false;
    }

    // 6: optional PCM branch. Set the segment at the WAV parser before Run.
    if (audio != nullptr && audioSampleCount != 0) {
        std::wstring tempWav;
        const wchar_t* sourcePath = audio->path;
        std::uint64_t effectiveStartSample = audioStartSample;
        if (leadingSilenceSamples > 0) {
            const std::uint64_t activeSamples =
                audioSampleCount > leadingSilenceSamples
                    ? audioSampleCount - leadingSilenceSamples : 0;
            if (!CreateSilencePrependedWavTempFile(*audio, leadingSilenceSamples,
                                                   activeSamples, tempWav)) {
                const wchar_t* messages[] = {
                    L"無音区間付き WAVE ファイルを準備できません。AVI の出力を中止しました。",
                    L"Could not prepare the delayed WAVE audio track. AVI export was stopped.",
                    L"无法准备带前置静音的 WAV 音轨，AVI 导出已停止。"
                };
                MessageBoxW(hwnd, messages[uiLanguage <= 2 ? uiLanguage : 1],
                            L"DirectShow", MB_OK | MB_ICONERROR);
                TeardownDShowGraph(rec);
                return false;
            }
            {
                std::lock_guard<std::mutex> lock(gAudioDelayMutex);
                gAudioTempFiles[rec] = tempWav;
            }
            sourcePath = tempWav.c_str();
            effectiveStartSample = 0;
        }
        IBaseFilter* waveSrc = nullptr;
        graph->AddSourceFilter(sourcePath, L"Source", &waveSrc);
        rec->waveSource = waveSrc;
        if (waveSrc == nullptr) {
            MessageBoxW(hwnd,
                UiText3(uiLanguage,
                    L"WAVE ファイルを読み込めませんでした。\n\n映像のみ出力を試みます。",
                    L"Could not read WAVE file.\n\nTrying output only movie.",
                    L"无法读取 WAVE 文件。\n\n将尝试仅输出视频。"),
                L"DirectShow", 0);
        } else {
            rec->waveOutput = FindOutputPin(rec, waveSrc, 0);
            rec->muxAudioInput = FindInputPin(rec, mux, 1);
            CoCreateInstance(kClsidSampleGrabber, nullptr,
                             CLSCTX_INPROC_SERVER, IID_IBaseFilter,
                             reinterpret_cast<void**>(&rec->audioGrabber));
            IBaseFilter* grabber2 = rec->audioGrabber;
            ISampleGrabber* sg2 = nullptr;
            if (grabber2 != nullptr)
                grabber2->QueryInterface(kIidISampleGrabber,
                                         reinterpret_cast<void**>(&sg2));
            if (sg2 != nullptr) {
                AM_MEDIA_TYPE mt = {};
                mt.bFixedSizeSamples = TRUE;
                mt.lSampleSize = 1;
                mt.majortype = MEDIATYPE_Audio;                   // "auds"
                sg2->SetMediaType(&mt);                          // SetMediaType
                sg2->Release();
            }
            if (grabber2 != nullptr)
                graph->AddFilter(grabber2, L"AudioGrabber");
            rec->audioGrabberInput = FindInputPin(rec, grabber2, 0);
            rec->audioGrabberOutput = FindOutputPin(rec, grabber2, 0);
            if (SUCCEEDED(graph->Connect(rec->waveOutput, rec->audioGrabberInput)) &&
                SUCCEEDED(graph->Connect(rec->audioGrabberOutput, rec->muxAudioInput))) {
                IPin* parser = nullptr;
                IMediaSeeking* seeking = nullptr;
                if (SUCCEEDED(rec->audioGrabberInput->ConnectedTo(&parser))) {
                    parser->QueryInterface(IID_IMediaSeeking, reinterpret_cast<void**>(&seeking));
                    parser->Release();
                }
                const auto sampleRate = audio->format.nSamplesPerSec;
                // The parser rounds the requested start down and the stop up
                // to PCM boundaries. Round the 100 ns conversion inward.
                constexpr std::uint64_t ticksPerSecond = 10000000;
                REFERENCE_TIME start = (effectiveStartSample * ticksPerSecond + sampleRate - 1) / sampleRate;
                REFERENCE_TIME stop = (effectiveStartSample + audioSampleCount) * ticksPerSecond / sampleRate;
                const bool positioned = seeking && SUCCEEDED(seeking->SetPositions(
                    &start, AM_SEEKING_AbsolutePositioning, &stop, AM_SEEKING_AbsolutePositioning));
                if (seeking) seeking->Release();
                if (!positioned) {
                    const wchar_t* messages[] = {
                        L"WAVE ファイルを指定範囲に設定できません。AVI の出力を中止しました。",
                        L"Could not set the requested WAVE range. AVI export was stopped.",
                        L"无法设置 WAV 音频范围，AVI 导出已停止。"
                    };
                    MessageBoxW(hwnd, messages[uiLanguage <= 2 ? uiLanguage : 1],
                                L"DirectShow", MB_OK | MB_ICONERROR);
                    TeardownDShowGraph(rec);
                    return false;
                }
                IConfigAviMux* aviMux = nullptr;
                if (mux != nullptr)
                    mux->QueryInterface(IID_IConfigAviMux,
                                        reinterpret_cast<void**>(&aviMux));
                if (aviMux != nullptr) {
                    aviMux->SetMasterStream(1);                   // 0x40A4A6
                    aviMux->Release();
                }
            } else {
                MessageBoxW(hwnd,
                    UiText3(uiLanguage,
                        L"WAVE ファイルを出力できませんでした。\n\n映像のみ出力を試みます。",
                        L"Could not out Wave file.\n\nTrying output only movie.",
                        L"无法输出 WAVE 文件。\n\n将尝试仅输出视频。"),
                    L"DirectShow", 0);
            }
        }
    }

    // 7: no clock, capture-grade interleave
    IMediaFilter* mediaFilter = nullptr;
    graph->QueryInterface(IID_IMediaFilter,
                          reinterpret_cast<void**>(&mediaFilter));
    if (mediaFilter != nullptr) {
        if (mediaFilter->SetSyncSource(nullptr) < 0)
            MessageBoxW(hwnd,
                UiText3(uiLanguage,
                    L"グラフに SetSyncSource(NULL) を設定できませんでした。",
                    L"Could not SetSyncSource NULL on the graph",
                    L"无法对滤镜图调用 SetSyncSource(NULL)。"),
                L"DirectShow", 0);
        mediaFilter->Release();
    }
    IConfigInterleaving* interleave = nullptr;
    bool interleaveOk = false;
    if (mux != nullptr)
        mux->QueryInterface(IID_IConfigInterleaving,
                            reinterpret_cast<void**>(&interleave));
    if (interleave != nullptr) {
        if (interleave->put_Mode(
                static_cast<InterleavingMode>(2)) < 0) {
            MessageBoxW(hwnd,
                UiText3(uiLanguage,
                    L"インターリーブモードを設定できませんでした。",
                    L"Could not set interleaving mode",
                    L"无法设置交错模式。"),
                L"DirectShow", 0);
        } else {
            // 0x40A620: 1s interleave / 0.75s preroll on the mux
            REFERENCE_TIME full = 10000000, cap = 7500000;
            if (interleave->put_Interleaving(&full, &cap) < 0) {
                MessageBoxW(hwnd,
                    UiText3(uiLanguage,
                        L"インターリーブ時間を設定できませんでした。",
                        L"Could not put interleave time",
                        L"无法设置交错时间。"),
                    L"DirectShow", 0);
            } else {
                interleaveOk = true;
            }
        }
        interleave->Release();
    }
    if (!interleaveOk) {
        TeardownDShowGraph(rec);                                  // 0x409320
        return false;
    }

    // 8: event sink, control interface, run
    graph->QueryInterface(IID_IMediaEvent,
                          reinterpret_cast<void**>(&rec->mediaEvent));
    graph->QueryInterface(IID_IMediaControl,
                          reinterpret_cast<void**>(&rec->mediaControl));
    IMediaControl* control = rec->mediaControl;
    if (control != nullptr)
        control->Run();                                           // 0x40A646
    return true;
}

}  // namespace mikumikustudio
