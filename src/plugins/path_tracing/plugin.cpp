#include <mms/cpp/ui.hpp>
#include <mms/dx12_viewport.h>

#include <DirectXMath.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <new>

#include "Composite.h"
#include "Denoise.h"
#include "Fullscreen.h"
#include "Trace.h"
#include "environment.hpp"
#include "project_settings.hpp"
#include "settings_dialog.hpp"

namespace {
using Microsoft::WRL::ComPtr;
using mms::sdk::Header;
using mms::sdk::Text;
using namespace DirectX;

struct Constants {
    XMFLOAT4X4 inverseWvp;
    XMFLOAT3 sunDirection;
    uint32_t vertexStride;
    uint32_t width, height, environmentWidth, environmentHeight;
    Settings settings;
    uint32_t normalOffset, uvOffset, filterStep, historyFrames;
    XMFLOAT3 sunColor;
    uint32_t useHistory;
};
static_assert(sizeof(Constants) == 44 * sizeof(uint32_t));
constexpr UINT constantCount = sizeof(Constants) / sizeof(uint32_t);

struct Material {
    uint32_t firstIndex, textureIndex, linearTexture, mode;
    float diffuse[4], tintEmission[4], pbr[4], scattering[4];
};
static_assert(sizeof(Material) == 80);

void Check(HRESULT result) {
    if (FAILED(result)) throw result;
}

ComPtr<ID3D12Resource> MakeBuffer(ID3D12Device* device, UINT64 bytes, D3D12_HEAP_TYPE type,
                               D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags) {
    D3D12_HEAP_PROPERTIES heap{};
    heap.Type = type;
    heap.CreationNodeMask = heap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = 1;
    desc.DepthOrArraySize = 1;
    desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = flags;
    ComPtr<ID3D12Resource> result;
    Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr,
                                          IID_PPV_ARGS(&result)));
    return result;
}

void EnsureUav(ID3D12Device* device, ComPtr<ID3D12Resource>& buffer, UINT64 bytes,
               D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_UNORDERED_ACCESS) {
    if (!buffer || buffer->GetDesc().Width < bytes)
        buffer = MakeBuffer(device, bytes, D3D12_HEAP_TYPE_DEFAULT, state,
                            D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS);
}

void UavBarrier(ID3D12GraphicsCommandList* commands, ID3D12Resource* resource) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
    barrier.UAV.pResource = resource;
    commands->ResourceBarrier(1, &barrier);
}

void Transition(ID3D12GraphicsCommandList* commands, ID3D12Resource* resource,
                D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    commands->ResourceBarrier(1, &barrier);
}

D3D12_ROOT_PARAMETER RootDescriptor(D3D12_ROOT_PARAMETER_TYPE type, UINT shaderRegister) {
    D3D12_ROOT_PARAMETER parameter{};
    parameter.ParameterType = type;
    parameter.Descriptor.ShaderRegister = shaderRegister;
    return parameter;
}

ComPtr<ID3D12RootSignature> MakeRoot(ID3D12Device* device, const D3D12_ROOT_PARAMETER* params,
                                   UINT count, const D3D12_STATIC_SAMPLER_DESC* sampler = nullptr) {
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = count;
    desc.pParameters = params;
    desc.NumStaticSamplers = sampler ? 1 : 0;
    desc.pStaticSamplers = sampler;
    ComPtr<ID3DBlob> serialized;
    Check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &serialized, nullptr));
    ComPtr<ID3D12RootSignature> root;
    Check(device->CreateRootSignature(0, serialized->GetBufferPointer(), serialized->GetBufferSize(),
                                      IID_PPV_ARGS(&root)));
    return root;
}

struct Slot {
    ComPtr<ID3D12Resource> blas, tlas, scratch, instance, image, direct, filtered, guides, materials;
    ComPtr<ID3D12DescriptorHeap> textures;
};

bool PrepareMaterials(ID3D12Device* device, const MmsDx12ViewportFrameV1_1& frame, Slot& slot,
                      std::vector<D3D12_RAYTRACING_GEOMETRY_DESC>& geometry,
                      const MmsDx12ViewportMaterialIdentityV1* identities,
                      const MaterialOverrides* overrides) {
    if (!frame.materials || !frame.materialCount || frame.materialCount > maxMaterials) return false;
    if (!slot.textures) {
        D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, maxMaterials + 1,
                                       D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        Check(device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&slot.textures)));
    }
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    const auto start = slot.textures->GetCPUDescriptorHandleForHeapStart().ptr;
    D3D12_SHADER_RESOURCE_VIEW_DESC textureDesc{};
    textureDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    textureDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    textureDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    textureDesc.Texture2D.MipLevels = 1;
    device->CreateShaderResourceView(nullptr, &textureDesc, {start});
    const auto& base = frame.base;
    const auto vertexAddress = base.vertices->GetGPUVirtualAddress();
    const auto indexAddress = base.indices->GetGPUVirtualAddress();
    std::map<ID3D12Resource*, uint32_t> textureIndices;
    std::vector<Material> materials;
    materials.reserve(frame.materialCount);
    geometry.reserve(frame.materialCount);
    uint32_t nextIndex = 0;
    for (UINT i = 0; i < frame.materialCount; ++i) {
        const auto& source = frame.materials[i];
        if (source.firstIndex != nextIndex || !source.indexCount || source.indexCount % 3 ||
            source.indexCount > base.indexCount - nextIndex)
            return false;
        nextIndex += source.indexCount;
        Material material{};
        material.firstIndex = source.firstIndex;
        std::copy_n(source.diffuse, 4, material.diffuse);
        if (identities && overrides && identities[i].modelPath && *identities[i].modelPath) {
            const auto& identity = identities[i];
            const auto found = overrides->find(MaterialKeyView{identity.modelPath, identity.modelSlot, identity.materialIndex});
            if (found != overrides->end()) {
                const auto& value = found->second;
                material.mode = value.mode;
                material.diffuse[3] *= value.opacity;
                material.tintEmission[0] = value.red;
                material.tintEmission[1] = value.green;
                material.tintEmission[2] = value.blue;
                material.tintEmission[3] = value.emission;
                material.pbr[0] = value.roughness;
                material.pbr[1] = value.metallic;
                material.pbr[2] = value.ior;
                material.scattering[0] = value.scattering;
                material.scattering[1] = std::min(value.radius, maxScatteringRadius);
            }
        }
        if (auto* texture = source.diffuseTexture) {
            auto [found, inserted] = textureIndices.try_emplace(texture, static_cast<uint32_t>(textureIndices.size()) + 1);
            material.textureIndex = found->second;
            const auto desc = texture->GetDesc();
            material.linearTexture = desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT ||
                                     desc.Format == DXGI_FORMAT_R32G32B32A32_FLOAT;
            if (inserted) {
                textureDesc.Format = desc.Format;
                textureDesc.Texture2D.MipLevels = desc.MipLevels;
                device->CreateShaderResourceView(texture, &textureDesc, {start + SIZE_T(material.textureIndex) * step});
            }
        }
        materials.push_back(material);

        D3D12_RAYTRACING_GEOMETRY_DESC range{};
        range.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        range.Flags = (source.flags & MMS_DX12_VIEWPORT_MATERIAL_ALPHA) || material.diffuse[3] < 1.f
            ? D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION : D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE;
        auto& triangles = range.Triangles;
        triangles.IndexFormat = DXGI_FORMAT_R32_UINT;
        triangles.VertexFormat = DXGI_FORMAT_R32G32B32_FLOAT;
        triangles.IndexCount = source.indexCount;
        triangles.VertexCount = base.vertexCount;
        triangles.IndexBuffer = indexAddress + uint64_t(source.firstIndex) * sizeof(uint32_t);
        triangles.VertexBuffer = {vertexAddress, base.vertexStride};
        geometry.push_back(range);
    }
    if (nextIndex != base.indexCount) return false;
    const UINT64 bytes = materials.size() * sizeof(Material);
    if (!slot.materials || slot.materials->GetDesc().Width < bytes)
        slot.materials = MakeBuffer(device, bytes, D3D12_HEAP_TYPE_UPLOAD,
                                    D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE);
    void* mapped;
    const D3D12_RANGE noRead{0, 0};
    Check(slot.materials->Map(0, &noRead, &mapped));
    std::memcpy(mapped, materials.data(), static_cast<size_t>(bytes));
    slot.materials->Unmap(0, nullptr);
    return true;
}

struct Renderer {
    uint64_t generation = 0;
    bool failed = false;
    bool reported = false;
    ComPtr<ID3D12Device5> device;
    ComPtr<ID3D12RootSignature> traceRoot, denoiseRoot, compositeRoot;
    ComPtr<ID3D12PipelineState> tracePso, denoisePso, compositePso;
    ComPtr<ID3D12Resource> environment;
    std::map<uint32_t, Slot> slots;
    ComPtr<ID3D12Resource> history, convergedIndirect, convergedDirect;
    uint64_t historyRevision = 0;
    uint32_t accumulatedFrames = 0;

    bool Initialize(ID3D12Device* source, const EnvironmentImage& hdr) {
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        D3D12_FEATURE_DATA_D3D12_OPTIONS binding{};
        D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{D3D_SHADER_MODEL_6_5};
        if (FAILED(source->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) ||
            options.RaytracingTier < D3D12_RAYTRACING_TIER_1_1 ||
            FAILED(source->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &binding, sizeof(binding))) ||
            binding.ResourceBindingTier < D3D12_RESOURCE_BINDING_TIER_2 ||
            FAILED(source->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel))) ||
            shaderModel.HighestShaderModel < D3D_SHADER_MODEL_6_5)
            return false;
        Check(source->QueryInterface(IID_PPV_ARGS(&device)));

        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants.Num32BitValues = constantCount;
        const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 5, 0, 0};
        D3D12_ROOT_PARAMETER textureTable{};
        textureTable.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        textureTable.DescriptorTable = {1, &range};
        D3D12_STATIC_SAMPLER_DESC sampler{};
        sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
        sampler.ComparisonFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        sampler.MaxAnisotropy = 1;
        sampler.MaxLOD = D3D12_FLOAT32_MAX;
        const D3D12_ROOT_PARAMETER traceParams[] = {
            constants,
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 0),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 1),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 3),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 4),
            textureTable,
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 1),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 2),
            RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 3),
        };
        traceRoot = MakeRoot(source, traceParams, ARRAYSIZE(traceParams), &sampler);
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = traceRoot.Get();
        compute.CS = {TraceBytecode, sizeof(TraceBytecode)};
        Check(source->CreateComputePipelineState(&compute, IID_PPV_ARGS(&tracePso)));

        const D3D12_ROOT_PARAMETER denoiseParams[] = {
            constants, traceParams[1], traceParams[2], RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
        };
        denoiseRoot = MakeRoot(source, denoiseParams, ARRAYSIZE(denoiseParams));
        compute.pRootSignature = denoiseRoot.Get();
        compute.CS = {DenoiseBytecode, sizeof(DenoiseBytecode)};
        Check(source->CreateComputePipelineState(&compute, IID_PPV_ARGS(&denoisePso)));

        const D3D12_ROOT_PARAMETER compositeParams[] = {constants, traceParams[1], traceParams[2]};
        compositeRoot = MakeRoot(source, compositeParams, ARRAYSIZE(compositeParams));
        D3D12_GRAPHICS_PIPELINE_STATE_DESC graphics{};
        graphics.pRootSignature = compositeRoot.Get();
        graphics.VS = {FullscreenBytecode, sizeof(FullscreenBytecode)};
        graphics.PS = {CompositeBytecode, sizeof(CompositeBytecode)};
        auto& target = graphics.BlendState.RenderTarget[0];
        target.SrcBlend = target.SrcBlendAlpha = D3D12_BLEND_ONE;
        target.DestBlend = target.DestBlendAlpha = D3D12_BLEND_ZERO;
        target.BlendOp = target.BlendOpAlpha = D3D12_BLEND_OP_ADD;
        target.LogicOp = D3D12_LOGIC_OP_NOOP;
        target.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        graphics.SampleMask = UINT_MAX;
        graphics.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        graphics.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        graphics.RasterizerState.DepthClipEnable = TRUE;
        graphics.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_ALWAYS;
        graphics.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        graphics.NumRenderTargets = 1;
        graphics.RTVFormats[0] = DXGI_FORMAT_B8G8R8A8_UNORM;
        graphics.SampleDesc.Count = 1;
        Check(source->CreateGraphicsPipelineState(&graphics, IID_PPV_ARGS(&compositePso)));

        const UINT64 bytes = hdr.pixels.size() * sizeof(hdr.pixels[0]);
        environment = MakeBuffer(source, std::max<UINT64>(bytes, 16), D3D12_HEAP_TYPE_UPLOAD,
                                 D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE);
        const D3D12_RANGE noRead{0, 0};
        void* pixels;
        Check(environment->Map(0, &noRead, &pixels));
        if (bytes) std::memcpy(pixels, hdr.pixels.data(), static_cast<size_t>(bytes));
        else std::memset(pixels, 0, 16);
        environment->Unmap(0, nullptr);
        return true;
    }

    void Composite(ID3D12GraphicsCommandList* commands, const MmsDx12ViewportFrameV1& frame,
                   const Constants& values, ID3D12Resource* indirect, ID3D12Resource* direct) {
        constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        constexpr auto pixelRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        Transition(commands, indirect, uav, pixelRead);
        Transition(commands, direct, uav, pixelRead);
        commands->SetGraphicsRootSignature(compositeRoot.Get());
        commands->SetPipelineState(compositePso.Get());
        commands->SetGraphicsRoot32BitConstants(0, constantCount, &values, 0);
        commands->SetGraphicsRootShaderResourceView(1, indirect->GetGPUVirtualAddress());
        commands->SetGraphicsRootShaderResourceView(2, direct->GetGPUVirtualAddress());
        const D3D12_VIEWPORT viewport{0, 0, float(frame.width), float(frame.height), 0, 1};
        const D3D12_RECT rect{0, 0, LONG(frame.width), LONG(frame.height)};
        commands->RSSetViewports(1, &viewport);
        commands->RSSetScissorRects(1, &rect);
        commands->OMSetRenderTargets(1, &frame.colorRtv, FALSE, nullptr);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->DrawInstanced(3, 1, 0, 0);
        Transition(commands, indirect, pixelRead, uav);
        Transition(commands, direct, pixelRead, uav);
    }

    MmsResult Record(const MmsDx12ViewportFrameV1_3& viewport, const EnvironmentImage& hdr,
                     Settings settings, uint32_t accumulationLimit,
                     const MmsDx12ViewportMaterialIdentityV1* identities = nullptr,
                     const MaterialOverrides* overrides = nullptr) {
        const auto& lighting = viewport.lighting;
        const auto& extended = lighting.geometry;
        const auto& frame = extended.base;
        LimitQuality(settings, accumulationLimit);
        const uint64_t revision = accumulationLimit > 1 ? viewport.sceneRevision : 0;
        Constants values{};
        values.width = frame.width;
        values.height = frame.height;
        values.settings = settings;
        if (revision && historyRevision == revision) {
            if (accumulatedFrames >= accumulationLimit && convergedIndirect && convergedDirect) {
                IUnknown* resources[] = {convergedIndirect.Get(), convergedDirect.Get(),
                                        compositeRoot.Get(), compositePso.Get()};
                for (auto* resource : resources) {
                    const auto result = frame.retain(frame.lifetime, resource);
                    if (result != MMS_OK) return result;
                }
                Composite(frame.commands, frame, values, convergedIndirect.Get(), convergedDirect.Get());
                return MMS_OK;
            }
            values.historyFrames = accumulatedFrames;
        }
        values.useHistory = revision != 0;
        XMFLOAT4X4 wvp;
        std::memcpy(&wvp, viewport.unjitteredWorldViewProjection, sizeof(wvp));
        XMVECTOR determinant;
        const auto inverse = XMMatrixInverse(&determinant, XMLoadFloat4x4(&wvp));
        const float det = XMVectorGetX(determinant);
        if (!std::isfinite(det) || det == 0 || XMMatrixIsInfinite(inverse) || XMMatrixIsNaN(inverse))
            return MMS_E_NOT_READY;
        XMStoreFloat4x4(&values.inverseWvp, inverse);
        auto light = XMVectorSet(-frame.lightDirection[0], -frame.lightDirection[1], -frame.lightDirection[2], 0);
        const float length = XMVectorGetX(XMVector3LengthSq(light));
        if (!std::isfinite(length) || length < 1e-8f) light = XMVectorSet(0, 1, 0, 0);
        XMStoreFloat3(&values.sunDirection, XMVector3Normalize(light));
        values.vertexStride = frame.vertexStride;
        values.environmentWidth = hdr.width;
        values.environmentHeight = hdr.height;
        values.normalOffset = extended.normalOffset;
        values.uvOffset = extended.uvOffset;
        // Map the MMS neutral light setting to a white key at unit intensity.
        constexpr float neutral = 0.602f;
        const auto channel = [neutral](float value) { return std::isfinite(value) ? std::max(0.f, value) : neutral; };
        values.sunColor = {channel(lighting.lightColor[0]) / neutral,
                           channel(lighting.lightColor[1]) / neutral,
                           channel(lighting.lightColor[2]) / neutral};

        auto& slot = slots[frame.slot];
        std::vector<D3D12_RAYTRACING_GEOMETRY_DESC> geometry;
        if (!PrepareMaterials(device.Get(), extended, slot, geometry, identities, overrides)) return MMS_E_ARGUMENT;

        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC bottom{};
        bottom.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL;
        bottom.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        bottom.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        bottom.Inputs.NumDescs = static_cast<UINT>(geometry.size());
        bottom.Inputs.pGeometryDescs = geometry.data();
        D3D12_BUILD_RAYTRACING_ACCELERATION_STRUCTURE_DESC top{};
        top.Inputs.Type = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL;
        top.Inputs.DescsLayout = D3D12_ELEMENTS_LAYOUT_ARRAY;
        top.Inputs.Flags = D3D12_RAYTRACING_ACCELERATION_STRUCTURE_BUILD_FLAG_PREFER_FAST_BUILD;
        top.Inputs.NumDescs = 1;
        D3D12_RAYTRACING_ACCELERATION_STRUCTURE_PREBUILD_INFO bottomSize{}, topSize{};
        device->GetRaytracingAccelerationStructurePrebuildInfo(&bottom.Inputs, &bottomSize);
        device->GetRaytracingAccelerationStructurePrebuildInfo(&top.Inputs, &topSize);
        if (!bottomSize.ResultDataMaxSizeInBytes || !topSize.ResultDataMaxSizeInBytes) return MMS_E_FAILED;
        EnsureUav(device.Get(), slot.blas, bottomSize.ResultDataMaxSizeInBytes,
                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        EnsureUav(device.Get(), slot.tlas, topSize.ResultDataMaxSizeInBytes,
                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        EnsureUav(device.Get(), slot.scratch, std::max(bottomSize.ScratchDataSizeInBytes, topSize.ScratchDataSizeInBytes));
        const UINT64 pixels = UINT64(frame.width) * frame.height;
        EnsureUav(device.Get(), slot.image, pixels * sizeof(XMFLOAT3));
        EnsureUav(device.Get(), slot.direct, pixels * sizeof(XMFLOAT3));
        EnsureUav(device.Get(), history, (revision ? pixels : 1) * 2 * sizeof(XMFLOAT3));
        EnsureUav(device.Get(), slot.guides, (settings.denoisePasses ? pixels : 1) * sizeof(XMUINT4));
        if (settings.denoisePasses) EnsureUav(device.Get(), slot.filtered, pixels * sizeof(XMFLOAT3));
        if (!slot.instance)
            slot.instance = MakeBuffer(device.Get(), sizeof(D3D12_RAYTRACING_INSTANCE_DESC), D3D12_HEAP_TYPE_UPLOAD,
                                       D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE);

        D3D12_RAYTRACING_INSTANCE_DESC instance{};
        instance.Transform[0][0] = instance.Transform[1][1] = instance.Transform[2][2] = 1;
        instance.InstanceMask = 255;
        instance.AccelerationStructure = slot.blas->GetGPUVirtualAddress();
        void* mapped;
        const D3D12_RANGE noRead{0, 0};
        Check(slot.instance->Map(0, &noRead, &mapped));
        std::memcpy(mapped, &instance, sizeof(instance));
        slot.instance->Unmap(0, nullptr);
        bottom.DestAccelerationStructureData = instance.AccelerationStructure;
        top.DestAccelerationStructureData = slot.tlas->GetGPUVirtualAddress();
        top.Inputs.InstanceDescs = slot.instance->GetGPUVirtualAddress();
        bottom.ScratchAccelerationStructureData = top.ScratchAccelerationStructureData = slot.scratch->GetGPUVirtualAddress();

        ComPtr<ID3D12GraphicsCommandList4> commands;
        Check(frame.commands->QueryInterface(IID_PPV_ARGS(&commands)));
        IUnknown* resources[] = {slot.blas.Get(), slot.tlas.Get(), slot.scratch.Get(), slot.instance.Get(),
                                slot.image.Get(), environment.Get(), traceRoot.Get(), tracePso.Get(),
                                compositeRoot.Get(), compositePso.Get(), slot.materials.Get(), slot.textures.Get(),
                                slot.guides.Get(), denoiseRoot.Get(), denoisePso.Get(), slot.filtered.Get(), slot.direct.Get(),
                                history.Get()};
        for (auto* resource : resources) {
            if (!resource) continue;
            const auto result = frame.retain(frame.lifetime, resource);
            if (result != MMS_OK) return result;
        }
        commands->BuildRaytracingAccelerationStructure(&bottom, 0, nullptr);
        UavBarrier(commands.Get(), nullptr);
        commands->BuildRaytracingAccelerationStructure(&top, 0, nullptr);
        UavBarrier(commands.Get(), slot.tlas.Get());
        commands->SetComputeRootSignature(traceRoot.Get());
        commands->SetPipelineState(tracePso.Get());
        ID3D12DescriptorHeap* heaps[] = {slot.textures.Get()};
        commands->SetDescriptorHeaps(ARRAYSIZE(heaps), heaps);
        commands->SetComputeRoot32BitConstants(0, constantCount, &values, 0);
        commands->SetComputeRootShaderResourceView(1, top.DestAccelerationStructureData);
        commands->SetComputeRootShaderResourceView(2, frame.vertices->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(3, frame.indices->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(4, environment->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(5, slot.materials->GetGPUVirtualAddress());
        commands->SetComputeRootDescriptorTable(6, slot.textures->GetGPUDescriptorHandleForHeapStart());
        commands->SetComputeRootUnorderedAccessView(7, slot.image->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(8, slot.guides->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(9, slot.direct->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(10, history->GetGPUVirtualAddress());
        const UINT groupsX = (frame.width + 7) / 8, groupsY = (frame.height + 7) / 8;
        commands->Dispatch(groupsX, groupsY, 1);
        if (revision) UavBarrier(commands.Get(), history.Get());

        constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        constexpr auto computeRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        auto* resolved = slot.image.Get();
        if (settings.denoisePasses) {
            auto* output = slot.filtered.Get();
            Transition(commands.Get(), slot.guides.Get(), uav, computeRead);
            commands->SetComputeRootSignature(denoiseRoot.Get());
            commands->SetPipelineState(denoisePso.Get());
            commands->SetComputeRootShaderResourceView(2, slot.guides->GetGPUVirtualAddress());
            for (UINT pass = 0; pass < settings.denoisePasses; ++pass) {
                Transition(commands.Get(), resolved, uav, computeRead);
                values.filterStep = 1u << pass;
                commands->SetComputeRoot32BitConstants(0, constantCount, &values, 0);
                commands->SetComputeRootShaderResourceView(1, resolved->GetGPUVirtualAddress());
                commands->SetComputeRootUnorderedAccessView(3, output->GetGPUVirtualAddress());
                commands->Dispatch(groupsX, groupsY, 1);
                Transition(commands.Get(), resolved, computeRead, uav);
                std::swap(resolved, output);
            }
            Transition(commands.Get(), slot.guides.Get(), computeRead, uav);
        }
        Composite(commands.Get(), frame, values, resolved, slot.direct.Get());
        historyRevision = revision;
        accumulatedFrames = revision ? values.historyFrames + 1 : 0;
        if (revision && accumulatedFrames >= accumulationLimit) {
            convergedIndirect = resolved;
            convergedDirect = slot.direct;
        } else {
            convergedIndirect.Reset();
            convergedDirect.Reset();
        }
        if (viewport.requestNextFrame && revision && accumulatedFrames < accumulationLimit)
            *viewport.requestNextFrame = 1;
        return MMS_OK;
    }
};

struct Plugin {
    MmsHostV1 host;
    MmsDx12ViewportApiV1_4 viewport;
    mms::sdk::CommandUi ui, settingsUi;
    EnvironmentImage environment;
    ProjectSettings defaults, project;
    std::vector<EditableMaterial> catalog;
    uint64_t projectGeneration = 0;
    MmsHandle serializer = 0;
    bool settingsOpen = false;
    Renderer renderer;
    bool enabled = false;

    Plugin(const MmsHostV1& host, MmsDx12ViewportApiV1_4 viewport, mms::sdk::UiServices services)
        : host(host), viewport(viewport), ui(services), settingsUi(std::move(services)) {}
};

MmsResult MMS_CALL Record(void* context, const MmsDx12ViewportFrameV1* frame) noexcept {
    auto& plugin = *static_cast<Plugin*>(context);
    auto& renderer = plugin.renderer;
    if (!frame || frame->h.size < sizeof(MmsDx12ViewportFrameV1_4) || frame->h.major != 1 ||
        frame->h.minor < MMS_DX12_VIEWPORT_PROJECT_PREVIEW_MINOR ||
        !frame->device || !frame->commands || !frame->retain || !frame->width || !frame->height ||
        !frame->vertices || !frame->indices || frame->vertexCount < 3 || frame->vertexStride < 12 ||
        frame->indexCount < 3 || frame->indexCount % 3)
        return MMS_E_NOT_READY;
    const auto& extendedViewport = *reinterpret_cast<const MmsDx12ViewportFrameV1_4*>(frame);
    const auto& viewport = extendedViewport.accumulation;
    const auto& lighting = viewport.lighting;
    const auto& extended = lighting.geometry;
    if (extended.normalOffset > frame->vertexStride - 12 || extended.uvOffset > frame->vertexStride - 8 ||
        (extended.normalOffset | extended.uvOffset | frame->vertexStride) % 4)
        return MMS_E_ARGUMENT;
    if (renderer.generation != frame->deviceGeneration) {
        renderer = {};
        renderer.generation = frame->deviceGeneration;
    }
    if (renderer.failed) return MMS_E_NOT_READY;
    try {
        if (extended.materialCount <= maxMaterials)
            UpdateMaterialCatalog(plugin.catalog, extendedViewport.materialIdentities, extended.materialCount);
        if (!renderer.device && !renderer.Initialize(frame->device, plugin.environment)) {
            renderer.failed = true;
            plugin.host.log(plugin.host.context, 2, Text("路径追踪需要 DXR 1.1、Shader Model 6.5 和资源绑定层级 2"));
            return MMS_E_UNSUPPORTED;
        }
        const bool wasConverged = renderer.historyRevision == viewport.sceneRevision &&
                                  renderer.accumulatedFrames >= plugin.project.accumulationFrames;
        const auto result = renderer.Record(viewport, plugin.environment, plugin.project.render, plugin.project.accumulationFrames,
                                            extendedViewport.materialIdentities, &plugin.project.materials);
        if (result == MMS_OK && !renderer.reported) {
            renderer.reported = true;
            const auto textured = std::count_if(extended.materials, extended.materials + extended.materialCount,
                [](const MmsDx12ViewportMaterialV1& material) { return material.diffuseTexture != nullptr; });
            char message[192];
            std::snprintf(message, sizeof(message),
                "DXR 路径追踪已录制首帧 materials=%u textured=%u denoise=%u light=(%.3f,%.3f,%.3f)",
                extended.materialCount, static_cast<unsigned>(textured), plugin.project.render.denoisePasses,
                lighting.lightColor[0], lighting.lightColor[1], lighting.lightColor[2]);
            plugin.host.log(plugin.host.context, 1, Text(message));
        }
        if (result == MMS_OK && !wasConverged && renderer.accumulatedFrames >= plugin.project.accumulationFrames) {
            char message[128];
            std::snprintf(message, sizeof(message), "DXR 路径追踪累积完成 frames=%u samples=%u",
                renderer.accumulatedFrames, renderer.accumulatedFrames * plugin.project.render.samplesPerPixel);
            plugin.host.log(plugin.host.context, 1, Text(message));
        }
        return result;
    } catch (...) {
        renderer.failed = true;
        plugin.host.log(plugin.host.context, 2, Text("DXR 路径追踪录制失败，已保留普通视口"));
        return MMS_E_FAILED;
    }
}

void MMS_CALL Retire(void* context, uint64_t generation) noexcept {
    auto& plugin = *static_cast<Plugin*>(context);
    if (plugin.renderer.generation == generation) {
        plugin.renderer = {};
        plugin.catalog.clear();
    }
}

void InvalidatePreview(Plugin& plugin) noexcept {
    plugin.renderer.historyRevision = 0;
    plugin.renderer.accumulatedFrames = 0;
}

MmsResult RegisterProjectSettings(Plugin& plugin) {
    const MmsSerializerV1 serializer{Header<MmsSerializerV1>(), &plugin,
        [](void* context, MmsBytes bytes, uint32_t schema, MmsHandle* out) noexcept -> MmsResult {
            if (schema != 0 && schema != projectSchema) return MMS_E_VERSION;
            try {
                auto settings = std::make_unique<ProjectSettings>(static_cast<Plugin*>(context)->defaults);
                if (schema && !DecodeProject(bytes, *settings)) return MMS_E_ARGUMENT;
                *out = reinterpret_cast<MmsHandle>(settings.release());
                return MMS_OK;
            } catch (...) { return MMS_E_MEMORY; }
        }, [](void* context, MmsHandle candidate) noexcept {
            auto& plugin = *static_cast<Plugin*>(context);
            std::unique_ptr<ProjectSettings> state(reinterpret_cast<ProjectSettings*>(candidate));
            plugin.project = std::move(*state);
            ++plugin.projectGeneration;
            plugin.catalog.clear();
            InvalidatePreview(plugin);
        }, [](void*, MmsHandle candidate) noexcept {
            delete reinterpret_cast<ProjectSettings*>(candidate);
        }, [](void* context, MmsBytes* data, uint32_t* schema, MmsHandle* lease) noexcept -> MmsResult {
            try {
                auto bytes = std::make_unique<std::vector<uint8_t>>(EncodeProject(static_cast<Plugin*>(context)->project));
                *data = {bytes->data(), bytes->size()};
                *schema = projectSchema;
                *lease = reinterpret_cast<MmsHandle>(bytes.release());
                return MMS_OK;
            } catch (...) { return MMS_E_MEMORY; }
        }, [](void*, MmsHandle lease) noexcept { delete reinterpret_cast<std::vector<uint8_t>*>(lease); }
    };
    return plugin.host.registerProvider(plugin.host.context, Text("mms.serializer"), Text("org.mmd-next.path-tracing"),
                                        &serializer, sizeof(serializer), &plugin.serializer);
}

MmsResult MMS_CALL OpenSettings(void* context, MmsObjectRef, MmsSpan args, MmsHandle transaction) noexcept {
    if (args.count || transaction) return MMS_E_ARGUMENT;
    auto& plugin = *static_cast<Plugin*>(context);
    if (plugin.settingsOpen) return MMS_E_BUSY;
    plugin.settingsOpen = true;
    MmsResult result = MMS_OK;
    try {
        const auto generation = plugin.projectGeneration;
        SettingsDialog dialog(plugin.project, plugin.defaults, plugin.catalog);
        const auto choice = dialog.Show(GetActiveWindow());
        if (choice == -1) result = MMS_E_FAILED;
        else if (choice == IDOK && generation != plugin.projectGeneration) result = MMS_E_NOT_READY;
        else if (choice == IDOK && EncodeProject(dialog.draft) != EncodeProject(plugin.project)) {
            result = plugin.viewport.projectChanged(plugin.viewport.base.context);
            if (result == MMS_OK) {
                plugin.project = std::move(dialog.draft);
                InvalidatePreview(plugin);
            }
        }
    } catch (...) { result = MMS_E_FAILED; }
    plugin.settingsOpen = false;
    return result;
}

MmsResult MMS_CALL GetState(void* context, MmsObjectRef, MmsCommandStateV1* out) noexcept {
    if (!out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {};
    out->h = Header<MmsCommandStateV1>();
    out->enabled = out->visible = 1;
    out->checked = static_cast<Plugin*>(context)->enabled;
    return MMS_OK;
}

MmsResult MMS_CALL GetSettingsState(void* context, MmsObjectRef, MmsCommandStateV1* out) noexcept {
    if (!out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {};
    out->h = Header<MmsCommandStateV1>();
    out->visible = 1;
    out->enabled = !static_cast<Plugin*>(context)->settingsOpen;
    return MMS_OK;
}

MmsResult MMS_CALL Toggle(void* context, MmsObjectRef, MmsSpan args, MmsHandle transaction) noexcept {
    if (args.count || transaction) return MMS_E_ARGUMENT;
    auto& plugin = *static_cast<Plugin*>(context);
    const bool enable = !plugin.enabled;
    const auto result = plugin.viewport.base.setCallbacks(plugin.viewport.base.context, enable ? Record : nullptr,
                                                     enable ? Retire : nullptr, enable ? &plugin : nullptr);
    if (result == MMS_OK) {
        plugin.enabled = enable;
        if (!enable) {
            plugin.renderer = {};
            plugin.catalog.clear();
        }
    }
    return result;
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) noexcept {
    if (!out) return MMS_E_ARGUMENT;
    *out = nullptr;
    if (!host || !info || host->h.size < sizeof(*host) || info->h.size < sizeof(*info) ||
        !host->queryService || !host->log)
        return MMS_E_ARGUMENT;
    if (host->h.major != 1 || info->h.major != 1) return MMS_E_VERSION;
    MmsDx12ViewportApiV1_4 viewport{};
    auto result = host->queryService(host->context, Text(MMS_DX12_VIEWPORT_SERVICE),
                                     1, MMS_DX12_VIEWPORT_PROJECT_PREVIEW_MINOR, sizeof(viewport), &viewport);
    if (result != MMS_OK) return result;
    if (!viewport.base.setCallbacks || !viewport.projectChanged || !host->registerProvider || !host->unregisterProvider) return MMS_E_UNSUPPORTED;
    mms::sdk::UiServices services;
    result = mms::sdk::UiServices::Query(*host, services);
    if (result != MMS_OK) return result;
    auto plugin = std::unique_ptr<Plugin>(new (std::nothrow) Plugin(*host, viewport, std::move(services)));
    if (!plugin) return MMS_E_MEMORY;
    try {
        if (info->packagePath.data && info->packagePath.bytes) {
            const auto* path = info->packagePath.data;
            const auto package = std::filesystem::u8path(path, path + info->packagePath.bytes);
            plugin->defaults = LoadDefaults(package / "lighting.ini");
            plugin->project = plugin->defaults;
            plugin->environment = LoadEnvironment(package / "environment.hdr");
        }
    } catch (...) {
        host->log(host->context, 2, Text("environment.hdr 无法读取，使用程序天空"));
    }
    *out = plugin.release();
    return MMS_OK;
}

MmsResult MMS_CALL Start(void* context) noexcept {
    auto& plugin = *static_cast<Plugin*>(context);
    const auto registered = RegisterProjectSettings(plugin);
    if (registered != MMS_OK) return registered;
    mms::sdk::CommandUiSpec menu;
    menu.id = "org.mmd-next.path-tracing.toggle";
    menu.owner = "org.mmd-next.path-tracing";
    menu.label = "路径追踪预览（DXR）";
    menu.description = "切换 DX12 主视口的路径追踪预览";
    menu.context = &plugin;
    menu.getState = GetState;
    menu.invoke = Toggle;
    menu.menu.id = "org.mmd-next.path-tracing.menu";
    const auto result = plugin.ui.Register(menu);
    if (result != MMS_OK) return result;
    menu.id = "org.mmd-next.path-tracing.settings";
    menu.label = "路径追踪设置…";
    menu.description = "编辑当前工程的渲染参数和材质";
    menu.getState = GetSettingsState;
    menu.invoke = OpenSettings;
    menu.menu.id = "org.mmd-next.path-tracing.settings.menu";
    return plugin.settingsUi.Register(menu);
}

void MMS_CALL OnEvent(void*, const MmsEventV1*) noexcept {}
MmsResult MMS_CALL Stop(void* context) noexcept {
    auto& plugin = *static_cast<Plugin*>(context);
    if (plugin.settingsOpen) return MMS_E_BUSY;
    if (plugin.serializer) {
        const auto result = plugin.host.unregisterProvider(plugin.host.context, plugin.serializer);
        if (result != MMS_OK) return result;
        plugin.serializer = 0;
    }
    plugin.renderer = {};
    const auto result = plugin.settingsUi.Close();
    if (result != MMS_OK) return result;
    return plugin.ui.Close();
}
void MMS_CALL Destroy(void* context) noexcept { delete static_cast<Plugin*>(context); }
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    uint32_t major, uint32_t minor, uint32_t outBytes, MmsPluginApiV1* out) {
    if (!out || outBytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    const MmsPluginApiV1 api{Header<MmsPluginApiV1>(), Create, Start, OnEvent, Stop, Destroy};
    std::memcpy(out, &api, sizeof(api));
    return MMS_OK;
}
