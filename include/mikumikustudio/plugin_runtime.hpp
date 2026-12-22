#pragma once
#include <cstdint>
#include <d3d9.h>
#include <dxgicommon.h>
#include <dxgiformat.h>
struct tagMSG;
struct MmsDx12ViewportFrameV1;
struct MmsDx12DeformerFrameV1;
struct MmsDx12DepthTransferV1;
struct MmsDx12VideoSampleInfoV1;
struct MmsSpan;
struct MmsDx12EffectClocksV1;
struct MmsDx12SceneTargetsV1;
struct MmsDx12PostprocessImageV1;
struct MmsDx12GeometryAssetCommandsV1;
struct MmsDx12SceneObjectV1;
struct MmsDx12SceneStateV1;
struct MmsDx12MaterialDrawV1;
struct MmsDx12FrameLayerV1;
struct MmsDx12FrameLayerListV1;
struct MmsDx9GeometryV1;
struct MmsUiShellViewportSurfaceV1;
struct ID3D12PipelineState;
namespace mikumikustudio {
class MMDApp;
struct SamplerDefaults;
namespace plugins {
void Initialize(MMDApp*);
void Shutdown();
void Refresh(MMDApp*);
void Layout(MMDApp*);
// Internal native-drag handoff. Mount bits: toolbar=1, properties=2,
// left=4, right=8. Success restores geometry before the caller takes its origin.
// A zero token denotes a host with no active plugin UI.
bool BeginLayoutInteraction(MMDApp*, std::uint32_t mounts, std::uint64_t& token) noexcept;
void EndLayoutInteraction(MMDApp*, std::uint64_t token) noexcept;
int ToolbarHeight(MMDApp*);
int PropertyAreaHeight(MMDApp*);
int LeftAreaWidth(MMDApp*);
int RightAreaWidth(MMDApp*);
bool HandleCommand(unsigned id);
bool HandleShortcut(unsigned key, bool viewportFocused);
bool HandleDialogMessage(tagMSG*);
#if !MMD_ORIGINAL_PROFILE
// Process-wide startup policy. Request before the first Initialize.
void RequestSafeUi() noexcept;
bool PaintWorkspaceCanvas(MMDApp*, HDC, const RECT& dirty, const RECT& canvas, size_t slot = 0) noexcept;
// Main-window UI thread only. A consumed pointer message must not also
// start a native gesture or mark the scene as having received input.
bool UiPointerActive(const MMDApp*) noexcept;
void PaintUiLayers(MMDApp*, HDC, const RECT& dirty) noexcept;
bool HandleUiPointer(MMDApp*, HWND, UINT, WPARAM, LPARAM, bool hostAvailable) noexcept;
bool HandleShellNcHitTest(MMDApp*, HWND, LPARAM, LRESULT&) noexcept;
bool ShellBlocksViewportInput(MMDApp*, HWND, UINT, WPARAM, LPARAM) noexcept;
struct ShellViewportSurfaceProvider {
    void* context = nullptr;
    std::int32_t (*queryCaps)(void*, std::uint32_t* capsMask, std::uint64_t* deviceGeneration) = nullptr;
    std::int32_t (*acquire)(void*, std::uint64_t lease, MmsUiShellViewportSurfaceV1* out) = nullptr;
    void (*release)(void*, std::uint64_t lease) = nullptr;
};
void SetShellViewportSurfaceProvider(MMDApp*, const ShellViewportSurfaceProvider*) noexcept;
#endif
bool InCallback();
bool HasDx12ViewportPass() noexcept;
bool IsDx12PathTracingPreview(bool video) noexcept;
void SetDx9FrameClearColor(D3DCOLOR) noexcept;
bool RecordDx9Clear(MMDApp*, IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD,
                    bool sceneTarget) noexcept;
HRESULT ClearDx9Offscreen(MMDApp*, IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD) noexcept;
bool RecordDx9Scene(MMDApp*, IDirect3DDevice9*, std::uint32_t phase) noexcept;
bool HasDx9MaterialRecorder(MMDApp*, IDirect3DDevice9*) noexcept;
void SetDx9CarrierCaptureOnly(bool enabled) noexcept;
bool RecordDx9Background(MMDApp*, IDirect3DDevice9*, const MmsDx9GeometryV1&, bool indexed) noexcept;
bool RecordDx9Material(MMDApp*, IDirect3DDevice9*, HRESULT (*submit)(void*), void*,
                       const MmsDx9GeometryV1&, HRESULT&, const float* edgeColor = nullptr,
                       const D3DMATRIX* zplotObjectWorld = nullptr) noexcept;
bool HasDx12FramePrepare(bool video) noexcept;
bool HasDx12VideoExportPass(std::uint32_t mode) noexcept;
std::int32_t BeginDx12VideoExport(std::uint64_t deviceGeneration, std::uint32_t mode, std::uint64_t previewGeneration) noexcept;
void EndDx12VideoExport(std::uint64_t deviceGeneration) noexcept;
void ReadDx12Carriers(const wchar_t* project, const MmsDx12SceneObjectV1*, std::uint32_t, std::uint8_t*) noexcept;
std::int32_t RecordDx12ViewportPass(const MmsDx12ViewportFrameV1&, const MmsDx12EffectClocksV1&,
    const MmsSpan&, const MmsSpan& materialShadows, const MmsDx12SceneTargetsV1&,
    const MmsSpan& postprocessImages, const MmsDx12VideoSampleInfoV1*) noexcept;
struct Dx12SceneTargetSink {
    void* context;
    std::int32_t (*set)(void*, const MmsDx12SceneTargetsV1&);
    const MmsDx12SceneStateV1& initial;
    std::int32_t (*setPostprocessImages)(void*, const MmsDx12ViewportFrameV1&,
        const MmsDx12PostprocessImageV1*, std::uint32_t);
    std::int32_t (*readAssetCommands)(void*, MmsDx12GeometryAssetCommandsV1*) = nullptr;
    std::int32_t (*readAssignmentMaterialCounts)(void*, MmsSpan*) = nullptr;
    std::int32_t (*readCarrierTextureModulations)(void*, MmsSpan*) = nullptr;
    std::int32_t (*readDrawMaterialCounts)(void*, MmsSpan*) = nullptr;
    std::int32_t (*requestMainStencil)(void*) = nullptr;
    DXGI_SAMPLE_DESC sceneSamples{};
    std::int32_t (*readDepthTransfer)(void*, DXGI_FORMAT, DXGI_SAMPLE_DESC, MmsDx12DepthTransferV1*) = nullptr;
    const SamplerDefaults* samplerDefaults = nullptr;
};
std::int32_t RecordDx12ViewportPreprocess(const MmsDx12ViewportFrameV1&, const MmsDx12EffectClocksV1&,
    const Dx12SceneTargetSink*, const MmsDx12VideoSampleInfoV1*) noexcept;
std::int32_t PrepareDx12ViewportFrame(const MmsDx12ViewportFrameV1&, const MmsDx12EffectClocksV1&,
    const Dx12SceneTargetSink*, const MmsDx12VideoSampleInfoV1*) noexcept;
bool HasDx12LayerProducers() noexcept;
struct Dx12PostprocessCommandSink;
std::int32_t RecordDx12LayerProducers(const MmsDx12ViewportFrameV1&, const MmsDx12EffectClocksV1&,
    const MmsSpan& styles, const MmsSpan& materialShadows, const MmsDx12VideoSampleInfoV1*,
    std::uint64_t radianceRevision, const Dx12PostprocessCommandSink&) noexcept;
void ClearDx12FrameLayers() noexcept;
std::int32_t QueryDx12FrameLayer(const char* name, MmsDx12FrameLayerV1& out) noexcept;
std::int32_t QueryDx12FrameLayers(MmsDx12FrameLayerListV1& out) noexcept;
void RetireDx12Viewport(std::uint64_t deviceGeneration) noexcept;
bool HasGpuDx12Deformers(std::uint32_t stage) noexcept;
std::int32_t EvaluateGpuDx12Deformers(std::uint32_t stage, const MmsDx12DeformerFrameV1&) noexcept;
bool HasDx12MaterialSelectors(std::uint32_t minimumMinor = 0) noexcept;
bool SelectingDxfxMaterial() noexcept;
ID3D12PipelineState* SelectDx12Material(const MmsDx12MaterialDrawV1&, bool* programReady, std::uint32_t mode) noexcept;
// UI-thread query for native close dispatch; does not invoke plugin code.
bool CloseBlocked(MMDApp*) noexcept;
}
}
