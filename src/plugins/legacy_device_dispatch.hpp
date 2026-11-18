#pragma once
#include <d3d9.h>
#include <tuple>
#include <type_traits>
#include <utility>

namespace mikumikustudio::legacy_mmd_plugin::device_dispatch {
struct Invocation {
    unsigned slot; // IDirect3DDevice9 slot; plugin pre/post slots are +1/+120.
    void* frame;
    void (*pre)(void*, void*);
    void (*body)(void*);
    void (*post)(void*, void*);
    void (*reject)(void*) noexcept;
    bool (*succeeded)(const void*) noexcept;
};
void Dispatch(IDirect3DDevice9*, Invocation&) noexcept;

template<class T> struct Identity { using Type = T; };
template<unsigned Slot, class Result, class... Args>
struct TypedInvocation : Invocation {
    using Member = Result(STDMETHODCALLTYPE IDirect3DDevice9::*)(Args...);
    using Stored = std::conditional_t<std::is_void_v<Result>, unsigned char, Result>;
    IDirect3DDevice9* device;
    Member member;
    std::tuple<Args...> arguments;
    Stored actual{};

    TypedInvocation(Member method, IDirect3DDevice9* target, Args... args)
        : Invocation{Slot, this, Pre, Body, Post, Reject, Succeeded},
          device(target), member(method), arguments(args...) {}

    static void Pre(void* frame, void* object) {
        auto& self = *static_cast<TypedInvocation*>(frame);
        using Callback = void(__cdecl*)(void*, Args...);
        const auto callback = reinterpret_cast<Callback>((*static_cast<void***>(object))[Slot + 1]);
        std::apply([&](Args... args) { callback(object, args...); }, self.arguments);
    }
    static void Body(void* frame) {
        auto& self = *static_cast<TypedInvocation*>(frame);
        std::apply([&](Args... args) {
            if constexpr (std::is_void_v<Result>) (self.device->*self.member)(args...);
            else self.actual = (self.device->*self.member)(args...);
        }, self.arguments);
    }
    static void Post(void* frame, void* object) {
        auto& self = *static_cast<TypedInvocation*>(frame);
        if constexpr (std::is_void_v<Result>) {
            using Callback = void(__cdecl*)(void*, Args...);
            const auto callback = reinterpret_cast<Callback>((*static_cast<void***>(object))[Slot + 120]);
            std::apply([&](Args... args) { callback(object, args...); }, self.arguments);
        } else {
            using Callback = void(__cdecl*)(void*, Args..., Result&);
            const auto callback = reinterpret_cast<Callback>((*static_cast<void***>(object))[Slot + 120]);
            auto observed = self.actual;
            std::apply([&](Args... args) { callback(object, args..., observed); }, self.arguments);
        }
    }
    static void Reject(void* frame) noexcept {
        auto& self = *static_cast<TypedInvocation*>(frame);
        if constexpr (std::is_same_v<Result, HRESULT>) self.actual = D3DERR_INVALIDCALL;
        else self.actual = {};
    }
    static bool Succeeded(const void* frame) noexcept {
        if constexpr (std::is_same_v<Result, HRESULT>)
            return SUCCEEDED(static_cast<const TypedInvocation*>(frame)->actual);
        else return true;
    }
};

// Args are deduced from the SDK member pointer, not decayed from call-site
// values. In particular, REFIID must remain a reference in plugin callbacks.
template<unsigned Slot, class Result, class... Args>
Result Invoke(Result(STDMETHODCALLTYPE IDirect3DDevice9::*member)(Args...),
        IDirect3DDevice9* device, typename Identity<Args>::Type... args) noexcept {
    static_assert(Slot < 119);
    TypedInvocation<Slot, Result, Args...> invocation(member, device, args...);
    if (device) Dispatch(device, invocation);
    else invocation.reject(invocation.frame);
    if constexpr (!std::is_void_v<Result>) return invocation.actual;
}

// The MMHack bridge runs its existing routing body inside the same callback
// lifetime as a direct host invocation. No host C++ objects cross the DLL boundary.
using Dispatcher = void(__cdecl*)(IDirect3DDevice9*, Invocation*) noexcept;
template<unsigned Slot, class Result, class Callable, class... Args>
struct BodyInvocation : TypedInvocation<Slot, Result, Args...> {
    using Base = TypedInvocation<Slot, Result, Args...>;
    Callable operation;
    BodyInvocation(IDirect3DDevice9* target, Callable body, Args... args)
        : Base(nullptr, target, args...), operation(std::move(body)) { this->body = Execute; }
    static void Execute(void* frame) {
        auto& self = *static_cast<BodyInvocation*>(static_cast<Base*>(frame));
        if constexpr (std::is_void_v<Result>) self.operation();
        else self.actual = self.operation();
    }
};
template<unsigned Slot, class Result, class... Args, class Callable>
Result InvokeBody(Result(STDMETHODCALLTYPE IDirect3DDevice9::*)(Args...),
        Dispatcher dispatcher, Callable body, IDirect3DDevice9* device,
        typename Identity<Args>::Type... args) noexcept {
    static_assert(Slot < 119);
    BodyInvocation<Slot, Result, Callable, Args...> invocation(device, std::move(body), args...);
    if (!device) invocation.reject(invocation.frame);
    else if (dispatcher) dispatcher(device, &invocation);
    else invocation.body(invocation.frame);
    if constexpr (!std::is_void_v<Result>) return invocation.actual;
}

#define MMS_DEVICE_UNPACK(...) __VA_ARGS__
#define MMS_DEVICE_METHOD(Slot, Result, Name, Params, Args, DeviceParams, DeviceArgs, PostParams) \
    inline Result Name DeviceParams noexcept { \
        using Member = Result(STDMETHODCALLTYPE IDirect3DDevice9::*) Params; \
        const Member member = &IDirect3DDevice9::Name; \
        return Invoke<Slot>(member, MMS_DEVICE_UNPACK DeviceArgs); \
    }
#include "legacy_device_methods.inc"
#undef MMS_DEVICE_METHOD
#undef MMS_DEVICE_UNPACK
}
