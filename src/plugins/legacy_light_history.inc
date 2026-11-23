// Reference light_direction followed by the complete D3DLIGHT9 image.
// Keep authored direction and device direction independent, as in MMD's
// memory contract. Ambient RGB additionally aliases PMM's authored colour.
constexpr size_t lightOffset = 0x9F040;
constexpr unsigned lightWords = 3 + sizeof(D3DLIGHT9) / sizeof(uint32_t);
constexpr unsigned ambientWord = 3 + offsetof(D3DLIGHT9, Ambient) / sizeof(uint32_t);
constexpr unsigned specularWord = 3 + offsetof(D3DLIGHT9, Specular) / sizeof(uint32_t);
constexpr unsigned directionWord = 3 + offsetof(D3DLIGHT9, Direction) / sizeof(uint32_t);
using LightWords = std::array<uint32_t, lightWords>;
bool LightByte(size_t byte) noexcept { return byte >= lightOffset && byte - lightOffset < sizeof(LightWords); }
LightWords ReadLight(MMDApp& app) noexcept {
    LightWords result{};
    std::memcpy(result.data(), app.LightDirection(), 3 * sizeof(float));
    std::memcpy(result.data() + 3, &app.SceneLight(), sizeof(D3DLIGHT9));
    return result;
}
bool FiniteLight(const LightWords& values) noexcept {
    // The reference promises a directional key light. Other device light
    // types still require renderer-specific semantics before admission.
    if (values[3] != D3DLIGHT_DIRECTIONAL) return false;
    for (unsigned i = 0; i < values.size(); ++i) if (i != 3) {
        float value; std::memcpy(&value, &values[i], sizeof(value));
        if (!std::isfinite(value)) return false;
    }
    return true;
}
size_t LightKeyAtFrame(MMDApp& app) noexcept {
    const auto* keys = app.LightKeys();
    const auto capacity = mdl::KeyPoolCapacity(keys);
    if (!capacity || app.CurrentFrame() < 0) return SIZE_MAX;
    const auto frame = static_cast<uint32_t>(app.CurrentFrame());
    for (size_t index = 0;;) {
        const auto& key = keys[index];
        if (key.frame == frame) return index;
        const auto next = key.next;
        if (key.frame > frame || !next || next >= capacity ||
            keys[next].previous != index || keys[next].frame <= key.frame) return SIZE_MAX;
        index = next;
    }
}
struct LegacyLightChange final : HistoryChange, std::enable_shared_from_this<LegacyLightChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene, revision, pool, binding, journalRevision;
    const int frame;
    const LightWords before, after;
    const uint32_t mask;
    const bool ordinary;
    size_t keyIndex = SIZE_MAX;
    mdl::LightKey keyBefore{}, keyAfter{};
    std::array<float, 3> oldColor{};
    std::weak_ptr<LegacySceneMemoryView> view;
    std::weak_ptr<const LegacySceneMemoryEdits> edits;
    uint64_t serial = 1;
    bool published = false, applied = false;
    LegacyLightChange(MMDApp& a, SharedHistory& h, uint64_t journal, LightWords b, LightWords n, uint32_t m,
        const std::shared_ptr<LegacySceneMemoryView>& v, const std::shared_ptr<const LegacySceneMemoryEdits>& e, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), revision(a.SceneRevision()),
          pool(mdl::KeyPoolIdentity(a.LightKeys())), binding(BoundNativePoseGeneration(&a)),
          journalRevision(journal), frame(a.CurrentFrame()), before(b), after(n), mask(m), ordinary(normal), view(v), edits(e) {
        std::memcpy(oldColor.data(), app.LightColor(), sizeof(oldColor));
    }
    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene && pool && mdl::KeyPoolIdentity(app.LightKeys()) == pool;
    }
    bool KeyCurrent() const noexcept {
        if (!ordinary) return true;
        if (curve_host::Has(&app, curve_host::Kind::Light) || keyIndex == SIZE_MAX ||
            LightKeyAtFrame(app) != keyIndex) return false;
        const auto& expected = applied ? keyAfter : keyBefore;
        const auto& key = app.LightKeys()[keyIndex];
        for (unsigned axis = 0; axis < 3; ++axis) {
            if ((mask & (1u << axis)) &&
                std::memcmp(key.direction + axis, expected.direction + axis, sizeof(float))) return false;
            if ((mask & (1u << (ambientWord + axis))) &&
                std::memcmp(key.color + axis, expected.color + axis, sizeof(float))) return false;
        }
        return true;
    }
    bool ReplayCurrent() const noexcept {
        // Native light tools still edit the live values outside this journal.
        // Do not replace later author changes or cross a playhead boundary.
        if (!app.CameraMode() || app.CurrentFrame() != frame) return false;
        const auto& source = applied ? after : before;
        // Render frames rotate the device direction and adjust accessory
        // lighting. Compare the authored values that produce those fields.
        for (unsigned axis = 0; axis < 3; ++axis) {
            if ((mask & (1u << axis)) &&
                std::memcmp(app.LightDirection() + axis, &source[axis], sizeof(float))) return false;
            if (mask & (1u << (ambientWord + axis))) {
                const void* color = applied ? static_cast<const void*>(&source[ambientWord + axis]) : &oldColor[axis];
                if (std::memcmp(app.LightColor() + axis, color, sizeof(float))) return false;
            }
        }
        return KeyCurrent();
    }
    bool InitialCurrent() const noexcept {
        uint64_t current = 0;
        return Structure() && app.SceneRevision() == revision && app.CurrentFrame() == frame &&
            BoundNativePoseGeneration(&app) == binding && history.Revision(current) == MMS_OK && current == journalRevision &&
            ReadLight(app) == before && !std::memcmp(app.LightColor(), oldColor.data(), sizeof(oldColor)) && KeyCurrent();
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyLightChange> source;
        std::shared_ptr<LegacySceneMemoryView> view;
        std::shared_ptr<const LegacySceneMemoryEdits> edits;
        const bool forward;
        const uint64_t serial, binding;
        const int frame;
        const LightWords expected;
        std::array<float, 3> color{};
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyLightChange> s, bool f) : source(std::move(s)), forward(f), serial(source->serial),
            binding(BoundNativePoseGeneration(&source->app)), frame(source->app.CurrentFrame()), expected(ReadLight(source->app)) {
            std::memcpy(color.data(), source->app.LightColor(), sizeof(color));
            if (!source->published) { view = source->view.lock(); edits = source->edits.lock(); }
        }
        bool IsCurrent() const noexcept override {
            if (consumed || source->serial != serial || forward == source->applied || !source->Structure() ||
                !Ready(source->app, source->published) || BoundNativePoseGeneration(&source->app) != binding ||
                source->app.CurrentFrame() != frame || ReadLight(source->app) != expected ||
                std::memcmp(color.data(), source->app.LightColor(), sizeof(color))) return false;
            if (source->published) return !source->ordinary || source->ReplayCurrent();
            try { return source->InitialCurrent() && view && edits && view->IsCurrent(*edits) &&
                view->LightSourceCurrent(source->app.state, source->app.SceneLight(), source->pool); }
            catch (...) { return false; }
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            const auto& values = forward ? source->after : source->before;
            for (unsigned i = 0; i < values.size(); ++i) if (source->mask & (1u << i)) {
                auto* target = i < 3 ? reinterpret_cast<unsigned char*>(source->app.LightDirection()) + i * 4 :
                    reinterpret_cast<unsigned char*>(&source->app.SceneLight()) + (i - 3) * 4;
                std::memcpy(target, &values[i], sizeof(uint32_t));
                if (i >= ambientWord && i < ambientWord + 3) {
                    const unsigned axis = i - ambientWord;
                    const void* color = forward ? static_cast<const void*>(&values[i]) : &source->oldColor[axis];
                    std::memcpy(source->app.LightColor() + axis, color, sizeof(float));
                }
            }
            if (source->ordinary) {
                auto& key = source->app.LightKeys()[source->keyIndex];
                const auto& target = forward ? source->keyAfter : source->keyBefore;
                for (unsigned axis = 0; axis < 3; ++axis) {
                    if (source->mask & (1u << axis)) key.direction[axis] = target.direction[axis];
                    if (source->mask & (1u << (ambientWord + axis))) key.color[axis] = target.color[axis];
                }
            }
            source->applied = forward; source->published = true; ++source->serial; consumed = true;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset(); return Boundary([&]() -> MmsResult {
            if (!Structure() || forward == applied || (!published && !InitialCurrent())) return MMS_E_STALE;
            if (!Ready(app, published)) return MMS_E_BUSY;
            if (serial == UINT64_MAX) return MMS_E_NOT_READY;
            if (!FiniteLight(ReadLight(app))) return MMS_E_ARGUMENT;
            for (unsigned i = 0; i < 3; ++i) if (!std::isfinite(app.LightColor()[i])) return MMS_E_ARGUMENT;
            auto candidate = std::make_unique<Candidate>(shared_from_this(), forward);
            if (!candidate->IsCurrent()) return MMS_E_STALE;
            out = std::move(candidate); return MMS_OK;
        });
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this) + sizeof(LegacySceneMemoryView) + sizeof(LegacySceneMemoryEdits) + 12 * sizeof(void*);
    }
    bool RequiresPhysicsReset() const noexcept override { return false; }
};
MmsResult PlanLightBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view, const std::shared_ptr<const LegacySceneMemoryEdits>& edits,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    LightWords before{}, after{};
    std::memcpy(before.data(), block.before.data() + lightOffset, sizeof(before));
    std::memcpy(after.data(), block.after.data() + lightOffset, sizeof(after));
    uint32_t mask = 0;
    for (unsigned i = 0; i < lightWords; ++i) if (before[i] != after[i]) mask |= 1u << i;
    if (!mask) return MMS_OK;
    if (!FiniteLight(before) || !FiniteLight(after)) return MMS_E_ARGUMENT;
    if (!view->LightSourceCurrent(app.state, app.SceneLight(), mdl::KeyPoolIdentity(app.LightKeys()))) return MMS_E_STALE;
    for (unsigned i = 0; i < 3; ++i) if (!std::isfinite(app.LightColor()[i])) return MMS_E_ARGUMENT;
    uint64_t revision = 0; if (auto result = history.Revision(revision)) return result;
    if (ordinary) for (unsigned i = 0; i < 3; ++i) {
        if (mask & (1u << i)) {
            after[directionWord + i] = after[i];
            mask |= 1u << (directionWord + i);
        }
        if (mask & (1u << (ambientWord + i))) {
            after[specularWord + i] = after[ambientWord + i];
            mask |= 1u << (specularWord + i);
        }
    }
    auto change = std::make_shared<LegacyLightChange>(app, history, revision, before, after, mask, view, edits, ordinary);
    if (ordinary) {
        const auto index = LightKeyAtFrame(app);
        if (index == SIZE_MAX || curve_host::Has(&app, curve_host::Kind::Light)) return MMS_E_NOT_READY;
        change->keyIndex = index;
        change->keyBefore = change->keyAfter = app.LightKeys()[index];
        for (unsigned i = 0; i < 3; ++i) {
            if (mask & (1u << i)) std::memcpy(change->keyAfter.direction + i, after.data() + i, sizeof(float));
            if (mask & (1u << (ambientWord + i)))
                std::memcpy(change->keyAfter.color + i, after.data() + ambientWord + i, sizeof(float));
        }
    }
    if (!change->InitialCurrent()) return MMS_E_STALE;
    out = std::move(change); return MMS_OK;
}
