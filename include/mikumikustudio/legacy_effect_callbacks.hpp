#pragma once
#include <d3d9.h>
#include <string>

struct _D3DXMACRO;
struct ID3DXInclude;
struct ID3DXEffectPool;
struct ID3DXEffect;
struct ID3DXBuffer;

namespace mikumikustudio::legacy_mmd_plugin {
struct EffectFileArguments {
    IDirect3DDevice9* device;
    LPCWSTR filename;
    const _D3DXMACRO* macros;
    ID3DXInclude* include;
    LPCSTR skipConstants;
    DWORD flags;
    ID3DXEffectPool* pool;
    ID3DXEffect** effect;
    ID3DXBuffer** errors;
};
using EffectFileBody = HRESULT(*)(EffectFileArguments&, void*);
// Keep foreign objects and parameter storage alive across both callbacks and
// the compiler. The body must use the possibly rewritten argument frame.
HRESULT CompileEffectFile(EffectFileArguments&, EffectFileBody, void* context);
// A foreign callback is a new dispatch boundary even when reached from inside
// a compiler body. Restore the previous forwarding state when it returns.
class EffectCallbackScope {
    unsigned previous_;
public:
    EffectCallbackScope() noexcept;
    ~EffectCallbackScope();
    EffectCallbackScope(const EffectCallbackScope&) = delete;
    EffectCallbackScope& operator=(const EffectCallbackScope&) = delete;
};
// Wrap only the native compiler's include interface, preserving the caller's
// argument frame and ownership. Open/Close run inside EffectCallbackScope.
HRESULT CallEffectCompiler(EffectFileArguments&, EffectFileBody, void* context);
// Intercept file W/ExW exports of D3DX versions already loaded in this process.
// Shared trampolines and compiler module references last until process exit;
// inactive hosts forward without dispatching plugin callbacks.
bool InstallEffectCompilerHooks(std::string& error);
}

namespace mikumikustudio {
// Shared by the MME import adapter and compiler/cache integration tests.
HRESULT CompileLegacyEffectFile(legacy_mmd_plugin::EffectFileArguments&, void* originalFileW);
}
