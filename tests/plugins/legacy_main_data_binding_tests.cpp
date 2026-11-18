#include "legacy_main_data_binding.hpp"
#include "legacy_scene_memory.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>

using mikumikustudio::MMDAppState;
using mikumikustudio::plugins::LegacyMainDataBinding;
using mikumikustudio::plugins::LegacyMemoryCapacities;
using mikumikustudio::plugins::LegacySceneMemory;
namespace {
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
template<class T> T Function(HMODULE module, const char* name) {
    auto value = reinterpret_cast<T>(GetProcAddress(module, name));
    Check(value != nullptr, "fixture export missing"); return value;
}
struct Fixture {
    HMODULE module;
    void* (*root)();
    int (*frame)();
    bool (*write)(int);
    HMODULE (*host)();
    HMODULE (*named)();
    UINT_PTR (*offset)();
    explicit Fixture(const wchar_t* path) : module(LoadLibraryW(path)) {
        Check(module != nullptr, "load reference fixture");
        root = Function<decltype(root)>(module, "ReferenceRoot");
        frame = Function<decltype(frame)>(module, "ReferenceFrame");
        write = Function<decltype(write)>(module, "ReferenceWriteFrame");
        host = Function<decltype(host)>(module, "RealHostModule");
        named = Function<decltype(named)>(module, "NamedModule");
        offset = Function<decltype(offset)>(module, "UnrelatedOffset");
    }
    ~Fixture() { if (module) FreeLibrary(module); }
    void OrdinaryQueries() const {
        Check(host() == GetModuleHandleW(nullptr), "ordinary executable query was redirected");
        Check(named() == GetModuleHandleW(L"kernel32.dll"), "named module query was redirected");
        Check(offset() == reinterpret_cast<UINT_PTR>(GetModuleHandleW(nullptr)) + 0x123456,
              "unrelated module offset was redirected");
    }
    void** Import() const {
        const auto* base = reinterpret_cast<const unsigned char*>(module);
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        const auto* desc = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base +
            nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress);
        for (; desc->Name; ++desc) {
            const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA64*>(base + desc->OriginalFirstThunk);
            for (size_t i = 0; names[i].u1.AddressOfData; ++i) {
                if (IMAGE_SNAP_BY_ORDINAL64(names[i].u1.AddressOfData)) continue;
                const auto* entry = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData);
                if (!std::strcmp(entry->Name, "GetModuleHandleW"))
                    return reinterpret_cast<void**>(const_cast<unsigned char*>(base) + desc->FirstThunk) + i;
            }
        }
        throw std::runtime_error("fixture module import missing");
    }
};
void SetImport(void** slot, void* value) {
    DWORD previous = 0, ignored = 0;
    Check(VirtualProtect(slot, sizeof(void*), PAGE_READWRITE, &previous) != 0, "fixture import protection");
    InterlockedExchangePointer(slot, value);
    Check(VirtualProtect(slot, sizeof(void*), previous, &ignored) != 0, "restore fixture import protection");
}
HMODULE WINAPI ForeignHook(LPCWSTR name) { return GetModuleHandleW(name); }
void ResolverChecks(Fixture& fixture, Fixture& peer) {
    LegacyMainDataBinding binding(fixture.module), other(peer.module);
    auto peerRoot = std::make_unique<MMDAppState>(); peerRoot->currentFrame = 51;
    other.Publish(peerRoot.get());
    unsigned calls = 0;
    std::weak_ptr<MMDAppState> last;
    binding.SetResolver([&]() -> std::shared_ptr<void> {
        ++calls;
        Check(fixture.root() == nullptr, "recursive resolver exposed a root");
        Check(peer.frame() == 51, "independent resolver deadlocked or lost its root");
        fixture.OrdinaryQueries();
        auto value = std::make_shared<MMDAppState>(); value->currentFrame = 60 + int(calls);
        last = value;
        return value;
    });
    Check(calls == 0, "installing resolver eagerly accessed the scene");
    Check(fixture.frame() == 61 && calls == 1 && !last.expired(), "lazy root owner did not survive return");
    auto retained = last;
    fixture.OrdinaryQueries();
    Check(calls == 1, "ordinary module query acquired scene data");
    Check(fixture.frame() == 62 && calls == 2 && retained.expired(), "resolver replacement ownership");
    bool wrongThread = false, rejected = false;
    std::thread worker([&] {
        wrongThread = fixture.root() == nullptr;
        try { binding.SetResolver({}); } catch (const std::runtime_error&) { rejected = true; }
    });
    worker.join();
    Check(wrongThread && rejected && calls == 2, "resolver crossed owner thread");
    retained = last;
    binding.SetResolver({});
    Check(retained.expired() && fixture.root() == nullptr, "clearing resolver retained or exposed old root");

    // Aliasing owners retain the entire snapshot, not just its root address.
    auto source = std::make_unique<MMDAppState>(); source->currentFrame = 87;
    std::weak_ptr<LegacySceneMemory> saved;
    binding.SetResolver([&]() -> std::shared_ptr<void> {
        auto snapshot = std::make_shared<LegacySceneMemory>(*source, LegacyMemoryCapacities{}, 2, 3);
        saved = snapshot;
        return {snapshot, const_cast<MMDAppState*>(&snapshot->Root())};
    });
    auto* root = static_cast<MMDAppState*>(fixture.root());
    source.reset();
    Check(root && root->currentFrame == 87 && !saved.expired(), "snapshot owner was released with the resolver stack");
    binding.Publish(peerRoot.get());
    Check(saved.expired() && fixture.frame() == 51, "static publication did not withdraw lazy ownership");

    auto retainedView = std::make_shared<mikumikustudio::plugins::LegacySceneMemoryView>();
    auto liveState = std::make_unique<MMDAppState>(); liveState->currentFrame = 13;
    binding.SetResolver([retainedView, &liveState]() -> std::shared_ptr<void> {
        retainedView->Refresh(std::make_unique<LegacySceneMemory>(*liveState, LegacyMemoryCapacities{}, 4, 1));
        return {retainedView, retainedView->Root()};
    });
    auto* cachedRoot = fixture.root();
    Check(cachedRoot && fixture.frame() == 13, "native getter did not acquire retained scene storage");
    liveState->currentFrame = 17;
    Check(fixture.root() == cachedRoot && fixture.frame() == 17, "cached reference root moved or became stale");
    Check(fixture.write(99) && retainedView->HasChanges() && liveState->currentFrame == 17,
          "reference write bypassed private retained storage");
    const auto writes = retainedView->CaptureEdits();
    Check(writes.Blocks().size() == 1 && retainedView->IsCurrent(writes), "reference getter write capture");
    int originalFrame = 0, desiredFrame = 0;
    std::memcpy(&originalFrame, writes.Blocks()[0].before.data() + offsetof(MMDAppState, currentFrame), sizeof(int));
    std::memcpy(&desiredFrame, writes.Blocks()[0].after.data() + offsetof(MMDAppState, currentFrame), sizeof(int));
    Check(originalFrame == 17 && desiredFrame == 99 && writes.Blocks()[0].changedPointers.empty(),
          "reference getter write lost expected or desired authoring");
    Check(fixture.root() == nullptr && retainedView->HasChanges(), "getter silently overwrote an uncommitted write");
    retainedView->DiscardChanges();
    Check(!retainedView->IsCurrent(writes), "discard left reference getter transaction valid");
    Check(fixture.frame() == 17 && fixture.root() == cachedRoot, "getter did not recover after explicit discard");
    binding.SetResolver({});
    retainedView.reset(); liveState.reset();

    unsigned refresh = 0;
    binding.SetResolver([&]() -> std::shared_ptr<void> {
        if (++refresh == 1) {
            auto initial = std::make_shared<MMDAppState>(); initial->currentFrame = 88; last = initial; return initial;
        }
        if (refresh == 2) throw std::runtime_error("failed refresh");
        return {};
    });
    Check(fixture.frame() == 88 && !last.expired(), "refresh baseline");
    Check(fixture.root() == nullptr && !last.expired(), "failed refresh exposed or prematurely released old publication");
    Check(fixture.root() == nullptr && last.expired(), "null refresh did not withdraw old publication");

    bool released = false;
    binding.SetResolver([&]() -> std::shared_ptr<void> {
        return {new MMDAppState{}, [&](void* p) {
            // A deleter is arbitrary caller code. It must run outside the
            // registry lock, including during setter/retirement paths.
            released = peer.frame() == 51;
            delete static_cast<MMDAppState*>(p);
        }};
    });
    Check(fixture.root() != nullptr, "owned root acquisition");
    binding.SetResolver([]() -> std::shared_ptr<void> { throw std::runtime_error("scene unavailable"); });
    Check(released && fixture.root() == nullptr, "resolver cleanup lock or exception boundary");
    binding.SetResolver([] { return std::shared_ptr<void>{}; });
    Check(fixture.frame() == -1, "null resolver result");

    binding.SetResolver([&]() -> std::shared_ptr<void> {
        binding.Publish(peerRoot.get());
        auto stale = std::make_shared<MMDAppState>(); stale->currentFrame = 91;
        return stale;
    });
    Check(fixture.root() == nullptr && fixture.frame() == 51, "stale acquisition overwrote nested publication");
    binding.SetResolver([&]() -> std::shared_ptr<void> {
        binding.SetResolver([&]() -> std::shared_ptr<void> {
            auto replacement = std::make_shared<MMDAppState>(); replacement->currentFrame = 93; return replacement;
        });
        auto stale = std::make_shared<MMDAppState>(); stale->currentFrame = 92; return stale;
    });
    Check(fixture.root() == nullptr && fixture.frame() == 93, "stale acquisition overwrote replacement resolver");

    bool deferred = false;
    auto* shim = *fixture.Import();
    binding.SetResolver([&]() -> std::shared_ptr<void> {
        deferred = !binding.Unbind();
        auto stale = std::make_shared<MMDAppState>(); last = stale; return stale;
    });
    Check(fixture.root() == nullptr && deferred && last.expired() && *fixture.Import() == shim,
          "resolver retirement freed the anchor before the SDK dereference");
    Check(fixture.root() == nullptr && peer.frame() == 51, "retired resolver resumed scene access");
    Check(binding.Unbind(), "deferred unbind did not finish after getter drained");
    LegacyMainDataBinding releasing(fixture.module);
    unsigned acquisitions = 0;
    bool releaseDeferred = false, releaseOutsideLock = false;
    releasing.SetResolver([&]() -> std::shared_ptr<void> {
        if (++acquisitions == 1)
            return {new MMDAppState{}, [&](void* value) {
                releaseOutsideLock = peer.frame() == 51;
                releaseDeferred = !releasing.Unbind();
                delete static_cast<MMDAppState*>(value);
            }};
        return std::make_shared<MMDAppState>();
    });
    Check(fixture.root() != nullptr, "deleter retirement initial root");
    Check(fixture.root() == nullptr && releaseDeferred && releaseOutsideLock,
          "previous root deleter retired the returned anchor too early");
    Check(releasing.Unbind(), "deleter deferred retirement retry");
    Check(other.Unbind(), "peer resolver cleanup");
    fixture.OrdinaryQueries(); peer.OrdinaryQueries();
}

}

int wmain(int argc, wchar_t** argv) {
    try {
        Check(argc == 3, "optimized and unoptimized reference fixtures required");
        Fixture optimized(argv[1]), unoptimized(argv[2]);
        optimized.OrdinaryQueries(); unoptimized.OrdinaryQueries();
        auto* firstOriginal = *optimized.Import();
        auto* secondOriginal = *unoptimized.Import();
        LegacyMainDataBinding first(optimized.module), second(unoptimized.module);
        Check(optimized.root() == nullptr && unoptimized.frame() == -1, "unpublished getter must return null");
        auto source = std::make_unique<MMDAppState>(); source->currentFrame = 12;
        LegacySceneMemory snapshot(*source, LegacyMemoryCapacities{}, 1, 1);
        first.Publish(const_cast<MMDAppState*>(&snapshot.Root()));
        auto other = std::make_unique<MMDAppState>(); other->currentFrame = 29;
        second.Publish(other.get());
        Check(optimized.root() == &snapshot.Root() && optimized.frame() == 12, "optimized reference getter");
        Check(unoptimized.root() == other.get() && unoptimized.frame() == 29, "unoptimized reference getter");
        Check(optimized.write(40) && snapshot.Root().currentFrame == 40 && source->currentFrame == 12,
              "native writes must stay in the supplied private view");
        Check(unoptimized.frame() == 29, "bindings must not share their scene root");
        optimized.OrdinaryQueries(); unoptimized.OrdinaryQueries();
        bool unavailable = false, wrongThreadRejected = false;
        std::thread reader([&] {
            unavailable = optimized.root() == nullptr && unoptimized.frame() == -1 && !optimized.write(99);
            try { first.Publish(other.get()); } catch (const std::runtime_error&) { wrongThreadRejected = true; }
        });
        reader.join();
        Check(unavailable && wrongThreadRejected && snapshot.Root().currentFrame == 40,
              "worker thread crossed the scene publication boundary");
        first.Publish(nullptr);
        Check(optimized.root() == nullptr && !optimized.write(3), "withdraw root before scene replacement");
        first.Publish(other.get());
        Check(optimized.root() == other.get() && optimized.frame() == 29, "publish replacement scene");
        bool duplicateRejected = false;
        try { LegacyMainDataBinding duplicate(optimized.module); }
        catch (const std::runtime_error&) { duplicateRejected = true; }
        Check(duplicateRejected && optimized.frame() == 29, "duplicate bind corrupted the original binding");
        auto* shim = *optimized.Import();
        SetImport(optimized.Import(), reinterpret_cast<void*>(&ForeignHook));
        Check(!first.Unbind() && *optimized.Import() == reinterpret_cast<void*>(&ForeignHook),
              "teardown overwrote a later hook");
        SetImport(optimized.Import(), shim);
        Check(optimized.root() == nullptr, "retired chained shim exposed a live scene");
        Check(first.Unbind() && *optimized.Import() == firstOriginal, "retry failed to restore the import");
        Check(second.Unbind() && *unoptimized.Import() == secondOriginal, "restore unoptimized import");
        optimized.OrdinaryQueries(); unoptimized.OrdinaryQueries();
        ResolverChecks(optimized, unoptimized);
        ResolverChecks(unoptimized, optimized);
        Check(FreeLibrary(optimized.module) != 0, "release optimized fixture"); optimized.module = nullptr;
        Check(FreeLibrary(unoptimized.module) != 0, "release unoptimized fixture"); unoptimized.module = nullptr;
        Check(!GetModuleHandleW(argv[1]) && !GetModuleHandleW(argv[2]), "binding retained a module after successful teardown");
        std::wcout << L"PASS native reference getter: optimized/unoptimized, lazy ownership, reentrancy, stale results, deferred retirement, threads and hook ownership\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n'; return 1;
    }
}
