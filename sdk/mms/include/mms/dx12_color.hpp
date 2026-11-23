#pragma once

#include <d3d12.h>

namespace mms::dx12 {

inline bool IsCubeTexture(const D3D12_RESOURCE_DESC& desc) noexcept {
    return desc.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D &&
        desc.DepthOrArraySize == 6 && desc.Width == desc.Height && desc.SampleDesc.Count == 1;
}

inline bool CubeColorFace(ID3D12Device* device, ID3D12DescriptorHeap* heap,
                          D3D12_CPU_DESCRIPTOR_HANDLE view, UINT& face) noexcept {
    if (!heap) return false;
    const auto desc = heap->GetDesc();
    if (desc.Type != D3D12_DESCRIPTOR_HEAP_TYPE_RTV || desc.NumDescriptors != 6) return false;
    const auto base = heap->GetCPUDescriptorHandleForHeapStart().ptr;
    const auto stride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    if (view.ptr < base || (view.ptr - base) % stride || (view.ptr - base) / stride >= 6) return false;
    face = static_cast<UINT>((view.ptr - base) / stride);
    return true;
}

inline UINT ColorSubresource(ID3D12Device* device, ID3D12Resource* resource, ID3D12DescriptorHeap* heap,
                             D3D12_CPU_DESCRIPTOR_HANDLE view) noexcept {
    if (resource) {
        const auto desc = resource->GetDesc();
        UINT face = 0;
        if (IsCubeTexture(desc) && CubeColorFace(device, heap, view, face)) return face * desc.MipLevels;
    }
    return D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
}

inline D3D12_RENDER_TARGET_VIEW_DESC CubeColorView(DXGI_FORMAT format, UINT face) noexcept {
    D3D12_RENDER_TARGET_VIEW_DESC desc{};
    desc.Format = format;
    desc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
    desc.Texture2DArray = {0, face, 1, 0};
    return desc;
}

inline bool SupportsColorMipmaps(ID3D12Device* device, DXGI_FORMAT format) noexcept {
    D3D12_FEATURE_DATA_FORMAT_SUPPORT support{format};
    constexpr auto required = D3D12_FORMAT_SUPPORT1_MIP | D3D12_FORMAT_SUPPORT1_SHADER_SAMPLE |
        D3D12_FORMAT_SUPPORT1_RENDER_TARGET;
    return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_FORMAT_SUPPORT, &support, sizeof(support))) &&
        (support.Support1 & required) == required;
}

inline constexpr char ColorMipShader[] = R"(
struct Vertex { float2 uv : TEXCOORD0; float4 position : SV_Position; };
Vertex Fullscreen(uint id : SV_VertexID) {
    Vertex result;
    result.uv = float2((id << 1) & 2, id & 2);
    result.position = float4(result.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return result;
}
Texture2D<float4> Source : register(MMS_MIP_TEXTURE);
SamplerState LinearClamp : register(MMS_MIP_SAMPLER);
float4 Downsample(float2 uv : TEXCOORD0) : SV_Target {
    return Source.SampleLevel(LinearClamp, uv, 0);
}
)";

inline void WriteColorMipViews(ID3D12Device* device, ID3D12Resource* texture,
                               D3D12_CPU_DESCRIPTOR_HANDLE srv, D3D12_CPU_DESCRIPTOR_HANDLE rtv) {
    const auto desc = texture->GetDesc();
    const auto srvStep = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const auto rtvStep = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    for (UINT mip = 1; mip < desc.MipLevels; ++mip) {
        D3D12_SHADER_RESOURCE_VIEW_DESC source{};
        source.Format = desc.Format;
        source.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        source.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        source.Texture2D.MostDetailedMip = mip - 1;
        source.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(texture, &source, srv);
        D3D12_RENDER_TARGET_VIEW_DESC destination{};
        destination.Format = desc.Format;
        destination.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        destination.Texture2D.MipSlice = mip;
        device->CreateRenderTargetView(texture, &destination, rtv);
        srv.ptr += srvStep;
        rtv.ptr += rtvStep;
    }
}

// All levels start and finish in shader-read state.
inline void RecordColorMips(ID3D12GraphicsCommandList* cmd, ID3D12Resource* texture,
                            D3D12_GPU_DESCRIPTOR_HANDLE srv, D3D12_CPU_DESCRIPTOR_HANDLE rtv,
                            UINT srvStep, UINT rtvStep, UINT textureTable) {
    const auto desc = texture->GetDesc();
    UINT width = static_cast<UINT>(desc.Width), height = desc.Height;
    constexpr auto read = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    for (UINT mip = 1; mip < desc.MipLevels; ++mip) {
        if (width > 1) width /= 2;
        if (height > 1) height /= 2;
        D3D12_RESOURCE_BARRIER transition{};
        transition.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        transition.Transition = {texture, mip, read, D3D12_RESOURCE_STATE_RENDER_TARGET};
        cmd->ResourceBarrier(1, &transition);
        const D3D12_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        const D3D12_RECT clip{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        cmd->RSSetViewports(1, &viewport);
        cmd->RSSetScissorRects(1, &clip);
        cmd->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        cmd->SetGraphicsRootDescriptorTable(textureTable, srv);
        cmd->DrawInstanced(3, 1, 0, 0);
        transition.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        transition.Transition.StateAfter = read;
        cmd->ResourceBarrier(1, &transition);
        srv.ptr += srvStep;
        rtv.ptr += rtvStep;
    }
}

inline DXGI_FORMAT SrgbViewFormat(DXGI_FORMAT format) noexcept {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
    case DXGI_FORMAT_B8G8R8A8_UNORM: return DXGI_FORMAT_B8G8R8A8_UNORM_SRGB;
    case DXGI_FORMAT_B8G8R8X8_UNORM: return DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
    case DXGI_FORMAT_BC1_UNORM: return DXGI_FORMAT_BC1_UNORM_SRGB;
    case DXGI_FORMAT_BC2_UNORM: return DXGI_FORMAT_BC2_UNORM_SRGB;
    case DXGI_FORMAT_BC3_UNORM: return DXGI_FORMAT_BC3_UNORM_SRGB;
    case DXGI_FORMAT_BC7_UNORM: return DXGI_FORMAT_BC7_UNORM_SRGB;
    default: return format;
    }
}

inline bool SupportsSrgbViewCast(ID3D12Device* device) noexcept {
    D3D12_FEATURE_DATA_D3D12_OPTIONS3 options{};
    return SUCCEEDED(device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3, &options, sizeof(options))) &&
        options.CastingFullyTypedFormatSupported;
}

} // namespace mms::dx12
