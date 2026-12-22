// The reference header treats morph_data as opaque rows. Decode only the
// weight in the private projection. Each live weight has a single owner.
static_assert(sizeof(mdl::MorphRecord) == 0xC0);
MmsResult CheckMorphStorage(MMDApp& app, unsigned slot, const mdl::ModelRecord& model) noexcept {
    if (!model.morphCount) return MMS_OK;
    if (!model.morphs) return MMS_E_STALE;
    const auto start = reinterpret_cast<uintptr_t>(model.morphs);
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        if (i == slot) continue;
        const auto* other = mdl::Mdl(app.ModelSlot(i));
        if (!other || !other->morphCount || !other->morphs) continue;
        const auto base = reinterpret_cast<uintptr_t>(other->morphs);
        if (start <= base ? base - start < model.morphCount * sizeof(mdl::MorphRecord)
                          : start - base < other->morphCount * sizeof(mdl::MorphRecord))
            return MMS_E_UNSUPPORTED;
    }
    return MMS_OK;
}
struct MorphChange final : HistoryChange, std::enable_shared_from_this<MorphChange> {
    struct Delta { unsigned index; float before, after; };
    struct Model {
        unsigned slot;
        unsigned char* raw;
        mdl::MorphRecord* table;
        unsigned count;
        uint64_t keys, sourceGeneration;
        std::shared_ptr<RetainedSceneObject> owner;
        std::vector<mdl::MorphRecord> metadata;
        std::vector<Delta> deltas;
        Model(MMDApp& app, unsigned s, uint64_t generation) : slot(s), raw(app.ModelSlot(s)), table(mdl::Mdl(raw)->morphs),
            count(mdl::Mdl(raw)->morphCount), keys(mdl::MorphKeyPoolIdentity(mdl::Mdl(raw)->morphKeys)),
            sourceGeneration(generation), owner(RetainSceneObject(app, MMS_OBJECT_MODEL, s)), metadata(count) {
            std::memcpy(metadata.data(), table, count * sizeof(*table));
            for (auto& row : metadata) row.value = 0;
        }
        bool Current(MMDApp& app) const noexcept {
            if (app.ModelSlot(slot) != raw || !owner || !owner->Present() || !SceneObjectPresent(raw, owner->Id())) return false;
            const auto& m = *mdl::Mdl(raw);
            if (m.morphs != table || m.morphCount != count || !keys || mdl::MorphKeyPoolIdentity(m.morphKeys) != keys ||
                CheckMorphStorage(app, slot, m)) return false;
            for (unsigned i = 0; i < count; ++i) {
                mdl::MorphRecord row; std::memcpy(&row, table + i, sizeof(row)); row.value = 0;
                if (std::memcmp(&row, metadata.data() + i, sizeof(row))) return false;
            }
            return true;
        }
    };
    MMDApp& app;
    SharedHistory& history;
    const DWORD thread = GetCurrentThreadId();
    const uint64_t scene, revision, binding, journalRevision;
    const int frame;
    const bool ordinary;
    std::vector<Model> models;
    std::weak_ptr<LegacySceneMemoryView> view;
    std::weak_ptr<const LegacySceneMemoryEdits> edits;
    uint64_t serial = 1;
    bool published = false, applied = false;
    MorphChange(MMDApp& a, SharedHistory& h, uint64_t journal,
        const std::shared_ptr<LegacySceneMemoryView>& v, const std::shared_ptr<const LegacySceneMemoryEdits>& e,
        bool normal = false)
        : app(a), history(h), scene(a.SceneGeneration()), revision(a.SceneRevision()), binding(BoundNativePoseGeneration(&a)),
          journalRevision(journal), frame(a.CurrentFrame()), ordinary(normal), view(v), edits(e) {}
    bool Structure() const noexcept {
        if (thread != GetCurrentThreadId() ||
            (ordinary ? NativeHistory(&app) : BoundNativePoseHistory(&app)) != &history ||
            app.SceneGeneration() != scene) return false;
        for (const auto& m : models) if (!m.Current(app)) return false;
        return true;
    }
    bool InitialCurrent() const noexcept {
        uint64_t current = 0;
        if (!Structure() || app.SceneRevision() != revision || app.CurrentFrame() != frame ||
            BoundNativePoseGeneration(&app) != binding || history.Revision(current) != MMS_OK || current != journalRevision) return false;
        for (const auto& m : models) {
            if (!BoneOwnerCurrent(app, m.slot, {m.owner->Id(), m.sourceGeneration})) return false;
            for (const auto& d : m.deltas)
                if (std::memcmp(&m.table[d.index].value, &d.before, sizeof(float))) return false;
        }
        return true;
    }
    struct Candidate final : PreparedHistoryChange {
        std::shared_ptr<MorphChange> source;
        std::shared_ptr<LegacySceneMemoryView> view;
        std::shared_ptr<const LegacySceneMemoryEdits> edits;
        const bool forward;
        const uint64_t serial, binding;
        const int frame;
        std::vector<float> expected;
        mutable resource_budget::Collector resources;
        uint64_t bytes = 0;
        bool consumed = false;
        Candidate(std::shared_ptr<MorphChange> s, bool f) : source(std::move(s)), forward(f), serial(source->serial),
            binding(BoundNativePoseGeneration(&source->app)), frame(source->app.CurrentFrame()) {
            if (!source->published && !source->ordinary) { view = source->view.lock(); edits = source->edits.lock(); }
            for (const auto& m : source->models) for (const auto& d : m.deltas) expected.push_back(m.table[d.index].value);
        }
        bool IsCurrent() const noexcept override {
            if (consumed || source->serial != serial || source->applied == forward || !source->Structure() ||
                !Ready(source->app, source->published) || BoundNativePoseGeneration(&source->app) != binding ||
                source->app.CurrentFrame() != frame) return false;
            size_t index = 0;
            for (const auto& m : source->models) {
                if (!m.owner->CoversBookkeeping(resources)) return false;
                for (const auto& d : m.deltas)
                    if (std::memcmp(&m.table[d.index].value, &expected[index++], sizeof(float))) return false;
            }
            if (source->published) return true;
            if (!source->InitialCurrent()) return false;
            if (source->ordinary) return true;
            try {
                if (!view || !edits || !view->IsCurrent(*edits)) return false;
                for (const auto& m : source->models) if (!view->MorphSourceCurrent(m.slot, *mdl::Mdl(m.raw), m.keys)) return false;
                return true;
            } catch (...) { return false; }
        }
        void Publish() noexcept override {
            if (!IsCurrent()) std::terminate();
            for (const auto& m : source->models) for (const auto& d : m.deltas) m.table[d.index].value = forward ? d.after : d.before;
            source->applied = forward; source->published = true; ++source->serial; consumed = true;
        }
        bool TargetRetainedBytes(uint64_t& out) const noexcept override { out = bytes; return true; }
    };
    MmsResult Prepare(bool forward, std::unique_ptr<PreparedHistoryChange>& out) override {
        out.reset(); return Boundary([&]() -> MmsResult {
            if (!Structure() || forward == applied || (!published && !InitialCurrent())) return MMS_E_STALE;
            if (!Ready(app, published)) return MMS_E_BUSY;
            if (serial == UINT64_MAX) return MMS_E_NOT_READY;
            auto next = std::make_unique<Candidate>(shared_from_this(), forward);
            for (float value : next->expected) if (!std::isfinite(value)) return MMS_E_ARGUMENT;
            for (const auto& m : models) if (auto result = m.owner->MeasureBookkeeping(next->resources)) return result;
            if (!next->resources.Result().Complete()) return MMS_E_NOT_READY;
            next->bytes = resource_budget::Collector::Sum(RetainedBytes(), next->resources.Result().totalBytes);
            if (!next->IsCurrent()) return MMS_E_STALE;
            out = std::move(next); return MMS_OK;
        });
    }
    uint64_t RetainedBytes() const noexcept override {
        uint64_t bytes = sizeof(*this) + sizeof(LegacySceneMemoryView) + sizeof(LegacySceneMemoryEdits) + 12 * sizeof(void*);
        bytes = resource_budget::Collector::Sum(bytes, models.capacity() * sizeof(Model));
        for (const auto& m : models) {
            bytes = resource_budget::Collector::Sum(bytes, m.metadata.capacity() * sizeof(mdl::MorphRecord));
            bytes = resource_budget::Collector::Sum(bytes, m.deltas.capacity() * sizeof(Delta));
        }
        return bytes;
    }
    bool RequiresPhysicsReset() const noexcept override { return false; }
};
MmsResult PlanMorphBlocks(MMDApp& app, SharedHistory& history,
        const std::shared_ptr<LegacySceneMemoryView>& view, const std::shared_ptr<const LegacySceneMemoryEdits>& edits,
        std::shared_ptr<HistoryChange>& out) {
    std::shared_ptr<MorphChange> change;
    for (const auto& block : edits->Blocks()) {
        if (!block.storageType || *block.storageType != typeid(mdl::MorphRecord)) continue;
        if (!block.changedPointers.empty()) return MMS_E_UNSUPPORTED;
        MmsLocalMorphViewV1 sample{};
        if (!view->MorphBlockOwner(block,sample) || !BoneOwnerCurrent(app,sample.modelSlot,sample.object))
            return MMS_E_STALE;
        const auto slot = sample.modelSlot;
        const auto& m = *mdl::Mdl(app.ModelSlot(slot));
        if (auto result = CheckMorphStorage(app,slot,m)) return result;
        const size_t value = offsetof(mdl::MorphRecord, value);
        const size_t stride = sizeof(mdl::MorphRecord), bytes = m.morphCount * stride;
        if (!m.morphCount || block.elementBytes != stride || block.snapshotCount != m.morphCount ||
            block.sourceCapacityBytes != bytes || block.before.size() != bytes || block.after.size() != bytes) return MMS_E_STALE;
        for (const auto& span : block.changed) for (size_t byte = span.offset; byte < span.offset + span.bytes; ++byte)
            if (byte % stride < value || byte % stride >= value + sizeof(float)) return MMS_E_UNSUPPORTED;
        if (!view->MorphSourceCurrent(slot, m, mdl::MorphKeyPoolIdentity(m.morphKeys))) return MMS_E_STALE;
        if (!change) {
            uint64_t revision = 0; if (auto result = history.Revision(revision)) return result;
            change = std::make_shared<MorphChange>(app, history, revision, view, edits, false);
        }
        change->models.emplace_back(app, slot, sample.object.generation);
        auto& target = change->models.back();
        for (unsigned i = 0; i < m.morphCount; ++i) {
            const float before = Load<float>(block.before, i * stride + value), after = Load<float>(block.after, i * stride + value);
            if (!std::isfinite(before) || !std::isfinite(after)) return MMS_E_ARGUMENT;
            if (std::memcmp(&before, &after, sizeof(float))) target.deltas.push_back({i, before, after});
        }
    }
    if (change && !change->InitialCurrent()) return MMS_E_STALE;
    out = std::move(change); return MMS_OK;
}
