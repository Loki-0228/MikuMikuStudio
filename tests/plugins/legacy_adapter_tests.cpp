#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <array>
#include <cstdint>
#include <cstdio>
#include <tuple>
#include <type_traits>
#include <utility>
#ifdef MMS_TEST_OBJECT_ALIASES
#include "../../sdk/mms/include/mms/scene.h"
#include "../../src/legacy_mmhack/host_api.hpp"
#endif

namespace {
int observed = 0;
std::array<std::uintptr_t, 3> arguments{};
template<class T> std::uintptr_t Bits(T value) {
    if constexpr (std::is_pointer_v<T>) return reinterpret_cast<std::uintptr_t>(value);
    else return static_cast<std::uintptr_t>(value);
}
template<class R, class... A> R Observe(int ordinal, const std::tuple<A...>& args) {
    observed = ordinal; arguments = {};
    std::apply([](auto... value) { size_t i = 0; ((arguments[i++] = Bits(value)), ...); }, args);
    if constexpr (std::is_void_v<R>) return;
    else if constexpr (std::is_pointer_v<R>) return reinterpret_cast<R>(std::uintptr_t(0x10000 + ordinal * 32));
    else if constexpr (std::is_same_v<R, float>) return ordinal + 0.375f;
    else if constexpr (std::is_same_v<R, std::uint32_t>) {
#ifdef MMS_TEST_OBJECT_ALIASES
        if (ordinal == 3 || ordinal == 27) return 0xfedc0010u;
#endif
        return 0x80000000u | unsigned(ordinal);
    }
    else return -ordinal * 19;
}
float buffer[16]{};
template<class T> T Sample(size_t index) {
    if constexpr (std::is_pointer_v<T>) return buffer + index;
    else return static_cast<T>(-17 - int(index));
}
template<class R, class... A, size_t... I>
bool CheckCall(int ordinal, R(__cdecl* actual)(A...), R(__cdecl* direct)(A...), std::index_sequence<I...>) {
    auto args = std::make_tuple(Sample<A>(I)...);
    if constexpr (std::is_void_v<R>) {
        std::apply(direct, args); const auto expected = arguments; observed = 0; arguments = {};
        std::apply(actual, args); return observed == ordinal && arguments == expected;
    } else {
        const auto result = std::apply(direct, args); const auto expected = arguments; observed = 0; arguments = {};
        const auto forwarded = std::apply(actual, args);
        return observed == ordinal && arguments == expected && forwarded == result;
    }
}
template<class R, class... A> bool Check(int ordinal, FARPROC p, R(__cdecl* direct)(A...)) {
    return p && CheckCall(ordinal, reinterpret_cast<R(__cdecl*)(A...)>(p), direct, std::index_sequence_for<A...>{});
}
}
extern "C" {
#define MMS_ADAPTER_EXPORT(ordinal, name, ret, params, args) \
    ret __cdecl name params { return Observe<ret>(ordinal, std::make_tuple args); }
#include "../../src/legacy_adapter/exports.inc"
#undef MMS_ADAPTER_EXPORT
}

#ifdef MMS_TEST_OBJECT_ALIASES
namespace {
std::array<MmsObjectRef, 2> models{{
    {{UINT64_C(0x100000010), 5}, 41},
    {{UINT64_C(0x200000010), 5}, 41}
}};
MmsObjectRef accessory{{UINT64_C(0x100000010), 6}, 41};
bool accessoryPresent = true;
unsigned refReads = 0;
}

extern "C" __declspec(dllexport) MmsResult MMS_CALL MMSLegacyObjectRefAt(
        std::uint32_t kind, int index, MmsObjectRef* out) {
    ++refReads;
    if (!out) return MMS_E_ARGUMENT;
    if (kind == MMS_OBJECT_MODEL && index >= 0 && static_cast<size_t>(index) < models.size())
        *out = models[index];
    else if (kind == MMS_OBJECT_ACCESSORY && index == 0 && accessoryPresent)
        *out = accessory;
    else
        return MMS_E_NOT_FOUND;
    return MMS_OK;
}
extern "C" __declspec(dllexport) void* __cdecl MMSLegacyObjectBacking(int, int, const wchar_t**, IUnknown**) {
    return nullptr;
}

bool CheckObjectAliases(HMODULE module) {
    auto model = reinterpret_cast<decltype(&ExpGetPmdID)>(GetProcAddress(module, "ExpGetPmdID"));
    auto child = reinterpret_cast<decltype(&ExpGetAcsID)>(GetProcAddress(module, "ExpGetAcsID"));
    auto external = reinterpret_cast<void (__cdecl*)()>(GetProcAddress(module, "MMSFacadeUseExternalMMHackIds"));
    if (!model || !child || !external) return false;

    const auto truncated = ExpGetPmdID(0);
    if (truncated != ExpGetPmdID(1) || truncated != ExpGetAcsID(0)) return false;
    observed = 0;
    const auto first = model(0), second = model(1), third = child(0);
    if (!first || !second || !third || first == second || first == third || second == third) return false;
    mme_re::mmhack::HostApi bound;
    std::string missing;
    if (!bound.bind(nullptr, missing) || !bound.native_scene_host ||
        bound.pmd_id(0) != first || bound.accessory_id(0) != third) return false;
    if (model(-1) || model(2) || child(1)) return false;
    std::swap(models[0], models[1]);
    if (model(0) != second || model(1) != first || child(0) != third) return false;
    accessoryPresent = false;
    if (child(0)) return false;
    accessoryPresent = true;
    ++accessory.generation;
    const auto replacement = child(0);
    if (!replacement || replacement == third || replacement == first || replacement == second ||
        bound.accessory_id(0) != replacement || observed) return false;

    const auto before = refReads;
    external();
    if (model(0) != ExpGetPmdID(0) || child(0) != ExpGetAcsID(0) || refReads != before) return false;
    std::puts("PASS published aliases, Router binding, reorder, same-slot replacement and external MMHack IDs");
    return true;
}
#endif

int wmain(int argc, wchar_t** argv) {
    if (argc != 2) return 2;
    HMODULE module = LoadLibraryExW(argv[1], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
#ifdef MMS_ADAPTER_MISSING_EXPORTS
    if (module || GetLastError() != ERROR_DLL_INIT_FAILED) return 3;
    std::puts("PASS adapter rejects a host without all 37 exports");
#else
    if (!module) { std::printf("adapter load error %lu\n", GetLastError()); return 4; }
#ifdef MMS_TEST_OBJECT_ALIASES
    if (!CheckObjectAliases(module)) { std::puts("FAIL facade object alias exports"); return 6; }
#endif
    unsigned checked = 0;
#define MMS_ADAPTER_EXPORT(ordinal, name, ret, params, args) \
    { auto p = GetProcAddress(module, #name); \
      if (p != GetProcAddress(module, MAKEINTRESOURCEA(ordinal)) || !Check(ordinal, p, &name)) { \
        std::printf("FAIL %s ordinal %d\n", #name, ordinal); return 5; } ++checked; }
#include "../../src/legacy_adapter/exports.inc"
#undef MMS_ADAPTER_EXPORT
    FreeLibrary(module);
    std::printf("PASS renamed host forwards all %u exports by name and ordinal\n", checked);
#endif
    return 0;
}
