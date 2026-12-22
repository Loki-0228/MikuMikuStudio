#pragma once
#include "legacy_scene_history.hpp"
#include <functional>

namespace mikumikustudio::plugins {
// One scene-owner boundary shared by the modules participating in an outer
// legacy callback. Bind each module's getter resolver to Acquire(). The app,
// journal and session must outlive the callbacks and their resolver bindings.
// Normal startup provides a read view and admits supported edits through
// plugin-owned commands. Migration sessions share the bound native journal.
class LegacySceneSession {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    // Trusted host capture only. It must not dispatch callbacks or change the
    // scene. An override supports deterministic allocation/lifecycle probes.
    using Capture = std::function<std::unique_ptr<LegacySceneMemory>()>;
    struct Result {
        MmsResult result = MMS_OK;
        bool committed = false;
        bool effectsAppliedByProvider = false;
        bool finishedOuterCallback = false;
        bool physicsReset = false;
        HistoryEffects effects = HistoryEffects::None;
    };
    explicit LegacySceneSession(MMDApp&, Capture = {});
    LegacySceneSession(MMDApp&, SharedHistory&, Capture = {});
    enum class Scope { Migration, Ordinary };
    LegacySceneSession(MMDApp&, SharedHistory&, Scope, Capture = {});
    LegacySceneSession(MMDApp&, SharedHistory*, Scope, LegacyMmdLayout);
    bool UsesHistory() const noexcept;
    // Owner-thread CPU snapshot used by legacy Effect worker callbacks.
    std::shared_ptr<const LegacySceneMemory> FreezeWorkerScene() const;
    ~LegacySceneSession();
    LegacySceneSession(const LegacySceneSession&) = delete;
    LegacySceneSession& operator=(const LegacySceneSession&) = delete;
    // Call only at drained host callback boundaries. Successful Begin calls
    // must be balanced, including exceptions. Nested calls share one view and
    // one transaction; an inner failure cancels the entire outer transaction.
    // Reentrant native commands are not folded into this raw-memory edit;
    // a changed native/journal version invalidates its pending private writes.
    // The outer callback supplies the journal intent; nested callbacks cannot
    // promote an adjustment to an explicit user commit.
    MmsResult Begin(SharedHistory::NativeIntent = SharedHistory::NativeIntent::Adjustment) noexcept;
    // Only for a top-level keyboard notification to a cached-root reader.
    // This does not authorize arbitrary scene writes or a key registration.
    bool PrepareKeyboardInput(bool allow) noexcept;
    enum class MouseAction { Press, Move, Release };
    // Drag previews borrow the main window's existing capture. Only release
    // attempts to publish an adjustment to the ordinary journal.
    bool PrepareMouseInput(MouseAction, bool eligible = true) noexcept;
    bool PrepareMouseCancel() noexcept;
    bool CameraDragCurrent() const noexcept;
    void CancelCameraDrag() noexcept;
    // Outside an active callback, while preparing/publishing/retiring, and on
    // foreign threads, the getter returns null. In a read session capture is
    // lazy, and a cached view is refreshed when the getter is called again.
    std::shared_ptr<void> Acquire() noexcept;
    Result End(bool accept = true, bool handled = true) noexcept;
    // Cancel the currently active outer transaction without retiring the
    // shared host view. Used when one package stops during a nested callback.
    bool Cancel() noexcept;
    // Quarantine only: if a plugin cannot be destroyed/drained, the host pins
    // its module and this already-owned storage together. No capture or source
    // dereference occurs, and this does not reopen getter access.
    std::shared_ptr<void> RetainStorage() noexcept;
    // The caller publishes UI/physics effects AFTER End and after all foreign
    // frames have returned. committed remains true if post-commit refresh
    // fails: report that error and retry refresh at the next Begin, never
    // repeat or roll back the already published history operation.
    // Retire during a callback withdraws acquisition immediately, cancels its
    // writes and returns false. Retry after callbacks drain, before unbinding
    // imports/unloading modules. The session cannot be reopened once retired.
    bool Retire() noexcept;
};
}
