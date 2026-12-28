#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "legacy_mmd_layout.hpp"
#include <Windows.h>
#include <memory>
#include <functional>
#include <vector>

namespace mikumikustudio::plugins {
// Binds the reference header's inline GetModuleHandleW(nullptr)+0x1445F8
// getter to a caller-owned, ABI-shaped scene view. It does not map native
// records or commit changes. The scene owner must supply those separately.
// Bind/unbind only after plugin callbacks and worker threads have drained.
// Each imported module query has a typed AMD64 leaf entry so optimized tail
// calls and cached IAT pointers retain the correct forwarding context.
class LegacyMainDataBinding {
    struct State;
    std::shared_ptr<State> state_;
    static HMODULE WINAPI ModuleHandle(LPCWSTR, void*, const void*);
    static HMODULE WINAPI ModuleHandleA(LPCSTR, void*, const void*);
public:
    // A wrapper may read the scene through the base used for its version
    // check. Ordinary callbacks must not acquire a scene on a version probe.
    enum class VersionRead { Isolated, WithOwnerScene };
    // Bounded owner-thread diagnostic, once per call site and outcome.
    using QueryLog = std::function<void(const char*)>;
    explicit LegacyMainDataBinding(HMODULE plugin, bool allowMissingImport = false,
                                   bool redirectProviderName = false,
                                   LegacyMmdVersion version = LegacyMmdVersion::V932,
                                   VersionRead versionRead = VersionRead::Isolated, QueryLog log = {});
    ~LegacyMainDataBinding();
    LegacyMainDataBinding(const LegacyMainDataBinding&) = delete;
    LegacyMainDataBinding& operator=(const LegacyMainDataBinding&) = delete;
    // Optional discovery may encounter ordinary plugins that never call the
    // inline getter. Missing imports then leave this object unbound; malformed
    // imports and conflicting hooks still fail rather than bypass validation.
    bool IsBound() const noexcept { return bool(state_); }

    // Publication is confined to the constructing (scene-owner) thread.
    // Root and all published allocations must outlive their publication. A
    // null root closes access before a scene replacement or plugin teardown.
    // Workers need a private Effect scope or an explicitly registered
    // event-loop resolver. Neither exposes the owner-thread publication.
    void Publish(void* root);
    // Lazy acquisition runs only for a recognized getter on the owner thread,
    // outside the import registry lock. The returned owner keeps the published
    // root (and its nested allocations) alive until withdrawal/replacement.
    // Return null when the scene is unavailable; exceptions also yield null.
    // Recursive acquisition of this binding yields null. Reconfiguration or
    // retirement during acquisition invalidates that in-flight result.
    // The resolver must maintain stable scene storage; this entry alone does
    // not synchronize cached plugin pointers, validate writes, or commit them.
    using Resolver = std::function<std::shared_ptr<void>()>;
    void SetResolver(Resolver);
    // Optional entry-module listener. The resolver owns lifetime and admission
    // and must keep the detached view alive on its calling thread.
    using Listener = std::function<void*()>;
    void SetListener(Listener);
    // Expose only the current package's imports while an Effect callback
    // owns its worker projection. Nested scopes restore the previous grants.
    class WorkerScope {
        friend class LegacyMainDataBinding;
        struct AnchorStorage;
        std::unique_ptr<AnchorStorage> anchor_;
        const std::vector<std::shared_ptr<LegacyMainDataBinding>>& bindings_;
        std::function<void*()> resolve_;
        WorkerScope* previous_;
        static thread_local WorkerScope* top_;
        static HMODULE Lookup(const State& state) noexcept;
    public:
        WorkerScope(const std::vector<std::shared_ptr<LegacyMainDataBinding>>& bindings,
                    std::function<void*()> resolve);
        ~WorkerScope();
        WorkerScope(const WorkerScope&) = delete;
        WorkerScope& operator=(const WorkerScope&) = delete;
    };

    // Restores only this binding's imports; never overwrites a later hook.
    // In-flight acquisition or forwarding defers unbinding: false requires a retry after
    // the getter caller has drained. Destruction without a retry retains the
    // module and null-root anchors until exit, as does a later foreign hook.
    bool Unbind() noexcept;
};

struct LegacyAnchorInfo {
    HMODULE base = nullptr;
    std::size_t sizeOfImage = 0;
    std::size_t entryRva = 0;
    double version = 0.0;
};

void RegisterLegacyModuleVersion(HMODULE module, LegacyMmdVersion version) noexcept;
void UnregisterLegacyModuleVersion(HMODULE module) noexcept;
double QueryActiveLegacyVersion() noexcept;
double QueryLegacyVersionForCaller(LPCVOID callerAddress) noexcept;
bool QueryLegacyAnchor(HMODULE module, LegacyAnchorInfo& out) noexcept;
bool QueryLegacyAnchorByAddress(LPCVOID address, LegacyAnchorInfo& out) noexcept;
}
