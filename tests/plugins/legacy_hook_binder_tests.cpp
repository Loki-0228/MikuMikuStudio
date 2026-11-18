#include MMS_MMD_REFERENCE_HEADER
#include <atomic>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

extern "C" __declspec(dllimport) void __cdecl MMSClearLegacyHookBinders();
using Base = mmp::detail::IFuncBinderImpl;
namespace {
unsigned checks = 0;
void Check(bool condition, const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
void* Key(unsigned value) { return reinterpret_cast<void*>(uintptr_t(value)); }
struct Binder final : Base {
    unsigned calls = 0;
    std::weak_ptr<Base> received;
    std::function<void()> onAdd, onDestroy;
    void add_prev(std::shared_ptr<Base> next) override {
        ++calls; received = next;
        if (onAdd) onAdd();
    }
    ~Binder() override { if (onDestroy) onDestroy(); }
};
void Register(const std::shared_ptr<Base>& binder, unsigned replacement, unsigned previous = 0) {
    Base::addPrev(binder, Key(previous), Key(replacement));
}
void WorkerDelete(unsigned key) {
    std::thread worker([key] { Base::deleteFunc(Key(key)); });
    worker.join(); // This must finish even when invoked by a provider callback.
}
struct AllocationProbe {
    unsigned freed = 0;
    std::function<void()> onFree;
};
template<class T> struct Allocator {
    using value_type = T;
    std::shared_ptr<AllocationProbe> probe;
    explicit Allocator(std::shared_ptr<AllocationProbe> p) : probe(std::move(p)) {}
    template<class U> Allocator(const Allocator<U>& other) : probe(other.probe) {}
    T* allocate(size_t count) { return std::allocator<T>{}.allocate(count); }
    void deallocate(T* memory, size_t count) {
        ++probe->freed;
        if (probe->onFree) probe->onFree();
        std::allocator<T>{}.deallocate(memory, count);
    }
    template<class U> bool operator==(const Allocator<U>& other) const { return probe == other.probe; }
    template<class U> bool operator!=(const Allocator<U>& other) const { return !(*this == other); }
};
void Ordinary() {
    auto first = std::make_shared<Binder>(), next = std::make_shared<Binder>();
    Register(first, 1); Register(next, 2, 1);
    Check(first->calls == 1 && first->received.lock() == next, "reference virtual callback ABI");
    Base::deleteFunc(Key(1)); Register(next, 3, 1);
    Check(first->calls == 1, "deleted registration remained discoverable");
    std::weak_ptr<Base> weak = first;
    Register(first, 4); first.reset();
    Check(weak.expired(), "registry strongly retained plugin object");
    Register(next, 5, 4);
    MMSClearLegacyHookBinders();
    Register(next, 6, 2);
    Check(next->calls == 0, "cleared registration remained discoverable");
    MMSClearLegacyHookBinders();
}
void Reentry() {
    std::cout << "checking virtual callback cross-thread reentry" << std::endl;
    auto first = std::make_shared<Binder>(), next = std::make_shared<Binder>(), probe = std::make_shared<Binder>();
    Register(first, 10);
    first->onAdd = [] { WorkerDelete(11); };
    Register(next, 11, 10);
    Register(probe, 12, 11);
    Check(first->calls == 1 && next->calls == 0, "reentrant deletion was overwritten by outer addPrev");
    first->onAdd = [] { MMSClearLegacyHookBinders(); };
    Register(next, 11, 10);
    Register(probe, 12, 11);
    Check(next->calls == 0, "reentrant clear was overwritten by outer addPrev");
    MMSClearLegacyHookBinders();
}
void StrongRelease() {
    auto first = std::make_shared<Binder>(), next = std::make_shared<Binder>();
    bool destroyed = false;
    first->onAdd = [&] { first.reset(); };
    first->onDestroy = [&] { WorkerDelete(21); destroyed = true; };
    Register(first, 20); Register(next, 21, 20);
    Check(destroyed, "callback retained strong reference was not released");
    auto probe = std::make_shared<Binder>(); Register(probe, 22, 21);
    Check(next->calls == 0, "destructor reentry did not remove registration");
    MMSClearLegacyHookBinders();
}
void WeakRelease() {
    for (int operation = 0; operation < 3; ++operation) {
        auto allocation = std::make_shared<AllocationProbe>();
        auto binder = std::allocate_shared<Binder>(Allocator<Binder>(allocation));
        auto next = std::make_shared<Binder>(), marker = std::make_shared<Binder>();
        allocation->onFree = [&] { WorkerDelete(999); Register(marker, 39); };
        Register(binder, 30); binder.reset();
        Check(allocation->freed == 0, "weak control block was not retained until removal");
        if (operation == 0) Base::deleteFunc(Key(30));
        else if (operation == 1) MMSClearLegacyHookBinders();
        else Register(next, 30);
        Check(allocation->freed == 1, "weak control block release count");
        auto probe = std::make_shared<Binder>(); Register(probe, 38, 39);
        Check(marker->calls == 1, "control block deallocator could not register after withdrawal");
        MMSClearLegacyHookBinders();
    }
}
void Exceptions() {
    for (int operation = 0; operation < 5; ++operation) {
        auto first = std::make_shared<Binder>(), displaced = std::make_shared<Binder>();
        auto next = std::make_shared<Binder>(), nested = std::make_shared<Binder>(), probe = std::make_shared<Binder>();
        Register(first, 40);
        if (operation != 1) Register(displaced, 41);
        first->onAdd = [&] {
            if (operation == 2) Register(nested, 41);
            if (operation == 3) Register(next, 41); // Same binder, different publication.
            if (operation == 4) Base::deleteFunc(Key(41));
            throw std::runtime_error("foreign virtual exception");
        };
        bool threw = false;
        try { Register(next, 41, 40); } catch (const std::runtime_error&) { threw = true; }
        Check(threw, "foreign virtual exception was lost");
        Register(probe, 42, 41);
        Check(displaced->calls == unsigned(operation == 0), "rollback of displaced registration");
        Check(next->calls == unsigned(operation == 3), "rollback replaced same-binder nested publication");
        Check(nested->calls == unsigned(operation == 2), "rollback replaced nested registration");
        MMSClearLegacyHookBinders();
    }
}
void Concurrent() {
    std::atomic<unsigned> calls{0};
    std::vector<std::thread> workers;
    for (unsigned t = 0; t < 8; ++t) workers.emplace_back([&, t] {
        const unsigned key = 100 + t * 4;
        for (unsigned i = 0; i < 250; ++i) {
            auto first = std::make_shared<Binder>(), next = std::make_shared<Binder>();
            first->onAdd = [&] { ++calls; };
            Register(first, key); Register(next, key + 1, key);
            Base::deleteFunc(Key(key)); Base::deleteFunc(Key(key + 1));
        }
    });
    for (auto& worker : workers) worker.join();
    Check(calls == 2000, "parallel independent hook chains");
    MMSClearLegacyHookBinders();
}
}
int main(int argc, char**) {
    try {
        if (argc > 1) { Reentry(); return 0; }
        Ordinary(); Reentry(); StrongRelease(); WeakRelease(); Exceptions(); Concurrent();
        std::cout << "PASS " << checks << " reference-header binder checks; 2000 parallel chains\n";
        return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
