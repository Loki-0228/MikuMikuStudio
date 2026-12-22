#pragma once
#include "legacy_main_data_binding.hpp"
#include "legacy_native_client.hpp"
#include "legacy_scene_session.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include <algorithm>
#include <atomic>
#include <map>
#include "mikumikustudio/runtime_log.hpp"
#include <mutex>
#include <stdexcept>

namespace mikumikustudio::legacy_mmd_plugin {

// Only the UI thread captures native data. Workers retain immutable snapshots
// and materialize writable CPU projections without touching the live scene.
class EffectWorkerScenes {
    struct Budget { std::atomic<size_t> bytes{0}; };
    struct Charge {
        std::shared_ptr<Budget> budget;
        size_t bytes;
        Charge(const std::shared_ptr<Budget>& b, size_t size) : budget(b), bytes(size) {
            constexpr size_t limit = size_t(1024) * 1024 * 1024;
            auto used = b->bytes.load();
            do {
                if (size > limit - used) throw std::length_error("legacy Effect worker scene budget");
            } while (!b->bytes.compare_exchange_weak(used, used + size));
        }
        ~Charge() { budget->bytes.fetch_sub(bytes); }
        Charge(const Charge&) = delete;
    };
    struct Snapshot {
        Charge storage;
        std::shared_ptr<const plugins::LegacySceneMemory> scene;
        Snapshot(const std::shared_ptr<Budget>& budget, std::shared_ptr<const plugins::LegacySceneMemory> data)
            : storage(budget, data->Bytes()), scene(std::move(data)) {}
    };
    // An unscoped listener can cache a root for its thread's entire life.
    // Coalesce simultaneous requests, but never refresh its memory from the UI.
    struct Request {
        HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::shared_ptr<const Snapshot> result;
        ~Request() { if (ready) CloseHandle(ready); }
    };
    std::mutex requests_;
    std::shared_ptr<Request> pending_;
    std::atomic<bool> requested_{false};
    std::shared_ptr<Budget> budget_ = std::make_shared<Budget>();
    std::shared_ptr<const Snapshot> latest_;
    std::atomic<bool> hasReaders_{false};
    // Owner-thread state only. Stamps detect ordinary host navigation at
    // message boundaries; explicit publications also capture unstamped drafts.
    bool tracking_ = false, publishing_ = false, readable_ = false, timelineDirty_ = false;
    uint64_t generation_ = 0, revision_ = 0;
    int frame_ = 0;
    static bool SameTimeline(const MmsTimelineViewV1& a, const MmsTimelineViewV1& b) noexcept {
        // The metadata-only read omits keyCount. Compare the mapping and
        // gesture against the exact capture from which the worker will read.
        return a.modelSlot == b.modelSlot && a.firstFrame == b.firstFrame && a.columnCount == b.columnCount &&
            a.listScroll == b.listScroll && a.globalRowMask == b.globalRowMask &&
            a.flags == b.flags && a.previewDelta == b.previewDelta &&
            a.marqueeAnchorX == b.marqueeAnchorX && a.marqueeAnchorY == b.marqueeAnchorY &&
            a.currentFrame == b.currentFrame && a.editMode == b.editMode;
    }
    static bool Readable(const MMDApp& app) noexcept {
        return !app.SceneMutationInProgress() && !app.sceneRecoveryPending && !bake::UiLocked();
    }
public:
    bool HasReaders() const noexcept { return hasReaders_.load(std::memory_order_relaxed); }
    bool Tracking() const noexcept { return tracking_; }
    // No plugin call, key walk or snapshot allocation at the mutation site.
    void InvalidateTimeline() noexcept { timelineDirty_ = true; }
    void PublishHostChanges(MMDApp& app, const plugins::LegacySceneSession& session) noexcept {
        if (publishing_) return;
        // A thread may ask for its only root while the initial scene is still
        // being installed. Leave the request queued until a readable boundary.
        if (requested_.load(std::memory_order_acquire) && Readable(app)) {
            std::shared_ptr<Request> request;
            {
                std::lock_guard<std::mutex> lock(requests_);
                request = std::move(pending_);
                requested_.store(false, std::memory_order_release);
            }
            if (request && request.use_count() > 1) {
                publishing_ = true;
                try {
                    if (auto image = session.FreezeWorkerScene())
                        request->result = std::make_shared<Snapshot>(budget_, std::move(image));
                } catch (const std::exception& error) {
                    runtime_log::Trace("LEGACY_MMD listener capture failed: %s", error.what());
                } catch (...) {}
                publishing_ = false;
                SetEvent(request->ready);
            }
        }
        if (!tracking_) return;
        if (timelineDirty_ || generation_ != app.SceneGeneration() || revision_ != app.SceneRevision() ||
            frame_ != app.CurrentFrame() || readable_ != Readable(app)) {
            Publish(app, session);
            return;
        }
        if (!readable_) return;

        // Scroll, resize, track switches and drag previews do not necessarily
        // advance the playhead or journal. Query only on the owner thread.
        const auto reader = plugins::FacadeTimelineReader();
        MmsTimelineViewV1 view{{sizeof(view), 1, 0}};
        const auto previous = std::atomic_load(&latest_);
        publishing_ = true;
        auto status = reader.readView(reader.context, &view, nullptr, 0);
        bool changed = !previous || !SameTimeline(previous->scene->TimelineView(), view);
        if (status == MMS_OK && !changed && previous->scene->ProjectsPhysicsMode()) {
            // Playback may switch the physics mode without changing frame or
            // journal. A context-only read neither walks models nor samples bones.
            MmsLocalPoseViewV1 pose{{sizeof(pose),1,0}};
            pose.modelSlot = UINT32_MAX;
            status = plugins::ReadFacadeLocalBones(nullptr,&pose,nullptr,0);
            changed = pose.physicsMode != previous->scene->Root().playbackPhysicsMode ||
                      pose.frame != frame_ || pose.sceneRevision != revision_;
        }
        publishing_ = false;
        if (status != MMS_OK) {
            // Keep in-flight scopes pinned, but never hand an old projection
            // to a new scope. A successful read after recovery republishes.
            if (previous) std::atomic_store(&latest_, std::shared_ptr<const Snapshot>{});
        } else if (changed) {
            Publish(app, session);
        }
    }
    bool Publish(MMDApp& app, const plugins::LegacySceneSession& session) noexcept {
        if (publishing_) return false;
        publishing_ = true;
        struct Reset { bool& flag; ~Reset() { flag = false; } } reset{publishing_};
        tracking_ = true;
        // A nested invalidation during capture belongs to the next boundary.
        timelineDirty_ = false;
        generation_ = app.SceneGeneration();
        revision_ = app.SceneRevision();
        frame_ = app.CurrentFrame();
        readable_ = Readable(app);
        try {
            if (readable_) {
                if (auto captured = session.FreezeWorkerScene()) {
                    std::shared_ptr<const Snapshot> next = std::make_shared<Snapshot>(budget_, std::move(captured));
                    std::atomic_store(&latest_, std::move(next));
                    return true;
                }
            }
        } catch (...) {}
        std::atomic_store(&latest_, std::shared_ptr<const Snapshot>{});
        return false;
    }
    // The projection lives until the owning thread exits or the package retires.
    struct ThreadView {
        std::unique_ptr<Charge> storage;
        std::unique_ptr<plugins::LegacySceneMemoryView> view;
        std::weak_ptr<const Snapshot> publication;
        unsigned depth = 0;
        bool failed = false;
    };
    void Materialize(ThreadView& entry, const std::shared_ptr<const Snapshot>& source) {
        // Account for the old and new projection during replacement.
        auto charge = std::make_unique<Charge>(budget_, source->scene->WorkerViewBytes());
        auto incoming = source->scene->CloneDetached();
        if (!entry.view) entry.view = std::make_unique<plugins::LegacySceneMemoryView>();
        entry.view->Refresh(std::move(incoming));
        entry.storage = std::move(charge);
        entry.publication = source;
    }

    // Capture only on demand, even for a listener that stays parked for the
    // rest of playback. The UI never waits for the worker. A synchronous
    // plugin join or a blocked window must not deadlock the getter.
    bool ReadEvent(ThreadView& entry, HWND window, UINT wake, HANDLE cancelled) noexcept {
        try {
            std::shared_ptr<Request> request;
            {
                std::lock_guard<std::mutex> lock(requests_);
                if (!pending_) {
                    auto next = std::make_shared<Request>();
                    if (!next->ready) return false;
                    pending_ = std::move(next);
                    requested_.store(true, std::memory_order_release);
                    if (!PostMessageW(window, wake, 0, 0)) {
                        pending_.reset();
                        requested_.store(false, std::memory_order_release);
                        return false;
                    }
                }
                request = pending_;
            }
            // The first call can precede device and UI initialization. Later
            // event turns keep the last complete view if the UI cannot reply.
            const HANDLE signals[]{cancelled, request->ready};
            if (WaitForMultipleObjects(2, signals, FALSE, entry.view ? 500 : 2000) != WAIT_OBJECT_0 + 1 ||
                !request->result) return false;
            if (entry.view && entry.view->HasChanges()) entry.view->DiscardChanges();
            Materialize(entry, request->result);
            return true;
        } catch (const std::exception& error) {
            runtime_log::Trace("LEGACY_MMD listener refresh failed %s", error.what());
            return false;
        } catch (...) { return false; }
    }
    class Package {
        struct Thread;
        struct Cache {
            std::mutex mutex;
            std::map<const Thread*, std::shared_ptr<ThreadView>> views;
        };
        std::shared_ptr<Cache> cache_ = std::make_shared<Cache>();
        struct Thread {
            std::vector<std::weak_ptr<Cache>> packages;
            ~Thread() {
                for (const auto& package : packages) if (auto cache = package.lock()) {
                    // Release potentially large CPU allocations after unlocking.
                    decltype(cache->views)::node_type removed;
                    {
                        std::lock_guard<std::mutex> lock(cache->mutex);
                        removed = cache->views.extract(this);
                    }
                }
            }
        };
    public:
        std::shared_ptr<ThreadView> ForThread() {
            static thread_local Thread thread;
            std::lock_guard<std::mutex> lock(cache_->mutex);
            auto found = cache_->views.find(&thread);
            if (found != cache_->views.end()) return found->second;
            auto view = std::make_shared<ThreadView>();
            auto& packages = thread.packages;
            packages.erase(std::remove_if(packages.begin(), packages.end(),
                [](const auto& package) { return package.expired(); }), packages.end());
            // Register cleanup before inserting. A failed insertion leaves
            // only a weak cleanup entry, never an uncollectable projection.
            packages.emplace_back(cache_);
            return cache_->views.emplace(&thread, std::move(view)).first->second;
        }
    };
    class Scope {
        EffectWorkerScenes& owner_;
        Scope* previous_ = nullptr;
        inline static thread_local Scope* top_ = nullptr;
        std::shared_ptr<const Snapshot> source_;
        std::shared_ptr<ThreadView> entry_;
        plugins::LegacyMainDataBinding::WorkerScope getters_;
        void Refresh() {
            if (!source_) throw std::runtime_error("legacy Effect worker scene unavailable");
            if (entry_->publication.lock() == source_) return;
            owner_.Materialize(*entry_, source_);
        }
        void* Resolve() noexcept {
            owner_.hasReaders_.store(true, std::memory_order_relaxed);
            if (!source_) return nullptr;
            try {
                if (!entry_->failed) { Refresh(); return entry_->view->Root(); }
            } catch (...) {}
            return nullptr;
        }
    public:
        Scope(EffectWorkerScenes& owner, Package& package,
              const std::vector<std::shared_ptr<plugins::LegacyMainDataBinding>>& bindings)
            : owner_(owner), previous_(top_), entry_(package.ForThread()), getters_(bindings, [this] { return Resolve(); }) {
            source_ = std::atomic_load(&owner.latest_);
            for (auto* enclosing = top_; enclosing; enclosing = enclosing->previous_) {
                if (&enclosing->owner_ == &owner) { source_ = enclosing->source_; break; }
            }
            if (!entry_->depth) {
                entry_->failed = false;
                if (entry_->view && entry_->view->Root()) {
                    if (entry_->view->HasChanges()) {
                        entry_->view->DiscardChanges();
                        entry_->failed = true;
                    }
                    // After exposing a raw root we must update it even when its
                    // owner does not call the getter again. An unavailable new
                    // scene must never dispatch against a stale cached root.
                    Refresh();
                }
            }
            ++entry_->depth;
            top_ = this;
        }
        bool Finish(bool accept) noexcept {
            try {
                if (entry_->view && entry_->view->HasChanges()) {
                    entry_->failed = true;
                    entry_->view->DiscardChanges();
                }
            } catch (...) { entry_->failed = true; }
            return accept && !entry_->failed;
        }
        ~Scope() { top_ = previous_; --entry_->depth; }
        Scope(const Scope&) = delete;
    };
};
}
