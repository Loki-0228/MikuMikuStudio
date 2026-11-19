#pragma once

struct RrDevice {
    ComPtr<ID3D12Device> device;
    NVSDK_NGX_Parameter* params = nullptr;
    bool initialized = false;
    NVSDK_NGX_Result status = NVSDK_NGX_Result_Fail;

    ~RrDevice() {
        if (params) NVSDK_NGX_D3D12_DestroyParameters(params);
        if (initialized) NVSDK_NGX_D3D12_Shutdown1(device.Get());
    }

    bool Initialize(ID3D12Device* source, const std::filesystem::path& runtime) {
        ComPtr<IDXGIFactory4> factory;
        ComPtr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 desc{};
        if (runtime.empty() || !std::filesystem::is_regular_file(runtime / L"nvngx_dlssd.dll") ||
            FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) ||
            FAILED(factory->EnumAdapterByLuid(source->GetAdapterLuid(), IID_PPV_ARGS(&adapter))) ||
            FAILED(adapter->GetDesc1(&desc)) || desc.VendorId != 0x10de) return false;

        const auto prepareStorage = [](const std::filesystem::path& path) {
            std::error_code error;
            if (std::filesystem::is_directory(path, error)) return true;
            error.clear();
            return std::filesystem::create_directories(path, error) || std::filesystem::is_directory(path, error);
        };
        std::filesystem::path storage;
        wchar_t localAppData[MAX_PATH];
        const DWORD count = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
        if (count && count < MAX_PATH)
            storage = std::filesystem::path(localAppData) / L"MikuMikuStudio" / L"NGX";
        if (storage.empty() || !prepareStorage(storage)) {
            std::error_code error;
            storage = std::filesystem::temp_directory_path(error);
            if (error) return false;
            storage /= L"MMS-PathTracing-NGX";
            if (!prepareStorage(storage)) return false;
        }
        const wchar_t* paths[]{runtime.c_str()};
        NVSDK_NGX_FeatureCommonInfo info{};
        info.PathListInfo.Path = paths;
        info.PathListInfo.Length = 1;
        device = source;
        status = NVSDK_NGX_D3D12_Init_with_ProjectID(
            "a26f1e02-1753-48b9-b1ac-ef600f78bafd", NVSDK_NGX_ENGINE_TYPE_CUSTOM, "1.0",
            storage.c_str(), source, &info);
        initialized = NVSDK_NGX_SUCCEED(status);
        int supported = 0;
        if (!initialized) return false;
        status = NVSDK_NGX_D3D12_GetCapabilityParameters(&params);
        if (NVSDK_NGX_FAILED(status)) return false;
        status = NVSDK_NGX_Parameter_GetI(params, NVSDK_NGX_Parameter_SuperSamplingDenoising_Available, &supported);
        return NVSDK_NGX_SUCCEED(status) && supported != 0;
    }
};

// The host holds a reference until work on its frame slot completes.
struct RrFeature final : IUnknown {
    std::atomic<ULONG> references{1};
    std::shared_ptr<RrDevice> ngx;
    NVSDK_NGX_Handle* handle = nullptr;
    uint32_t width = 0, height = 0, outputWidth = 0, outputHeight = 0;
    NVSDK_NGX_Result status = NVSDK_NGX_Result_Fail;

    explicit RrFeature(std::shared_ptr<RrDevice> device) : ngx(std::move(device)) {}
    ~RrFeature() { if (handle) NVSDK_NGX_D3D12_ReleaseFeature(handle); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != __uuidof(IUnknown)) return E_NOINTERFACE;
        *out = static_cast<IUnknown*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --references;
        if (!left) delete this;
        return left;
    }

    bool Create(const MmsDx12ViewportFrameV1& frame) {
        outputWidth = frame.width;
        outputHeight = frame.height;
        constexpr auto quality = NVSDK_NGX_PerfQuality_Value_MaxQuality;
        unsigned maxX, maxY, minX, minY;
        float ignored;
        status = NGX_DLSSD_GET_OPTIMAL_SETTINGS(ngx->params, outputWidth, outputHeight,
            quality, &width, &height, &maxX, &maxY, &minX, &minY, &ignored);
        if (NVSDK_NGX_FAILED(status) ||
            !width || !height || width >= outputWidth || height >= outputHeight) return false;
        NVSDK_NGX_DLSSD_Create_Params desc{};
        desc.InWidth = width;
        desc.InHeight = height;
        desc.InTargetWidth = outputWidth;
        desc.InTargetHeight = outputHeight;
        desc.InPerfQualityValue = quality;
        desc.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
        desc.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
        desc.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
        status = NGX_D3D12_CREATE_DLSSD_EXT(frame.commands, 1, 1, &handle, ngx->params, &desc);
        return NVSDK_NGX_SUCCEED(status);
    }
};

enum RrImage { RrColor, RrDiffuse, RrSpecular, RrNormal, RrDepth, RrMotion, RrHitDistance, RrOutput, RrImageCount };
constexpr DXGI_FORMAT rrFormats[RrImageCount]{
    DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT,
    DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16_FLOAT,
    DXGI_FORMAT_R32_FLOAT, DXGI_FORMAT_R16G16B16A16_FLOAT,
};

struct RrConstants {
    Constants trace;
    XMFLOAT4X4 wvp, previousWvp;
    XMFLOAT2 jitter;
    XMFLOAT2 padding{};
};
static_assert(sizeof(RrConstants) == 320);

struct RrSlot {
    std::array<ComPtr<ID3D12Resource>, RrImageCount> images;
    ComPtr<ID3D12Resource> constants;

    void Prepare(ID3D12Device* device, const RrFeature& feature, D3D12_CPU_DESCRIPTOR_HANDLE first) {
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        const auto step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        for (unsigned i = 0; i < images.size(); ++i) {
            const uint32_t w = i == RrOutput ? feature.outputWidth : feature.width;
            const uint32_t h = i == RrOutput ? feature.outputHeight : feature.height;
            if (!images[i] || images[i]->GetDesc().Width != w || images[i]->GetDesc().Height != h) {
                const D3D12_RESOURCE_DESC desc{D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, w, h, 1, 1, rrFormats[i],
                    {1, 0}, D3D12_TEXTURE_LAYOUT_UNKNOWN, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS};
                Check(device->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr, IID_PPV_ARGS(&images[i])));
            }
            if (i != RrOutput) device->CreateUnorderedAccessView(images[i].Get(), nullptr, nullptr, {first.ptr + i * step});
            else {
                D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
                desc.Format = rrFormats[i];
                desc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
                desc.Texture2D.MipLevels = 1;
                device->CreateShaderResourceView(images[i].Get(), &desc, {first.ptr + i * step});
            }
        }
        if (!constants) constants = MakeBuffer(device, 512, D3D12_HEAP_TYPE_UPLOAD,
            D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_RESOURCE_FLAG_NONE);
    }

    ID3D12Resource* operator[](RrImage image) const { return images[image].Get(); }
};

float RrHalton(unsigned index, unsigned base) {
    float result = 0;
    for (float scale = 1.f / base; index; index /= base, scale /= base)
        result += scale * (index % base);
    return result - .5f;
}
