#include "../../src/legacy_mmhack/isolated_classic_device.hpp"
#include <cstdio>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
int main()
{
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (!mme_isolated::inputState(GetThreadDesktop(GetCurrentThreadId()), FALSE))
        return 1;
    if (!LoadLibraryExW(L"d3d9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
        return 18;
    HWND main = CreateWindowExW(WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, 0, 0, 100, 80, nullptr, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
    if (!main)
        return 2;
    ShowWindow(main, SW_SHOWNOACTIVATE);
    for (int n = 0; n < 2; ++n)
    {
        mme_isolated::Owner owner;
        if (!owner.start(main))
            return 3;
        D3DPRESENT_PARAMETERS pp{};
        pp.Windowed = TRUE;
        pp.BackBufferWidth = 100;
        pp.BackBufferHeight = 80;
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.BackBufferCount = 1;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = main;
        pp.PresentationInterval = D3DPRESENT_INTERVAL_IMMEDIATE;
        IDirect3DDevice9 *d = nullptr;
        if (FAILED(owner.create(0, D3DDEVTYPE_HAL, main, D3DCREATE_HARDWARE_VERTEXPROCESSING, &pp, &d)))
            return 4;
        ComPtr<IDirect3DTexture9> tex;
        if (FAILED(d->CreateTexture(2, 2, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &tex, nullptr)))
            return 5;
        D3DLOCKED_RECT l{};
        if (FAILED(tex->LockRect(0, &l, nullptr, 0)))
            return 6;
        *static_cast<DWORD *>(l.pBits) = 0xffabcdef;
        tex->UnlockRect(0);
        for (int phase = 0; phase < 2; ++phase)
        {
            if (phase)
            {
                pp.BackBufferWidth = 200;
                pp.BackBufferHeight = 160;
                if (FAILED(owner.reset(&pp)))
                    return 7;
            }
            const DWORD marker = 0xff102042 + n * 0x010101 + phase;
            if (FAILED(d->Clear(0, nullptr, D3DCLEAR_TARGET, marker, 1, 0)))
                return 8;
            ComPtr<IDirect3DSurface9> bb, staging;
            D3DSURFACE_DESC desc{};
            if (FAILED(d->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || FAILED(bb->GetDesc(&desc)))
                return 9;
            if (desc.Width != (phase ? 200u : 100u) || desc.Height != (phase ? 160u : 80u))
                return 10;
            if (FAILED(d->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format, D3DPOOL_SYSTEMMEM, &staging,
                                                      nullptr)) ||
                FAILED(d->GetRenderTargetData(bb.Get(), staging.Get())))
                return 11;
            if (FAILED(staging->LockRect(&l, nullptr, D3DLOCK_READONLY)))
                return 12;
            const auto pixel = *static_cast<DWORD *>(l.pBits) & 0xffffff;
            staging->UnlockRect();
            if (pixel != (marker & 0xffffff))
                return 13;
            if (FAILED(tex->LockRect(0, &l, nullptr, D3DLOCK_READONLY)))
                return 14;
            const auto cached = *static_cast<DWORD *>(l.pBits);
            tex->UnlockRect(0);
            if (cached != 0xffabcdef)
                return 15;
            auto present = d->Present(nullptr, nullptr, nullptr, nullptr);
            std::printf("generation=%d phase=%d bb=%ux%u rgb=%06lx texture=%08lx present=%08lx\n", n, phase, desc.Width,
                        desc.Height, pixel, cached, present);
        }
        tex.Reset();
        DWORD ownerThread = 0;
        if (FAILED(owner.invoke([&] {
                ownerThread = GetCurrentThreadId();
                return mme_isolated::inputState(GetThreadDesktop(ownerThread), TRUE) ? S_OK : E_FAIL;
            })))
            return 19;
        ULONG left = ~0u;
        if (n)
        {
            // Reenter the release path while an owner call is active. The
            // transferred reference must be drained before the next operation.
            d->AddRef();
            if (FAILED(owner.invoke([&] {
                    owner.releaseRetained(d, 2);
                    return S_OK;
                })))
                return 20;
        }
        const auto released = owner.invoke([&] {
            if (ownerThread != GetCurrentThreadId())
                return E_UNEXPECTED;
            left = d->Release();
            return S_OK;
        });
        if (FAILED(released) || left != 0)
            return 16;
        owner.device = nullptr;
        owner.transferFactory();
        if (owner.factory->Release() != 0)
            return 17;
        std::printf("generation=%d releaseOwnerThread=%lu privateThread=%lu realDeviceReleased=%lu\n", n, ownerThread,
                    GetCurrentThreadId(), left);
    }
    DestroyWindow(main);
    std::puts("both worker threads joined and private output windows destroyed");
}
