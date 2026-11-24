#include "mikumikustudio/dshow_recorder.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/recording_output_path.hpp"
#include "mmdxshow.hpp"
#include "mikumikustudio/wave_audio_context.hpp"
#include <amvideo.h>
#include <filesystem>
#include <array>
#include <cstdio>
#include <string>

namespace mikumikustudio {
int FillCodecCombo(DShowRecorder *, HWND, char);
bool BuildRecordingGraph(DShowRecorder *, HWND, unsigned char, void *, void *, float, std::uint32_t,
                         std::uint32_t, std::uint64_t, std::uint64_t, const WaveAudioContext *, unsigned char,
                         const recording_output_path::Selection *);
}
namespace {
LRESULT CALLBACK Dismiss(int code, WPARAM w, LPARAM l) {
    if (code == HCBT_ACTIVATE) {
        wchar_t cls[32]{};
        HWND window = reinterpret_cast<HWND>(w);
        GetClassNameW(window, cls, 32);
        if (!wcscmp(cls, L"#32770")) {
            wchar_t text[512]{};
            GetDlgItemTextW(window, 65535, text, 512);
            std::printf("graph dialog: %ls\n", text);
            PostMessageW(window, WM_COMMAND, IDOK, 0);
        }
    }
    return CallNextHookEx(nullptr, code, w, l);
}
}
int wmain(int argc, wchar_t **argv) {
    using namespace mikumikustudio;
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    wchar_t desktop[256]{};
    DWORD size = 0;
    if (argc != 2 ||
        !GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_NAME, desktop, sizeof desktop,
                                   &size) ||
        wcsncmp(desktop, L"MMS_GuiTest_", 12) || !std::filesystem::create_directory(argv[1]))
        return 2;
    if (FAILED(CoInitialize(nullptr)))
        return 3;
    auto guard = SetWindowsHookExW(WH_CBT, Dismiss, nullptr, GetCurrentThreadId());
    HWND combo = CreateWindowExW(WS_EX_NOACTIVATE, L"COMBOBOX", L"", WS_POPUP | CBS_DROPDOWNLIST, 0, 0, 10,
                                 10, nullptr, nullptr, nullptr, nullptr);
    DShowRecorder enumeration{};
    FillCodecCombo(&enumeration, combo, 1);
    unsigned passed = 0, failed = 0;
    for (LRESULT row = 0; row < SendMessageW(combo, CB_GETCOUNT, 0, 0); ++row) {
        const auto n = SendMessageW(combo, CB_GETLBTEXTLEN, row, 0);
        if (n < 1)
            continue;
        std::wstring name(n + 1, L'\0');
        SendMessageW(combo, CB_GETLBTEXT, row, reinterpret_cast<LPARAM>(name.data()));
        name.resize(n);
        if (name.find(L"UtVideo") == std::wstring::npos)
            continue;
        DShowRecorder rec{};
        rec.selectedCodec = static_cast<int>(SendMessageW(combo, CB_GETITEMDATA, row, 0));
        const auto path = std::filesystem::path(argv[1]) / (std::to_wstring(row) + L".avi");
        BITMAPINFOHEADER in{};
        in.biSize = sizeof(in);
        in.biWidth = 128;
        in.biHeight = 64;
        in.biPlanes = 1;
        in.biBitCount = 32;
        in.biSizeImage = 128 * 64 * 4;
        std::printf("try row=%lld %ls\n", static_cast<long long>(row), name.c_str());
        auto filename = path.wstring();
        if (!BuildRecordingGraph(&rec, combo, 1, filename.data(), &in, 30, 1, 0, 0, 0, nullptr, 1, nullptr)) {
            ++failed;
            continue;
        }
        AM_MEDIA_TYPE media{};
        if (SUCCEEDED(rec.compressorInput->ConnectionMediaType(&media))) {
            auto *fmt = reinterpret_cast<VIDEOINFOHEADER *>(media.pbFormat);
            if (fmt)
                std::printf("input subtype=%08lx compression=%08lx bpp=%u\n", media.subtype.Data1,
                            fmt->bmiHeader.biCompression, fmt->bmiHeader.biBitCount);
            MMDxShow_FreeMediaType(&media);
        }
        std::array<DWORD, 128 * 64> pixels;
        for (size_t i = 0; i < pixels.size(); ++i)
            pixels[i] = i < 128 * 32 ? 0x400000ff : 0xc0ff0000;
        auto *push = static_cast<::IPushSource *>(rec.framePush);
        bool ok = true;
        for (int i = 0; ok && i < 3; ++i) {
            ok = SUCCEEDED(push->StartStreaming(reinterpret_cast<DWORD_PTR>(pixels.data())));
            for (int tries = 0; ok; ++tries) {
                BYTE ack = 0;
                ok = SUCCEEDED(push->GetStreamingState(&ack)) && tries < 3000;
                if (ack || !ok)
                    break;
                Sleep(1);
            }
        }
        bool completed = false;
        const bool stopped = TeardownDShowGraph(&rec, &completed);
        if (ok && stopped && completed) {
            ++passed;
            std::printf("saved %ls\n", path.c_str());
        } else
            ++failed;
    }
    UnhookWindowsHookEx(guard);
    DestroyWindow(combo);
    CoUninitialize();
    std::printf("UtVideo DirectShow passed=%u failed=%u\n", passed, failed);
    return !passed || failed;
}
