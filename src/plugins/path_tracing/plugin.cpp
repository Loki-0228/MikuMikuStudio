#include <mms/cpp/ui.hpp>
#include <mms/dx12_viewport.h>

#include <DirectXMath.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <new>
#include <optional>

#include "Composite.h"
#include "Denoise.h"
#include "Fullscreen.h"
#include "Trace.h"
#include "TraceSoftware.h"
#include "environment.hpp"
#include "project_settings.hpp"
#include "settings_dialog.hpp"
#ifdef MMS_WITH_NGX
#include <atomic>
#include <nvsdk_ngx_helpers_dlssd_d3d.h>
#include "CompositeRr.h"
#include "TraceRr.h"
#endif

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
    uint32_t normalOffset, uvOffset, filterAxis, historyFrames;
    XMFLOAT3 sunColor;
    uint32_t useHistory;
};
static_assert(sizeof(Constants) == 44 * sizeof(uint32_t));
constexpr UINT constantCount = sizeof(Constants) / sizeof(uint32_t);

struct Material {
    uint32_t firstIndex, textureIndex, textureFlags, mode;
    float diffuse[4], tintEmission[4], pbr[4], scattering[2];
    uint32_t opaque, scatteringColor;
    uint32_t toonTexture, sphereTexture, sphereMode, uv2Offset;
    uint32_t layerGroup, alphaObject;
    uint32_t shadowFlags;
};
static_assert(sizeof(Material) == 108);

struct GpuLight {
    XMFLOAT3 position;
    uint32_t type;
    XMFLOAT3 axisX;
    float width;
    XMFLOAT3 axisY;
    float height;
    XMFLOAT3 axisZ;
    float range;
    XMFLOAT3 color;
    float innerCos;
    float outerCos, cdf;
    uint32_t iesOffset;
    float rimPower;
};
static_assert(sizeof(GpuLight) == 96);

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
                                   UINT count, const D3D12_STATIC_SAMPLER_DESC* samplers = nullptr, UINT samplerCount = 0) {
    D3D12_ROOT_SIGNATURE_DESC desc{};
    desc.NumParameters = count;
    desc.pParameters = params;
    desc.NumStaticSamplers = samplerCount;
    desc.pStaticSamplers = samplers;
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
    ComPtr<ID3D12Resource> lights, photometry;
    ComPtr<ID3D12Resource> layerColor, directColor;
    ComPtr<ID3D12DescriptorHeap> layerRtv, directRtv;
};

constexpr UINT lightDescriptorBase = 3 * maxMaterials + 1;
#ifdef MMS_WITH_NGX
#include "ray_reconstruction.hpp"
constexpr UINT rrDescriptorBase = lightDescriptorBase + 4;
constexpr UINT descriptorCount = rrDescriptorBase + RrImageCount;
#else
constexpr UINT descriptorCount = lightDescriptorBase + 4;
#endif

bool PrepareMaterials(ID3D12Device* device, const MmsDx12ViewportFrameV1& frame, Slot& slot,
                      std::vector<D3D12_RAYTRACING_GEOMETRY_DESC>& geometry,
                      const MmsDx12ViewportMaterialIdentityV1* identities,
                      const MaterialOverrides* overrides, const MmsDx12ViewportMaterialStyleV1* styles,
                      const MmsDx12ViewportMaterialShadowV1* shadows,
                      const LayerSettings* layerFilter = nullptr) {
    if (!frame.materials || !frame.materialCount || frame.materialCount > maxMaterials) return false;
    if (!slot.textures) {
        D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, descriptorCount,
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
    const auto& base = frame;
    const auto vertexAddress = base.vertices->GetGPUVirtualAddress();
    const auto indexAddress = base.indices->GetGPUVirtualAddress();
    struct TextureEntry { uint32_t index; bool linear; };
    std::map<ID3D12Resource*, TextureEntry> textureIndices;
    const auto addTexture = [&](ID3D12Resource* texture, uint32_t linearFlag, Material& material) -> uint32_t {
        if (!texture) return 0;
        const auto [found, inserted] = textureIndices.try_emplace(texture, TextureEntry{static_cast<uint32_t>(textureIndices.size()) + 1, false});
        auto& entry = found->second;
        if (inserted) {
            const auto desc = texture->GetDesc();
            entry.linear = desc.Format == DXGI_FORMAT_R16G16B16A16_FLOAT || desc.Format == DXGI_FORMAT_R32G32B32A32_FLOAT ||
                desc.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || desc.Format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB ||
                desc.Format == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
            textureDesc.Format = desc.Format;
            textureDesc.Texture2D.MipLevels = desc.MipLevels;
            device->CreateShaderResourceView(texture, &textureDesc, {start + SIZE_T(entry.index) * step});
        }
        if (entry.linear) material.textureFlags |= linearFlag;
        return entry.index;
    };
    std::vector<Material> materials;
    materials.reserve(frame.materialCount);
    geometry.reserve(frame.materialCount);
    std::vector<uint32_t> layerGroups(frame.materialCount);
    using ObjectKey = std::pair<uint32_t, bool>;
    const auto objectKey = [&](uint32_t i) -> ObjectKey {
        return {identities[i].modelSlot, bool(frame.materials[i].flags & MMS_DX12_VIEWPORT_MATERIAL_ACCESSORY)};
    };
    std::map<ObjectKey, uint32_t> alphaObjects;
    if (identities) {
        std::map<std::pair<ObjectKey, uint32_t>, uint32_t> firstInGroup;
        for (uint32_t i = 0; i < frame.materialCount; ++i) {
            if (!identities[i].modelPath || !*identities[i].modelPath) continue;
            const auto& material = frame.materials[i];
            const auto object = objectKey(i);
            const auto key = std::make_pair(object, material.indexCount);
            const auto [first, inserted] = firstInGroup.try_emplace(key, i);
            if (!inserted) layerGroups[first->second] = layerGroups[i] = first->second + 1;
        }
    }
    uint32_t nextIndex = 0;
    for (UINT i = 0; i < frame.materialCount; ++i) {
        const auto& source = frame.materials[i];
        if (source.firstIndex != nextIndex || !source.indexCount || source.indexCount % 3 ||
            source.indexCount > base.indexCount - nextIndex)
            return false;
        nextIndex += source.indexCount;
        if (layerFilter && !layerFilter->excludedModels.empty() &&
            identities && identities[i].modelPath && *identities[i].modelPath &&
            layerFilter->IsModelExcluded(identities[i].modelPath, identities[i].modelSlot))
            continue;
        Material material{};
        material.firstIndex = source.firstIndex;
        material.layerGroup = layerGroups[i];
        // Hosts before the material-shadow minor keep the previous behavior:
        // every material both receives and casts ray-traced direct shadows.
        material.shadowFlags = shadows ? shadows[i].flags :
            (MMS_DX12_VIEWPORT_MATERIAL_RECEIVES_SELF_SHADOW | MMS_DX12_VIEWPORT_MATERIAL_CASTS_SELF_SHADOW);
        std::copy_n(source.diffuse, 4, material.diffuse);
        if (identities && overrides && identities[i].modelPath && *identities[i].modelPath) {
            const auto& identity = identities[i];
            const auto found = overrides->find(MaterialKeyView{identity.modelPath, identity.modelSlot, identity.materialIndex});
            if (found != overrides->end()) {
                const auto& value = found->second;
                if (styles) {
                    const auto& style = styles[i];
                    if (value.styles & UseToon) material.toonTexture = addTexture(style.toonRamp, 2u, material);
                    if ((value.styles & UseSphere) && style.sphereMode >= 1 && style.sphereMode <= 3 &&
                        (style.sphereMode != 3 || (style.uv2Offset <= base.vertexStride - 8 && style.uv2Offset % 4 == 0))) {
                        material.sphereTexture = addTexture(style.sphereMap, 4u, material);
                        material.sphereMode = material.sphereTexture ? style.sphereMode : 0;
                        material.uv2Offset = style.uv2Offset;
                    }
                }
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
                material.scatteringColor = value.scatteringColor;
            }
        }
        material.textureIndex = addTexture(source.diffuseTexture, 1u, material);
        D3D12_RAYTRACING_GEOMETRY_DESC range{};
        range.Type = D3D12_RAYTRACING_GEOMETRY_TYPE_TRIANGLES;
        material.opaque = !(source.flags & MMS_DX12_VIEWPORT_MATERIAL_ALPHA) && material.diffuse[3] >= 1.f;
        if (!material.opaque && identities && identities[i].modelPath && *identities[i].modelPath)
            alphaObjects.try_emplace(objectKey(i), i + 1);
        materials.push_back(material);
        range.Flags = material.opaque ?
            D3D12_RAYTRACING_GEOMETRY_FLAG_OPAQUE : D3D12_RAYTRACING_GEOMETRY_FLAG_NO_DUPLICATE_ANYHIT_INVOCATION;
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
    // A decal can duplicate only a subset of another material's triangles.
    // The extra group permits a depth-local camera query for that object.
    if (!alphaObjects.empty()) {
        for (size_t gi = 0; gi < materials.size(); ++gi) {
            if (!identities) break;
            for (uint32_t i = 0; i < frame.materialCount; ++i) {
                if (frame.materials[i].firstIndex != materials[gi].firstIndex) continue;
                if (!identities[i].modelPath || !*identities[i].modelPath) break;
                const auto found = alphaObjects.find(objectKey(i));
                if (found != alphaObjects.end()) materials[gi].alphaObject = found->second;
                break;
            }
        }
    }
    if (materials.empty()) return true;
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

void ApplyController(SceneLight& light, XMFLOAT4X4& transform, const MmsDx12ViewportFrameV1* sceneFrame) {
    if (!sceneFrame || !sceneFrame->readObject || !sceneFrame->objects || light.controller.empty()) return;
    const auto matches = [&](const MmsDx12SceneObjectV1& object) {
        if (object.kind != MMS_DX12_OBJECT_MODEL || !object.sourcePath) return false;
        std::wstring_view path(object.sourcePath);
        const auto file = path.substr(path.find_last_of(L"\\/") + 1);
        return CompareStringOrdinal(file.data(), int(file.size()), light.controller.data(),
                                    int(light.controller.size()), TRUE) == CSTR_EQUAL;
    };
    const auto* end = sceneFrame->objects + sceneFrame->objectCount;
    const auto* found = std::find_if(sceneFrame->objects, end, matches);
    if (found == end) return;
    const auto read = [&](const wchar_t* name, int32_t bone, MmsDx12ObjectValueV1& value) {
        value = {};
        value.h = Header<MmsDx12ObjectValueV1>();
        return sceneFrame->readObject(sceneFrame->offscreen, found->kind, found->slot, name, bone, &value) == MMS_OK;
    };
    MmsDx12ObjectValueV1 value;
    if (!read(controllerBoneName, -1, value) || !(value.flags & MMS_DX12_OBJECT_MATRIX) ||
        !std::all_of(std::begin(value.values), std::end(value.values), [](float x) { return std::isfinite(x); })) return;
    XMFLOAT4X4 controller;
    std::memcpy(&controller, value.values, sizeof(controller));
    XMStoreFloat4x4(&transform, XMLoadFloat4x4(&transform) * XMLoadFloat4x4(&controller));
    light.position = {value.values[12], value.values[13], value.values[14]};
    float weights[std::size(controllerMorphNames)]{};
    for (size_t i = 0; i < std::size(controllerMorphNames); ++i)
        if (read(controllerMorphNames[i], -1, value) && std::isfinite(value.values[12]))
            weights[i] = std::clamp(value.values[12], -1.f, 1.f);
    light.intensity *= std::max(0.f, 1 + 4 * weights[0]) * std::clamp(1 - weights[1], 0.f, 1.f);
    for (size_t c = 0; c < light.color.size(); ++c) light.color[c] *= std::clamp(1 - weights[2 + c], 0.f, 1.f);
    light.range *= std::exp2(2 * weights[5]);
    light.width *= std::exp2(2 * weights[6]);
    light.height *= std::exp2(2 * weights[7]);
    light.innerAngle = std::clamp(light.innerAngle + 45 * weights[8], 0.f, 179.f);
    light.outerAngle = std::clamp(light.outerAngle + 45 * weights[9], .1f, 179.f);
    light.rimPower *= std::exp2(2 * weights[10]);
}

uint32_t UploadLights(ID3D12Device* device, Slot& slot, const std::vector<SceneLight>* source,
                      const MmsDx12ViewportFrameV1* sceneFrame) {
    std::vector<GpuLight> gpu;
    std::vector<float> profiles;
    std::map<const IesSamples*, uint32_t> offsets;
    double total = 0;
    if (source) for (const auto& entry : *source) {
        if (!entry.enabled || entry.intensity <= 0) continue;
        SceneLight light = entry;
        XMFLOAT4X4 transform;
        XMStoreFloat4x4(&transform, XMMatrixRotationRollPitchYaw(XMConvertToRadians(light.rotation[0]),
            XMConvertToRadians(light.rotation[1]), XMConvertToRadians(light.rotation[2])));
        ApplyController(light, transform, sceneFrame);
        const float weight = light.intensity * *std::max_element(light.color.begin(), light.color.end());
        if (weight <= 0) continue;
        GpuLight value{};
        value.type = light.type;
        value.position = XMFLOAT3(light.position.data());
        value.axisX = {transform._11, transform._12, transform._13};
        value.axisY = {transform._21, transform._22, transform._23};
        value.axisZ = {transform._31, transform._32, transform._33};
        value.width = light.width;
        value.height = light.height;
        value.range = light.range;
        value.color = {light.color[0] * light.intensity, light.color[1] * light.intensity, light.color[2] * light.intensity};
        value.innerCos = std::cos(XMConvertToRadians(std::min(light.innerAngle, light.outerAngle)));
        value.outerCos = std::cos(XMConvertToRadians(light.outerAngle));
        value.rimPower = light.rimPower;
        value.iesOffset = UINT_MAX;
        if (IsIes(light.type) && light.ies) {
            const auto [it, added] = offsets.try_emplace(light.ies.get(), uint32_t(profiles.size()));
            if (added) profiles.insert(profiles.end(), light.ies->begin(), light.ies->end());
            value.iesOffset = it->second;
        }
        value.cdf = std::max(weight, 1e-5f);
        total += value.cdf;
        gpu.push_back(value);
    }
    double sum = 0;
    for (size_t i = 0; i < gpu.size(); ++i) {
        auto& light = gpu[i];
        sum += light.cdf;
        light.cdf = float(.9 * sum / total + .1 * double(i + 1) / double(gpu.size()));
    }
    const auto setup = [&](auto& data, ComPtr<ID3D12Resource>& buffer, UINT descriptor) {
        const UINT stride = sizeof(data.front());
        const auto count = UINT(data.size());
        const UINT64 bytes = UINT64(count) * stride;
        if (bytes && (!buffer || buffer->GetDesc().Width < bytes))
            buffer = MakeBuffer(device, bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ,
                                D3D12_RESOURCE_FLAG_NONE);
        if (bytes) {
            void* mapped;
            const D3D12_RANGE noRead{0, 0};
            Check(buffer->Map(0, &noRead, &mapped));
            std::memcpy(mapped, data.data(), size_t(bytes));
            buffer->Unmap(0, nullptr);
        }
        D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
        desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        desc.Buffer.NumElements = std::max(1u, count);
        desc.Buffer.StructureByteStride = stride;
        auto handle = slot.textures->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += SIZE_T(descriptor) * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        device->CreateShaderResourceView(count ? buffer.Get() : nullptr, &desc, handle);
    };
    setup(gpu, slot.lights, lightDescriptorBase);
    setup(profiles, slot.photometry, lightDescriptorBase + 1);
    return uint32_t(gpu.size());
}

#include "software_bvh.hpp"

bool IsWarpDevice(ID3D12Device* device) {
    ComPtr<IDXGIFactory4> factory;
    ComPtr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 desc{};
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
        FAILED(factory->EnumWarpAdapter(IID_PPV_ARGS(&adapter))) || FAILED(adapter->GetDesc1(&desc))) return false;
    const LUID luid = device->GetAdapterLuid();
    return luid.LowPart == desc.AdapterLuid.LowPart && luid.HighPart == desc.AdapterLuid.HighPart;
}

struct Renderer {
    uint64_t generation = 0;
    bool failed = false;
    bool reported = false;
    ComPtr<ID3D12Device> device;
    ComPtr<ID3D12Device5> dxrDevice;
    std::optional<SoftwareBvh> software;
    ComPtr<ID3D12RootSignature> traceRoot, denoiseRoot, compositeRoot;
    ComPtr<ID3D12PipelineState> tracePso, denoisePso, compositePso;
    ComPtr<ID3D12Resource> environment;
    std::map<uint32_t, Slot> slots;
    ComPtr<ID3D12Resource> history, convergedIndirect, convergedDirect, convergedGuides;
    uint64_t historyRevision = 0;
    uint32_t accumulatedFrames = 0;
#ifdef MMS_WITH_NGX
    ComPtr<ID3D12RootSignature> rrTraceRoot, rrCompositeRoot;
    ComPtr<ID3D12PipelineState> rrTracePso, rrCompositePso;
    std::shared_ptr<RrDevice> rrDevice;
    ComPtr<RrFeature> rrFeature;
    ComPtr<ID3D12Resource> rrPreviousVertices;
    std::map<uint32_t, RrSlot> rrSlots;
    XMFLOAT4X4 rrPreviousWvp{};
    uint64_t rrTopology = 0, rrRevision = 0;
    uint32_t rrSequence = 0, rrStaticFrames = 0;
    const char* rrStage = "pipeline";
    std::string rrError;
    uint32_t rrFailureWidth = 0, rrFailureHeight = 0;
    bool rrUnavailable = false;
#endif
    uint32_t activeDenoiser = SpatialDenoiser, rrWidth = 0, rrHeight = 0, rrStatus = 0;

    bool Initialize(ID3D12Device* source, const EnvironmentImage& hdr, bool forceSoftware = false) {
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        D3D12_FEATURE_DATA_D3D12_OPTIONS binding{};
        D3D12_FEATURE_DATA_SHADER_MODEL shaderModel{D3D_SHADER_MODEL_6_5};
        auto shaderResult = source->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel));
        if (FAILED(shaderResult)) {
            shaderModel.HighestShaderModel = D3D_SHADER_MODEL_6_0;
            shaderResult = source->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaderModel, sizeof(shaderModel));
        }
        if (FAILED(source->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS, &binding, sizeof(binding))) ||
            binding.ResourceBindingTier < D3D12_RESOURCE_BINDING_TIER_2 ||
            FAILED(shaderResult) ||
            shaderModel.HighestShaderModel < D3D_SHADER_MODEL_6_0)
            return false;
        device = source;
        if (!forceSoftware && shaderModel.HighestShaderModel >= D3D_SHADER_MODEL_6_5 &&
            SUCCEEDED(source->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) &&
            options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1 && !IsWarpDevice(source))
            source->QueryInterface(IID_PPV_ARGS(&dxrDevice));

        D3D12_ROOT_PARAMETER constants{};
        constants.ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        constants.Constants.Num32BitValues = constantCount;
        const D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, UINT_MAX, 5, 0, 0};
        D3D12_ROOT_PARAMETER textureTable{};
        textureTable.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        textureTable.DescriptorTable = {1, &range};
        const D3D12_DESCRIPTOR_RANGE lightRange{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, dxrDevice ? 2u : 4u, 0, 1, 0};
        D3D12_ROOT_PARAMETER lightTable{};
        lightTable.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        lightTable.DescriptorTable = {1, &lightRange};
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
            lightTable,
        };
        auto clampSampler = sampler;
        clampSampler.ShaderRegister = 1;
        clampSampler.AddressU = clampSampler.AddressV = clampSampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        const D3D12_STATIC_SAMPLER_DESC samplers[]{sampler, clampSampler};
        traceRoot = MakeRoot(source, traceParams, ARRAYSIZE(traceParams), samplers, ARRAYSIZE(samplers));
        D3D12_COMPUTE_PIPELINE_STATE_DESC compute{};
        compute.pRootSignature = traceRoot.Get();
        compute.CS = dxrDevice ? D3D12_SHADER_BYTECODE{TraceBytecode, sizeof(TraceBytecode)} :
            D3D12_SHADER_BYTECODE{TraceSoftwareBytecode, sizeof(TraceSoftwareBytecode)};
        Check(source->CreateComputePipelineState(&compute, IID_PPV_ARGS(&tracePso)));
        if (!dxrDevice) software.emplace().Initialize(source);

        const D3D12_ROOT_PARAMETER denoiseParams[] = {
            constants, traceParams[1], traceParams[2], RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_UAV, 0),
        };
        denoiseRoot = MakeRoot(source, denoiseParams, ARRAYSIZE(denoiseParams));
        compute.pRootSignature = denoiseRoot.Get();
        compute.CS = {DenoiseBytecode, sizeof(DenoiseBytecode)};
        Check(source->CreateComputePipelineState(&compute, IID_PPV_ARGS(&denoisePso)));

        const D3D12_ROOT_PARAMETER compositeParams[] = {
            constants, traceParams[1], traceParams[2], RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2)
        };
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
#ifdef MMS_WITH_NGX
        if (dxrDevice) try {
            D3D12_ROOT_PARAMETER rrTraceParams[14]{};
            std::copy(std::begin(traceParams), std::end(traceParams), rrTraceParams);
            rrTraceParams[0] = RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_CBV, 0);
            rrTraceParams[12] = RootDescriptor(D3D12_ROOT_PARAMETER_TYPE_SRV, 2);
            rrTraceParams[12].Descriptor.RegisterSpace = 1;
            const D3D12_DESCRIPTOR_RANGE guides{D3D12_DESCRIPTOR_RANGE_TYPE_UAV, RrOutput, 4, 0, 0};
            rrTraceParams[13].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            rrTraceParams[13].DescriptorTable = {1, &guides};
            rrTraceRoot = MakeRoot(source, rrTraceParams, ARRAYSIZE(rrTraceParams), samplers, ARRAYSIZE(samplers));
            compute.pRootSignature = rrTraceRoot.Get();
            compute.CS = {TraceRrBytecode, sizeof(TraceRrBytecode)};
            Check(source->CreateComputePipelineState(&compute, IID_PPV_ARGS(&rrTracePso)));
            const D3D12_DESCRIPTOR_RANGE image{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 2, 0};
            D3D12_ROOT_PARAMETER table{};
            table.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            table.DescriptorTable = {1, &image};
            const D3D12_ROOT_PARAMETER rrCompositeParams[]{constants, table};
            rrCompositeRoot = MakeRoot(source, rrCompositeParams, ARRAYSIZE(rrCompositeParams));
            graphics.pRootSignature = rrCompositeRoot.Get();
            graphics.PS = {CompositeRrBytecode, sizeof(CompositeRrBytecode)};
            Check(source->CreateGraphicsPipelineState(&graphics, IID_PPV_ARGS(&rrCompositePso)));
        } catch (HRESULT error) {
            rrStatus = uint32_t(error);
            rrTracePso.Reset();
            rrCompositePso.Reset();
        }
#endif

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

    void BindTraceScene(const MmsDx12ViewportFrameV1& frame, Slot& slot) {
        auto* commands = frame.commands;
        ID3D12DescriptorHeap* heaps[]{slot.textures.Get()};
        commands->SetDescriptorHeaps(ARRAYSIZE(heaps), heaps);
        commands->SetComputeRootShaderResourceView(1, dxrDevice ? slot.tlas->GetGPUVirtualAddress() :
                                                   frame.vertices->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(2, frame.vertices->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(3, frame.indices->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(4, environment->GetGPUVirtualAddress());
        commands->SetComputeRootShaderResourceView(5, slot.materials->GetGPUVirtualAddress());
        commands->SetComputeRootDescriptorTable(6, slot.textures->GetGPUDescriptorHandleForHeapStart());
        auto lightHandle = slot.textures->GetGPUDescriptorHandleForHeapStart();
        lightHandle.ptr += UINT64(lightDescriptorBase) * device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        commands->SetComputeRootDescriptorTable(11, lightHandle);
    }

#ifdef MMS_WITH_NGX
#include "ray_reconstruction_record.inc"
#endif

    void Composite(ID3D12GraphicsCommandList* commands, const MmsDx12ViewportFrameV1& frame,
                   Constants values, ID3D12Resource* indirect, ID3D12Resource* direct,
                   ID3D12Resource* guides, const D3D12_CPU_DESCRIPTOR_HANDLE* directRtv = nullptr) {
        constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        constexpr auto pixelRead = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        Transition(commands, indirect, uav, pixelRead);
        Transition(commands, direct, uav, pixelRead);
        Transition(commands, guides, uav, pixelRead);
        commands->SetGraphicsRootSignature(compositeRoot.Get());
        commands->SetPipelineState(compositePso.Get());
        commands->SetGraphicsRoot32BitConstants(0, constantCount, &values, 0);
        commands->SetGraphicsRootShaderResourceView(1, indirect->GetGPUVirtualAddress());
        commands->SetGraphicsRootShaderResourceView(2, direct->GetGPUVirtualAddress());
        commands->SetGraphicsRootShaderResourceView(3, guides->GetGPUVirtualAddress());
        const D3D12_VIEWPORT viewport{0, 0, float(frame.width), float(frame.height), 0, 1};
        const D3D12_RECT rect{0, 0, LONG(frame.width), LONG(frame.height)};
        commands->RSSetViewports(1, &viewport);
        commands->RSSetScissorRects(1, &rect);
        commands->OMSetRenderTargets(1, &frame.colorRtv, FALSE, nullptr);
        commands->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        commands->DrawInstanced(3, 1, 0, 0);
        if (directRtv) {
            values.useHistory |= 4u;
            commands->SetGraphicsRoot32BitConstants(0, constantCount, &values, 0);
            commands->OMSetRenderTargets(1, directRtv, FALSE, nullptr);
            commands->DrawInstanced(3, 1, 0, 0);
        }
        Transition(commands, indirect, pixelRead, uav);
        Transition(commands, direct, pixelRead, uav);
        Transition(commands, guides, pixelRead, uav);
    }

    MmsResult BuildDxr(const MmsDx12ViewportFrameV1& frame, Slot& slot,
                       const std::vector<D3D12_RAYTRACING_GEOMETRY_DESC>& geometry) {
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
        dxrDevice->GetRaytracingAccelerationStructurePrebuildInfo(&bottom.Inputs, &bottomSize);
        dxrDevice->GetRaytracingAccelerationStructurePrebuildInfo(&top.Inputs, &topSize);
        if (!bottomSize.ResultDataMaxSizeInBytes || !topSize.ResultDataMaxSizeInBytes) return MMS_E_FAILED;
        EnsureUav(device.Get(), slot.blas, bottomSize.ResultDataMaxSizeInBytes,
                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        EnsureUav(device.Get(), slot.tlas, topSize.ResultDataMaxSizeInBytes,
                  D3D12_RESOURCE_STATE_RAYTRACING_ACCELERATION_STRUCTURE);
        EnsureUav(device.Get(), slot.scratch, std::max(bottomSize.ScratchDataSizeInBytes, topSize.ScratchDataSizeInBytes));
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


        for (auto* resource : {slot.blas.Get(), slot.tlas.Get(), slot.scratch.Get(), slot.instance.Get()}) {
            const auto result = frame.retain(frame.lifetime, resource);
            if (result != MMS_OK) return result;
        }
        ComPtr<ID3D12GraphicsCommandList4> commands;
        Check(frame.commands->QueryInterface(IID_PPV_ARGS(&commands)));
        commands->BuildRaytracingAccelerationStructure(&bottom, 0, nullptr);
        UavBarrier(commands.Get(), nullptr);
        commands->BuildRaytracingAccelerationStructure(&top, 0, nullptr);
        UavBarrier(commands.Get(), slot.tlas.Get());
        return MMS_OK;
    }

    MmsResult Record(const MmsDx12ViewportFrameV1& frame, const EnvironmentImage& hdr,
                     Settings settings, uint32_t accumulationLimit,
                     const MmsDx12ViewportMaterialIdentityV1* identities = nullptr,
                     const MaterialOverrides* overrides = nullptr,
                     const std::vector<SceneLight>* lights = nullptr,
                     const MmsDx12ViewportFrameV1* sceneFrame = nullptr,
                     const MmsDx12ViewportMaterialStyleV1* styles = nullptr,
                     const MmsDx12ViewportMaterialShadowV1* shadows = nullptr,
                     uint32_t previewDenoiser = SpatialDenoiser, const std::filesystem::path* ngxPath = nullptr,
                     const LayerSettings* layerSettings = nullptr,
                     const D3D12_CPU_DESCRIPTOR_HANDLE* directRtv = nullptr) {
        const auto& viewport = frame;
        const auto& lighting = frame;
        const auto& extended = frame;
        LimitQuality(settings, accumulationLimit);
        const uint64_t revision = accumulationLimit > 1 ? viewport.sceneRevision : 0;
        Constants values{};
        values.width = frame.width;
        values.height = frame.height;
        values.settings = settings;
        activeDenoiser = SpatialDenoiser;
#ifdef MMS_WITH_NGX
        const bool tryRr = previewDenoiser == RrQuality && sceneFrame && ngxPath && rrTracePso &&
            !rrUnavailable && (rrFailureWidth != frame.width || rrFailureHeight != frame.height);
        if (!tryRr && rrFeature) {
            rrFeature.Reset();
            rrSlots.clear();
            rrPreviousVertices.Reset();
            rrTopology = 0;
        }
#else
        constexpr bool tryRr = false;
        (void)previewDenoiser;
        (void)ngxPath;
#endif
        const bool transparentBg = layerSettings && layerSettings->transparentBackground;
        if (revision && historyRevision == revision && !tryRr) {
            if (accumulatedFrames >= accumulationLimit && convergedIndirect && convergedDirect && convergedGuides) {
                IUnknown* resources[] = {convergedIndirect.Get(), convergedDirect.Get(), convergedGuides.Get(),
                                        compositeRoot.Get(), compositePso.Get()};
                for (auto* resource : resources) {
                    const auto result = frame.retain(frame.lifetime, resource);
                    if (result != MMS_OK) return result;
                }
                values.useHistory = (revision != 0 ? 1u : 0u) | (transparentBg ? 2u : 0u);
                Composite(frame.commands, frame, values, convergedIndirect.Get(), convergedDirect.Get(),
                          convergedGuides.Get(), directRtv);
                return MMS_OK;
            }
            values.historyFrames = accumulatedFrames;
        }
        values.useHistory = (revision != 0 ? 1u : 0u) | (transparentBg ? 2u : 0u);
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
        if (!PrepareMaterials(device.Get(), extended, slot, geometry, identities, overrides, styles, shadows, layerSettings))
            return MMS_E_ARGUMENT;
        if (geometry.empty()) {
            const float clearZero[4]{0.f, 0.f, 0.f, 0.f};
            frame.commands->ClearRenderTargetView(frame.colorRtv, clearZero, 0, nullptr);
            if (directRtv) frame.commands->ClearRenderTargetView(*directRtv, clearZero, 0, nullptr);
            return MMS_OK;
        }
        values.settings.reserved = UploadLights(device.Get(), slot, lights, sceneFrame);
#ifdef MMS_WITH_NGX
        if (tryRr) {
            try {
                if (TryRecordRr(viewport, *sceneFrame, extended, slot, geometry, values, wvp, identities, *ngxPath,
                                accumulationLimit)) {
                    historyRevision = 0;
                    accumulatedFrames = 0;
                    return MMS_OK;
                }
            } catch (HRESULT error) {
                rrStatus = uint32_t(error);
                rrFailureWidth = frame.width;
                rrFailureHeight = frame.height;
            } catch (const std::exception& error) {
                rrError = error.what();
                rrStatus = uint32_t(E_FAIL);
                rrFailureWidth = frame.width;
                rrFailureHeight = frame.height;
            }
        }
        rrTopology = 0;
        rrRevision = 0;
        rrStaticFrames = 0;
#endif

        const UINT64 pixels = UINT64(frame.width) * frame.height;
        EnsureUav(device.Get(), slot.image, pixels * sizeof(XMFLOAT3));
        EnsureUav(device.Get(), slot.direct, pixels * sizeof(XMFLOAT3));
        EnsureUav(device.Get(), history, (revision ? pixels : 1) * 2 * sizeof(XMFLOAT3));
        EnsureUav(device.Get(), slot.guides, ((settings.denoisePasses || transparentBg) ? pixels : 1) * sizeof(XMUINT4));
        if (settings.denoisePasses) EnsureUav(device.Get(), slot.filtered, pixels * sizeof(XMFLOAT3));
        IUnknown* resources[] = {slot.image.Get(), environment.Get(), traceRoot.Get(), tracePso.Get(),
                                compositeRoot.Get(), compositePso.Get(), slot.materials.Get(), slot.textures.Get(),
                                slot.guides.Get(), denoiseRoot.Get(), denoisePso.Get(), slot.filtered.Get(), slot.direct.Get(),
                                history.Get(), slot.lights.Get(), slot.photometry.Get()};
        for (auto* resource : resources) {
            if (!resource) continue;
            const auto result = frame.retain(frame.lifetime, resource);
            if (result != MMS_OK) return result;
        }

        const auto acceleration = software ? software->Record(device.Get(), extended, slot, viewport.sceneRevision) :
            BuildDxr(frame, slot, geometry);
        if (acceleration != MMS_OK) return acceleration;
        auto* commands = frame.commands;
        commands->SetComputeRootSignature(traceRoot.Get());
        commands->SetPipelineState(tracePso.Get());
        BindTraceScene(frame, slot);
        commands->SetComputeRoot32BitConstants(0, constantCount, &values, 0);
        commands->SetComputeRootUnorderedAccessView(7, slot.image->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(8, slot.guides->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(9, slot.direct->GetGPUVirtualAddress());
        commands->SetComputeRootUnorderedAccessView(10, history->GetGPUVirtualAddress());
        const UINT groupsX = (frame.width + 7) / 8, groupsY = (frame.height + 7) / 8;
        if (software) {
            // Keep long-running software workloads in smaller dispatches.
            constexpr UINT rowsPerDispatch = 8;
            for (UINT row = 0; row < groupsY; row += rowsPerDispatch) {
                commands->SetComputeRoot32BitConstant(0, row, offsetof(Constants, filterAxis) / sizeof(uint32_t));
                commands->Dispatch(groupsX, std::min(rowsPerDispatch, groupsY - row), 1);
            }
        } else {
            commands->Dispatch(groupsX, groupsY, 1);
        }
        if (revision) UavBarrier(commands, history.Get());

        constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        constexpr auto computeRead = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        auto* resolved = slot.image.Get();
        if (settings.denoisePasses) {
            auto* output = slot.filtered.Get();
            Transition(commands, slot.guides.Get(), uav, computeRead);
            commands->SetComputeRootSignature(denoiseRoot.Get());
            commands->SetPipelineState(denoisePso.Get());
            commands->SetComputeRootShaderResourceView(2, slot.guides->GetGPUVirtualAddress());
            // Apply the wider pass on both axes with consecutive taps to avoid a sparse sampling grid.
            const UINT dispatches = settings.denoisePasses > 1 ? 3u : 1u;
            for (UINT pass = 0; pass < dispatches; ++pass) {
                Transition(commands, resolved, uav, computeRead);
                values.filterAxis = pass;
                commands->SetComputeRoot32BitConstants(0, constantCount, &values, 0);
                commands->SetComputeRootShaderResourceView(1, resolved->GetGPUVirtualAddress());
                commands->SetComputeRootUnorderedAccessView(3, output->GetGPUVirtualAddress());
                commands->Dispatch(groupsX, groupsY, 1);
                Transition(commands, resolved, computeRead, uav);
                std::swap(resolved, output);
            }
            Transition(commands, slot.guides.Get(), computeRead, uav);
        }
        Composite(commands, frame, values, resolved, slot.direct.Get(), slot.guides.Get(), directRtv);
        historyRevision = revision;
        accumulatedFrames = revision ? values.historyFrames + 1 : 0;
        if (revision && accumulatedFrames >= accumulationLimit) {
            convergedIndirect = resolved;
            convergedDirect = slot.direct;
            convergedGuides = slot.guides;
        } else {
            convergedIndirect.Reset();
            convergedDirect.Reset();
            convergedGuides.Reset();
        }
        if (viewport.requestNextFrame && revision && accumulatedFrames < accumulationLimit)
            *viewport.requestNextFrame = 1;
        return MMS_OK;
    }
};

struct Plugin {
    MmsHostV1 host;
    MmsDx12ViewportApiV1 viewport;
    mms::sdk::RegistrationBundle menu;
    mms::sdk::CommandUi ui, layerUi, settingsUi;
    EnvironmentImage environment;
    std::filesystem::path package;
    ProjectSettings defaults, project;
    std::vector<EditableMaterial> catalog;
    MmsHandle serializer = 0;
    std::unique_ptr<SettingsDialog> dialog;
    std::optional<ProjectSettings> preview;
    Renderer renderer;
    bool enabled = false;
    bool layerEnabled = false;
    uint32_t layerBlendMode = MMS_DX12_LAYER_BLEND_NORMAL;
    float layerOpacity = 0.5f;
    bool layerAutoComposite = true;
    uint32_t reportedDenoiser = UINT32_MAX, reportedActiveDenoiser = UINT32_MAX;

    Plugin(const MmsHostV1& host, MmsDx12ViewportApiV1 viewport, mms::sdk::UiServices services)
        : host(host), viewport(viewport), menu(services), ui(services), layerUi(services), settingsUi(std::move(services)) {}
};

MmsResult RecordCore(Plugin& plugin, const MmsDx12ViewportFrameV1* hostFrame,
                     ID3D12Resource* targetColor, D3D12_CPU_DESCRIPTOR_HANDLE targetRtv,
                     const LayerSettings* layerSettings = nullptr,
                     const D3D12_CPU_DESCRIPTOR_HANDLE* directRtv = nullptr) noexcept {
    auto& renderer = plugin.renderer;
    const auto* frame = hostFrame;
    if (!frame || frame->h.size < sizeof(MmsDx12ViewportFrameV1) || frame->h.major != 1)
        return MMS_E_NOT_READY;
    const bool video = frame->isVideoExport != 0;
    if (!frame->device || !frame->commands || !frame->retain || !frame->width || !frame->height ||
        !frame->vertices || !frame->indices || frame->vertexCount < 3 || frame->vertexStride < 12 ||
        frame->indexCount < 3 || frame->indexCount % 3) {
        if (!video && !frame->vertexCount && !plugin.catalog.empty()) {
            plugin.catalog.clear();
            if (plugin.dialog) plugin.dialog->MaterialCatalogChanged();
        }
        return MMS_E_NOT_READY;
    }
    MmsDx12ViewportFrameV1 renderFrame = *frame;
    if (targetColor) {
        renderFrame.color = targetColor;
        renderFrame.colorRtv = targetRtv;
    }
    const auto* sceneFrame = &renderFrame;
    const auto& settings = !video && plugin.preview ? *plugin.preview : plugin.project;
    if (frame->normalOffset > frame->vertexStride - 12 || frame->uvOffset > frame->vertexStride - 8 ||
        (frame->normalOffset | frame->uvOffset | frame->vertexStride) % 4)
        return MMS_E_ARGUMENT;
    if (renderer.generation != frame->deviceGeneration) {
        renderer = {};
        renderer.generation = frame->deviceGeneration;
    }
    if (renderer.failed) return MMS_E_NOT_READY;
    try {
        MmsSpan styles{};
        const MmsDx12ViewportMaterialStyleV1* materialStyles = nullptr;
        if (plugin.viewport.readMaterialStyles &&
            plugin.viewport.readMaterialStyles(plugin.viewport.context, frame, &styles) == MMS_OK &&
            styles.count == frame->materialCount && styles.stride == sizeof(MmsDx12ViewportMaterialStyleV1) &&
            styles.recordVersion == 1)
            materialStyles = static_cast<const MmsDx12ViewportMaterialStyleV1*>(styles.data);
        MmsSpan shadowSpan{};
        const MmsDx12ViewportMaterialShadowV1* materialShadows = nullptr;
        if (plugin.viewport.readMaterialShadows &&
            plugin.viewport.readMaterialShadows(plugin.viewport.context, frame, &shadowSpan) == MMS_OK &&
            shadowSpan.count == frame->materialCount && shadowSpan.stride == sizeof(MmsDx12ViewportMaterialShadowV1) &&
            shadowSpan.recordVersion == 1)
            materialShadows = static_cast<const MmsDx12ViewportMaterialShadowV1*>(shadowSpan.data);
        if (!video && UpdateMaterialCatalog(plugin.catalog, frame->materialIdentities, frame->materials,
                                             frame->materialCount, materialStyles) && plugin.dialog)
            plugin.dialog->MaterialCatalogChanged();
        if (!renderer.device) {
            wchar_t forced[2]{};
            const bool forceSoftware = GetEnvironmentVariableW(L"MMS_PATH_TRACING_SOFTWARE", forced, ARRAYSIZE(forced)) == 1 &&
                forced[0] == L'1';
            if (!renderer.Initialize(frame->device, plugin.environment, forceSoftware)) {
                renderer.failed = true;
                plugin.host.log(plugin.host.context, 2, Text("路径追踪需要 DirectX 12、Shader Model 6.0 和资源绑定层级 2"));
                return MMS_E_UNSUPPORTED;
            }
            plugin.host.log(plugin.host.context, 1, Text(renderer.software ? "路径追踪后端：DX12 Compute" : "路径追踪后端：DXR 1.1"));
        }
        const bool wasConverged = renderer.historyRevision == frame->sceneRevision &&
                                  renderer.accumulatedFrames >= settings.accumulationFrames;
        const auto result = renderer.Record(renderFrame, plugin.environment, settings.render, settings.accumulationFrames,
                                            frame->materialIdentities, &settings.materials, &settings.lights,
                                            sceneFrame, materialStyles, materialShadows,
                                            video ? SpatialDenoiser : settings.previewDenoiser, &plugin.package,
                                            layerSettings, directRtv);
        if (!video && (plugin.reportedDenoiser != settings.previewDenoiser ||
                       plugin.reportedActiveDenoiser != renderer.activeDenoiser)) {
            plugin.reportedDenoiser = settings.previewDenoiser;
            plugin.reportedActiveDenoiser = renderer.activeDenoiser;
            const bool fellBack = settings.previewDenoiser != SpatialDenoiser &&
                                  renderer.activeDenoiser == SpatialDenoiser;
            if (renderer.activeDenoiser != SpatialDenoiser) {
                char message[160];
                std::snprintf(message, sizeof(message), "DLSS RR active mode=%u input=%ux%u output=%ux%u",
                    renderer.activeDenoiser, renderer.rrWidth, renderer.rrHeight, frame->width, frame->height);
                plugin.host.log(plugin.host.context, 1, Text(message));
            } else if (fellBack) {
                char message[192];
                std::snprintf(message, sizeof(message), "DLSS RR fallback mode=%u output=%ux%u scene=%u result=0x%08x",
                    settings.previewDenoiser, frame->width, frame->height, unsigned(sceneFrame != nullptr), renderer.rrStatus);
#ifdef MMS_WITH_NGX
                plugin.host.log(plugin.host.context, 2, Text(renderer.rrStage));
                if (!renderer.rrError.empty()) plugin.host.log(plugin.host.context, 2, Text(renderer.rrError.c_str()));
#endif
                plugin.host.log(plugin.host.context, 2, Text(message));
            }
            if (plugin.dialog) plugin.dialog->ShowDenoiserStatus(fellBack ? L"RR 不可用，当前使用现有降噪" :
                renderer.activeDenoiser != SpatialDenoiser ? L"DLSS RR 已启用" : L"当前使用现有降噪");
        }
        if (result == MMS_OK && !renderer.reported) {
            renderer.reported = true;
            const auto textured = std::count_if(frame->materials, frame->materials + frame->materialCount,
                [](const MmsDx12ViewportMaterialV1& material) { return material.diffuseTexture != nullptr; });
            char message[192];
            std::snprintf(message, sizeof(message),
                "DXR 路径追踪已录制首帧 materials=%u textured=%u denoise=%u light=(%.3f,%.3f,%.3f)",
                frame->materialCount, static_cast<unsigned>(textured), settings.render.denoisePasses,
                frame->lightColor[0], frame->lightColor[1], frame->lightColor[2]);
            plugin.host.log(plugin.host.context, 1, Text(message));
        }
        if (result == MMS_OK && !wasConverged && renderer.accumulatedFrames >= settings.accumulationFrames) {
            char message[128];
            std::snprintf(message, sizeof(message), "DXR 路径追踪累积完成 frames=%u samples=%u",
                renderer.accumulatedFrames, renderer.accumulatedFrames * settings.render.samplesPerPixel);
            plugin.host.log(plugin.host.context, 1, Text(message));
        }
        return result;
    } catch (...) {
        renderer.failed = true;
        plugin.host.log(plugin.host.context, 2, Text("DXR 路径追踪录制失败，已保留普通视口"));
        return MMS_E_FAILED;
    }
}

MmsResult MMS_CALL Record(void* context, const MmsDx12ViewportFrameV1* frame) noexcept {
    if (!context || !frame) return MMS_E_ARGUMENT;
    return RecordCore(*static_cast<Plugin*>(context), frame, nullptr, {});
}

MmsResult MMS_CALL RecordNamedLayer(void* context, const MmsDx12ViewportFrameV1* frame) noexcept {
    if (!context || !frame) return MMS_E_ARGUMENT;
    auto& plugin = *static_cast<Plugin*>(context);
    if (!frame->device || !frame->commands || !frame->retain || !frame->width || !frame->height)
        return MMS_E_NOT_READY;
    if (plugin.renderer.generation != frame->deviceGeneration) {
        plugin.renderer = {};
        plugin.renderer.generation = frame->deviceGeneration;
    }
    try {
        constexpr auto shaderRead =
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        auto& slot = plugin.renderer.slots[frame->slot % plugin.renderer.slots.size()];
        const bool video = frame->isVideoExport != 0;
        const auto& activeSettings = !video && plugin.preview ? *plugin.preview : plugin.project;
        const auto& layerCfg = activeSettings.layer;
        const auto ensureRt = [&](ComPtr<ID3D12Resource>& tex, ComPtr<ID3D12DescriptorHeap>& rtvHeap) {
            if (!rtvHeap) {
                D3D12_DESCRIPTOR_HEAP_DESC heap{};
                heap.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
                heap.NumDescriptors = 1;
                Check(frame->device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(rtvHeap.ReleaseAndGetAddressOf())));
            }
            const auto curDesc = tex ? tex->GetDesc() : D3D12_RESOURCE_DESC{};
            if (!tex || curDesc.Width != frame->width || curDesc.Height != frame->height) {
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = D3D12_HEAP_TYPE_DEFAULT;
                D3D12_RESOURCE_DESC desc{};
                desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
                desc.Width = frame->width;
                desc.Height = frame->height;
                desc.DepthOrArraySize = 1;
                desc.MipLevels = 1;
                desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
                desc.SampleDesc = {1, 0};
                desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
                Check(frame->device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                    shaderRead, nullptr, IID_PPV_ARGS(tex.ReleaseAndGetAddressOf())));
                frame->device->CreateRenderTargetView(tex.Get(), nullptr,
                    rtvHeap->GetCPUDescriptorHandleForHeapStart());
            }
        };
        ensureRt(slot.layerColor, slot.layerRtv);
        if (const auto retainRes = frame->retain(frame->lifetime, slot.layerColor.Get()); retainRes != MMS_OK)
            return retainRes;

        D3D12_CPU_DESCRIPTOR_HANDLE directRtvHandle{};
        const D3D12_CPU_DESCRIPTOR_HANDLE* directRtvPtr = nullptr;
        if (layerCfg.publishDirectAov) {
            ensureRt(slot.directColor, slot.directRtv);
            if (const auto retainRes = frame->retain(frame->lifetime, slot.directColor.Get()); retainRes != MMS_OK)
                return retainRes;
            directRtvHandle = slot.directRtv->GetCPUDescriptorHandleForHeapStart();
            directRtvPtr = &directRtvHandle;
            Transition(frame->commands, slot.directColor.Get(), shaderRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
        }

        Transition(frame->commands, slot.layerColor.Get(), shaderRead, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const auto result = RecordCore(plugin, frame, slot.layerColor.Get(),
            slot.layerRtv->GetCPUDescriptorHandleForHeapStart(), &layerCfg, directRtvPtr);
        Transition(frame->commands, slot.layerColor.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, shaderRead);
        if (directRtvPtr)
            Transition(frame->commands, slot.directColor.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, shaderRead);
        if (result != MMS_OK) return result;

        if (plugin.viewport.publishLayer) {
            const uint32_t alphaFlag = layerCfg.transparentBackground ? MMS_DX12_LAYER_FLAG_HAS_ALPHA : 0u;
            MmsDx12FrameLayerV1 layer{};
            layer.h = Header<MmsDx12FrameLayerV1>();
            std::snprintf(layer.name, sizeof(layer.name), "dxr.beauty");
            layer.color = slot.layerColor.Get();
            layer.colorFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
            layer.colorState = shaderRead;
            layer.width = frame->width;
            layer.height = frame->height;
            layer.blendMode = layerCfg.blendMode;
            layer.flags = (layerCfg.autoComposite ? MMS_DX12_LAYER_FLAG_AUTO_COMPOSITE : 0u) | alphaFlag;
            layer.opacity = layerCfg.opacity;
            layer.order = layerCfg.order;
            if (const auto pubRes = plugin.viewport.publishLayer(plugin.viewport.context, frame, &layer); pubRes != MMS_OK)
                return pubRes;

            if (layerCfg.publishDirectAov && slot.directColor) {
                MmsDx12FrameLayerV1 directLayer{};
                directLayer.h = Header<MmsDx12FrameLayerV1>();
                std::snprintf(directLayer.name, sizeof(directLayer.name), "dxr.direct");
                directLayer.color = slot.directColor.Get();
                directLayer.colorFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
                directLayer.colorState = shaderRead;
                directLayer.width = frame->width;
                directLayer.height = frame->height;
                directLayer.blendMode = MMS_DX12_LAYER_BLEND_NONE;
                directLayer.flags = alphaFlag;
                directLayer.opacity = 1.0f;
                directLayer.order = layerCfg.order - 1;
                plugin.viewport.publishLayer(plugin.viewport.context, frame, &directLayer);
            }
        }
        return MMS_OK;
    } catch (...) {
        return MMS_E_FAILED;
    }
}

void MMS_CALL Retire(void* context, uint64_t generation) noexcept {
    auto& plugin = *static_cast<Plugin*>(context);
    if (plugin.renderer.generation == generation) {
        plugin.renderer = {};
        plugin.catalog.clear();
        if (plugin.dialog) plugin.dialog->MaterialCatalogChanged();
    }
}

void InvalidatePreview(Plugin& plugin) noexcept {
    plugin.renderer.historyRevision = 0;
    plugin.renderer.accumulatedFrames = 0;
#ifdef MMS_WITH_NGX
    plugin.renderer.rrTopology = 0;
#endif
}

MmsResult RegisterProjectSettings(Plugin& plugin) {
    const MmsSerializerV1 serializer{Header<MmsSerializerV1>(), &plugin,
        [](void* context, MmsBytes bytes, uint32_t schema, MmsHandle* out) noexcept -> MmsResult {
            if (schema > projectSchema) return MMS_E_VERSION;
            try {
                auto settings = std::make_unique<ProjectSettings>(static_cast<Plugin*>(context)->defaults);
                if (schema && !DecodeProject(bytes, *settings, schema)) return MMS_E_ARGUMENT;
                *out = reinterpret_cast<MmsHandle>(settings.release());
                return MMS_OK;
            } catch (...) { return MMS_E_MEMORY; }
        }, [](void* context, MmsHandle candidate) noexcept {
            auto& plugin = *static_cast<Plugin*>(context);
            std::unique_ptr<ProjectSettings> state(reinterpret_cast<ProjectSettings*>(candidate));
            plugin.project = std::move(*state);
            if (plugin.dialog) plugin.dialog->Close();
            plugin.viewport.setEditorWindow(plugin.viewport.context, nullptr);
            plugin.preview.reset();
            plugin.catalog.clear();
            InvalidatePreview(plugin);
        }, [](void*, MmsHandle candidate) noexcept {
            delete reinterpret_cast<ProjectSettings*>(candidate);
        }, [](void* context, MmsBytes* data, uint32_t* schema, MmsHandle* lease) noexcept -> MmsResult {
            try {
                const auto& project = static_cast<Plugin*>(context)->project;
                auto bytes = std::make_unique<std::vector<uint8_t>>(EncodeProject(project));
                *data = {bytes->data(), bytes->size()};
                *schema = ProjectSchemaFor(project);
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
    if (plugin.dialog && plugin.dialog->Window()) {
        SetActiveWindow(plugin.dialog->Window());
        return MMS_OK;
    }
    try {
        auto dialog = std::make_unique<SettingsDialog>(plugin.project, plugin.defaults, plugin.catalog,
            plugin.viewport.readMaterialStyles != nullptr, &plugin,
            [](void* context, const ProjectSettings& draft) {
                auto& plugin = *static_cast<Plugin*>(context);
                plugin.preview = draft;
                InvalidatePreview(plugin);
                plugin.viewport.requestRedraw(plugin.viewport.context);
            }, [](void* context, const ProjectSettings* draft) {
                auto& plugin = *static_cast<Plugin*>(context);
                auto* service = plugin.viewport.context;
                if (draft && EncodeProject(*draft) != EncodeProject(plugin.project)) {
                    ProjectSettings next = *draft;
                    if (plugin.viewport.projectChanged(service) != MMS_OK) return false;
                    plugin.project = std::move(next);
                }
                plugin.preview.reset();
                InvalidatePreview(plugin);
                plugin.viewport.setEditorWindow(service, nullptr);
                plugin.viewport.requestRedraw(service);
                return true;
            });
        const HWND window = dialog->Show(GetActiveWindow());
        if (!window) return MMS_E_FAILED;
        const auto result = plugin.viewport.setEditorWindow(plugin.viewport.context, window);
        if (result == MMS_OK) plugin.dialog = std::move(dialog);
        return result;
    } catch (...) { return MMS_E_FAILED; }
}

MmsResult MMS_CALL GetState(void* context, MmsObjectRef, MmsCommandStateV1* out) noexcept {
    if (!out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {};
    out->h = Header<MmsCommandStateV1>();
    out->enabled = out->visible = 1;
    out->checked = static_cast<Plugin*>(context)->enabled;
    return MMS_OK;
}

MmsResult MMS_CALL GetSettingsState(void*, MmsObjectRef, MmsCommandStateV1* out) noexcept {
    if (!out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {};
    out->h = Header<MmsCommandStateV1>();
    out->visible = 1;
    out->enabled = 1;
    return MMS_OK;
}

MmsResult MMS_CALL GetLayerState(void* context, MmsObjectRef, MmsCommandStateV1* out) noexcept {
    if (!out || out->h.size < sizeof(*out)) return MMS_E_ARGUMENT;
    const auto& plugin = *static_cast<Plugin*>(context);
    *out = {};
    out->h = Header<MmsCommandStateV1>();
    out->visible = 1;
    out->enabled = plugin.viewport.setLayerProducer != nullptr ? 1 : 0;
    out->checked = plugin.layerEnabled;
    return MMS_OK;
}

MmsResult MMS_CALL Toggle(void* context, MmsObjectRef, MmsSpan args, MmsHandle transaction) noexcept {
    if (args.count || transaction) return MMS_E_ARGUMENT;
    auto& plugin = *static_cast<Plugin*>(context);
    const bool enable = !plugin.enabled;
    if (enable && plugin.layerEnabled && plugin.viewport.setLayerProducer) {
        plugin.viewport.setLayerProducer(plugin.viewport.context, 0, nullptr, nullptr, nullptr);
        plugin.layerEnabled = false;
    }
    const auto result = plugin.viewport.setPreviewCallbacks(plugin.viewport.context, enable ? Record : nullptr,
                                                     enable ? Retire : nullptr, enable ? &plugin : nullptr);
    if (result == MMS_OK) {
        plugin.enabled = enable;
        if (!enable && !plugin.layerEnabled) {
            plugin.renderer = {};
            plugin.catalog.clear();
            if (plugin.dialog) plugin.dialog->MaterialCatalogChanged();
        }
    }
    return result;
}

MmsResult MMS_CALL ToggleLayer(void* context, MmsObjectRef, MmsSpan args, MmsHandle transaction) noexcept {
    if (args.count || transaction) return MMS_E_ARGUMENT;
    auto& plugin = *static_cast<Plugin*>(context);
    if (!plugin.viewport.setLayerProducer) return MMS_E_UNSUPPORTED;
    const bool enable = !plugin.layerEnabled;
    if (enable && plugin.enabled) {
        plugin.viewport.setPreviewCallbacks(plugin.viewport.context, nullptr, nullptr, nullptr);
        plugin.enabled = false;
    }
    const auto result = plugin.viewport.setLayerProducer(plugin.viewport.context, 0,
        enable ? RecordNamedLayer : nullptr, enable ? Retire : nullptr, enable ? &plugin : nullptr);
    if (result == MMS_OK) {
        plugin.layerEnabled = enable;
        if (!enable && !plugin.enabled) {
            plugin.renderer = {};
            plugin.catalog.clear();
            if (plugin.dialog) plugin.dialog->MaterialCatalogChanged();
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
    MmsDx12ViewportApiV1 viewport{};
    auto result = host->queryService(host->context, Text(MMS_DX12_VIEWPORT_SERVICE),
                                    1, 0, sizeof(viewport), &viewport);
    if (result != MMS_OK) return result;
    if (!viewport.setPreviewCallbacks || !viewport.projectChanged ||
        !viewport.requestRedraw || !viewport.setEditorWindow || !host->registerProvider || !host->unregisterProvider) return MMS_E_UNSUPPORTED;
    mms::sdk::UiServices services;
    result = mms::sdk::UiServices::Query(*host, services);
    if (result != MMS_OK) return result;
    auto plugin = std::unique_ptr<Plugin>(new (std::nothrow) Plugin(*host, viewport, std::move(services)));
    if (!plugin) return MMS_E_MEMORY;
    if (viewport.setVideoExportEnabled) {
        result = viewport.setVideoExportEnabled(viewport.context, 1);
        if (result != MMS_OK) return result;
    }
    try {
        if (info->packagePath.data && info->packagePath.bytes) {
            const auto* path = info->packagePath.data;
            const auto package = std::filesystem::u8path(path, path + info->packagePath.bytes);
            plugin->package = package;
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
    constexpr char owner[] = "org.mmd-next.path-tracing";
    constexpr char submenuId[] = "org.mmd-next.path-tracing.submenu";
    MmsUiElementV1 submenu{};
    submenu.h = Header<MmsUiElementV1>();
    submenu.id = Text(submenuId);
    submenu.ownerPlugin = Text(owner);
    submenu.parentId = Text("mms.menu.plugins");
    submenu.label = Text("路径追踪");
    submenu.kind = MMS_UI_MENU;
    submenu.capabilities = MMS_UI_CONTAINER | MMS_UI_MOVE | MMS_UI_HIDE;
    if (const auto result = plugin.menu.AddElement(submenu)) return result;

    mms::sdk::CommandUiSpec menu;
    menu.id = "org.mmd-next.path-tracing.toggle";
    menu.owner = owner;
    menu.label = "路径追踪预览（DXR）";
    menu.description = "切换 DX12 主视口的路径追踪预览";
    menu.context = &plugin;
    menu.getState = GetState;
    menu.invoke = Toggle;
    menu.menu.id = "org.mmd-next.path-tracing.menu";
    menu.menu.parent = submenuId;
    const auto result = plugin.ui.Register(menu);
    if (result != MMS_OK) return result;
    menu.id = "org.mmd-next.path-tracing.layer-toggle";
    menu.label = "路径追踪命名层叠加（协同模式）";
    menu.description = "以命名层（dxr.beauty）与光栅 / DXFX12 同帧叠加";
    menu.getState = GetLayerState;
    menu.invoke = ToggleLayer;
    menu.menu.id = "org.mmd-next.path-tracing.layer.menu";
    if (const auto layerRes = plugin.layerUi.Register(menu)) return layerRes;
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
    plugin.dialog.reset();
    plugin.preview.reset();
    if (plugin.layerEnabled && plugin.viewport.setLayerProducer) {
        plugin.viewport.setLayerProducer(plugin.viewport.context, 0, nullptr, nullptr, nullptr);
        plugin.layerEnabled = false;
    }
    plugin.viewport.setEditorWindow(plugin.viewport.context, nullptr);
    if (plugin.serializer) {
        const auto result = plugin.host.unregisterProvider(plugin.host.context, plugin.serializer);
        if (result != MMS_OK) return result;
        plugin.serializer = 0;
    }
    plugin.renderer = {};
    const auto result = plugin.settingsUi.Close();
    if (result != MMS_OK) return result;
    if (const auto closed = plugin.layerUi.Close()) return closed;
    if (const auto closed = plugin.ui.Close()) return closed;
    return plugin.menu.Close();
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
