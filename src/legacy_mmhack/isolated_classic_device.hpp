#pragma once
#include <atomic>
#include <d3d9.h>
#include <d3d9on12.h>
#include <thread>
#include <utility>

namespace mme_isolated
{
inline bool inputState(HDESK desktop, BOOL expected)
{
    BOOL state = !expected;
    DWORD used = 0;
    return desktop && GetUserObjectInformationW(desktop, UOI_IO, &state, sizeof(state), &used) && state == expected;
}
inline LRESULT CALLBACK noInputWindows(int code, WPARAM w, LPARAM l)
{
    if (code == HCBT_CREATEWND || code == HCBT_ACTIVATE || code == HCBT_SETFOCUS)
        return 1;
    return CallNextHookEx(nullptr, code, w, l);
}
inline void waitSentMessages(HANDLE signal)
{
    while (MsgWaitForMultipleObjects(1, &signal, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1)
    {
        MSG message;
        PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
    }
}
class Owner
{
    // Only the system D3D9 factory and device-lifecycle calls run here. MME's
    // scripts and callbacks must continue on the private GUI desktop.
    HANDLE wake_ = nullptr, complete_ = nullptr, releaseRequested_ = nullptr;
    std::thread thread_;
    void (*call_)(void *) = nullptr;
    void *arg_ = nullptr;
    std::atomic<bool> quit_ = false;
    bool ready_ = false;
    bool ownsFactory_ = false;
    std::atomic_flag busy_ = ATOMIC_FLAG_INIT;
    std::atomic<IDirect3DDevice9 *> deferredRelease_{nullptr};
    void run()
    {
        const auto saved = GetThreadDesktop(GetCurrentThreadId());
        const auto input = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS | DESKTOP_HOOKCONTROL | DESKTOP_ENUMERATE);
        HHOOK hook = nullptr;
        if (inputState(saved, FALSE) && inputState(input, TRUE) && SetThreadDesktop(input))
            hook = SetWindowsHookExW(WH_CBT, noInputWindows, nullptr, GetCurrentThreadId());
        ready_ = hook != nullptr;
        SetEvent(complete_);
        if (hook)
        {
            for (;;)
            {
                HANDLE events[] = {releaseRequested_, wake_};
                if (WaitForMultipleObjects(2, events, FALSE, INFINITE) == WAIT_OBJECT_0)
                {
                    // A synchronous Windows message can reenter the private UI
                    // during Reset. Complete the retained Release on this
                    // thread after the in-flight D3D call has returned.
                    if (auto *pending = deferredRelease_.exchange(nullptr))
                        pending->Release();
                    continue;
                }
                if (quit_)
                    break;
                call_(arg_);
                SetEvent(complete_);
            }
            UnhookWindowsHookEx(hook);
        }
        SetThreadDesktop(saved);
        if (input)
            CloseDesktop(input);
    }

  public:
    IDirect3D9 *factory = nullptr;
    IDirect3D9 *wrapped = nullptr;
    IDirect3DDevice9 *device = nullptr;
    HWND mainWindow = nullptr;
    HWND output = nullptr;
    HRESULT lastPresent = E_PENDING;
    ULONG presents = 0;
    bool start(HWND main)
    {
        const auto desktop = GetThreadDesktop(GetCurrentThreadId());
        DWORD pid = 0;
        const DWORD tid = GetWindowThreadProcessId(main, &pid);
        if (tid != GetCurrentThreadId() || pid != GetCurrentProcessId() || !inputState(desktop, FALSE))
            return false;
        mainWindow = main;
        output = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
        if (!output || IsWindowVisible(output))
            return false;
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        complete_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        releaseRequested_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!wake_ || !complete_ || !releaseRequested_)
            return false;
        thread_ = std::thread(&Owner::run, this);
        waitSentMessages(complete_);
        if (!ready_)
            return false;
        return SUCCEEDED(invoke([&] {
            const auto create = reinterpret_cast<decltype(&Direct3DCreate9)>(
                GetProcAddress(GetModuleHandleW(L"d3d9.dll"), "Direct3DCreate9"));
            factory = create ? create(D3D_SDK_VERSION) : nullptr;
            ownsFactory_ = factory != nullptr;
            return factory ? S_OK : E_FAIL;
        }));
    }
    void transferFactory() noexcept
    {
        ownsFactory_ = false;
    }
    template <class F> HRESULT invoke(F f)
    {
        if (!ready_ || busy_.test_and_set())
            return E_PENDING;
        HRESULT result = E_FAIL;
        auto action = [&] { result = f(); };
        arg_ = &action;
        call_ = [](void *p) { (*static_cast<decltype(action) *>(p))(); };
        SetEvent(wake_);
        waitSentMessages(complete_);
        busy_.clear();
        return result;
    }
    HRESULT create(UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags, D3DPRESENT_PARAMETERS *pp,
                   IDirect3DDevice9 **out)
    {
        if (!out)
            return D3DERR_INVALIDCALL;
        *out = nullptr;
        if (!pp || !pp->Windowed || type != D3DDEVTYPE_HAL || device || deferredRelease_.load() || focus != mainWindow)
            return D3DERR_INVALIDCALL;
        const auto result = invoke([&] {
            auto options = *pp;
            options.hDeviceWindow = output;
            const auto hr = factory->CreateDevice(
                adapter, type, focus, flags | D3DCREATE_MULTITHREADED | D3DCREATE_NOWINDOWCHANGES, &options, out);
            if (FAILED(hr))
                return hr;
            IUnknown *bridge = nullptr;
            if (SUCCEEDED((*out)->QueryInterface(__uuidof(IDirect3DDevice9On12), reinterpret_cast<void **>(&bridge))) ||
                SUCCEEDED((*out)->QueryInterface(__uuidof(IDirect3DDevice9Ex), reinterpret_cast<void **>(&bridge))))
            {
                bridge->Release();
                (*out)->Release();
                *out = nullptr;
                return E_NOINTERFACE;
            }
            device = *out;
            options.hDeviceWindow = pp->hDeviceWindow;
            *pp = options;
            return hr;
        });
        return result;
    }
    HRESULT reset(D3DPRESENT_PARAMETERS *pp)
    {
        if (!pp || !pp->Windowed || !device)
            return D3DERR_INVALIDCALL;
        return invoke([&] {
            auto options = *pp;
            options.hDeviceWindow = output;
            const HRESULT result = device->Reset(&options);
            if (SUCCEEDED(result))
            {
                options.hDeviceWindow = pp->hDeviceWindow;
                *pp = options;
            }
            return result;
        });
    }
    ULONG releaseRetained(IDirect3DDevice9 *value, ULONG lastCount)
    {
        ULONG remaining = lastCount;
        if (invoke([&] {
                remaining = value->Release();
                return S_OK;
            }) == E_PENDING)
        {
            deferredRelease_.store(value);
            SetEvent(releaseRequested_);
        }
        device = nullptr;
        return remaining;
    }
    ~Owner()
    {
        if (ownsFactory_)
            invoke([&] {
                factory->Release();
                return S_OK;
            });
        if (thread_.joinable())
        {
            quit_ = true;
            SetEvent(wake_);
            waitSentMessages(thread_.native_handle());
            thread_.join();
        }
        if (wake_)
            CloseHandle(wake_);
        if (complete_)
            CloseHandle(complete_);
        if (releaseRequested_)
            CloseHandle(releaseRequested_);
        if (output)
        {
            if (GetWindowThreadProcessId(output, nullptr) == GetCurrentThreadId())
                DestroyWindow(output);
            else
                PostMessageW(output, WM_CLOSE, 0, 0);
        }
    }
};
inline Owner *owner = nullptr;
inline bool owns(IDirect3DDevice9 *d)
{
    return owner && owner->device == d && d;
}
inline HRESULT reset(IDirect3DDevice9 *d, D3DPRESENT_PARAMETERS *p)
{
    return owns(d) ? owner->reset(p) : d->Reset(p);
}
inline HRESULT cooperative(IDirect3DDevice9 *d)
{
    return owns(d) ? owner->invoke([&] { return d->TestCooperativeLevel(); }) : d->TestCooperativeLevel();
}
} // namespace mme_isolated
