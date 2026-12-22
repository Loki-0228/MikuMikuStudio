#pragma once
#include "build_profile.hpp"
#include "model.hpp"
#include <memory>
#include <vector>

namespace mikumikustudio {
class MMDApp;
namespace display_preview {
// The owner thread freezes one read-only pose for the entire viewport pass.
// A nested non-editor pass hides the outer view. A cancelled gesture cannot
// invalidate the palette already in use by an in-flight draw.
struct State {
    const mdl::ModelRecord* model = nullptr;
    unsigned char visible = 0;
    std::vector<unsigned char> ik;
    std::vector<mdl::BoneRecord> bones;
};
struct Source {
    virtual std::shared_ptr<const State> Acquire(const MMDApp&) const noexcept = 0;
protected:
    ~Source() = default;
};
inline thread_local const Source* source = nullptr;
inline thread_local const State* drawing = nullptr;
class Frame {
    const State* previous_ = drawing;
    std::shared_ptr<const State> state_;
public:
    Frame(const MMDApp& app, bool enabled) noexcept {
#if !MMD_ORIGINAL_PROFILE
        if (enabled && source) state_ = source->Acquire(app);
#endif
        drawing = state_.get();
    }
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
    ~Frame() { drawing = previous_; }
};
inline bool Active(const mdl::ModelRecord& model) noexcept {
    return drawing && drawing->model == &model;
}
inline unsigned char Visible(const mdl::ModelRecord& model) noexcept {
    return Active(model) ? drawing->visible : model.loadComplete;
}
inline bool IkEnabled(const mdl::ModelRecord& model, unsigned index) noexcept {
    return Active(model) && index < drawing->ik.size() ? drawing->ik[index] != 0 : model.ikChains[index].enabled != 0;
}
inline const mdl::BoneRecord* Bones(const mdl::ModelRecord& model) noexcept {
    return Active(model) && !drawing->bones.empty() ? drawing->bones.data() : model.boneTable;
}
inline const mdl::BoneRecord* Bones(const unsigned char* raw) noexcept {
    return raw ? Bones(*mdl::Mdl(raw)) : nullptr;
}
}
}
