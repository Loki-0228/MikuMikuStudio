#include "legacy_main_data_binding.hpp"
#include "legacy_module_redirect.hpp"
#include "legacy_scene_memory.hpp"
#include <array>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using mikumikustudio::MMDAppState;
using mikumikustudio::plugins::LegacyMainDataBinding;
using mikumikustudio::plugins::LegacyMmdVersion;
using mikumikustudio::plugins::LegacyMemoryCapacities;
using mikumikustudio::plugins::LegacySceneMemory;
namespace {
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void ModuleRedirectChecks() {
    using mikumikustudio::plugins::RedirectLegacyModuleNameA;
    using mikumikustudio::plugins::RedirectLegacyModuleNameW;
    using mikumikustudio::plugins::ShouldRedirectLegacyModuleA;
    using mikumikustudio::plugins::ShouldRedirectLegacyModuleW;
    Check(!ShouldRedirectLegacyModuleW(nullptr, true, true, false, true), "null wide name not redirected");
    Check(!ShouldRedirectLegacyModuleA(nullptr, true, true, false, true), "null ansi name not redirected");
    Check(!ShouldRedirectLegacyModuleW(L"", true, true, false, true), "empty wide name not redirected");
    Check(!ShouldRedirectLegacyModuleA("", true, true, false, true), "empty ansi name not redirected");
    Check(!ShouldRedirectLegacyModuleW(L"MikuMikuDance.exe", false, true, false, true), "no redirect without facade");
    Check(!ShouldRedirectLegacyModuleW(L"MMDPlugin.dll", false, true, false, true), "no provider redirect without facade");
    Check(!ShouldRedirectLegacyModuleW(L"MMHack.dll", false, true, false, true), "no hack redirect without facade");
    Check(ShouldRedirectLegacyModuleW(L"MikuMikuDance.exe", true, false, false, false), "redirect host exe wide");
    Check(ShouldRedirectLegacyModuleW(L"mikumikudance", true, false, false, false), "redirect host stem wide");
    Check(ShouldRedirectLegacyModuleA("MIKUMIKUDANCE.EXE", true, false, false, false), "redirect host exe ansi");
    Check(ShouldRedirectLegacyModuleA("mikumikudance", true, false, false, false), "redirect host stem ansi");
    Check(!ShouldRedirectLegacyModuleW(L"MMDPlugin.dll", true, false, false, false), "provider flag gates MMDPlugin");
    Check(ShouldRedirectLegacyModuleW(L"mmdplugin.dll", true, false, false, true), "redirect MMDPlugin wide");
    Check(ShouldRedirectLegacyModuleA("MMDPlugin", true, false, false, true), "redirect MMDPlugin stem ansi");
    Check(!ShouldRedirectLegacyModuleW(L"MMHack.dll", true, false, false, true), "MMHack requires builtin bridge");
    Check(!ShouldRedirectLegacyModuleW(L"MMHack.dll", true, true, true, true), "external MMHack takes precedence");
    Check(ShouldRedirectLegacyModuleW(L"mmhack.dll", true, true, false, true), "redirect MMHack builtin wide");
    Check(ShouldRedirectLegacyModuleA("MMHack", true, true, false, true), "redirect MMHack builtin ansi");
    Check(!ShouldRedirectLegacyModuleW(L"C:\\MikuMikuDance.exe", true, true, false, true), "backslash path untouched");
    Check(!ShouldRedirectLegacyModuleW(L"sub/MMHack.dll", true, true, false, true), "slash path untouched");
    Check(!ShouldRedirectLegacyModuleA("sub\\MMDPlugin.dll", true, true, false, true), "ansi path untouched");
    Check(!ShouldRedirectLegacyModuleW(L"kernel32.dll", true, true, false, true), "system dll untouched");
    Check(std::wcscmp(RedirectLegacyModuleNameW(L"kernel32.dll", true), L"kernel32.dll") == 0, "live system wide unchanged");
    Check(std::strcmp(RedirectLegacyModuleNameA("kernel32.dll", true), "kernel32.dll") == 0, "live system ansi unchanged");
    using mikumikustudio::plugins::HackAliasHandle;
    using mikumikustudio::plugins::IsMMHackModuleNameA;
    using mikumikustudio::plugins::IsMMHackModuleNameW;
    using mikumikustudio::plugins::MapMMHackOrdinal;
    using mikumikustudio::plugins::UnwrapHackAliasHandle;
    Check(IsMMHackModuleNameW(L"MMHack.dll") && IsMMHackModuleNameW(L"mmhack") &&
          IsMMHackModuleNameA("MMHACK.DLL") && IsMMHackModuleNameA("mmhack") &&
          !IsMMHackModuleNameW(L"sub\\MMHack.dll") && !IsMMHackModuleNameA("MikuMikuDance.exe"),
          "MMHack bare name matching");
    const HMODULE fakeFacade = reinterpret_cast<HMODULE>(std::uintptr_t{0x180000000ull});
    const HMODULE alias = HackAliasHandle(fakeFacade);
    Check(alias != fakeFacade && UnwrapHackAliasHandle(alias) == fakeFacade && HackAliasHandle(nullptr) == nullptr,
          "MMHack alias handle tag and unwrap");
    Check(MapMMHackOrdinal(1) == 101 && MapMMHackOrdinal(11) == 111 && MapMMHackOrdinal(22) == 122 &&
          MapMMHackOrdinal(23) == 23 && MapMMHackOrdinal(24) == 124 && MapMMHackOrdinal(25) == 125 &&
          MapMMHackOrdinal(26) == 26, "MMHack ordinal shift table");
}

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

void QueryLogChecks(Fixture& fixture) {
    std::vector<std::string> log;
    LegacyMainDataBinding binding(fixture.module, false, false, LegacyMmdVersion::V926,
        LegacyMainDataBinding::VersionRead::WithOwnerScene, [&](const char* line) {
            log.emplace_back(line);
            SetLastError(ERROR_ACCESS_DENIED);
        });
    const auto word = Function<HMODULE(*)()>(fixture.module, "UnrelatedWordCheck");
    const auto helper = Function<HMODULE(*)()>(fixture.module, "UnrelatedHelper");
    const auto exe = GetModuleHandleW(nullptr);
    for (int i = 0; i < 3; ++i) {
        Check(word() == exe && helper() == exe, "ordinary PE/resource check lost the executable handle");
    }
    Check(log.size() == 2 && log[0].find("GetModuleHandleW request=NULL") != std::string::npos &&
          log[1].find("GetModuleHandleA request=NULL") != std::string::npos,
          "ordinary module diagnostics did not distinguish A/W or suppress duplicates");
    SetLastError(ERROR_SUCCESS);
    const auto* before = fixture.root();
    const auto error = GetLastError();
    Check(!before && !fixture.root(), "unexpected scene before publication");
    Check(error == ERROR_SUCCESS, "diagnostic changed the Win32 last error");
    int scene = 1;
    binding.Publish(&scene);
    Check(fixture.root() == &scene && fixture.root() == &scene, "published scene not available");
    Check(log.size() == 4 && log[2].find("root query: scene unavailable") != std::string::npos &&
          log[3].find("root query: scene available") != std::string::npos &&
          log[3].find("callerRva=0x") != std::string::npos, "scene state transition not logged");
}

void VersionAnchorChecks(Fixture& v926Fixture, Fixture& v932Fixture) {
    using VerFn = double(*)();
    using RootFn = void*(*)();
    auto checkVer = [](Fixture& f, double expected) {
        const auto verW = reinterpret_cast<VerFn>(GetProcAddress(f.module, "ReferenceVersionW"));
        const auto verA = reinterpret_cast<VerFn>(GetProcAddress(f.module, "ReferenceVersionA"));
        const auto verNamedW = reinterpret_cast<VerFn>(GetProcAddress(f.module, "ReferenceVersionNamedW"));
        const auto verNamedA = reinterpret_cast<VerFn>(GetProcAddress(f.module, "ReferenceVersionNamedA"));
        Check(verW && verA && verNamedW && verNamedA, "version anchor exports missing");
        Check(verW() == expected && verA() == expected &&
              verNamedW() == expected && verNamedA() == expected,
              "RVA 0x132EA8 version anchor mismatch on owner thread");
        bool workerOk = false;
        std::thread worker([&] {
            workerOk = verW() == expected && verA() == expected &&
                       verNamedW() == expected && verNamedA() == expected;
        });
        worker.join();
        Check(workerOk, "RVA 0x132EA8 version anchor mismatch on worker thread");
    };
    {
        LegacyMainDataBinding ordinary(v926Fixture.module, false, false, LegacyMmdVersion::V926);
        bool acquired = false, listened = false;
        ordinary.SetResolver([&] { acquired = true; return std::shared_ptr<void>{}; });
        ordinary.SetListener([&]() -> void* { listened = true; return nullptr; });
        checkVer(v926Fixture, 9.26);
        Check(!acquired && !listened, "ordinary version reads started a scene or listener");
    }
    using VersionRead = LegacyMainDataBinding::VersionRead;
    LegacyMainDataBinding b926(v926Fixture.module, false, false, LegacyMmdVersion::V926, VersionRead::WithOwnerScene);
    LegacyMainDataBinding b932(v932Fixture.module, false, false, LegacyMmdVersion::V932, VersionRead::WithOwnerScene);
    // Version anchor must work even before any scene root is published (early Initialize).
    checkVer(v926Fixture, 9.26);
    checkVer(v932Fixture, 9.32);
    // Verify GetModuleHandleA root getter also resolves published root.
    auto root926 = std::make_unique<MMDAppState>();
    auto root932 = std::make_unique<MMDAppState>();
    b926.Publish(root926.get());
    b932.Publish(root932.get());
    const auto rootA926 = reinterpret_cast<RootFn>(GetProcAddress(v926Fixture.module, "ReferenceRootA"));
    const auto rootA932 = reinterpret_cast<RootFn>(GetProcAddress(v932Fixture.module, "ReferenceRootA"));
    Check(rootA926 && rootA932 && rootA926() == root926.get() && rootA932() == root932.get(),
          "GetModuleHandleA root getter mismatch");
    const auto combined = [](Fixture& fixture, LegacyMainDataBinding& binding, double expected,
                             const std::shared_ptr<int>& root) {
        using Checked = void*(*)(double*);
        const auto checkA = Function<Checked>(fixture.module, "CheckedRootA");
        const auto checkW = Function<Checked>(fixture.module, "CheckedRootW");
        const auto hasRoot = Function<bool(*)()>(fixture.module, "HasRoot");
        const auto matches = [&](void* value) {
            double a = 0, w = 0;
            return checkA(&a) == value && checkW(&w) == value && a == expected && w == expected &&
                   hasRoot() == (value != nullptr);
        };
        binding.SetResolver([&] { return root; });
        Check(matches(root.get()), "version-first read did not acquire the scene on the same base");
        bool isolated = false;
        std::thread worker([&] { isolated = matches(nullptr); });
        worker.join();
        Check(isolated, "worker saw owner scene or lost version");
        binding.Publish(nullptr);
        Check(matches(nullptr), "withdrawn scene visible after a version read");
        Check(Function<VerFn>(fixture.module, "ShortVersionW")() == expected &&
              Function<VerFn>(fixture.module, "ShortVersionA")() == expected, "extensionless MMD name");
    };
    combined(v926Fixture, b926, 9.26, std::make_shared<int>(926));
    combined(v932Fixture, b932, 9.32, std::make_shared<int>(932));
    Check(b926.Unbind() && b932.Unbind(), "version anchor unbind");
    v926Fixture.OrdinaryQueries(); v932Fixture.OrdinaryQueries();
}

void AnchorMetadataAndRedirectChecks(Fixture& fixture) {
    using namespace mikumikustudio::plugins;
    LegacyMainDataBinding binding(fixture.module, false, false, LegacyMmdVersion::V926,
        LegacyMainDataBinding::VersionRead::WithOwnerScene);
    const auto verW = Function<double(*)()>(fixture.module, "ReferenceVersionW");
    Check(verW() == 9.26, "9.26 anchor version");
    Check(QueryActiveLegacyVersion() == 9.26, "active legacy version reflects 9.26 anchor");

    // A legacy plugin that SHA-256 hashes the complete host EXE must see the
    // digest of the original 9.26 executable instead of MikuMikuStudio's.
    {
        HCRYPTPROV provider = 0;
        Check(CryptAcquireContextW(&provider, nullptr, nullptr, PROV_RSA_AES, CRYPT_VERIFYCONTEXT) != FALSE,
              "crypto provider for host hash check");
        HCRYPTHASH hostHash = 0;
        Check(LegacyCryptCreateHash(provider, CALG_SHA_256, 0, 0, &hostHash) != FALSE && hostHash,
              "create host hash");
        wchar_t hostPath[32768]{};
        const DWORD hostLen = GetModuleFileNameW(nullptr, hostPath, 32768);
        Check(hostLen > 0 && hostLen < 32768, "real host path for hash check");
        HANDLE hostFile = CreateFileW(hostPath, GENERIC_READ,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                      nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        Check(hostFile != INVALID_HANDLE_VALUE, "open real host EXE");
        std::array<unsigned char, 0x4000> chunk{};
        DWORD read = 0;
        while (ReadFile(hostFile, chunk.data(), static_cast<DWORD>(chunk.size()), &read, nullptr) && read > 0)
            Check(LegacyCryptHashData(hostHash, chunk.data(), read, 0) != FALSE, "hash real host EXE chunk");
        CloseHandle(hostFile);
        std::array<unsigned char, 32> digest{};
        DWORD digestLen = static_cast<DWORD>(digest.size());
        Check(LegacyCryptGetHashParam(hostHash, HP_HASHVAL, digest.data(), &digestLen, 0) != FALSE &&
              digestLen == digest.size(), "read forged host hash");
        static constexpr unsigned char kOriginal926[32] = {
            0x72, 0xC3, 0x4B, 0x7A, 0xB6, 0x07, 0xAE, 0xF7, 0xB1, 0x89, 0x74, 0x74, 0x2A, 0xE1, 0x8C, 0xE6,
            0x2F, 0x11, 0x5F, 0x6A, 0x61, 0x4B, 0xBE, 0xDC, 0x1A, 0x43, 0x10, 0xE4, 0xA5, 0x40, 0x6F, 0x72};
        static constexpr unsigned char kOriginal932[32] = {
            0x07, 0x51, 0x6F, 0xD3, 0xBF, 0x1E, 0x6B, 0x13, 0x39, 0x83, 0x6B, 0x67, 0x73, 0xA1, 0x56, 0xF6,
            0x1B, 0xDD, 0x6F, 0x84, 0x8E, 0xEB, 0x62, 0x1F, 0xDD, 0xA0, 0x12, 0x37, 0x5D, 0xF3, 0x13, 0xA1};
        const auto& expected926 = detail::LegacyHostSha256ForVersion(9.26);
        const auto& expected932 = detail::LegacyHostSha256ForVersion(9.32);
        Check(std::memcmp(expected926.data(), kOriginal926, 32) == 0, "9.26 digest constant matches original");
        Check(std::memcmp(expected932.data(), kOriginal932, 32) == 0, "9.32 digest constant matches original");
        Check(std::memcmp(digest.data(), expected926.data(), digest.size()) == 0,
              "9.26 hash gate reports original 9.26 digest");
        DWORD queryLen = 0;
        Check(LegacyCryptGetHashParam(hostHash, HP_HASHVAL, nullptr, &queryLen, 0) != FALSE && queryLen == 32,
              "forged hash size query");
        DWORD shortLen = 8;
        Check(LegacyCryptGetHashParam(hostHash, HP_HASHVAL, digest.data(), &shortLen, 0) == FALSE &&
              shortLen == 32 && GetLastError() == ERROR_MORE_DATA, "forged hash short buffer");
        Check(LegacyCryptDestroyHash(hostHash) != FALSE, "destroy host hash");

        HCRYPTHASH otherHash = 0;
        Check(LegacyCryptCreateHash(provider, CALG_SHA_256, 0, 0, &otherHash) != FALSE && otherHash,
              "create passthrough hash");
        const char text[] = "hello";
        Check(LegacyCryptHashData(otherHash, reinterpret_cast<const BYTE*>(text), 5, 0) != FALSE,
              "hash unrelated input");
        std::array<unsigned char, 32> otherDigest{};
        digestLen = static_cast<DWORD>(otherDigest.size());
        Check(LegacyCryptGetHashParam(otherHash, HP_HASHVAL, otherDigest.data(), &digestLen, 0) != FALSE &&
              digestLen == 32, "read passthrough hash");
        static constexpr unsigned char kHello[32] = {
            0x2c, 0xf2, 0x4d, 0xba, 0x5f, 0xb0, 0xa3, 0x0e,
            0x26, 0xe8, 0x3b, 0x2a, 0xc5, 0xb9, 0xe2, 0x9e,
            0x1b, 0x16, 0x1e, 0x5c, 0x1f, 0xa7, 0x42, 0x5e,
            0x73, 0x04, 0x33, 0x62, 0x93, 0x8b, 0x98, 0x24};
        Check(std::memcmp(otherDigest.data(), kHello, 32) == 0, "unrelated sha256 unchanged");
        Check(LegacyCryptDestroyHash(otherHash) != FALSE, "destroy passthrough hash");
        CryptReleaseContext(provider, 0);
    }

    // GetModuleFileNameW/A(nullptr) MUST remain real EXE (Q1=no spoofing).
    wchar_t realExeW[MAX_PATH]{};
    const DWORD realLenW = LegacyGetModuleFileNameW(nullptr, realExeW, MAX_PATH);
    wchar_t sysExeW[MAX_PATH]{};
    const DWORD sysLenW = GetModuleFileNameW(nullptr, sysExeW, MAX_PATH);
    Check(realLenW == sysLenW && std::wcscmp(realExeW, sysExeW) == 0,
          "GetModuleFileNameW(nullptr) must preserve real EXE path");

    // Version info for logical MikuMikuDance.exe path reports 9.26.0.0.
    DWORD handle = 0;
    const DWORD szW = LegacyGetFileVersionInfoSizeW(L"MikuMikuDance.exe", &handle);
    Check(szW > 0, "logical host version size W");
    std::vector<unsigned char> verBufW(szW);
    Check(LegacyGetFileVersionInfoW(L"MikuMikuDance.exe", 0, szW, verBufW.data()) != FALSE,
          "logical host version data W");
    LPVOID fixedPtr = nullptr;
    UINT fixedLen = 0;
    Check(LegacyVerQueryValueW(verBufW.data(), L"\\", &fixedPtr, &fixedLen) != FALSE &&
          fixedPtr && fixedLen == sizeof(VS_FIXEDFILEINFO), "VerQueryValueW fixed info");
    const auto* fixed = static_cast<const VS_FIXEDFILEINFO*>(fixedPtr);
    Check(HIWORD(fixed->dwFileVersionMS) == 9 && LOWORD(fixed->dwFileVersionMS) == 26,
          "logical host version matches 9.26");

    const DWORD szA = LegacyGetFileVersionInfoSizeA("MikuMikuDance.exe", &handle);
    Check(szA > 0, "logical host version size A");
    std::vector<unsigned char> verBufA(szA);
    Check(LegacyGetFileVersionInfoA("MikuMikuDance.exe", 0, szA, verBufA.data()) != FALSE,
          "logical host version data A");
    Check(LegacyVerQueryValueA(verBufA.data(), "\\", &fixedPtr, &fixedLen) != FALSE &&
          fixedPtr && fixedLen == sizeof(VS_FIXEDFILEINFO), "VerQueryValueA fixed info");

    // Non-anchor VirtualQuery must remain unchanged.
    MEMORY_BASIC_INFORMATION mbi{};
    Check(LegacyVirtualQuery(fixture.module, &mbi, sizeof(mbi)) != 0 && mbi.Type == MEM_IMAGE,
          "VirtualQuery passthrough for real module");
    Check(binding.Unbind(), "anchor metadata binding cleanup");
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
        QueryLogChecks(optimized);
        QueryLogChecks(unoptimized);
        VersionAnchorChecks(optimized, unoptimized);
        VersionAnchorChecks(unoptimized, optimized);
        AnchorMetadataAndRedirectChecks(optimized);
        Check(FreeLibrary(optimized.module) != 0, "release optimized fixture"); optimized.module = nullptr;
        Check(FreeLibrary(unoptimized.module) != 0, "release unoptimized fixture"); unoptimized.module = nullptr;
        Check(!GetModuleHandleW(argv[1]) && !GetModuleHandleW(argv[2]), "binding retained a module after successful teardown");
        ModuleRedirectChecks();
        std::wcout << L"PASS native reference getter: optimized/unoptimized, lazy ownership, reentrancy, stale results, deferred retirement, threads and hook ownership\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "FAIL " << error.what() << '\n'; return 1;
    }
}
