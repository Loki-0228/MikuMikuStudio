#include "sampler_state_snapshot.hpp"
#include "../../third_party/dxsdk-d3dx/include/d3dx9effect.h"
namespace mikumikustudio {
// Observe the built-in effect's state declarations through the documented
// D3DX state-manager callback. No GPU command or device state is issued.
class NativeSamplerStateRecorder final : public ID3DXEffectStateManager {
    ULONG references_ = 1;
public:
    std::vector<NativeSamplerWrite> writes;
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out) return E_POINTER;
        constexpr GUID managerId{0x79aab587, 0x6dbc, 0x4fa7, {0x82, 0xde, 0x37, 0xfa, 0x17, 0x81, 0xc5, 0xce}};
        if (id != IID_IUnknown && id != managerId) { *out = nullptr; return E_NOINTERFACE; }
        *out = static_cast<ID3DXEffectStateManager*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto left = --references_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE SetSamplerState(DWORD sampler, D3DSAMPLERSTATETYPE type, DWORD value) override {
        try {
            writes.emplace_back(sampler, type, value);
            return S_OK;
        } catch (...) { return E_OUTOFMEMORY; }
    }
    HRESULT STDMETHODCALLTYPE SetTransform(D3DTRANSFORMSTATETYPE, const D3DMATRIX*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetMaterial(const D3DMATERIAL9*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetLight(DWORD, const D3DLIGHT9*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE LightEnable(DWORD, BOOL) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetRenderState(D3DRENDERSTATETYPE, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetTexture(DWORD, IDirect3DBaseTexture9*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetTextureStageState(DWORD, D3DTEXTURESTAGESTATETYPE, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetNPatchMode(FLOAT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetFVF(DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetVertexShader(IDirect3DVertexShader9*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantF(UINT, const FLOAT*, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantI(UINT, const INT*, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetVertexShaderConstantB(UINT, const BOOL*, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPixelShader(IDirect3DPixelShader9*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantF(UINT, const FLOAT*, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantI(UINT, const INT*, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetPixelShaderConstantB(UINT, const BOOL*, UINT) override { return S_OK; }
};

std::vector<NativeSamplerWrite> CaptureStockSamplerWrites(void* opaque, const char* technique) {
    std::vector<NativeSamplerWrite> result;
    if (!opaque || !technique) return result;
    auto& effect = *static_cast<ID3DXEffect*>(opaque);
    const auto requested = effect.GetTechniqueByName(technique);
    if (!requested) return result;
    const auto previousTechnique = effect.GetCurrentTechnique();
    Microsoft::WRL::ComPtr<ID3DXEffectStateManager> previous;
    if (FAILED(effect.GetStateManager(&previous))) return result;
    Microsoft::WRL::ComPtr<NativeSamplerStateRecorder> recorder;
    recorder.Attach(new NativeSamplerStateRecorder);
    if (FAILED(effect.SetStateManager(recorder.Get()))) return result;
    UINT passes = 0;
    const bool began = SUCCEEDED(effect.SetTechnique(requested)) && SUCCEEDED(effect.Begin(&passes, 0));
    if (began) {
        if (passes && SUCCEEDED(effect.BeginPass(0))) {
            result = std::move(recorder->writes);
            effect.EndPass();
        }
        effect.End();
    }
    effect.SetTechnique(previousTechnique);
    effect.SetStateManager(previous.Get());
    return result;
}
}
