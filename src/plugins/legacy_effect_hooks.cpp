#include "mikumikustudio/legacy_effect_callbacks.hpp"
#include "../../third_party/dxsdk-d3dx/include/d3dx9shader.h"
#include <MinHook.h>
#include <array>
#include <atomic>
#include <mutex>
#include <utility>

namespace mikumikustudio::legacy_mmd_plugin {
namespace {
using File = HRESULT(WINAPI*)(IDirect3DDevice9*, LPCWSTR, const _D3DXMACRO*, ID3DXInclude*,
    DWORD, ID3DXEffectPool*, ID3DXEffect**, ID3DXBuffer**);
using Extended = HRESULT(WINAPI*)(IDirect3DDevice9*, LPCWSTR, const _D3DXMACRO*, ID3DXInclude*,
    LPCSTR, DWORD, ID3DXEffectPool*, ID3DXEffect**, ID3DXBuffer**);
struct Compiler {
    HMODULE retained = nullptr;
    void* fileTarget = nullptr;
    void* extendedTarget = nullptr;
    std::atomic<File> file{nullptr};
    std::atomic<Extended> extended{nullptr};
};
// Do not tear down a shared trampoline while a non-host thread may be inside
// the compiler. The retained module also keeps GetProcAddress callers valid
// after a plugin drops its own loader reference.
std::array<Compiler, 20> compilers;
std::mutex installationMutex;

template<size_t Index, bool IsExtended>
HRESULT ForwardOriginal(EffectFileArguments& a, void*) {
    const auto& compiler = compilers[Index];
    if (IsExtended || a.skipConstants) {
        const auto original = compiler.extended.load(std::memory_order_acquire);
        return original ? original(a.device, a.filename, a.macros, a.include, a.skipConstants,
            a.flags, a.pool, a.effect, a.errors) : E_NOINTERFACE;
    }
    const auto original = compiler.file.load(std::memory_order_acquire);
    return original ? original(a.device, a.filename, a.macros, a.include,
        a.flags, a.pool, a.effect, a.errors) : E_NOINTERFACE;
}
template<size_t Index, bool IsExtended>
HRESULT CompileOriginal(EffectFileArguments& a, void* context) {
    return CallEffectCompiler(a, ForwardOriginal<Index, IsExtended>, context);
}
template<size_t Index>
HRESULT WINAPI FileHook(IDirect3DDevice9* device, LPCWSTR filename, const _D3DXMACRO* macros,
        ID3DXInclude* include, DWORD flags, ID3DXEffectPool* pool, ID3DXEffect** effect, ID3DXBuffer** errors) {
    EffectFileArguments arguments{device, filename, macros, include, nullptr, flags, pool, effect, errors};
    return CompileEffectFile(arguments, CompileOriginal<Index, false>, nullptr);
}
template<size_t Index>
HRESULT WINAPI ExtendedHook(IDirect3DDevice9* device, LPCWSTR filename, const _D3DXMACRO* macros,
        ID3DXInclude* include, LPCSTR skip, DWORD flags, ID3DXEffectPool* pool,
        ID3DXEffect** effect, ID3DXBuffer** errors) {
    EffectFileArguments arguments{device, filename, macros, include, skip, flags, pool, effect, errors};
    return CompileEffectFile(arguments, CompileOriginal<Index, true>, nullptr);
}
template<size_t... Indices>
constexpr auto FileHooks(std::index_sequence<Indices...>) {
    return std::array<File, sizeof...(Indices)>{FileHook<Indices>...};
}
template<size_t... Indices>
constexpr auto ExtendedHooks(std::index_sequence<Indices...>) {
    return std::array<Extended, sizeof...(Indices)>{ExtendedHook<Indices>...};
}
constexpr auto fileHooks = FileHooks(std::make_index_sequence<20>{});
constexpr auto extendedHooks = ExtendedHooks(std::make_index_sequence<20>{});

template<class Function>
bool Install(void*& ownedTarget, std::atomic<Function>& original, void* target, Function replacement,
        std::string& error) {
    if (ownedTarget == target) {
        const auto status = MH_EnableHook(target);
        if (status == MH_OK || status == MH_ERROR_ENABLED) return true;
        // Test harnesses can reset MinHook between host sessions. Recreate only
        // if our previously installed hook no longer exists.
        if (status != MH_ERROR_NOT_CREATED) {
            error = MH_StatusToString(status); return false;
        }
    }
    void* trampoline = nullptr;
    auto status = MH_CreateHook(target, reinterpret_cast<void*>(replacement), &trampoline);
    if (status != MH_OK) { error = MH_StatusToString(status); return false; }
    original.store(reinterpret_cast<Function>(trampoline), std::memory_order_release);
    ownedTarget = target;
    status = MH_EnableHook(target);
    if (status == MH_OK || status == MH_ERROR_ENABLED) return true;
    error = MH_StatusToString(status);
    return false;
}
}

HRESULT CallEffectCompiler(EffectFileArguments& arguments, EffectFileBody body, void* context) {
    if (!arguments.include) return body(arguments, context);
    class IncludeCallbacks final : public ID3DXInclude {
        ID3DXInclude* original_;
    public:
        explicit IncludeCallbacks(ID3DXInclude* original) : original_(original) {}
        HRESULT STDMETHODCALLTYPE Open(D3DXINCLUDE_TYPE kind, LPCSTR name, LPCVOID parent,
                LPCVOID* data, UINT* bytes) override {
            const EffectCallbackScope callbacks;
            return original_->Open(kind, name, parent, data, bytes);
        }
        HRESULT STDMETHODCALLTYPE Close(LPCVOID data) override {
            const EffectCallbackScope callbacks;
            return original_->Close(data);
        }
    } include(arguments.include);
    auto forwarded = arguments;
    forwarded.include = &include;
    return body(forwarded, context);
}

bool InstallEffectCompilerHooks(std::string& error) {
    std::lock_guard<std::mutex> lock(installationMutex);
    const auto initialized = MH_Initialize();
    if (initialized != MH_OK && initialized != MH_ERROR_ALREADY_INITIALIZED) {
        error = MH_StatusToString(initialized); return false;
    }
    for (size_t index = 0; index < compilers.size(); ++index) {
        const auto name = L"d3dx9_" + std::to_wstring(index + 24) + L".dll";
        const auto module = GetModuleHandleW(name.c_str());
        if (!module) continue;
        const auto file = reinterpret_cast<void*>(GetProcAddress(module, "D3DXCreateEffectFromFileW"));
        const auto extended = reinterpret_cast<void*>(GetProcAddress(module, "D3DXCreateEffectFromFileExW"));
        if (!file || !extended) {
            error = "loaded D3DX compiler is missing W/ExW exports"; return false;
        }
        auto& compiler = compilers[index];
        if (!compiler.retained && !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                reinterpret_cast<LPCWSTR>(file), &compiler.retained)) {
            error = "cannot retain D3DX compiler for callback trampolines"; return false;
        }
        if (!Install(compiler.extendedTarget, compiler.extended, extended, extendedHooks[index], error) ||
            !Install(compiler.fileTarget, compiler.file, file, fileHooks[index], error)) return false;
    }
    return true;
}
}
