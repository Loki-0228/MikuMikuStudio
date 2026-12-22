#pragma once
#include <Windows.h>
#include <memory>
#include <vector>

namespace mikumikustudio::plugins {
// Ownership of SDK registration requests and explicitly entered replacement
// executions. Every installed callable gate must use Target::Enter; merely
// capturing a target or pinning its DLL does not protect execution.
// Retire must return true before destroying the context passed to Bind.
class LegacyRewriteOwner {
public:
    struct State;
    class Target;
    class Execution {
        std::shared_ptr<State> owner_, codeOwner_;
        std::shared_ptr<void> storage_;
        void* function_ = nullptr;
        friend class Target;
        Execution(std::shared_ptr<State>, std::shared_ptr<State>, std::shared_ptr<void>, void*);
    public:
        Execution() = default;
        ~Execution();
        Execution(Execution&&) noexcept;
        Execution& operator=(Execution&&) noexcept;
        Execution(const Execution&) = delete;
        Execution& operator=(const Execution&) = delete;
        explicit operator bool() const noexcept { return function_ != nullptr; }
        void* Function() const noexcept { return function_; }
        void* Context() const noexcept;
    };
    class Target {
        struct Data;
        std::shared_ptr<Data> data_;
        friend class LegacyRewriteOwner;
    public:
        Target() = default;
        explicit operator bool() const noexcept { return bool(data_); }
        // Each actual invocation, including cached entries, must obtain a fresh
        // lease. Empty means either installing or code-owning session retired.
        Execution Enter() const noexcept;
        // Both the installer and the package supplying the implementation
        // must be able to revoke the endpoint before unloading.
        bool Uses(const void* context) const noexcept;
    };
    class Lease {
        std::shared_ptr<State> state_;
        friend class LegacyRewriteOwner;
        explicit Lease(std::shared_ptr<State>);
    public:
        Lease() = default;
        ~Lease();
        Lease(Lease&&) noexcept;
        Lease& operator=(Lease&&) noexcept;
        Lease(const Lease&) = delete;
        Lease& operator=(const Lease&) = delete;
        explicit operator bool() const noexcept { return bool(state_); }
        void* Context() const noexcept;
    };
    LegacyRewriteOwner() = default;
    ~LegacyRewriteOwner();
    LegacyRewriteOwner(const LegacyRewriteOwner&) = delete;
    LegacyRewriteOwner& operator=(const LegacyRewriteOwner&) = delete;
    void Bind(void* context, const std::vector<HMODULE>& modules, HWND window, UINT wakeMessage);
    // Revoke new registration and execution immediately. False retains the
    // session until both request and execution leases drain; their final
    // release posts the supplied wake message outside locks.
    bool Retire() noexcept;
    // A unique caller module selects its owner on any thread. Shared modules
    // require an explicit matching active context; never guess from replacement
    // function addresses (reset can pass a system function as its replacement).
    static Lease Acquire(const void* caller, const void* activeContext = nullptr) noexcept;
    // Capture from a live registration request. Both installer and replacement
    // code owner are protected by Enter. Unknown/ambiguous code ownership is
    // rejected; reset-to-original requests belong to restoration, not Capture.
    static Target Capture(const Lease&, void* replacement);
private:
    std::shared_ptr<State> state_;
};
}
