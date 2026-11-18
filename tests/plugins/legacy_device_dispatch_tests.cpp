#include "../../../refs/mmd_plugin.h"
#include "legacy_device_dispatch.hpp"
#include <array>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace dispatch = mikumikustudio::legacy_mmd_plugin::device_dispatch;
namespace {
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
#define MMS_DEVICE_METHOD(S, R, N, P, A, DP, DA, PP) \
    using N##Native = R(STDMETHODCALLTYPE IDirect3DDevice9::*) P; \
    using N##Pre = void(MMDPluginDLL1::*) P; \
    using N##Post = void(MMDPluginDLL2::*) PP; \
    constexpr N##Native N##Checked = &IDirect3DDevice9::N; \
    static_assert(std::is_same_v<decltype(&MMDPluginDLL1::N), N##Pre>, "Pre " #N); \
    static_assert(std::is_same_v<decltype(&MMDPluginDLL2::Post##N), N##Post>, "Post " #N);
#include "legacy_device_methods.inc"
#undef MMS_DEVICE_METHOD

const GUID referenceGuid{0x01234567, 0x89ab, 0xcdef, {1, 3, 5, 7, 9, 11, 13, 15}};
unsigned expectedSlot;
size_t expectedHash;
bool rejectCall;
unsigned dispatchCalls;
std::vector<int> order;

template<class T> T Argument(unsigned index) {
    if constexpr (std::is_reference_v<T>) return referenceGuid;
    else if constexpr (std::is_pointer_v<T>) return reinterpret_cast<T>(uintptr_t(0x10000 + index * 32));
    else if constexpr (std::is_floating_point_v<T>) return T(index) + T(0.25);
    else return static_cast<T>(index * 13 + 7);
}
template<class T> size_t Hash(const T& value) {
    if constexpr (std::is_same_v<T, GUID>) {
        Check(&value == &referenceGuid, "REFIID reference identity");
        return value.Data1 ^ value.Data2 ^ value.Data3;
    } else if constexpr (std::is_pointer_v<T>) return reinterpret_cast<uintptr_t>(value);
    else if constexpr (std::is_floating_point_v<T>) {
        uint32_t bits; static_assert(sizeof(value) == sizeof(bits)); std::memcpy(&bits, &value, sizeof(bits)); return bits;
    } else return static_cast<size_t>(value);
}
template<class... A> size_t HashArguments(const A&... args) {
    size_t value = 17;
    ((value = value * 131 + Hash(args)), ...);
    return value;
}
template<class R> R NativeResult(unsigned slot) {
    if constexpr (std::is_void_v<R>) return;
    else if constexpr (std::is_floating_point_v<R>) return R(slot) + R(0.125);
    else if constexpr (std::is_same_v<R, HRESULT>) return static_cast<R>(0x88760000u + slot);
    else return static_cast<R>(0x10203000u + slot);
}
template<class... A> void Observe(unsigned slot, int phase, const A&... args) {
    Check(slot == expectedSlot, "callback/native virtual slot");
    Check(HashArguments(args...) == expectedHash, "callback/native arguments");
    order.push_back(phase);
}
template<class R> void ChangeResult(R& result, unsigned slot) {
    Check(result == NativeResult<R>(slot), "post callback result type/value");
    result = {};
}
struct Device final : IDirect3DDevice9 {
// The helper lambda keeps zero-argument and multi-argument methods identical.
#define MMS_DEVICE_METHOD(S, R, N, P, A, DP, DA, PP) \
    R STDMETHODCALLTYPE N P override { \
        auto observe = [&](auto&&... args) { Observe(S, 2, args...); }; \
        observe A; return NativeResult<R>(S); \
    }
#include "legacy_device_methods.inc"
#undef MMS_DEVICE_METHOD
} device;
#define MMS_CHANGE_HRESULT(value, slot) ChangeResult(value, slot)
#define MMS_CHANGE_ULONG(value, slot) ChangeResult(value, slot)
#define MMS_CHANGE_UINT(value, slot) ChangeResult(value, slot)
#define MMS_CHANGE_BOOL(value, slot) ChangeResult(value, slot)
#define MMS_CHANGE_float(value, slot) ChangeResult(value, slot)
#define MMS_CHANGE_void(value, slot) ((void)0)
struct Plugin final : MMDPluginDLL2 {
#define MMS_DEVICE_METHOD(S, R, N, P, A, DP, DA, PP) \
    void N P override { auto observe = [&](auto&&... args) { Observe(S, 1, args...); }; observe A; } \
    void Post##N PP override { \
        auto observe = [&](auto&&... args) { Observe(S, 3, args...); }; observe A; MMS_CHANGE_##R(result, S); \
    }
#include "legacy_device_methods.inc"
#undef MMS_DEVICE_METHOD
} plugin;
#undef MMS_CHANGE_HRESULT
#undef MMS_CHANGE_ULONG
#undef MMS_CHANGE_UINT
#undef MMS_CHANGE_BOOL
#undef MMS_CHANGE_float
#undef MMS_CHANGE_void

template<unsigned Slot, class R, class... A, size_t... I>
void Run(R(*call)(IDirect3DDevice9*, A...) noexcept, std::index_sequence<I...>) {
    expectedSlot = Slot;
    expectedHash = HashArguments(Argument<A>(unsigned(I))...);
    for (int mode = 0; mode < 3; ++mode) {
        order.clear(); dispatchCalls = 0; rejectCall = mode == 1;
        auto* target = mode == 2 ? nullptr : &device;
        if constexpr (std::is_void_v<R>) call(target, Argument<A>(unsigned(I))...);
        else {
            const R result = call(target, Argument<A>(unsigned(I))...);
            const R expected = mode == 0 ? NativeResult<R>(Slot) :
                std::is_same_v<R, HRESULT> ? static_cast<R>(D3DERR_INVALIDCALL) : R{};
            Check(result == expected, "native result preserved after post mutation / rejection");
        }
        Check(dispatchCalls == unsigned(mode != 2), "null device bypasses dispatch");
        Check(order == (mode == 0 ? std::vector<int>{1, 2, 3} : std::vector<int>{}), "exact pre/native/post sequence");
    }
}
template<unsigned Slot, class R, class... A>
void Run(R(*call)(IDirect3DDevice9*, A...) noexcept) { Run<Slot>(call, std::index_sequence_for<A...>{}); }
}

// Test the typed bridge against independently compiled SDK and reference-header
// objects. Host ownership and teardown use the separate real DLL matrix.
void dispatch::Dispatch(IDirect3DDevice9* target, Invocation& call) noexcept {
    ++dispatchCalls;
    Check(target == &device && call.slot == expectedSlot, "dispatch target / slot");
    if (rejectCall) { call.reject(call.frame); return; }
    call.pre(call.frame, &plugin);
    call.body(call.frame);
    call.post(call.frame, &plugin);
}
namespace {
void __cdecl Bridge(IDirect3DDevice9* target, dispatch::Invocation* call) noexcept { dispatch::Dispatch(target, *call); }
#define MMS_DEVICE_UNPACK(...) __VA_ARGS__
#define MMS_DEVICE_METHOD(S, R, N, P, A, DP, DA, PP) \
    R N##BodyBridge DP noexcept { \
        using Member = R(STDMETHODCALLTYPE IDirect3DDevice9::*) P; \
        const Member member = &IDirect3DDevice9::N; \
        return dispatch::InvokeBody<S>(member, Bridge, [&]() { return (device->*member) A; }, MMS_DEVICE_UNPACK DA); \
    }
#include "legacy_device_methods.inc"
#undef MMS_DEVICE_METHOD
#undef MMS_DEVICE_UNPACK
}
int main() {
    try {
#define MMS_DEVICE_METHOD(S, R, N, P, A, DP, DA, PP) Run<S>(&dispatch::N); Run<S>(&N##BodyBridge);
#include "legacy_device_methods.inc"
#undef MMS_DEVICE_METHOD
        std::puts("PASS 119 SDK methods / 238 reference callbacks, SDK and routed bodies, arguments, result types, rejection and null device");
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL slot %u: %s\n", expectedSlot, error.what()); return 1;
    }
}
