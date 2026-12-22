// Controlled write-back and common-history transactions for legacy Light,
// Self-Shadow, and Gravity keyframe pools (LightKeyFrameData /
// ShadowKeyFrameData / GravityKeyFrameData).

template<class Key> Key* GlobalKeyPool(MMDApp& app) noexcept {
    if constexpr (std::is_same_v<Key, mdl::LightKey>) return app.LightKeys();
    else if constexpr (std::is_same_v<Key, mdl::SelfShadowKey>) return app.ShadowKeys();
    else return app.GravityKeys();
}

template<class Key> bool ValidGlobalKeyPayload(const Key& key) noexcept {
    if (key.frame > frame_limits::maximum || key.selected > 1) return false;
    if constexpr (std::is_same_v<Key, mdl::LightKey>) {
        for (float v : key.direction) if (!std::isfinite(v)) return false;
        for (float v : key.color) if (!std::isfinite(v)) return false;
        return true;
    } else if constexpr (std::is_same_v<Key, mdl::SelfShadowKey>) {
        return key.mode <= 2 && !key.reserved0[0] && !key.reserved0[1] && !key.reserved0[2] &&
            std::isfinite(key.distance);
    } else {
        for (float v : key.direction) if (!std::isfinite(v)) return false;
        return std::isfinite(key.acceleration) && key.noiseEnabled <= 1;
    }
}

template<class Key> bool SameGlobalKeyReserved(const Key& left, const Key& right) noexcept {
    if constexpr (std::is_same_v<Key, mdl::SelfShadowKey>) {
        return !std::memcmp(left.reserved0, right.reserved0, sizeof(left.reserved0)) &&
            !std::memcmp(left.reserved1, right.reserved1, sizeof(left.reserved1));
    } else {
        return !std::memcmp(left.reserved1, right.reserved1, sizeof(left.reserved1));
    }
}

template<class Key> void SyncGlobalLiveKey(MMDApp& app) noexcept {
    const auto* live = GlobalKeyPool<Key>(app);
    const auto capacity = mdl::KeyPoolCapacity(live);
    if (!live || !capacity || app.CurrentFrame() < 0) return;
    const auto target = static_cast<uint32_t>(app.CurrentFrame());
    size_t best = 0;
    for (size_t slot = 0;;) {
        const auto& key = live[slot];
        if (key.frame <= target) best = slot;
        if (key.frame >= target || !key.next || key.next >= capacity) break;
        slot = key.next;
    }
    const auto& k = live[best];
    if constexpr (std::is_same_v<Key, mdl::LightKey>) {
        for (int i = 0; i < 3; ++i) {
            app.LightDirection()[i] = k.direction[i];
            app.LightColor()[i] = k.color[i];
        }
        app.ApplyTimelineLightState();
    } else if constexpr (std::is_same_v<Key, mdl::SelfShadowKey>) {
        app.ShadowMode() = static_cast<int>(k.mode);
        app.ShadowDistance() = k.distance;
    } else {
        app.GravityMagnitude() = k.acceleration;
        for (int i = 0; i < 3; ++i) app.GravityDirection()[i] = k.direction[i];
        app.GravityNoise() = k.noise;
        app.GravityNoiseModeWord() = static_cast<std::uint32_t>(k.noiseEnabled);
    }
}

template<class Key>
struct LegacyGlobalKeyChange final : HistoryChange, std::enable_shared_from_this<LegacyGlobalKeyChange<Key>> {
    struct SlotChange { uint32_t slot; Key before, after; };
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene, pool;
    const size_t capacity;
    const bool ordinary;
    std::vector<SlotChange> changes;
    uint64_t serial = 1;
    bool applied = false;

    LegacyGlobalKeyChange(MMDApp& a, SharedHistory& h, uint64_t p, size_t cap, std::vector<SlotChange> list, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), pool(p), capacity(cap), ordinary(normal), changes(std::move(list)) {}

    bool Structure() const noexcept {
        const auto* live = GlobalKeyPool<Key>(app);
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene && live && pool &&
            mdl::KeyPoolIdentity(live) == pool && mdl::KeyPoolCapacity(live) == capacity;
    }
    bool Current() const noexcept {
        if (!Structure()) return false;
        const auto* live = GlobalKeyPool<Key>(app);
        for (const auto& c : changes) {
            const auto& expected = applied ? c.after : c.before;
            if (c.slot >= capacity || std::memcmp(&live[c.slot], &expected, sizeof(Key)) != 0) return false;
        }
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyGlobalKeyChange<Key>> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyGlobalKeyChange<Key>> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            auto* live = GlobalKeyPool<Key>(source->app);
            for (const auto& c : source->changes) live[c.slot] = forward ? c.after : c.before;
            SyncGlobalLiveKey<Key>(source->app);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this) + changes.size() * sizeof(SlotChange);
    }
    bool RequiresPhysicsReset() const noexcept override { return std::is_same_v<Key, mdl::GravityKey>; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

template<class Key>
MmsResult PlanOrdinaryGlobalKeys(MMDApp& app, SharedHistory& history,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = true) {
    const auto* live = GlobalKeyPool<Key>(app);
    const auto poolId = mdl::KeyPoolIdentity(live);
    const auto capacity = mdl::KeyPoolCapacity(live);
    const auto bytes = capacity * sizeof(Key);
    if (!live || !poolId || !capacity || block.sourceIdentity != reinterpret_cast<uintptr_t>(live) ||
        block.elementBytes != sizeof(Key) || block.sourceCapacityBytes != bytes || !block.snapshotCount ||
        block.snapshotCount > capacity || block.before.size() != bytes || block.after.size() != bytes)
        return MMS_E_STALE;

    using Change = LegacyGlobalKeyChange<Key>;
    std::vector<typename Change::SlotChange> changes;
    std::vector<Key> finalPool(capacity);
    for (size_t slot = 0; slot < capacity; ++slot) {
        const auto before = Load<Key>(block.before, slot * sizeof(Key));
        const auto after = Load<Key>(block.after, slot * sizeof(Key));
        const bool occupied = !slot || live[slot].frame != 0;
        if (occupied && (slot >= block.snapshotCount || std::memcmp(&live[slot], &before, sizeof(Key)) != 0))
            return MMS_E_STALE;
        finalPool[slot] = after;
        if (std::memcmp(&before, &after, sizeof(Key)) == 0) continue;
        if (std::memcmp(&live[slot], &before, sizeof(Key)) != 0) return MMS_E_STALE;
        if (slot && !after.frame) {
            if (!occupied) return MMS_E_UNSUPPORTED;
            Key zero{};
            if (std::memcmp(&after, &zero, sizeof(Key)) != 0) return MMS_E_ARGUMENT;
            changes.push_back({static_cast<uint32_t>(slot), before, zero});
            continue;
        }
        if ((!slot && (after.frame != 0 || after.previous != 0)) || !ValidGlobalKeyPayload(after))
            return MMS_E_ARGUMENT;
        if (!SameGlobalKeyReserved(before, after)) return MMS_E_UNSUPPORTED;
        changes.push_back({static_cast<uint32_t>(slot), before, after});
    }
    if (changes.empty()) return MMS_OK;

    // Validate complete post-edit linked-list integrity: no cycles, strictly
    // ascending frames, reciprocal previous pointers, and no orphan slots.
    std::vector<bool> visited(capacity, false);
    uint32_t prev = 0;
    for (uint32_t cur = 0;;) {
        if (cur >= capacity || visited[cur]) return MMS_E_ARGUMENT;
        visited[cur] = true;
        const auto& k = finalPool[cur];
        if (cur == 0) {
            if (k.frame != 0 || k.previous != 0) return MMS_E_ARGUMENT;
        } else {
            if (k.frame == 0 || k.previous != prev || k.frame <= finalPool[prev].frame) return MMS_E_ARGUMENT;
        }
        if (!k.next) break;
        prev = cur;
        cur = k.next;
    }
    for (size_t slot = 1; slot < capacity; ++slot) {
        if (finalPool[slot].frame != 0 && !visited[slot]) return MMS_E_ARGUMENT;
    }

    out = std::make_shared<Change>(app, history, poolId, capacity, std::move(changes), ordinary);
    return MMS_OK;
}

bool ValidAccessoryKeyPayload(const mdl::AccessoryKey& key) noexcept {
    if (key.frame > frame_limits::maximum || key.visible > 1 || key.shadowEnabled > 1 ||
        key.selected > 1 || key.parentModel < -1) return false;
    for (float v : key.position) if (!std::isfinite(v)) return false;
    for (float v : key.rotation) if (!std::isfinite(v)) return false;
    return std::isfinite(key.scale) && std::isfinite(key.opacity) &&
        key.opacity >= 0.0f && key.opacity <= 1.0f;
}

bool SameAccessoryKeyReserved(const mdl::AccessoryKey& left, const mdl::AccessoryKey& right) noexcept {
    return !std::memcmp(left.reserved, right.reserved, sizeof(left.reserved)) &&
        !std::memcmp(left.reservedSelection, right.reservedSelection, sizeof(left.reservedSelection));
}

void SyncAccessoryLiveKey(MMDApp& app, int accSlot) noexcept {
    const auto* live = (accSlot >= 0 && accSlot < 255) ? app.AccessoryKeys(accSlot) : nullptr;
    const auto capacity = mdl::KeyPoolCapacity(live);
    auto* acc = (accSlot >= 0 && accSlot < 255) ? app.AccessorySlot(accSlot) : nullptr;
    if (!live || !capacity || !acc || app.CurrentFrame() < 0) return;
    const auto target = static_cast<uint32_t>(app.CurrentFrame());
    size_t best = 0;
    for (size_t slot = 0;;) {
        const auto& key = live[slot];
        if (key.frame <= target) best = slot;
        if (key.frame >= target || !key.next || key.next >= capacity) break;
        slot = key.next;
    }
    const auto& k = live[best];
    for (int i = 0; i < 3; ++i) {
        acc->position[i] = k.position[i];
        acc->rotation[i] = k.rotation[i];
    }
    acc->scale = k.scale;
    acc->opacity = k.opacity;
    acc->visible = k.visible;
    acc->shadowEnabled = k.shadowEnabled;
    acc->parentModel = k.parentModel;
    acc->parentBone = k.parentBone;
}

struct LegacyAccessoryKeyChange final : HistoryChange, std::enable_shared_from_this<LegacyAccessoryKeyChange> {
    struct SlotChange { uint32_t slot; mdl::AccessoryKey before, after; };
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene, pool;
    const size_t capacity;
    const int accSlot;
    const bool ordinary;
    std::vector<SlotChange> changes;
    uint64_t serial = 1;
    bool applied = false;

    LegacyAccessoryKeyChange(MMDApp& a, SharedHistory& h, int s, uint64_t p, size_t cap,
                             std::vector<SlotChange> list, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), pool(p), capacity(cap),
          accSlot(s), ordinary(normal), changes(std::move(list)) {}

    bool Structure() const noexcept {
        const auto* live = (accSlot >= 0 && accSlot < 255) ? app.AccessoryKeys(accSlot) : nullptr;
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene && live && pool &&
            mdl::KeyPoolIdentity(live) == pool && mdl::KeyPoolCapacity(live) == capacity;
    }
    bool Current() const noexcept {
        if (!Structure()) return false;
        const auto* live = app.AccessoryKeys(accSlot);
        for (const auto& c : changes) {
            const auto& expected = applied ? c.after : c.before;
            if (c.slot >= capacity || std::memcmp(&live[c.slot], &expected, sizeof(mdl::AccessoryKey)) != 0)
                return false;
        }
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyAccessoryKeyChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyAccessoryKeyChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            auto* live = source->app.AccessoryKeys(source->accSlot);
            for (const auto& c : source->changes) live[c.slot] = forward ? c.after : c.before;
            SyncAccessoryLiveKey(source->app, source->accSlot);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this) + changes.size() * sizeof(SlotChange);
    }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanOrdinaryAccessoryKeys(MMDApp& app, SharedHistory& history,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = true) {
    int accSlot = -1;
    for (int i = 0; i < 255; ++i) {
        if (app.AccessoryKeys(i) && reinterpret_cast<uintptr_t>(app.AccessoryKeys(i)) == block.sourceIdentity) {
            accSlot = i;
            break;
        }
    }
    if (accSlot < 0) return MMS_E_STALE;
    using Key = mdl::AccessoryKey;
    const auto* live = app.AccessoryKeys(accSlot);
    const auto poolId = mdl::KeyPoolIdentity(live);
    const auto capacity = mdl::KeyPoolCapacity(live);
    const auto bytes = capacity * sizeof(Key);
    if (!live || !poolId || !capacity || block.elementBytes != sizeof(Key) ||
        block.sourceCapacityBytes != bytes || !block.snapshotCount ||
        block.snapshotCount > capacity || block.before.size() != bytes || block.after.size() != bytes)
        return MMS_E_STALE;

    std::vector<LegacyAccessoryKeyChange::SlotChange> changes;
    std::vector<Key> finalPool(capacity);
    for (size_t slot = 0; slot < capacity; ++slot) {
        const auto before = Load<Key>(block.before, slot * sizeof(Key));
        const auto after = Load<Key>(block.after, slot * sizeof(Key));
        const bool occupied = !slot || live[slot].frame != 0;
        if (occupied && (slot >= block.snapshotCount || std::memcmp(&live[slot], &before, sizeof(Key)) != 0))
            return MMS_E_STALE;
        finalPool[slot] = after;
        if (std::memcmp(&before, &after, sizeof(Key)) == 0) continue;
        if (std::memcmp(&live[slot], &before, sizeof(Key)) != 0) return MMS_E_STALE;
        if (slot && !after.frame) {
            if (!occupied) return MMS_E_UNSUPPORTED;
            Key zero{};
            if (std::memcmp(&after, &zero, sizeof(Key)) != 0) return MMS_E_ARGUMENT;
            changes.push_back({static_cast<uint32_t>(slot), before, zero});
            continue;
        }
        if ((!slot && (after.frame != 0 || after.previous != 0)) || !ValidAccessoryKeyPayload(after))
            return MMS_E_ARGUMENT;
        if (!SameAccessoryKeyReserved(before, after)) return MMS_E_UNSUPPORTED;
        changes.push_back({static_cast<uint32_t>(slot), before, after});
    }
    if (changes.empty()) return MMS_OK;

    std::vector<bool> visited(capacity, false);
    uint32_t prev = 0;
    for (uint32_t cur = 0;;) {
        if (cur >= capacity || visited[cur]) return MMS_E_ARGUMENT;
        visited[cur] = true;
        const auto& k = finalPool[cur];
        if (cur == 0) {
            if (k.frame != 0 || k.previous != 0) return MMS_E_ARGUMENT;
        } else {
            if (k.frame == 0 || k.previous != prev || k.frame <= finalPool[prev].frame) return MMS_E_ARGUMENT;
        }
        if (!k.next) break;
        prev = cur;
        cur = k.next;
    }
    for (size_t slot = 1; slot < capacity; ++slot) {
        if (finalPool[slot].frame != 0 && !visited[slot]) return MMS_E_ARGUMENT;
    }

    out = std::make_shared<LegacyAccessoryKeyChange>(app, history, accSlot, poolId, capacity, std::move(changes), ordinary);
    return MMS_OK;
}

struct AccessoryLiveScalars {
    std::uint8_t visible;
    float position[3];
    float rotation[3];
    float scale;
    std::int32_t parentModel;
    std::int32_t parentBone;
    std::uint8_t shadowEnabled;
    std::uint8_t additiveBlend;
    float opacity;
    std::uint8_t order;
    std::int32_t currentMaterial;
    std::uint8_t rowSelected;
};

AccessoryLiveScalars ReadAccessoryScalars(const mdl::AccessoryRecord& rec) noexcept {
    AccessoryLiveScalars out{};
    out.visible = rec.visible;
    std::memcpy(out.position, rec.position, sizeof(out.position));
    std::memcpy(out.rotation, rec.rotation, sizeof(out.rotation));
    out.scale = rec.scale;
    out.parentModel = rec.parentModel;
    out.parentBone = rec.parentBone;
    out.shadowEnabled = rec.shadowEnabled;
    out.additiveBlend = rec.additiveBlend;
    out.opacity = rec.opacity;
    out.order = rec.order;
    out.currentMaterial = rec.currentMaterial;
    out.rowSelected = rec.rowSelected;
    return out;
}

bool SameAccessoryScalars(const AccessoryLiveScalars& a, const AccessoryLiveScalars& b) noexcept {
    return a.visible == b.visible &&
        !std::memcmp(a.position, b.position, sizeof(a.position)) &&
        !std::memcmp(a.rotation, b.rotation, sizeof(a.rotation)) &&
        !std::memcmp(&a.scale, &b.scale, sizeof(a.scale)) &&
        a.parentModel == b.parentModel && a.parentBone == b.parentBone &&
        a.shadowEnabled == b.shadowEnabled && a.additiveBlend == b.additiveBlend &&
        !std::memcmp(&a.opacity, &b.opacity, sizeof(a.opacity)) &&
        a.order == b.order && a.currentMaterial == b.currentMaterial &&
        a.rowSelected == b.rowSelected;
}

bool ValidAccessoryScalars(const AccessoryLiveScalars& v, std::uint32_t materialCount) noexcept {
    if (v.visible > 1 || v.shadowEnabled > 1 || v.additiveBlend > 1 || v.rowSelected > 1 || v.parentModel < -1) return false;
    if (v.currentMaterial < -1 || (v.currentMaterial >= 0 && static_cast<std::uint32_t>(v.currentMaterial) >= materialCount))
        return false;
    for (float f : v.position) if (!std::isfinite(f)) return false;
    for (float f : v.rotation) if (!std::isfinite(f)) return false;
    return std::isfinite(v.scale) && std::isfinite(v.opacity) && v.opacity >= 0.0f && v.opacity <= 1.0f;
}

void WriteAccessoryScalars(mdl::AccessoryRecord& rec, const AccessoryLiveScalars& v) noexcept {
    rec.visible = v.visible;
    std::memcpy(rec.position, v.position, sizeof(rec.position));
    std::memcpy(rec.rotation, v.rotation, sizeof(rec.rotation));
    rec.scale = v.scale;
    rec.parentModel = v.parentModel;
    rec.parentBone = v.parentBone;
    rec.shadowEnabled = v.shadowEnabled;
    rec.additiveBlend = v.additiveBlend;
    rec.opacity = v.opacity;
    rec.order = v.order;
    rec.currentMaterial = v.currentMaterial;
    rec.rowSelected = v.rowSelected;
}

bool AccessoryEditableByte(size_t offset) noexcept {
    const auto inField = [offset](size_t start, size_t size) {
        return offset >= start && offset < start + size;
    };
    using R = mdl::AccessoryRecord;
    return inField(offsetof(R, visible), sizeof(R::visible)) ||
        inField(offsetof(R, position), sizeof(R::position)) ||
        inField(offsetof(R, rotation), sizeof(R::rotation)) ||
        inField(offsetof(R, scale), sizeof(R::scale)) ||
        inField(offsetof(R, parentModel), sizeof(R::parentModel)) ||
        inField(offsetof(R, parentBone), sizeof(R::parentBone)) ||
        inField(offsetof(R, shadowEnabled), sizeof(R::shadowEnabled)) ||
        inField(offsetof(R, additiveBlend), sizeof(R::additiveBlend)) ||
        inField(offsetof(R, opacity), sizeof(R::opacity)) ||
        inField(offsetof(R, order), sizeof(R::order)) ||
        inField(offsetof(R, currentMaterial), sizeof(R::currentMaterial)) ||
        inField(offsetof(R, rowSelected), sizeof(R::rowSelected));
}

struct LegacyAccessoryRecordChange final : HistoryChange, std::enable_shared_from_this<LegacyAccessoryRecordChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const int accSlot;
    const mdl::AccessoryRecord* const raw;
    const uint32_t materialCount;
    const AccessoryLiveScalars before, after;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyAccessoryRecordChange(MMDApp& a, SharedHistory& h, int s, const mdl::AccessoryRecord* r,
                                AccessoryLiveScalars b, AccessoryLiveScalars n, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), accSlot(s), raw(r),
          materialCount(r->materialCount), before(b), after(n), ordinary(normal) {}

    bool Structure() const noexcept {
        const auto* live = (accSlot >= 0 && accSlot < 255) ? app.AccessorySlot(accSlot) : nullptr;
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene && live == raw && live->materialCount == materialCount;
    }
    bool Current() const noexcept {
        if (!Structure()) return false;
        const auto cur = ReadAccessoryScalars(*app.AccessorySlot(accSlot));
        return SameAccessoryScalars(cur, applied ? after : before);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyAccessoryRecordChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyAccessoryRecordChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteAccessoryScalars(*source->app.AccessorySlot(source->accSlot),
                                  forward ? source->after : source->before);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanOrdinaryAccessoryRecord(MMDApp& app, SharedHistory& history,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = true) {
    int accSlot = -1;
    for (int i = 0; i < 255; ++i) {
        if (app.AccessorySlot(i) && reinterpret_cast<uintptr_t>(app.AccessorySlot(i)) == block.sourceIdentity) {
            accSlot = i;
            break;
        }
    }
    if (accSlot < 0) return MMS_E_STALE;
    using R = mdl::AccessoryRecord;
    const auto* live = app.AccessorySlot(accSlot);
    if (!live || block.elementBytes != sizeof(R) || block.snapshotCount != 1 ||
        block.sourceCapacityBytes != sizeof(R) || block.before.size() != sizeof(R) ||
        block.after.size() != sizeof(R))
        return MMS_E_STALE;
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            if (!AccessoryEditableByte(byte)) return MMS_E_UNSUPPORTED;
        }
    }
    const auto beforeRec = Load<R>(block.before, 0);
    const auto afterRec = Load<R>(block.after, 0);
    const auto before = ReadAccessoryScalars(beforeRec);
    const auto after = ReadAccessoryScalars(afterRec);
    if (!SameAccessoryScalars(ReadAccessoryScalars(*live), before)) return MMS_E_STALE;
    if (SameAccessoryScalars(before, after)) return MMS_OK;
    if (!ValidAccessoryScalars(after, live->materialCount)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyAccessoryRecordChange>(app, history, accSlot, live, before, after, ordinary);
    return MMS_OK;
}

struct EnvLiveScalars {
    float gravity[3];
    float gravityAccel;
    std::int32_t gravityNoise;
    std::uint8_t gravityNoiseEnabled;
    float shadowParam;
    std::int32_t shadowMode;
};

bool EnvScalarByte(size_t byte, LegacyMmdLayout layout) noexcept {
    const auto in = [byte, layout](size_t refOff, size_t size) {
        const size_t off = layout.Offset(refOff);
        return byte >= off && byte < off + size;
    };
    return in(0x9FCC4, 4) || in(0x9FCC8, 4) || in(0x9FCCC, 4) ||
        in(0x9FCD0, 4) || in(0x9FCD4, 4) || in(0xA1D68, 1) ||
        in(0xA1DCC, 4) || in(0xA1DD0, 4);
}

EnvLiveScalars ReadEnvScalars(MMDApp& app) noexcept {
    EnvLiveScalars out{};
    for (int i = 0; i < 3; ++i) out.gravity[i] = app.GravityDirection()[i];
    out.gravityAccel = app.GravityMagnitude();
    out.gravityNoise = app.GravityNoise();
    out.gravityNoiseEnabled = app.state.gravityNoiseEnabled;
    out.shadowParam = app.ShadowDistance();
    out.shadowMode = app.ShadowMode();
    return out;
}

EnvLiveScalars LoadEnvScalars(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    EnvLiveScalars out{};
    out.gravity[0] = Load<float>(bytes, layout.Offset(0x9FCC4));
    out.gravity[1] = Load<float>(bytes, layout.Offset(0x9FCC8));
    out.gravity[2] = Load<float>(bytes, layout.Offset(0x9FCCC));
    out.gravityAccel = Load<float>(bytes, layout.Offset(0x9FCD0));
    out.gravityNoise = Load<std::int32_t>(bytes, layout.Offset(0x9FCD4));
    out.gravityNoiseEnabled = Load<std::uint8_t>(bytes, layout.Offset(0xA1D68));
    out.shadowParam = Load<float>(bytes, layout.Offset(0xA1DCC));
    out.shadowMode = Load<std::int32_t>(bytes, layout.Offset(0xA1DD0));
    return out;
}

bool SameEnvScalars(const EnvLiveScalars& a, const EnvLiveScalars& b) noexcept {
    return !std::memcmp(a.gravity, b.gravity, sizeof(a.gravity)) &&
        !std::memcmp(&a.gravityAccel, &b.gravityAccel, sizeof(a.gravityAccel)) &&
        a.gravityNoise == b.gravityNoise && a.gravityNoiseEnabled == b.gravityNoiseEnabled &&
        !std::memcmp(&a.shadowParam, &b.shadowParam, sizeof(a.shadowParam)) &&
        a.shadowMode == b.shadowMode;
}

bool ValidEnvScalars(const EnvLiveScalars& v) noexcept {
    for (float f : v.gravity) if (!std::isfinite(f)) return false;
    return std::isfinite(v.gravityAccel) && std::isfinite(v.shadowParam) &&
        v.gravityNoiseEnabled <= 1 && v.shadowMode >= 0 && v.shadowMode <= 2;
}

void WriteEnvScalars(MMDApp& app, const EnvLiveScalars& v, uint32_t mask) noexcept {
    for (int i = 0; i < 3; ++i) if (mask & (1u << i)) app.GravityDirection()[i] = v.gravity[i];
    if (mask & (1u << 3)) app.GravityMagnitude() = v.gravityAccel;
    if (mask & (1u << 4)) app.GravityNoise() = v.gravityNoise;
    if (mask & (1u << 5)) app.state.gravityNoiseEnabled = v.gravityNoiseEnabled;
    if (mask & (1u << 6)) app.ShadowDistance() = v.shadowParam;
    if (mask & (1u << 7)) app.ShadowMode() = v.shadowMode;
}

struct LegacyEnvScalarChange final : HistoryChange, std::enable_shared_from_this<LegacyEnvScalarChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const EnvLiveScalars before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyEnvScalarChange(MMDApp& a, SharedHistory& h, EnvLiveScalars b, EnvLiveScalars n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        if (!Structure()) return false;
        const auto cur = ReadEnvScalars(app);
        const auto& exp = applied ? after : before;
        for (int i = 0; i < 3; ++i)
            if ((mask & (1u << i)) && std::memcmp(&cur.gravity[i], &exp.gravity[i], sizeof(float))) return false;
        if ((mask & (1u << 3)) && std::memcmp(&cur.gravityAccel, &exp.gravityAccel, sizeof(float))) return false;
        if ((mask & (1u << 4)) && cur.gravityNoise != exp.gravityNoise) return false;
        if ((mask & (1u << 5)) && cur.gravityNoiseEnabled != exp.gravityNoiseEnabled) return false;
        if ((mask & (1u << 6)) && std::memcmp(&cur.shadowParam, &exp.shadowParam, sizeof(float))) return false;
        if ((mask & (1u << 7)) && cur.shadowMode != exp.shadowMode) return false;
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyEnvScalarChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyEnvScalarChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteEnvScalars(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return (mask & 0x3Fu) != 0; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanEnvScalarBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const std::array<std::pair<size_t, size_t>, 8> fields{{
        {layout.Offset(0x9FCC4), 4}, {layout.Offset(0x9FCC8), 4}, {layout.Offset(0x9FCCC), 4},
        {layout.Offset(0x9FCD0), 4}, {layout.Offset(0x9FCD4), 4}, {layout.Offset(0xA1D68), 1},
        {layout.Offset(0xA1DCC), 4}, {layout.Offset(0xA1DD0), 4}
    }};
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            for (unsigned i = 0; i < fields.size(); ++i) {
                if (byte >= fields[i].first && byte < fields[i].first + fields[i].second) {
                    mask |= 1u << i;
                    break;
                }
            }
        }
    }
    if (!mask) return MMS_OK;
    const auto before = LoadEnvScalars(block.before, layout);
    const auto after = LoadEnvScalars(block.after, layout);
    const auto live = ReadEnvScalars(app);
    for (int i = 0; i < 3; ++i)
        if ((mask & (1u << i)) && std::memcmp(&live.gravity[i], &before.gravity[i], sizeof(float))) return MMS_E_STALE;
    if ((mask & (1u << 3)) && std::memcmp(&live.gravityAccel, &before.gravityAccel, sizeof(float))) return MMS_E_STALE;
    if ((mask & (1u << 4)) && live.gravityNoise != before.gravityNoise) return MMS_E_STALE;
    if ((mask & (1u << 5)) && live.gravityNoiseEnabled != before.gravityNoiseEnabled) return MMS_E_STALE;
    if ((mask & (1u << 6)) && std::memcmp(&live.shadowParam, &before.shadowParam, sizeof(float))) return MMS_E_STALE;
    if ((mask & (1u << 7)) && live.shadowMode != before.shadowMode) return MMS_E_STALE;
    if (!ValidEnvScalars(after)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyEnvScalarChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}

struct ModelLiveScalars {
    uint8_t characterTransparency;
    uint8_t visible;
    int32_t selectedBone;
    int32_t selectedMorphs[4];
    uint8_t additiveBlend;
    float edgeScale;
    uint8_t selfShadowEnabled;
    uint32_t displayKeyCursor;
    uint8_t displayTrackActive;
    int32_t searchCursor;
    uint8_t renderOrder;
    uint8_t updateOrder;
    int32_t configTrackRow;
    int32_t listRowCount;
    int32_t listScroll;
    uint32_t maxKeyframeFrame;
    uint32_t bankIndex;
    uint32_t snapshotHeadIndex;
    uint8_t undoEnabled;
    uint8_t redoEnabled;
    uint8_t englishModeCached;
    uint32_t currentMaterial;
    float footIkLegLength;
    float footIkScale;
    float footIkOffsetY;
    float footIkOffsetX;
    int32_t initialPoseCount;
    uint8_t openniVersionCode;
    uint32_t listSelectedBone;
    int32_t centerBoneIndex;
    int32_t displayFrameComboIndex;
};

ModelLiveScalars ReadModelScalars(const mdl::ModelRecord& rec) noexcept {
    ModelLiveScalars s{};
    s.characterTransparency = rec.displayState;
    s.visible = rec.loadComplete;
    s.selectedBone = rec.selectedBone;
    std::memcpy(s.selectedMorphs, rec.selectedMorphs, sizeof(s.selectedMorphs));
    s.additiveBlend = rec.postLoadFlag2;
    s.edgeScale = rec.edgeScale;
    s.selfShadowEnabled = rec.toonFlag;
    s.displayKeyCursor = rec.displayKeyCursor;
    s.displayTrackActive = rec.displayTrackActive;
    s.searchCursor = rec.searchCursor;
    s.renderOrder = rec.comboSelIndex;
    s.updateOrder = rec.comboSelIndex2;
    s.configTrackRow = rec.boneListSelLine;
    s.listRowCount = rec.boneListRows;
    s.listScroll = rec.boneListPos;
    s.maxKeyframeFrame = rec.maxFrame;
    s.bankIndex = rec.undoState[0];
    s.snapshotHeadIndex = rec.undoState[1];
    s.undoEnabled = rec.undoDirty;
    s.redoEnabled = rec.redoDirty;
    s.englishModeCached = rec.physicsFlags;
    s.currentMaterial = rec.toonShared;
    s.footIkLegLength = rec.lightDir[0];
    s.footIkScale = rec.lightDir[1];
    s.footIkOffsetY = rec.lightDir[2];
    s.footIkOffsetX = rec.legIkXOffset;
    s.initialPoseCount = rec.matMisc;
    s.openniVersionCode = rec.openniVersion;
    s.listSelectedBone = rec.displayRootBone;
    s.centerBoneIndex = rec.centerBone;
    s.displayFrameComboIndex = rec.frameRegistrationSelection;
    return s;
}

bool SameModelScalars(const ModelLiveScalars& a, const ModelLiveScalars& b) noexcept {
    return std::memcmp(&a, &b, sizeof(a)) == 0;
}

bool ValidModelScalars(const ModelLiveScalars& s, uint32_t boneCount, uint32_t morphCount) noexcept {
    if (s.characterTransparency > 1 || s.visible > 1 || s.additiveBlend > 1 || s.selfShadowEnabled > 1) return false;
    if (!std::isfinite(s.edgeScale) || s.edgeScale < 0.0f || s.edgeScale > 10.0f) return false;
    if (s.selectedBone < -1 || (s.selectedBone >= 0 && static_cast<uint32_t>(s.selectedBone) >= boneCount)) return false;
    for (int i = 0; i < 4; ++i) {
        if (s.selectedMorphs[i] < -1 || (s.selectedMorphs[i] >= 0 && static_cast<uint32_t>(s.selectedMorphs[i]) >= morphCount))
            return false;
    }
    if (s.displayTrackActive > 1 || s.undoEnabled > 1 || s.redoEnabled > 1 ||
        s.englishModeCached > 1) return false;
    if (s.searchCursor < 0 || s.searchCursor > 600000) return false;
    if (s.configTrackRow < -1 || s.listRowCount < 0 || s.listScroll < 0) return false;
    if (s.bankIndex >= 30 || s.snapshotHeadIndex >= 30) return false;
    if (!std::isfinite(s.footIkLegLength) || !std::isfinite(s.footIkScale) ||
        !std::isfinite(s.footIkOffsetY) || !std::isfinite(s.footIkOffsetX)) return false;
    if (s.initialPoseCount < 0 || s.initialPoseCount > 12599) return false;
    if (s.centerBoneIndex < -1 || s.displayFrameComboIndex < -1) return false;
    return true;
}

void WriteModelScalars(mdl::ModelRecord& rec, const ModelLiveScalars& s) noexcept {
    rec.displayState = s.characterTransparency;
    rec.loadComplete = s.visible;
    rec.selectedBone = s.selectedBone;
    std::memcpy(rec.selectedMorphs, s.selectedMorphs, sizeof(rec.selectedMorphs));
    rec.postLoadFlag2 = s.additiveBlend;
    rec.edgeScale = s.edgeScale;
    rec.toonFlag = s.selfShadowEnabled;
    rec.displayKeyCursor = s.displayKeyCursor;
    rec.displayTrackActive = s.displayTrackActive;
    rec.searchCursor = s.searchCursor;
    rec.comboSelIndex = s.renderOrder;
    rec.comboSelIndex2 = s.updateOrder;
    rec.boneListSelLine = s.configTrackRow;
    rec.boneListRows = s.listRowCount;
    rec.boneListPos = s.listScroll;
    rec.maxFrame = s.maxKeyframeFrame;
    rec.undoState[0] = s.bankIndex;
    rec.undoState[1] = s.snapshotHeadIndex;
    rec.undoDirty = s.undoEnabled;
    rec.redoDirty = s.redoEnabled;
    rec.physicsFlags = s.englishModeCached;
    rec.toonShared = s.currentMaterial;
    rec.lightDir[0] = s.footIkLegLength;
    rec.lightDir[1] = s.footIkScale;
    rec.lightDir[2] = s.footIkOffsetY;
    rec.legIkXOffset = s.footIkOffsetX;
    rec.matMisc = s.initialPoseCount;
    rec.openniVersion = s.openniVersionCode;
    rec.displayRootBone = s.listSelectedBone;
    rec.centerBone = s.centerBoneIndex;
    rec.frameRegistrationSelection = s.displayFrameComboIndex;
}

bool ModelEditableByte(size_t byte) noexcept {
    using M = mdl::ModelRecord;
    auto in = [byte](size_t off, size_t sz) noexcept { return byte >= off && byte < off + sz; };
    return in(offsetof(M, displayState), sizeof(M::displayState)) ||
           in(offsetof(M, loadComplete), sizeof(M::loadComplete)) ||
           in(offsetof(M, selectedBone), sizeof(M::selectedBone)) ||
           in(offsetof(M, selectedMorphs), sizeof(M::selectedMorphs)) ||
           in(offsetof(M, postLoadFlag2), sizeof(M::postLoadFlag2)) ||
           in(offsetof(M, edgeScale), sizeof(M::edgeScale)) ||
           in(offsetof(M, toonFlag), sizeof(M::toonFlag)) ||
           in(offsetof(M, displayKeyCursor), sizeof(M::displayKeyCursor)) ||
           in(offsetof(M, displayTrackActive), sizeof(M::displayTrackActive)) ||
           in(offsetof(M, searchCursor), sizeof(M::searchCursor)) ||
           in(offsetof(M, comboSelIndex), sizeof(M::comboSelIndex)) ||
           in(offsetof(M, comboSelIndex2), sizeof(M::comboSelIndex2)) ||
           in(offsetof(M, boneListSelLine), sizeof(M::boneListSelLine)) ||
           in(offsetof(M, boneListRows), sizeof(M::boneListRows)) ||
           in(offsetof(M, boneListPos), sizeof(M::boneListPos)) ||
           in(offsetof(M, maxFrame), sizeof(M::maxFrame)) ||
           in(offsetof(M, undoState), sizeof(M::undoState)) ||
           in(offsetof(M, undoDirty), sizeof(M::undoDirty)) ||
           in(offsetof(M, redoDirty), sizeof(M::redoDirty)) ||
           in(offsetof(M, physicsFlags), sizeof(M::physicsFlags)) ||
           in(offsetof(M, toonShared), sizeof(M::toonShared)) ||
           in(offsetof(M, lightDir), sizeof(M::lightDir)) ||
           in(offsetof(M, legIkXOffset), sizeof(M::legIkXOffset)) ||
           in(offsetof(M, matMisc), sizeof(M::matMisc)) ||
           in(offsetof(M, openniVersion), sizeof(M::openniVersion)) ||
           in(offsetof(M, displayRootBone), sizeof(M::displayRootBone)) ||
           in(offsetof(M, centerBone), sizeof(M::centerBone)) ||
           in(offsetof(M, frameRegistrationSelection), sizeof(M::frameRegistrationSelection));
}

struct LegacyModelRecordChange final : HistoryChange, std::enable_shared_from_this<LegacyModelRecordChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const int modelSlot;
    const mdl::ModelRecord* const raw;
    const uint32_t boneCount;
    const uint32_t morphCount;
    const ModelLiveScalars before, after;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyModelRecordChange(MMDApp& a, SharedHistory& h, int s, const mdl::ModelRecord* r,
                            ModelLiveScalars b, ModelLiveScalars n, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), modelSlot(s), raw(r),
          boneCount(r->boneCount), morphCount(r->morphCount), before(b), after(n), ordinary(normal) {}

    bool Structure() const noexcept {
        auto* slotPtr = (modelSlot >= 0 && modelSlot < static_cast<int>(kModelSlotCount)) ? app.ModelSlot(modelSlot) : nullptr;
        const auto* live = slotPtr ? mdl::Mdl(slotPtr) : nullptr;
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene && live == raw &&
            live->boneCount == boneCount && live->morphCount == morphCount;
    }
    bool Current() const noexcept {
        if (!Structure()) return false;
        const auto cur = ReadModelScalars(*mdl::Mdl(app.ModelSlot(modelSlot)));
        return SameModelScalars(cur, applied ? after : before);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyModelRecordChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyModelRecordChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteModelScalars(*mdl::Mdl(source->app.ModelSlot(source->modelSlot)),
                              forward ? source->after : source->before);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanOrdinaryModelRecord(MMDApp& app, SharedHistory& history,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = true) {
    if (!block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    int modelSlot = -1;
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        if (auto* p = app.ModelSlot(static_cast<int>(i)); p && reinterpret_cast<uintptr_t>(mdl::Mdl(p)) == block.sourceIdentity) {
            modelSlot = static_cast<int>(i);
            break;
        }
    }
    if (modelSlot < 0) return MMS_E_STALE;
    using M = mdl::ModelRecord;
    const auto* live = mdl::Mdl(app.ModelSlot(modelSlot));
    if (!live || block.elementBytes != sizeof(M) || block.snapshotCount != 1 ||
        block.sourceCapacityBytes != sizeof(M) || block.before.size() != sizeof(M) ||
        block.after.size() != sizeof(M))
        return MMS_E_STALE;
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            if (!ModelEditableByte(byte)) return MMS_E_UNSUPPORTED;
        }
    }
    const auto before = ReadModelScalars(*reinterpret_cast<const M*>(block.before.data()));
    const auto after = ReadModelScalars(*reinterpret_cast<const M*>(block.after.data()));
    if (!SameModelScalars(ReadModelScalars(*live), before)) return MMS_E_STALE;
    if (SameModelScalars(before, after)) return MMS_OK;
    if (!ValidModelScalars(after, live->boneCount, live->morphCount)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyModelRecordChange>(app, history, modelSlot, live, before, after, ordinary);
    return MMS_OK;
}

struct ViewToggleScalars {
    uint8_t flags[17];
    float fps;
    int32_t outlineColor[3];
};

constexpr std::array<size_t, 17> kViewToggleFlagOffsets{{
    0x00355, 0x00356, 0x00379, 0x0037A, 0x013E8,
    0x9FA72, 0x9FCA0, 0x9FCA1, 0x9FCA2, 0xA10F8,
    0xA1104, 0xA1105, 0xA1106, 0xA1107, 0xA1154,
    0xA1D50, 0xA1DC8
}};

std::array<std::pair<size_t, size_t>, 21> ViewToggleFieldRanges(LegacyMmdLayout layout) noexcept {
    std::array<std::pair<size_t, size_t>, 21> out{};
    for (size_t i = 0; i < 17; ++i) out[i] = {layout.Offset(kViewToggleFlagOffsets[i]), 1};
    out[17] = {layout.Offset(0xA1904), sizeof(float)};
    out[18] = {layout.Offset(offsetof(MMDAppState, modelOutlineColorRed)), sizeof(int32_t)};
    out[19] = {layout.Offset(offsetof(MMDAppState, modelOutlineColorGreen)), sizeof(int32_t)};
    out[20] = {layout.Offset(offsetof(MMDAppState, modelOutlineColorBlue)), sizeof(int32_t)};
    return out;
}

bool ViewToggleByte(size_t byte, LegacyMmdLayout layout) noexcept {
    const auto fields = ViewToggleFieldRanges(layout);
    for (const auto& [off, sz] : fields) {
        if (byte >= off && byte < off + sz) return true;
    }
    return false;
}

ViewToggleScalars ReadViewToggleScalars(MMDApp& app) noexcept {
    ViewToggleScalars v{};
    v.flags[0] = app.state.groundGridEnabled ? 1 : 0;
    v.flags[1] = app.state.fpsOverlayEnabled ? 1 : 0;
    v.flags[2] = app.state.playbackLoopEnabled;
    v.flags[3] = app.state.playbackReturnsToStartFrame;
    v.flags[4] = app.state.groundShadowEnabled ? 1 : 0;
    v.flags[5] = app.state.characterTransparentMode ? 1 : 0;
    v.flags[6] = app.state.followCameraEnabled ? 1 : 0;
    v.flags[7] = app.state.playbackStartsAtCurrentFrame ? 1 : 0;
    v.flags[8] = app.state.projectedShadowBlendEnabled ? 1 : 0;
    v.flags[9] = app.state.selfShadowEnabled ? 1 : 0;
    v.flags[10] = app.state.blackBackgroundEnabled ? 1 : 0;
    v.flags[11] = app.state.modelNonDisplayMode ? 1 : 0;
    v.flags[12] = app.state.wavPlaysOnFrameMove ? 1 : 0;
    v.flags[13] = app.state.floorVisible ? 1 : 0;
    v.flags[14] = app.state.wireframeRenderingEnabled ? 1 : 0;
    v.flags[15] = app.state.rigidBodyDisplayEnabled ? 1 : 0;
    v.flags[16] = app.state.selfShadowCompositionEnabled ? 1 : 0;
    v.fps = app.state.fpsLimit;
    v.outlineColor[0] = app.state.modelOutlineColorRed;
    v.outlineColor[1] = app.state.modelOutlineColorGreen;
    v.outlineColor[2] = app.state.modelOutlineColorBlue;
    return v;
}

ViewToggleScalars LoadViewToggleScalars(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    ViewToggleScalars v{};
    const auto fields = ViewToggleFieldRanges(layout);
    for (size_t i = 0; i < 17; ++i) v.flags[i] = Load<uint8_t>(bytes, fields[i].first);
    v.fps = Load<float>(bytes, fields[17].first);
    for (int c = 0; c < 3; ++c) v.outlineColor[c] = Load<int32_t>(bytes, fields[18 + c].first);
    return v;
}

bool SameViewToggleMasked(const ViewToggleScalars& a, const ViewToggleScalars& b, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 17; ++i)
        if ((mask & (1u << i)) && a.flags[i] != b.flags[i]) return false;
    if ((mask & (1u << 17)) && std::memcmp(&a.fps, &b.fps, sizeof(float))) return false;
    for (unsigned c = 0; c < 3; ++c)
        if ((mask & (1u << (18 + c))) && a.outlineColor[c] != b.outlineColor[c]) return false;
    return true;
}

bool ValidViewToggleScalars(const ViewToggleScalars& v, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 17; ++i)
        if ((mask & (1u << i)) && v.flags[i] > 1) return false;
    if ((mask & (1u << 17)) && (!std::isfinite(v.fps) || v.fps <= 0.0f || v.fps > 1000.0f)) return false;
    for (unsigned c = 0; c < 3; ++c)
        if ((mask & (1u << (18 + c))) && (v.outlineColor[c] < 0 || v.outlineColor[c] > 255)) return false;
    return true;
}

void WriteViewToggleScalars(MMDApp& app, const ViewToggleScalars& v, uint32_t mask) noexcept {
    if (mask & (1u << 0)) app.state.groundGridEnabled = v.flags[0];
    if (mask & (1u << 1)) app.state.fpsOverlayEnabled = v.flags[1];
    if (mask & (1u << 2)) app.state.playbackLoopEnabled = v.flags[2];
    if (mask & (1u << 3)) app.state.playbackReturnsToStartFrame = v.flags[3];
    if (mask & (1u << 4)) app.state.groundShadowEnabled = v.flags[4];
    if (mask & (1u << 5)) app.state.characterTransparentMode = v.flags[5];
    if (mask & (1u << 6)) app.state.followCameraEnabled = v.flags[6];
    if (mask & (1u << 7)) app.state.playbackStartsAtCurrentFrame = v.flags[7];
    if (mask & (1u << 8)) app.state.projectedShadowBlendEnabled = v.flags[8];
    if (mask & (1u << 9)) app.state.selfShadowEnabled = v.flags[9];
    if (mask & (1u << 10)) app.state.blackBackgroundEnabled = v.flags[10];
    if (mask & (1u << 11)) app.state.modelNonDisplayMode = v.flags[11];
    if (mask & (1u << 12)) app.state.wavPlaysOnFrameMove = v.flags[12];
    if (mask & (1u << 13)) app.state.floorVisible = v.flags[13];
    if (mask & (1u << 14)) app.state.wireframeRenderingEnabled = v.flags[14];
    if (mask & (1u << 15)) app.state.rigidBodyDisplayEnabled = v.flags[15];
    if (mask & (1u << 16)) app.state.selfShadowCompositionEnabled = v.flags[16];
    if (mask & (1u << 17)) app.state.fpsLimit = v.fps;
    if (mask & (1u << 18)) app.state.modelOutlineColorRed = v.outlineColor[0];
    if (mask & (1u << 19)) app.state.modelOutlineColorGreen = v.outlineColor[1];
    if (mask & (1u << 20)) app.state.modelOutlineColorBlue = v.outlineColor[2];
}

struct LegacyViewToggleChange final : HistoryChange, std::enable_shared_from_this<LegacyViewToggleChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const ViewToggleScalars before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyViewToggleChange(MMDApp& a, SharedHistory& h, ViewToggleScalars b, ViewToggleScalars n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameViewToggleMasked(ReadViewToggleScalars(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyViewToggleChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyViewToggleChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteViewToggleScalars(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanViewToggleBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto fields = ViewToggleFieldRanges(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            for (unsigned i = 0; i < fields.size(); ++i) {
                if (byte >= fields[i].first && byte < fields[i].first + fields[i].second) {
                    mask |= 1u << i;
                    break;
                }
            }
        }
    }
    if (!mask) return MMS_OK;
    const auto before = LoadViewToggleScalars(block.before, layout);
    const auto after = LoadViewToggleScalars(block.after, layout);
    if (!SameViewToggleMasked(ReadViewToggleScalars(app), before, mask)) return MMS_E_STALE;
    if (SameViewToggleMasked(before, after, mask)) return MMS_OK;
    if (!ValidViewToggleScalars(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyViewToggleChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}

struct SessionParamScalars {
    uint8_t flags[10];
    float floats[9];
    int32_t ints[8];
};

std::array<std::pair<size_t, size_t>, 27> SessionParamFieldRanges(LegacyMmdLayout layout) noexcept {
    return {{
        {layout.Offset(0x00329), 1}, {layout.Offset(0x0032A), 1}, {layout.Offset(0x0032B), 1},
        {layout.Offset(0x0032C), 1}, {layout.Offset(0x0032D), 1}, {layout.Offset(0x0032E), 1},
        {layout.Offset(0xA1B30), 1}, {layout.Offset(0xA1E0D), 1}, {layout.Offset(0xA54CC), 1},
        {layout.Offset(offsetof(MMDAppState, pictureBackgroundEnabled)), 1},
        {layout.Offset(0x9F548), sizeof(float)}, {layout.Offset(0x9F54C), sizeof(float)},
        {layout.Offset(0xA1908), sizeof(float)}, {layout.Offset(0xA190C), sizeof(float)},
        {layout.Offset(0xA1910), sizeof(float)}, {layout.Offset(0xA1B2C), sizeof(float)},
        {layout.Offset(0xA54D4), sizeof(float)},
        {layout.Offset(offsetof(MMDAppState, aviScale)), sizeof(float)},
        {layout.Offset(offsetof(MMDAppState, pictureScale)), sizeof(float)},
        {layout.Offset(0xA1B24), sizeof(int32_t)}, {layout.Offset(0xA1B28), sizeof(int32_t)},
        {layout.Offset(0xA1E10), sizeof(int32_t)}, {layout.Offset(0xA54D0), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, aviOffsetX)), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, aviOffsetY)), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, pictureOffsetX)), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, pictureOffsetY)), sizeof(int32_t)}
    }};
}

bool SessionParamByte(size_t byte, LegacyMmdLayout layout) noexcept {
    const auto fields = SessionParamFieldRanges(layout);
    for (const auto& [off, sz] : fields) {
        if (byte >= off && byte < off + sz) return true;
    }
    return false;
}

SessionParamScalars ReadSessionParamScalars(MMDApp& app) noexcept {
    SessionParamScalars s{};
    for (int i = 0; i < 6; ++i) s.flags[i] = app.state.optflag[i + 1] ? 1 : 0;
    s.flags[6] = app.state.aviIncludeWave ? 1 : 0;
    s.flags[7] = app.state.aviStereoOutput ? 1 : 0;
    s.flags[8] = app.state.frameVolumeControlEnabled ? 1 : 0;
    s.flags[9] = app.state.pictureBackgroundEnabled ? 1 : 0;
    s.floats[0] = app.state.playbackStartSeconds;
    s.floats[1] = app.state.playbackEndSeconds;
    s.floats[2] = app.state.modelOffsetX;
    s.floats[3] = app.state.modelOffsetY;
    s.floats[4] = app.state.modelOffsetZ;
    s.floats[5] = app.state.aviRecordFps;
    s.floats[6] = app.state.sidebarRatio;
    s.floats[7] = app.state.aviScale;
    s.floats[8] = app.state.pictureScale;
    s.ints[0] = app.state.aviRecordStartFrame;
    s.ints[1] = app.state.aviRecordEndFrame;
    s.ints[2] = app.state.aviStereoWidthMultiplier;
    s.ints[3] = app.state.frameNormalization;
    s.ints[4] = app.state.aviOffsetX;
    s.ints[5] = app.state.aviOffsetY;
    s.ints[6] = app.state.pictureOffsetX;
    s.ints[7] = app.state.pictureOffsetY;
    return s;
}

SessionParamScalars LoadSessionParamScalars(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    SessionParamScalars s{};
    const auto fields = SessionParamFieldRanges(layout);
    for (size_t i = 0; i < 10; ++i) s.flags[i] = Load<uint8_t>(bytes, fields[i].first);
    for (size_t i = 0; i < 9; ++i) s.floats[i] = Load<float>(bytes, fields[10 + i].first);
    for (size_t i = 0; i < 8; ++i) s.ints[i] = Load<int32_t>(bytes, fields[19 + i].first);
    return s;
}

bool SameSessionParamMasked(const SessionParamScalars& a, const SessionParamScalars& b, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 10; ++i)
        if ((mask & (1u << i)) && a.flags[i] != b.flags[i]) return false;
    for (unsigned i = 0; i < 9; ++i)
        if ((mask & (1u << (10 + i))) && std::memcmp(&a.floats[i], &b.floats[i], sizeof(float))) return false;
    for (unsigned i = 0; i < 8; ++i)
        if ((mask & (1u << (19 + i))) && a.ints[i] != b.ints[i]) return false;
    return true;
}

bool ValidSessionParamScalars(const SessionParamScalars& s, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 10; ++i)
        if ((mask & (1u << i)) && s.flags[i] > 1) return false;
    for (unsigned i = 0; i < 9; ++i) {
        if (!(mask & (1u << (10 + i)))) continue;
        const float v = s.floats[i];
        if (!std::isfinite(v)) return false;
        if ((i == 0 || i == 1) && v < 0.0f) return false;
        if (i == 5 && (v <= 0.0f || v > 1000.0f)) return false;
        if (i == 6 && (v < 0.0f || v > 1.0f)) return false;
        if ((i == 7 || i == 8) && (v <= 0.0f || v > 100.0f)) return false;
    }
    if ((mask & (1u << 19)) && s.ints[0] < 0) return false;
    if ((mask & (1u << 20)) && s.ints[1] < 0) return false;
    if ((mask & (1u << 21)) && (s.ints[2] < 0 || s.ints[2] > 4)) return false;
    if ((mask & (1u << 22)) && (s.ints[3] < 0 || s.ints[3] > 100)) return false;
    return true;
}

void WriteSessionParamScalars(MMDApp& app, const SessionParamScalars& s, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 6; ++i) if (mask & (1u << i)) app.state.optflag[i + 1] = s.flags[i];
    if (mask & (1u << 6)) app.state.aviIncludeWave = s.flags[6];
    if (mask & (1u << 7)) app.state.aviStereoOutput = s.flags[7];
    if (mask & (1u << 8)) app.state.frameVolumeControlEnabled = s.flags[8];
    if (mask & (1u << 9)) app.state.pictureBackgroundEnabled = s.flags[9];
    if (mask & (1u << 10)) app.state.playbackStartSeconds = s.floats[0];
    if (mask & (1u << 11)) app.state.playbackEndSeconds = s.floats[1];
    if (mask & (1u << 12)) app.state.modelOffsetX = s.floats[2];
    if (mask & (1u << 13)) app.state.modelOffsetY = s.floats[3];
    if (mask & (1u << 14)) app.state.modelOffsetZ = s.floats[4];
    if (mask & (1u << 15)) app.state.aviRecordFps = s.floats[5];
    if (mask & (1u << 16)) app.state.sidebarRatio = s.floats[6];
    if (mask & (1u << 17)) app.state.aviScale = s.floats[7];
    if (mask & (1u << 18)) app.state.pictureScale = s.floats[8];
    if (mask & (1u << 19)) app.state.aviRecordStartFrame = s.ints[0];
    if (mask & (1u << 20)) app.state.aviRecordEndFrame = s.ints[1];
    if (mask & (1u << 21)) app.state.aviStereoWidthMultiplier = s.ints[2];
    if (mask & (1u << 22)) app.state.frameNormalization = s.ints[3];
    if (mask & (1u << 23)) app.state.aviOffsetX = s.ints[4];
    if (mask & (1u << 24)) app.state.aviOffsetY = s.ints[5];
    if (mask & (1u << 25)) app.state.pictureOffsetX = s.ints[6];
    if (mask & (1u << 26)) app.state.pictureOffsetY = s.ints[7];
}

struct LegacySessionParamChange final : HistoryChange, std::enable_shared_from_this<LegacySessionParamChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const SessionParamScalars before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacySessionParamChange(MMDApp& a, SharedHistory& h, SessionParamScalars b, SessionParamScalars n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameSessionParamMasked(ReadSessionParamScalars(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacySessionParamChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacySessionParamChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteSessionParamScalars(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanSessionParamBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto fields = SessionParamFieldRanges(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            for (unsigned i = 0; i < fields.size(); ++i) {
                if (byte >= fields[i].first && byte < fields[i].first + fields[i].second) {
                    mask |= 1u << i;
                    break;
                }
            }
        }
    }
    if (!mask) return MMS_OK;
    const auto before = LoadSessionParamScalars(block.before, layout);
    const auto after = LoadSessionParamScalars(block.after, layout);
    if (!SameSessionParamMasked(ReadSessionParamScalars(app), before, mask)) return MMS_E_STALE;
    if (SameSessionParamMasked(before, after, mask)) return MMS_OK;
    if (!ValidSessionParamScalars(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacySessionParamChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}

struct WorkspaceParamScalars {
    uint8_t flags[5];
    float floats[5];
    int32_t ints[11];
};

std::array<std::pair<size_t, size_t>, 21> WorkspaceParamFieldRanges(LegacyMmdLayout layout) noexcept {
    return {{
        {layout.Offset(0x00378), 1}, {layout.Offset(0xA1B90), 1},
        {layout.Offset(offsetof(MMDAppState, aviUsesThirtyFpsTiming)), 1},
        {layout.Offset(0xA1679), 1}, {layout.Offset(0xA15D9), 1},
        {layout.Offset(0x00340), sizeof(float)}, {layout.Offset(0x00344), sizeof(float)},
        {layout.Offset(0xA1498), sizeof(float)}, {layout.Offset(0xA149C), sizeof(float)},
        {layout.Offset(0xA14A0), sizeof(float)},
        {layout.Offset(0xA18F8), sizeof(int32_t)}, {layout.Offset(0xA18FC), sizeof(int32_t)},
        {layout.Offset(0xA16E8), sizeof(int32_t)}, {layout.Offset(0xA1DE8), sizeof(int32_t)},
        {layout.Offset(0xA1CA0), sizeof(int32_t)}, {layout.Offset(0xA1D48), sizeof(int32_t)},
        {layout.Offset(0x013EC), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, aviStreamStart)), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, aviStreamEnd)), sizeof(int32_t)},
        {layout.Offset(offsetof(MMDAppState, aviBackgroundSample)), sizeof(int32_t)},
        {layout.Offset(0xA167C), sizeof(int32_t)}
    }};
}

bool WorkspaceParamByte(size_t byte, LegacyMmdLayout layout) noexcept {
    const auto fields = WorkspaceParamFieldRanges(layout);
    for (const auto& [off, sz] : fields) {
        if (byte >= off && byte < off + sz) return true;
    }
    return false;
}

WorkspaceParamScalars ReadWorkspaceParamScalars(MMDApp& app) noexcept {
    WorkspaceParamScalars w{};
    w.flags[0] = app.state.cameraReferenceMode;
    w.flags[1] = app.state.englishUI ? 1 : 0;
    w.flags[2] = app.state.aviUsesThirtyFpsTiming ? 1 : 0;
    w.flags[3] = app.state.playbackAlwaysOnOffMode ? 1 : 0;
    w.flags[4] = app.state.viewDirty ? 1 : 0;
    w.floats[0] = app.state.viewOffsetX;
    w.floats[1] = app.state.viewOffsetY;
    w.floats[2] = app.state.eulerX;
    w.floats[3] = app.state.eulerY;
    w.floats[4] = app.state.eulerZ;
    w.ints[0] = app.state.renderW;
    w.ints[1] = app.state.renderH;
    w.ints[2] = app.state.sidebarWidth;
    w.ints[3] = app.state.separateWindowSidebarWidth;
    w.ints[4] = app.state.selectedRigidIndex;
    w.ints[5] = app.state.selectedJointIndex;
    w.ints[6] = app.state.aviBackgroundEnabled;
    w.ints[7] = app.state.aviStreamStart;
    w.ints[8] = app.state.aviStreamEnd;
    w.ints[9] = app.state.aviBackgroundSample;
    w.ints[10] = app.state.savedPlaybackPhysicsMode;
    return w;
}

WorkspaceParamScalars LoadWorkspaceParamScalars(const std::vector<unsigned char>& bytes, LegacyMmdLayout layout) noexcept {
    WorkspaceParamScalars w{};
    const auto fields = WorkspaceParamFieldRanges(layout);
    for (size_t i = 0; i < 5; ++i) w.flags[i] = Load<uint8_t>(bytes, fields[i].first);
    for (size_t i = 0; i < 5; ++i) w.floats[i] = Load<float>(bytes, fields[5 + i].first);
    for (size_t i = 0; i < 11; ++i) w.ints[i] = Load<int32_t>(bytes, fields[10 + i].first);
    return w;
}

bool SameWorkspaceParamMasked(const WorkspaceParamScalars& a, const WorkspaceParamScalars& b, uint32_t mask) noexcept {
    for (unsigned i = 0; i < 5; ++i)
        if ((mask & (1u << i)) && a.flags[i] != b.flags[i]) return false;
    for (unsigned i = 0; i < 5; ++i)
        if ((mask & (1u << (5 + i))) && std::memcmp(&a.floats[i], &b.floats[i], sizeof(float))) return false;
    for (unsigned i = 0; i < 11; ++i)
        if ((mask & (1u << (10 + i))) && a.ints[i] != b.ints[i]) return false;
    return true;
}

bool ValidWorkspaceParamScalars(const WorkspaceParamScalars& w, uint32_t mask) noexcept {
    if ((mask & (1u << 0)) && w.flags[0] > 2) return false;
    for (unsigned i = 1; i < 5; ++i)
        if ((mask & (1u << i)) && w.flags[i] > 1) return false;
    for (unsigned i = 0; i < 5; ++i)
        if ((mask & (1u << (5 + i))) && !std::isfinite(w.floats[i])) return false;
    if ((mask & (1u << 10)) && (w.ints[0] < 1 || w.ints[0] > 16384)) return false;
    if ((mask & (1u << 11)) && (w.ints[1] < 1 || w.ints[1] > 16384)) return false;
    if ((mask & (1u << 12)) && (w.ints[2] < 0 || w.ints[2] > 4096)) return false;
    if ((mask & (1u << 13)) && (w.ints[3] < 0 || w.ints[3] > 4096)) return false;
    if ((mask & (1u << 14)) && w.ints[4] < -1) return false;
    if ((mask & (1u << 15)) && w.ints[5] < -1) return false;
    if ((mask & (1u << 16)) && (w.ints[6] < 0 || w.ints[6] > 1)) return false;
    if ((mask & (1u << 17)) && w.ints[7] < 0) return false;
    if ((mask & (1u << 18)) && w.ints[8] < 0) return false;
    if ((mask & (1u << 19)) && w.ints[9] < 0) return false;
    if ((mask & (1u << 20)) && (w.ints[10] < 0 || w.ints[10] > 3)) return false;
    return true;
}

void WriteWorkspaceParamScalars(MMDApp& app, const WorkspaceParamScalars& w, uint32_t mask) noexcept {
    if (mask & (1u << 0)) app.state.cameraReferenceMode = w.flags[0];
    if (mask & (1u << 1)) app.state.englishUI = w.flags[1];
    if (mask & (1u << 2)) app.state.aviUsesThirtyFpsTiming = w.flags[2];
    if (mask & (1u << 3)) app.state.playbackAlwaysOnOffMode = w.flags[3];
    if (mask & (1u << 4)) app.state.viewDirty = w.flags[4];
    if (mask & (1u << 5)) app.state.viewOffsetX = w.floats[0];
    if (mask & (1u << 6)) app.state.viewOffsetY = w.floats[1];
    if (mask & (1u << 7)) app.state.eulerX = w.floats[2];
    if (mask & (1u << 8)) app.state.eulerY = w.floats[3];
    if (mask & (1u << 9)) app.state.eulerZ = w.floats[4];
    if (mask & (1u << 10)) app.state.renderW = w.ints[0];
    if (mask & (1u << 11)) app.state.renderH = w.ints[1];
    if (mask & (1u << 12)) app.state.sidebarWidth = w.ints[2];
    if (mask & (1u << 13)) app.state.separateWindowSidebarWidth = w.ints[3];
    if (mask & (1u << 14)) app.state.selectedRigidIndex = w.ints[4];
    if (mask & (1u << 15)) app.state.selectedJointIndex = w.ints[5];
    if (mask & (1u << 16)) app.state.aviBackgroundEnabled = w.ints[6];
    if (mask & (1u << 17)) app.state.aviStreamStart = w.ints[7];
    if (mask & (1u << 18)) app.state.aviStreamEnd = w.ints[8];
    if (mask & (1u << 19)) app.state.aviBackgroundSample = w.ints[9];
    if (mask & (1u << 20)) app.state.savedPlaybackPhysicsMode = w.ints[10];
}

struct LegacyWorkspaceParamChange final : HistoryChange, std::enable_shared_from_this<LegacyWorkspaceParamChange> {
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene;
    const WorkspaceParamScalars before, after;
    const uint32_t mask;
    const bool ordinary;
    uint64_t serial = 1;
    bool applied = false;

    LegacyWorkspaceParamChange(MMDApp& a, SharedHistory& h, WorkspaceParamScalars b, WorkspaceParamScalars n, uint32_t m, bool normal)
        : app(a), history(h), scene(a.SceneGeneration()), before(b), after(n), mask(m), ordinary(normal) {}

    bool Structure() const noexcept {
        return thread == GetCurrentThreadId() &&
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) == &history &&
            app.SceneGeneration() == scene;
    }
    bool Current() const noexcept {
        return Structure() && SameWorkspaceParamMasked(ReadWorkspaceParamScalars(app), applied ? after : before, mask);
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<LegacyWorkspaceParamChange> source;
        const bool forward;
        const uint64_t serial;
        bool consumed = false;
        Candidate(std::shared_ptr<LegacyWorkspaceParamChange> s, bool f)
            : source(std::move(s)), forward(f), serial(source->serial) {}
        bool IsCurrent() const noexcept override {
            return !consumed && source->serial == serial && source->applied != forward &&
                source->Current() && Ready(source->app, true);
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            consumed = true;
            WriteWorkspaceParamScalars(source->app, forward ? source->after : source->before, source->mask);
            source->applied = forward;
            ++source->serial;
        }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) noexcept override {
        out.reset();
        if (applied == forward || !Current() || !Ready(app, true)) return MMS_E_STALE;
        try {
            out = std::make_unique<Candidate>(this->shared_from_this(), forward);
            return MMS_OK;
        } catch (...) { return MMS_E_MEMORY; }
    }
    uint64_t RetainedBytes() const noexcept override { return sizeof(*this); }
    bool RequiresPhysicsReset() const noexcept override { return false; }
    HistoryEffects Effects() const noexcept override { return HistoryEffects::All; }
};

MmsResult PlanWorkspaceParamBlock(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view,
        const LegacySceneMemoryEdits::Block& block, std::shared_ptr<HistoryChange>& out, bool ordinary = false) {
    if (block.allocationIndex || !block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
    if (block.sourceIdentity != reinterpret_cast<uintptr_t>(&app.state) || !block.storageType ||
        *block.storageType != typeid(MMDAppState) || block.snapshotCount != 1 ||
        block.elementBytes != sizeof(MMDAppState) || block.sourceCapacityBytes != sizeof(MMDAppState) ||
        block.before.size() != sizeof(MMDAppState) || block.after.size() != sizeof(MMDAppState))
        return MMS_E_STALE;
    const auto layout = view->Layout();
    const auto fields = WorkspaceParamFieldRanges(layout);
    uint32_t mask = 0;
    for (const auto& span : block.changed) {
        for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte) {
            for (unsigned i = 0; i < fields.size(); ++i) {
                if (byte >= fields[i].first && byte < fields[i].first + fields[i].second) {
                    mask |= 1u << i;
                    break;
                }
            }
        }
    }
    if (!mask) return MMS_OK;
    const auto before = LoadWorkspaceParamScalars(block.before, layout);
    const auto after = LoadWorkspaceParamScalars(block.after, layout);
    if (!SameWorkspaceParamMasked(ReadWorkspaceParamScalars(app), before, mask)) return MMS_E_STALE;
    if (SameWorkspaceParamMasked(before, after, mask)) return MMS_OK;
    if (!ValidWorkspaceParamScalars(after, mask)) return MMS_E_ARGUMENT;
    out = std::make_shared<LegacyWorkspaceParamChange>(app, history, before, after, mask, ordinary);
    return MMS_OK;
}
