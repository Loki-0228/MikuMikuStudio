#pragma once
#include "d3d12_viewport_indices.hpp"
#include "mikumikustudio/gpu_model.hpp"

namespace mikumikustudio {

class ViewportVertexPreparation {
public:
    explicit ViewportVertexPreparation(ViewportPreparationWorker& worker) : worker_(worker) {}

    // Pending work owns only CPU copies. A model removed or changed while
    // the worker runs is never a target for those results.
    bool Poll(MMDApp& app, const std::vector<ViewportModelIndices>& models,
              const std::vector<std::uint64_t>& stamp, bool& prepared) {
        prepared = false;
        if (models.empty()) {
            DiscardCompleted();
            return true;
        }
        if (pending_) {
            if (!pending_->ready.load(std::memory_order_acquire)) return false;
            if (pending_->generation == app.SceneGeneration() && pending_->stamp == stamp &&
                Matches(app, models, *pending_)) {
                if (pending_->built) {
                    misses_ = 0;
                    prepared = true;
                    return true;
                }
                pending_.reset();
                misses_ = 0;
                return true;
            }
            pending_.reset();
            // Fast edits still get a frame if both prepared versions expired.
            if (++misses_ == 2) {
                misses_ = 0;
                return true;
            }
        }

        auto next = std::make_shared<Scene>();
        next->generation = app.SceneGeneration();
        next->stamp = stamp;
        next->models.reserve(models.size());
        unsigned boneBase = 0, materialBase = 0;
        for (const auto& source : models) {
            const auto* model = app.ModelSlot(source.slot);
            auto snapshot = GpuVertexSnapshot::Capture(model);
            if (!snapshot) return true;
            next->models.push_back({source.slot, boneBase, materialBase, std::move(snapshot)});
            boneBase += mdl::Mdl(model)->boneCount;
            materialBase += mdl::Mdl(model)->materialCount;
        }
        worker_.Submit([next](const std::atomic<bool>& stopping) {
            try {
                next->built = true;
                for (const auto& model : next->models) {
                    if (stopping.load(std::memory_order_relaxed) ||
                        !model.snapshot->Build(next->vertices, model.boneBase, model.materialBase, stopping)) {
                        next->built = false;
                        break;
                    }
                }
            } catch (...) {
                // The ordinary path needs less temporary memory and produces
                // the existing renderer error if the model is unsupported.
                next->built = false;
            }
            next->ready.store(true, std::memory_order_release);
        });
        pending_ = std::move(next);
        return false;
    }

    void Publish(MMDApp& app, std::vector<gpu::Vertex>& vertices) {
        for (const auto& model : pending_->models) model.snapshot->Publish(app.ModelSlot(model.slot));
        vertices = std::move(pending_->vertices);
        pending_.reset();
    }

    void DiscardCompleted() {
        if (pending_ && pending_->ready.load(std::memory_order_acquire)) pending_.reset();
        misses_ = 0;
    }

private:
    struct Model {
        unsigned slot, boneBase, materialBase;
        std::unique_ptr<GpuVertexSnapshot> snapshot;
    };
    struct Scene {
        std::vector<Model> models;
        std::vector<std::uint64_t> stamp;
        std::vector<gpu::Vertex> vertices;
        std::uint64_t generation = 0;
        bool built = false;
        std::atomic<bool> ready{false};
    };

    static bool Matches(MMDApp& app, const std::vector<ViewportModelIndices>& models, const Scene& scene) {
        if (models.size() != scene.models.size()) return false;
        for (size_t i = 0; i < models.size(); ++i) {
            const auto& stored = scene.models[i];
            if (stored.slot != models[i].slot || !stored.snapshot->Matches(app.ModelSlot(stored.slot)))
                return false;
        }
        return true;
    }

    ViewportPreparationWorker& worker_;
    std::shared_ptr<Scene> pending_;
    unsigned misses_ = 0;
};

}  // namespace mikumikustudio
