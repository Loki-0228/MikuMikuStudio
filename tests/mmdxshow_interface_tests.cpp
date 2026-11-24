// MAINTENANCE: regression-keep; purpose and cleanup conditions in tests/README.md.
#include <initguid.h>
#include "../src/mmdxshow/mmdxshow.hpp"
#include <amvideo.h>
#include "../src/mmdxshow/video_pixels.hpp"
#include <array>

#include <cstdio>
#include <cstdlib>
#include <limits>
#include <initializer_list>

static void Check(bool ok, const char* message) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", message); std::exit(1); }
}

struct RejectingInput final : IMemInputPin {
    unsigned deliveries = 0;
    HRESULT refusal = E_FAIL;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID, void**) override { return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE GetAllocator(IMemAllocator**) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE NotifyAllocator(IMemAllocator*, BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE GetAllocatorRequirements(ALLOCATOR_PROPERTIES*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE Receive(IMediaSample*) override { ++deliveries; return refusal; }
    HRESULT STDMETHODCALLTYPE ReceiveMultiple(IMediaSample**, long, long*) override { return E_FAIL; }
    HRESULT STDMETHODCALLTYPE ReceiveCanBlock() override { return S_FALSE; }
};

static void DeliveryFailure(IClassFactory* factory, HRESULT refusal) {
    IBaseFilter* filter = nullptr;
    Check(factory->CreateInstance(nullptr, IID_IBaseFilter, reinterpret_cast<void**>(&filter)) == S_OK,
          "create isolated failed-delivery source");
    IPushSource* push = nullptr;
    Check(filter->QueryInterface(MMDXSHOW_IID_IPushSource, reinterpret_cast<void**>(&push)) == S_OK,
          "failed-delivery source exposes push interface");
    auto* pin = static_cast<CPushSourceDIBSq*>(filter)->m_pPin;
    IMemAllocator* allocator = nullptr;
    Check(CoCreateInstance(CLSID_MemoryAllocator, nullptr, CLSCTX_INPROC_SERVER,
        IID_IMemAllocator, reinterpret_cast<void**>(&allocator)) == S_OK, "allocate ordinary DirectShow sample");
    ALLOCATOR_PROPERTIES requested{1, 16, 1, 0}, actual{};
    Check(allocator->SetProperties(&requested, &actual) == S_OK && allocator->Commit() == S_OK,
          "prepare ordinary sample allocator");
    RejectingInput downstream;
    downstream.refusal = refusal;
    pin->m_pAllocator = allocator; pin->m_pInputPin = &downstream;
    BITMAPINFOHEADER info{}; info.biSize = sizeof info; info.biWidth = info.biHeight = 2;
    info.biPlanes = 1; info.biBitCount = 32; info.biSizeImage = 16;
    DWORD pixels[4]{};
    Check(push->SetBitmapInfo(&info, 40, 29.97f) == S_OK &&
          push->StartStreaming(reinterpret_cast<DWORD_PTR>(pixels)) == S_OK, "queue frame before encoder refusal");
    Check(FAILED(static_cast<HRESULT>(static_cast<CAMThread*>(pin)->DoBufferProcessingLoop())),
          "failed and refused deliveries return a terminal error from the real source loop");
    BYTE acknowledged = 1;
    Check(downstream.deliveries == 1 && push->GetStreamingState(&acknowledged) == E_FAIL &&
          push->StartStreaming(reinterpret_cast<DWORD_PTR>(pixels)) == E_FAIL,
          "downstream refusal publishes a terminal state instead of waiting for another acknowledgement");
    pin->m_pInputPin = nullptr;
    push->Release(); filter->Release();
}

static void NegotiatedSamples() {
    using namespace dshow_pixels;
    // Positive RGB DIB height stores the bottom (blue) row first.
    const std::array<DWORD, 4> frame{0xff0000ff, 0xff0000ff, 0xffff0000, 0xffff0000};
    for (const auto code : {yuy2,nv12,yv24,p010,p210,b64a}) {
        VIDEOINFOHEADER header{};
        auto& in = header.bmiHeader;
        in.biSize = sizeof(in); in.biWidth = in.biHeight = 2;
        in.biPlanes = 1; in.biBitCount = 32; in.biSizeImage = 16;
        const auto source = in;
        AM_MEDIA_TYPE mt{}; mt.formattype = FORMAT_VideoInfo; mt.cbFormat = sizeof(header);
        mt.pbFormat = reinterpret_cast<BYTE*>(&header);
        Check(Format(mt,Subtype(code)) && mt.lSampleSize==in.biSizeImage,"negotiate exact converted sample size");
        for (bool hd : {false,true}) {
            std::array<BYTE,34> out{};out.fill(0xf1);
            Check(!Convert(source,in,reinterpret_cast<const BYTE*>(frame.data()),out.data()+1,in.biSizeImage-1,hd) && out[1]==0xf1,
                  "reject a short sample without touching the allocator");
            Check(Convert(source,in,reinterpret_cast<const BYTE*>(frame.data()),out.data()+1,in.biSizeImage,hd) &&
                  out[0]==0xf1 && out[1+in.biSizeImage]==0xf1,"write only negotiated samples");
            if (code==p010 || code==p210) {
                WORD y;std::memcpy(&y,out.data()+1,2);
                Check((y&63)==0 && (y>>6)==(hd?250:326),"ten-bit red luma matches selected matrix");
            } else if(code==b64a) {
                Check(out[1]==255 && out[3]==255 && !out[5] && !out[7],"big-endian ARGB begins with top red row");
            } else {
                Check(out[1]==(hd?63:81),"eight-bit red luma matches selected matrix");
            }
        }
    }
}

int wmain(int argc, wchar_t** argv) {
    NegotiatedSamples();
    Check(argc == 2, "MMDxShow DLL path supplied");
    CoInitialize(nullptr);
    HMODULE dll = LoadLibraryW(argv[1]);
    Check(dll != nullptr, "load rebuilt MMDxShow");
    auto getClass = reinterpret_cast<HRESULT (STDAPICALLTYPE*)(REFCLSID, REFIID, void**)>(
        GetProcAddress(dll, "DllGetClassObject"));
    Check(getClass != nullptr, "resolve class factory");
    IClassFactory* factory = nullptr;
    Check(SUCCEEDED(getClass(MMDXSHOW_CLSID_PushSourceDIBSq, IID_IClassFactory,
                            reinterpret_cast<void**>(&factory))), "obtain filter factory");
    IBaseFilter* filter = nullptr;
    Check(SUCCEEDED(factory->CreateInstance(nullptr, IID_IBaseFilter,
                    reinterpret_cast<void**>(&filter))), "query native IBaseFilter subobject");
    IPushSource* push = nullptr;
    Check(SUCCEEDED(filter->QueryInterface(MMDXSHOW_IID_IPushSource,
                    reinterpret_cast<void**>(&push))), "query native IPushSource subobject");
    IAMovieSetup* setup = nullptr;
    Check(SUCCEEDED(filter->QueryInterface(IID_IAMovieSetup,
                    reinterpret_cast<void**>(&setup))), "query IAMovieSetup subobject");
    setup->Release();
    IEnumPins* pins = nullptr;
    Check(SUCCEEDED(filter->EnumPins(&pins)), "enumerate output pins");
    IPin* pin = nullptr;
    Check(pins->Next(1, &pin, nullptr) == S_OK, "obtain typed IPin subobject");
    IQualityControl* quality = nullptr;
    const auto qualityHr = pin->QueryInterface(IID_IQualityControl,
                    reinterpret_cast<void**>(&quality));
    Check(SUCCEEDED(qualityHr), "query pin's IQualityControl subobject");
    quality->Release();
    float version = 0.f;
    Check(push->GetRate(&version) == S_OK && version > 1.01f, "version handshake");
    BITMAPINFOHEADER header{};
    header.biSize = sizeof(header);
    header.biWidth = header.biHeight = 2;
    header.biPlanes = 1;
    header.biBitCount = 32;
    header.biSizeImage = 16;
    for (float fps : {0.f, -.5f, 241.f, std::numeric_limits<float>::infinity(),
                      std::numeric_limits<float>::quiet_NaN()})
        Check(push->SetBitmapInfo(&header, 0, fps) == E_INVALIDARG, "reject unusable frame rates");
    Check(push->SetBitmapInfo(&header, 0, .5f) == S_OK, "sub-one FPS does not divide by zero");
    Check(push->SetBitmapInfo(&header, 0, 29.97f) == S_OK, "accept fractional FPS");
    auto* configuredPin = static_cast<CPushSourceDIBSq*>(filter)->m_pPin;
    const auto* configuration = configuredPin->m_pPushCfg;
    const auto duration = configuredPin->m_rtAvgPerFrame;
    Check(push->SetBitmapInfo(nullptr, 0, 30.f) == E_POINTER &&
          push->SetBitmapInfo(&header, 0, 0.f) == E_INVALIDARG &&
          configuredPin->m_pPushCfg == configuration && configuredPin->m_rtAvgPerFrame == duration,
          "invalid reconfiguration preserves the previous bitmap and fractional frame duration");
    Check(push->GetStreamingState(nullptr) == E_POINTER && push->StartStreaming(0) == E_POINTER,
          "invalid state and frame pointers fail before altering the handshake");
    IEnumMediaTypes* mediaTypes = nullptr;
    Check(pin->EnumMediaTypes(&mediaTypes) == S_OK, "enumerate configured frame timing");
    AM_MEDIA_TYPE* mediaType = nullptr;
    Check(mediaTypes->Next(1, &mediaType, nullptr) == S_OK && mediaType &&
          reinterpret_cast<VIDEOINFOHEADER*>(mediaType->pbFormat)->AvgTimePerFrame == 333667,
          "the published AVI media type retains 29.97 FPS");
    Check(mediaType->subtype == MEDIASUBTYPE_ARGB32 && pin->QueryAccept(mediaType) == S_OK,
          "the source advertises ARGB32 as its default");
    mediaType->subtype = MEDIASUBTYPE_RGB32;
    Check(pin->QueryAccept(mediaType) == S_OK, "accept the same 32-bit DIB as RGB32");
    auto* video = reinterpret_cast<VIDEOINFOHEADER*>(mediaType->pbFormat);
    video->bmiHeader.biWidth++;
    Check(pin->QueryAccept(mediaType) == S_FALSE, "reject RGB32 with different bitmap dimensions");
    video->bmiHeader.biWidth--;
    mediaType->subtype = MEDIASUBTYPE_RGB24;
    Check(pin->QueryAccept(mediaType) == S_FALSE, "reject relabeling the 32-bit DIB as RGB24");
    CoTaskMemFree(mediaType->pbFormat); CoTaskMemFree(mediaType); mediaTypes->Release();
    Check(push->SetBitmapInfo(&header, 0, 30.f) == S_OK, "set bitmap fields");
    BYTE state = 0;
    Check(push->GetStreamingState(&state) == S_OK && state == 1, "frame acknowledgement field");
    DWORD pixels[4]{};
    Check(push->StartStreaming(reinterpret_cast<DWORD_PTR>(pixels)) == S_OK,
          "pass native-width frame pointer");
    Check(push->GetStreamingState(&state) == S_OK && state == 0, "frame state changes after push");
    Check(push->BeginStreaming() == S_OK && push->GetRate(&version) == E_FAIL,
          "stream-end latch uses the same typed field as the pin");
    pin->Release();
    pins->Release();
    push->Release();
    filter->Release();
    DeliveryFailure(factory, E_FAIL);
    DeliveryFailure(factory, S_FALSE);
    factory->Release();
    auto canUnload = reinterpret_cast<HRESULT (STDAPICALLTYPE*)()>(
        GetProcAddress(dll, "DllCanUnloadNow"));
    Check(canUnload && canUnload() == S_OK, "typed destruction releases filter and pin");
    FreeLibrary(dll);
    CoUninitialize();
    std::puts("MMDxShow interface and streaming-state regressions passed");
}
