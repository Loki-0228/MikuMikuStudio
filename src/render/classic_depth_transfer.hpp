#pragma once
#include <mms/dx12_depth_transfer.h>
#include <d3d9.h>
#include <d3d9on12.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace mikumikustudio::classic_msaa {
// All tests share one small render target and one CPU readback. Only run outside a D3D9 scene.
inline bool MeasureDepthTransfer(IDirect3DDevice9* device, UINT ordinal, D3DFORMAT format,
        D3DMULTISAMPLE_TYPE samples, DWORD quality, MmsDx12DepthTransferV1& out) {
    using Microsoft::WRL::ComPtr;
    const auto n = static_cast<unsigned>(samples);
    if (!device || (n != 2 && n != 4 && n != 8)) return false;
    ComPtr<IDirect3DDevice9On12> on12;
    D3DDEVICE_CREATION_PARAMETERS creation{};
    D3DCAPS9 caps{};
    D3DVIEWPORT9 viewport{};
    RECT scissor{};
    if (device->QueryInterface(IID_PPV_ARGS(&on12)) != E_NOINTERFACE ||
        FAILED(device->GetCreationParameters(&creation)) || creation.DeviceType != D3DDEVTYPE_HAL ||
        creation.AdapterOrdinal != ordinal || FAILED(device->GetDeviceCaps(&caps)) ||
        FAILED(device->GetViewport(&viewport)) || FAILED(device->GetScissorRect(&scissor))) return false;

    std::array<ComPtr<IDirect3DSurface9>, 4> oldColors;
    const auto count = std::min<UINT>(UINT(oldColors.size()), caps.NumSimultaneousRTs);
    for (unsigned i = 0; i < count; ++i) {
        const auto hr = device->GetRenderTarget(i, &oldColors[i]);
        if (FAILED(hr) && (!i || hr != D3DERR_NOTFOUND)) return false;
    }
    ComPtr<IDirect3DSurface9> oldDepth, msColor, msDepth, color, depth, readback;
    ComPtr<IDirect3DStateBlock9> state;
    const auto oldDepthHr = device->GetDepthStencilSurface(&oldDepth);
    if ((FAILED(oldDepthHr) && oldDepthHr != D3DERR_NOTFOUND) ||
        FAILED(device->CreateStateBlock(D3DSBT_ALL, &state))) return false;
    constexpr unsigned height = 19;
    const unsigned width = n * 4;
    D3DSURFACE_DESC original{};
    if (FAILED(oldColors[0]->GetDesc(&original))) return false;
    const auto colorFormat = original.Format == D3DFMT_X8R8G8B8 ? D3DFMT_X8R8G8B8 : D3DFMT_A8R8G8B8;
    const auto noMs = D3DMULTISAMPLE_NONE;
    if (FAILED(device->CreateRenderTarget(width, height, colorFormat, noMs, 0, FALSE, &color, nullptr)) ||
        FAILED(device->CreateRenderTarget(width, height, colorFormat, samples, quality, FALSE, &msColor, nullptr)) ||
        FAILED(device->CreateDepthStencilSurface(width, height, format, noMs, 0, FALSE, &depth, nullptr)) ||
        FAILED(device->CreateDepthStencilSurface(width, height, format, samples, quality, FALSE, &msDepth, nullptr)) ||
        FAILED(device->CreateOffscreenPlainSurface(width, height, colorFormat, D3DPOOL_SYSTEMMEM, &readback, nullptr)))
        return false;
    if (FAILED(device->BeginScene())) return false;
    bool ok = SUCCEEDED(device->EndScene());
    const auto check = [&](HRESULT hr) { if (FAILED(hr)) ok = false; };
    const auto rs = [&](D3DRENDERSTATETYPE s, DWORD v) { check(device->SetRenderState(s, v)); };
    for (unsigned i = 1; i < count; ++i) check(device->SetRenderTarget(i, nullptr));
    const auto bind = [&](IDirect3DSurface9* rt, IDirect3DSurface9* ds) {
        if (!ok) return;
        check(device->SetDepthStencilSurface(nullptr));
        check(device->SetRenderTarget(0, rt));
        check(device->SetDepthStencilSurface(ds));
        RECT whole{0,0,LONG(width),LONG(height)};
        check(device->SetScissorRect(&whole));
    };
    const bool stencil = format == D3DFMT_D24S8 || format == D3DFMT_D24FS8 || format == D3DFMT_D15S1;
    const DWORD dsFlags = D3DCLEAR_ZBUFFER | (stencil ? D3DCLEAR_STENCIL : 0u);
    const unsigned lowStencil = 0, highStencil = format == D3DFMT_D15S1 ? 1 : 0xac;
    const unsigned sentinel = format == D3DFMT_D15S1 ? 0 : 0x65;
    const auto clear = [&](DWORD flags, float z, unsigned ref) {
        if (ok) check(device->Clear(0, nullptr, flags, 0xff000000, z, ref));
    };
    const auto scene = [&](auto draw) {
        if (!ok || FAILED(device->BeginScene())) { ok = false; return; }
        draw();
        check(device->EndScene());
    };
    check(device->SetVertexShader(nullptr));
    check(device->SetPixelShader(nullptr));
    check(device->SetFVF(D3DFVF_XYZRHW | D3DFVF_DIFFUSE));
    for (auto s : {D3DRS_LIGHTING,D3DRS_FOGENABLE,D3DRS_ALPHATESTENABLE,D3DRS_ALPHABLENDENABLE,
                   D3DRS_SRGBWRITEENABLE,D3DRS_CLIPPLANEENABLE,D3DRS_TWOSIDEDSTENCILMODE,
                   D3DRS_DEPTHBIAS,D3DRS_SLOPESCALEDEPTHBIAS})
        rs(s, 0);
    rs(D3DRS_CULLMODE, D3DCULL_NONE);
    rs(D3DRS_FILLMODE, D3DFILL_SOLID);
    rs(D3DRS_SCISSORTESTENABLE, TRUE);
    rs(D3DRS_MULTISAMPLEANTIALIAS, TRUE);
    rs(D3DRS_STENCILMASK, 255);
    rs(D3DRS_STENCILWRITEMASK, 255);
    rs(D3DRS_STENCILFAIL, D3DSTENCILOP_KEEP);
    rs(D3DRS_STENCILZFAIL, D3DSTENCILOP_KEEP);
    check(device->SetTexture(0, nullptr));
    check(device->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1));
    check(device->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE));
    check(device->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1));
    check(device->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE));
    check(device->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE));
    const auto quad = [&](float z, unsigned left, unsigned top, unsigned right, unsigned bottom) {
        RECT clip{LONG(left),LONG(top),LONG(right),LONG(bottom)};
        check(device->SetScissorRect(&clip));
        struct Vertex { float x, y, z, rhw; DWORD color; };
        const Vertex triangle[] = {{-1,-1,z,1,~0u},{128,-1,z,1,~0u},{-1,128,z,1,~0u}};
        check(device->DrawPrimitiveUP(D3DPT_TRIANGLELIST, 1, triangle, sizeof(Vertex)));
    };
    const auto depthTest = [&] {
        rs(D3DRS_ZENABLE, TRUE); rs(D3DRS_ZWRITEENABLE, FALSE); rs(D3DRS_ZFUNC,D3DCMP_LESS);
        rs(D3DRS_STENCILENABLE, FALSE); rs(D3DRS_COLORWRITEENABLE, 15); rs(D3DRS_MULTISAMPLEMASK, ~0u);
    };
    const auto stencilTest = [&](DWORD ref) {
        rs(D3DRS_ZENABLE, FALSE); rs(D3DRS_STENCILENABLE, TRUE); rs(D3DRS_STENCILPASS,D3DSTENCILOP_KEEP);
        rs(D3DRS_STENCILREF,ref); rs(D3DRS_STENCILFUNC,D3DCMP_EQUAL);
    };
    const auto stretch = [&](IDirect3DSurface9* src, IDirect3DSurface9* dst) {
        if (!ok) return E_FAIL;
        check(device->SetDepthStencilSurface(nullptr));
        return device->StretchRect(src, nullptr, dst, nullptr, D3DTEXF_NONE);
    };
    // Rows 0..4 identify broadcast/retention independently for depth and stencil.
    bind(color.Get(), depth.Get()); clear(dsFlags,.25f,highStencil);
    bind(msColor.Get(), msDepth.Get()); clear(dsFlags|D3DCLEAR_TARGET,.75f,lowStencil);
    const auto expandHr = stretch(depth.Get(), msDepth.Get());
    bind(msColor.Get(), msDepth.Get());
    scene([&] {
        depthTest();
        quad(.125f,0,0,width,1); quad(.5f,0,1,width,2); quad(.875f,0,2,width,3);
        if (stencil) {
            stencilTest(highStencil); quad(0,0,3,width,4);
            stencilTest(lowStencil); quad(0,0,4,width,5);
        }
    });
    check(device->StretchRect(msColor.Get(),nullptr,color.Get(),nullptr,D3DTEXF_NONE));

    // Each four-pixel column singles out one MS sample. Rows 5..8 use a low
    // outlier, rows 9..12 reverse it. Thresholds bracketing the mean reject
    // first/last, min/max, and a destination that was never written.
    constexpr float lo=.125f, hi=.875f, initial=.375f, epsilon=1.f/128.f;
    const float hiMean = hi-(hi-lo)/n, loMean = lo+(hi-lo)/n;
    const std::array<float,4> hiTests{.2f,.8f,hiMean-epsilon,hiMean+epsilon};
    const std::array<float,4> loTests{.2f,.8f,loMean-epsilon,loMean+epsilon};
    bind(msColor.Get(),msDepth.Get()); clear(dsFlags,hi,lowStencil);
    D3DRECT inverse{0,9,LONG(width),13};
    if (ok) check(device->Clear(1,&inverse,D3DCLEAR_ZBUFFER,0,lo,0));
    scene([&] {
        rs(D3DRS_ZENABLE,TRUE); rs(D3DRS_ZWRITEENABLE,TRUE); rs(D3DRS_ZFUNC,D3DCMP_ALWAYS);
        rs(D3DRS_COLORWRITEENABLE,0);
        rs(D3DRS_STENCILENABLE,stencil);
        rs(D3DRS_STENCILFUNC,D3DCMP_ALWAYS); rs(D3DRS_STENCILPASS,D3DSTENCILOP_REPLACE);
        rs(D3DRS_STENCILREF,highStencil);
        for (unsigned i=0;i<n;++i) {
            rs(D3DRS_MULTISAMPLEMASK,1u<<i);
            quad(lo,i*4,5,i*4+4,9);
            quad(hi,i*4,9,i*4+4,13);
            quad(lo,i*4,13,i*4+4,16);
        }
    });
    bind(color.Get(),depth.Get()); clear(dsFlags,initial,sentinel);
    const auto reduceHr = stretch(msDepth.Get(),depth.Get());
    bind(color.Get(),depth.Get());
    scene([&] {
        depthTest();
        for(unsigned i=0;i<4;++i) {
            quad(hiTests[i],0,5+i,width,6+i);
            quad(loTests[i],0,9+i,width,10+i);
        }
        if(stencil) {
            stencilTest(highStencil); quad(0,0,13,width,14);
            stencilTest(lowStencil); quad(0,0,14,width,15);
            stencilTest(sentinel); quad(0,0,15,width,16);
        }
    });

    check(device->SetDepthStencilSurface(nullptr));
    for (unsigned i=0;i<count;++i) check(device->SetRenderTarget(i,oldColors[i].Get()));
    check(device->SetDepthStencilSurface(oldDepth.Get()));
    check(state->Apply());
    check(device->SetViewport(&viewport));
    check(device->SetScissorRect(&scissor));
    if (!ok || FAILED(device->GetRenderTargetData(color.Get(),readback.Get()))) return false;
    D3DLOCKED_RECT lock{};
    if (FAILED(readback->LockRect(&lock,nullptr,D3DLOCK_READONLY))) return false;
    const auto read = [&](unsigned column,unsigned row,bool white) {
        const auto* line = static_cast<const BYTE*>(lock.pBits) + row*lock.Pitch;
        for (unsigned offset=1;offset<=2;++offset) {
            DWORD pixel;
            std::memcpy(&pixel,line+(column*4+offset)*sizeof(pixel),sizeof(pixel));
            if ((pixel&0xffffffu)!=(white?0xffffffu:0u)) return false;
        }
        return true;
    };
    MmsDx12DepthTransferV1 policy{out.h};
    const auto copy=MMS_DX12_DEPTH_TRANSFER_COPY_SAMPLE, keep=MMS_DX12_DEPTH_TRANSFER_KEEP;
    const auto unsupported=MMS_DX12_DEPTH_TRANSFER_UNSUPPORTED;
    if (FAILED(expandHr)) {
        policy.depthExpand = unsupported;
        if (stencil) policy.stencilExpand=unsupported;
    } else {
        if(read(0,0,true) && read(0,2,false)) {
            if(read(0,1,false)) policy.depthExpand=copy;
            if(read(0,1,true)) policy.depthExpand=keep;
        }
        if(stencil) {
            if(read(0,3,true) && read(0,4,false)) policy.stencilExpand=copy;
            if(read(0,3,false) && read(0,4,true)) policy.stencilExpand=keep;
        }
    }
    if (FAILED(reduceHr)) {
        policy.depthResolve=unsupported;
        if(stencil) policy.stencilResolve=unsupported;
    } else {
        const auto matches = [&](unsigned mode,unsigned sample) {
            for (unsigned i=0;i<n;++i) {
                float x=initial,y=initial;
                if(mode==copy) {x=i==sample?lo:hi;y=i==sample?hi:lo;}
                else if(mode==MMS_DX12_DEPTH_TRANSFER_AVERAGE) {x=hiMean;y=loMean;}
                else if(mode==MMS_DX12_DEPTH_TRANSFER_MIN) x=y=lo;
                else if(mode==MMS_DX12_DEPTH_TRANSFER_MAX) x=y=hi;
                for(unsigned k=0;k<4;++k)
                    if(!read(i,5+k,hiTests[k]<x) || !read(i,9+k,loTests[k]<y))return false;
            }
            return true;
        };
        for(unsigned i=0;i<n;++i)
            if(matches(copy,i)) {policy.depthResolve=copy;policy.depthSample=i;break;}
        if(!policy.depthResolve)
            for(auto mode:{MMS_DX12_DEPTH_TRANSFER_AVERAGE,MMS_DX12_DEPTH_TRANSFER_MIN,MMS_DX12_DEPTH_TRANSFER_MAX,keep})
                if(matches(mode,0)) {policy.depthResolve=mode;break;}
        if(stencil) {
            for(unsigned j=0;j<n;++j) {
                bool selected=true;
                for(unsigned i=0;i<n;++i)
                    selected &= read(i,13,i==j) && read(i,14,i!=j);
                if(selected) {policy.stencilResolve=copy;policy.stencilSample=j;break;}
            }
            if(!policy.stencilResolve && format!=D3DFMT_D15S1) {
                bool unchanged=true;
                for(unsigned i=0;i<n;++i) unchanged &= read(i,15,true);
                if(unchanged) policy.stencilResolve=keep;
            }
        }
    }
    if(FAILED(readback->UnlockRect()))return false;
    if(!policy.depthExpand || !policy.depthResolve || (stencil && (!policy.stencilExpand || !policy.stencilResolve)))return false;
    out=policy;
    return true;
}
}
