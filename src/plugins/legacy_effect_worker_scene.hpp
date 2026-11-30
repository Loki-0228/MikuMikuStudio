#pragma once
#include "legacy_main_data_binding.hpp"
#include "legacy_scene_session.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include <algorithm>
#include <atomic>
#include <map>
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
    std::shared_ptr<Budget> budget_ = std::make_shared<Budget>();
    std::shared_ptr<const Snapshot> latest_;
    std::atomic<bool> hasReaders_{false};
    // Owner-thread state only. Stamps detect ordinary host navigation at
    // message boundaries; explicit publications also capture unstamped drafts.
    bool tracking_ = false, publishing_ = false, readable_ = false;
    uint64_t generation_ = 0, revision_ = 0;
    int frame_ = 0;
    static bool Readable(const MMDApp& app) noexcept {
        return !app.SceneMutationInProgress() && !app.sceneRecoveryPending && !bake::UiLocked();
    }
public:
    bool HasReaders() const noexcept { return hasReaders_.load(std::memory_order_relaxed); }
    bool Tracking() const noexcept { return tracking_; }
    void PublishHostChanges(MMDApp& app, const plugins::LegacySceneSession& session) noexcept {
        if (!tracking_ || publishing_) return;
        if (generation_ != app.SceneGeneration() || revision_ != app.SceneRevision() ||
            frame_ != app.CurrentFrame() || readable_ != Readable(app)) Publish(app, session);
    }
    bool Publish(MMDApp& app, const plugins::LegacySceneSession& session) noexcept {
        if (publishing_) return false;
        publishing_ = true;
        struct Reset { bool& flag; ~Reset() { flag = false; } } reset{publishing_};
        tracking_ = true;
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
            // Account for the old and new projection during replacement.
            auto charge = std::make_unique<Charge>(owner_.budget_, source_->scene->WorkerViewBytes());
            auto incoming = source_->scene->CloneDetached();
            if (!entry_->view) entry_->view = std::make_unique<plugins::LegacySceneMemoryView>();
            entry_->view->Refresh(std::move(incoming));
            entry_->storage = std::move(charge);
            entry_->publication = source_;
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
