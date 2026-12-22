// Included by negative_frames.cpp. No signed storage or active selection
// pointer leaves this translation unit.
namespace {
bool RateTrack(const Key& key, const unsigned char* model) noexcept {
    return key.model == model && !key.morph &&
        (model ? key.target >= 0 : key.target == int(Global::Camera));
}
// Only the current owner is cached. Marks can change without moving a key,
// so the index contains positions only and reads marks from the live rows.
const std::vector<std::size_t>& RateOrder(State& state, const unsigned char* model) {
    auto& cache = state.rateOrder;
    if (cache.valid && cache.generation == state.keysGeneration && cache.model == model) return cache.indices;
    cache.valid = false;
    cache.indices.clear();
    const auto& keys = state.keys;
    for (std::size_t i = 0; i < keys.size(); ++i)
        if (RateTrack(keys[i], model)) cache.indices.push_back(i);
    std::sort(cache.indices.begin(), cache.indices.end(), [&](auto a, auto b) {
        return std::tie(keys[a].target, keys[a].frame) < std::tie(keys[b].target, keys[b].frame);
    });
    cache.generation = state.keysGeneration;
    cache.model = model;
    cache.valid = true;
    return cache.indices;
}
bool NativeRate(const MMDApp& app, const Key& key) noexcept {
    if (key.frame >= 0 || !key.author || key.author->Semantics() != authoring::Mode::Native) return false;
    const auto& data = key.author->Native();
    return key.model ? key.author->FamilyKind() == authoring::Family::Bone &&
        data.boneControlsPresent && data.scaleControlsPresent && CurrentModelTrack(mdl::Mdl(key.model), key)
        : key.author->FamilyKind() == authoring::Family::Camera && data.cameraControlsPresent && Current(app, key);
}
RateControl ReadRate(const authoring::NativeData& data, unsigned channel) noexcept {
    if (data.cameraControlsPresent) {
        const auto* p = data.cameraControls.data() + channel;
        return {p[0], p[6], p[12], p[18]};
    }
    if (channel == 4) return data.scaleControls;
    const auto* p = data.boneControls.data() + channel;
    return {p[0], p[4], p[8], p[12]};
}
void StoreRate(authoring::NativeData& data, unsigned channel, const RateControl& value) noexcept {
    if (!data.cameraControlsPresent && channel == 4) {
        data.scaleControls = value;
        return;
    }
    auto* bytes = data.cameraControlsPresent ? data.cameraControls.data() : data.boneControls.data();
    const unsigned stride = data.cameraControlsPresent ? 6 : 4;
    for (unsigned i = 0; i < value.size(); ++i) bytes[i * stride + channel] = value[i];
}

bool ValueMarksCurrent(MMDApp&, const State&, const unsigned char*, const ValueSource&) noexcept;

// Edits change only immutable incoming controls. Unlike a range replacement,
// no seek, vector replacement, or pose preparation is needed on either sign.
struct IntervalEdit final : plugins::HistoryChange, std::enable_shared_from_this<IntervalEdit> {
    struct Patch {
        std::size_t index;
        int target, frame;
        Values values;
        authoring::Ptr before, after;
    };
    MMDApp& app;
    const unsigned slot;
    const unsigned char* model;
    const std::uint64_t scene, pool, generation;
    const std::shared_ptr<const char> lifetime;
    std::shared_ptr<plugins::RetainedSceneObject> owner;
    std::shared_ptr<plugins::HistoryChange> positive;
    std::vector<Patch> patches;
    std::vector<std::size_t> selected;
    // The positive planner can return a no-op while the negative side
    // changes. Guard even those selected controls until initial publication.
    using Mark = std::pair<std::uint64_t, std::array<std::uint8_t, 24>>;
    std::vector<Mark> positiveMarks;
    std::vector<NegativeChange::MoveOwner> parents;
    ValueSource value;
    bool published = false, applied = false;

    IntervalEdit(MMDApp& a, unsigned s, const State& state) : app(a), slot(s),
        model(s == UINT32_MAX ? nullptr : a.ModelSlot(s)), scene(a.SceneGeneration()),
        pool(model ? mdl::BoneKeyPoolIdentity(mdl::Mdl(model)->boneKeys) : mdl::KeyPoolIdentity(a.CameraKeys())),
        generation(state.keysGeneration), lifetime(state.lifetime) {
        if (model) owner = plugins::RetainSceneObject(app, MMS_OBJECT_MODEL, slot);
    }

    template<class Visit>
    bool VisitPositiveMarks(Visit visit) const {
        if (model) {
            const auto* keys = mdl::Mdl(model)->boneKeys;
            const auto capacity = mdl::BoneKeyCapacity(keys);
            for (std::size_t i = 0; i < capacity; ++i) if (keys[i].allocated) {
                Mark mark{(std::uint64_t(i) << 32) | keys[i].frame, {}};
                std::copy_n(keys[i].interpolation, 16, mark.second.begin());
                const auto scale = bone_scale::KeyCurve(model, int(i));
                std::copy(scale.begin(), scale.end(), mark.second.begin() + 16);
                if (!visit(mark)) return false;
            }
        } else {
            const auto* keys = app.CameraKeys();
            const auto capacity = mdl::KeyPoolCapacity(keys);
            for (std::size_t i = 0; i < capacity; ++i) if (keys[i].selected) {
                Mark mark{(std::uint64_t(i) << 32) | keys[i].frame, {}};
                std::memcpy(mark.second.data(), keys[i].interpolation, mark.second.size());
                if (!visit(mark)) return false;
            }
        }
        return true;
    }
    bool InitialSelection(const State& state) const {
        if (state.keysGeneration != generation || bool(app.CameraMode()) != !model ||
            (model && app.SelectedModelSlot() != slot)) return false;
        if (value.last < 0) return ValueMarksCurrent(app, state, model, value);
        std::size_t j = 0;
        for (std::size_t i = 0; i < state.keys.size(); ++i) {
            const auto& key = state.keys[i];
            if (key.selected && RateTrack(key, model) && (j == selected.size() || selected[j++] != i)) return false;
        }
        if (j != selected.size()) return false;
        j = 0;
        return VisitPositiveMarks([&](const Mark& mark) {
            return j < positiveMarks.size() && positiveMarks[j++] == mark;
        }) && j == positiveMarks.size();
    }
    bool Resolve(State& state, std::vector<std::size_t>& locations) const {
        for (const auto& p : patches) {
            if (p.index < state.keys.size()) {
                const auto& key = state.keys[p.index];
                if (RateTrack(key, model) && key.target == p.target && key.frame == p.frame) continue;
            }
            // Removing an unrelated model can compact shared signed storage.
            // Resolve by track and frame once, before the publication gate.
            const auto& indices = RateOrder(state, model);
            locations.reserve(patches.size());
            for (const auto& patch : patches) {
                const auto id = std::tie(patch.target, patch.frame);
                const auto it = std::lower_bound(indices.begin(), indices.end(), id, [&](auto i, auto value) {
                    const auto& row = state.keys[i];
                    return std::tie(row.target, row.frame) < value;
                });
                if (it == indices.end()) return false;
                locations.push_back(*it);
            }
            break;
        }
        return true;
    }
    bool Current(const State& state, bool forward, const std::vector<std::size_t>& locations) const {
        if (forward == applied || scene != app.SceneGeneration() || lifetime != state.lifetime ||
            state.keysGeneration == UINT64_MAX || state.boundDragOwned || !state.dragging.empty()) return false;
        if (model) {
            if (app.ModelSlot(slot) != model || !owner || !owner->Present() ||
                !plugins::SceneObjectPresent(model, owner->Id()) ||
                mdl::BoneKeyPoolIdentity(mdl::Mdl(model)->boneKeys) != pool) return false;
        } else if (mdl::KeyPoolIdentity(app.CameraKeys()) != pool) return false;
        if (!published && !InitialSelection(state)) return false;
        for (const auto& parent : parents) if (!parent.Current(app)) return false;
        for (std::size_t i = 0; i < patches.size(); ++i) {
            const auto& p = patches[i];
            const auto index = locations.empty() ? p.index : locations[i];
            if (index >= state.keys.size()) return false;
            const auto& key = state.keys[index];
            if (!RateTrack(key, model) || key.target != p.target || key.frame != p.frame ||
                key.values != p.values || !(model ? CurrentModelTrack(mdl::Mdl(model), key) :
                    negative_frames::Current(app, key)) ||
                !authoring::Same(key.author, forward ? p.before : p.after)) return false;
        }
        return true;
    }
    struct Candidate final : plugins::PreparedHistoryChange {
        std::shared_ptr<IntervalEdit> source;
        std::unique_ptr<plugins::PreparedHistoryChange> positive;
        std::vector<std::size_t> locations;
        std::uint64_t generation;
        bool forward, consumed = false;
        bool IsCurrent() const noexcept override {
            const auto found = states.find(&source->app);
            return !consumed && found != states.end() && generation == found->second.keysGeneration &&
                source->Current(found->second, forward, locations) && (!positive || positive->IsCurrent());
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            PublishValidated();
        }
        void PublishValidated() noexcept override {
            auto& state = states.find(&source->app)->second;
            if (positive) positive->PublishValidated();
            for (std::size_t i = 0; i < source->patches.size(); ++i) {
                const auto& p = source->patches[i];
                state.keys[locations.empty() ? p.index : locations[i]].author = forward ? p.after : p.before;
            }
            if (!source->patches.empty()) {
                auto& order = state.rateOrder;
                if (order.valid && order.generation == state.keysGeneration) ++order.generation;
                ++state.keysGeneration;
            }
            source->published = consumed = true;
            source->applied = forward;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<plugins::PreparedHistoryChange>& out) override {
        out.reset();
        return plugins::Boundary([&]() -> MmsResult {
            const auto found = states.find(&app);
            if (found == states.end() || found->second.lifetime != lifetime) return MMS_E_STALE;
            auto result = std::make_unique<Candidate>();
            if (!Resolve(found->second, result->locations) ||
                !Current(found->second, forward, result->locations)) return MMS_E_STALE;
            result->source = shared_from_this();
            result->generation = found->second.keysGeneration;
            result->forward = forward;
            if (positive) {
                if (auto r = positive->Prepare(forward, result->positive)) return r;
                if (!result->positive) return MMS_E_FAILED;
            }
            if (!result->IsCurrent()) return MMS_E_STALE;
            out = std::move(result);
            return MMS_OK;
        });
    }
    std::uint64_t RetainedBytes() const noexcept override {
        auto bytes = detail::AddBytes(sizeof(*this) + 4 * sizeof(void*), positive ? positive->RetainedBytes() : 0);
        bytes = detail::AddBytes(bytes, selected.capacity() * sizeof(selected[0]));
        bytes = detail::AddBytes(bytes, positiveMarks.capacity() * sizeof(positiveMarks[0]));
        bytes = detail::AddBytes(bytes, parents.capacity() * sizeof(parents[0]));
        bytes = detail::AddBytes(bytes, patches.capacity() * sizeof(Patch));
        for (const auto& p : patches) {
            bytes = detail::AddBytes(bytes, authoring::RetainedBytes(p.before));
            bytes = detail::AddBytes(bytes, authoring::RetainedBytes(p.after));
        }
        return bytes;
    }
};
}

bool VisitSelectedRates(const MMDApp& app, const unsigned char* model, void* context,
                        void (*visit)(void*, const RateKey&), std::uint8_t* blockedLinks) {
    if (blockedLinks) *blockedLinks = 0;
    const auto found = states.find(&app);
    if (found == states.end()) return true;
    const Key* single = nullptr;
    bool multiple = false, incompatible = false;
    for (const auto& key : found->second.keys) {
        if (!RateTrack(key, model)) continue;
        if (!key.selected) {
            if (blockedLinks && !incompatible && !NativeRate(app, key)) incompatible = true;
            continue;
        }
        if (!NativeRate(app, key)) return false;
        multiple = single != nullptr;
        single = &key;
        RateKey value{model ? unsigned(key.target) : UINT32_MAX, key.frame};
        for (unsigned c = 0; c < (model ? 5u : 6u); ++c) value.lanes[c] = ReadRate(key.author->Native(), c);
        visit(context, value);
    }
    if (!blockedLinks || !single || !incompatible) return true;
    // Precompute both directions, including when linking is currently off.
    // Toggling the option and previewing a handle need no storage traversal.
    const auto join = [&](const Key& left, const Key& right) {
        if (left.target != right.target) return;
        if (right.selected && !NativeRate(app, left)) *blockedLinks |= 1;
        if (left.selected && !NativeRate(app, right)) *blockedLinks |= 2;
    };
    if (!multiple) {
        const Key* left = nullptr;
        const Key* right = nullptr;
        for (const auto& key : found->second.keys) {
            if (key.target != single->target || !RateTrack(key, model)) continue;
            if (key.frame < single->frame && (!left || left->frame < key.frame)) left = &key;
            if (key.frame > single->frame && (!right || right->frame > key.frame)) right = &key;
        }
        if (left) join(*left, *single);
        if (right) join(*single, *right);
    } else {
        const auto& track = RateOrder(found->second, model);
        const auto& keys = found->second.keys;
        for (std::size_t i = 1; i < track.size(); ++i) join(keys[track[i - 1]], keys[track[i]]);
    }
    return true;
}

MmsResult JoinRateEdit(MMDApp& app, unsigned slot, unsigned channels, unsigned handle,
                       bool link, const RateControl* values, std::shared_ptr<plugins::HistoryChange>& out) noexcept {
    auto positive = std::move(out);
    return plugins::Boundary([&]() -> MmsResult {
        const auto found = states.find(&app);
        if (found == states.end()) return MMS_E_STALE;
        auto& state = found->second;
        auto edit = std::make_shared<IntervalEdit>(app, slot, state);
        const auto& keys = state.keys;
        for (std::size_t i = 0; i < keys.size(); ++i) {
            const auto& key = keys[i];
            if (!RateTrack(key, edit->model)) continue;
            if (key.selected) {
                if (!NativeRate(app, key)) return MMS_E_UNSUPPORTED;
                edit->selected.push_back(i);
            }
        }
        if (edit->selected.empty()) return MMS_E_STALE;
        const auto& indices = link ? RateOrder(state, edit->model) : edit->selected;
        const unsigned first = handle == 2 ? 2 : 0, end = handle ? first + 2 : 4;
        for (std::size_t i = 0; i < indices.size(); ++i) {
            const auto& key = keys[indices[i]];
            const Key* source = nullptr;
            if (link) {
                if (handle == 1 && i + 1 < indices.size()) source = &keys[indices[i + 1]];
                if (handle == 2 && i) source = &keys[indices[i - 1]];
                if (source && (source->target != key.target || !source->selected)) source = nullptr;
            }
            if (!source && !key.selected) continue;
            // Compute every destination from the original track. An incoming
            // mirror is constrained against its own freshly edited handle.
            const bool native = NativeRate(app, key);
            auto data = native ? key.author->Native() : authoring::NativeData{};
            bool changed = false;
            for (unsigned c = 0; c < (edit->model ? 5u : 6u); ++c) {
                if (!(channels & (1u << c))) continue;
                const auto& requested = values[c];
                bool mirror = false;
                if (source) {
                    const auto from = ReadRate(source->author->Native(), c);
                    mirror = from[first] != requested[first] || from[first + 1] != requested[first + 1];
                }
                if (!key.selected && !mirror) continue;
                if (!native) return MMS_E_UNSUPPORTED;
                const auto before = ReadRate(data, c);
                auto curve = before;
                if (key.selected) std::copy(requested.begin() + first, requested.begin() + end, curve.begin() + first);
                if (mirror) interpolation_link::Mirror(curve, requested, handle == 1);
                if (curve == before) continue;
                StoreRate(data, c, curve);
                changed = true;
            }
            if (changed) edit->patches.push_back({indices[i], key.target, key.frame, key.values, key.author,
                authoring::Make(key.author->FamilyKind(), authoring::Mode::Native, data)});
        }
        if (!positive && edit->patches.empty()) return MMS_OK;
        edit->VisitPositiveMarks([&](const auto& mark) { edit->positiveMarks.push_back(mark); return true; });
        edit->positive = std::move(positive);
        out = std::move(edit);
        return MMS_OK;
    });
}
