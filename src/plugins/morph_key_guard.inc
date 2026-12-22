// Only the registered-key path owns explicit membership and selection changes.
// Key history keeps native bytes private, including stale bytes in a free slot.
struct RegisteredMorphEdit {
    struct Member {
        unsigned track;
        bool inserted, removed, mark;
    };
    std::vector<Member> members;
    unsigned char physicsMode;
    bool data = false;

    template<class Read>
    bool ValidTarget(const std::vector<Patch>& patches, const Owners& current,
                     unsigned count, size_t capacity, bool forward, Read read) const {
        Owners target;
        TrackChains(count,capacity,read,target);
        auto expected = current.size();
        for (size_t i = 0; i < patches.size(); ++i) {
            const auto slot = patches[i].slot;
            const auto& m = members[i];
            const bool insert = forward ? m.inserted : m.removed;
            const bool remove = forward ? m.removed : m.inserted;
            const auto a = current.find(slot);
            const auto b = target.find(slot);
            if (insert != (a == current.end()) || remove != (b == target.end()) ||
                (!insert && a->second != m.track) || (!remove && b->second != m.track)) return false;
            if (insert) ++expected;
            if (remove) --expected;
        }
        if (expected != target.size()) return false;
        // A relink cannot implicitly detach, adopt or transfer an unlisted slot.
        auto patch = patches.begin();
        for (const auto& [slot,track] : current) {
            while (patch != patches.end() && patch->slot < slot) ++patch;
            if (patch != patches.end() && patch->slot == slot) continue;
            const auto found = target.find(slot);
            if (found == target.end() || found->second != track) return false;
        }
        return true;
    }
};

bool IsolatedMorphStorage(MMDApp& app, unsigned slot) noexcept {
    struct Span {
        const void* base;
        size_t bytes;
        bool overlaps(Span other) const noexcept {
            if (!base || !other.base || !bytes || !other.bytes) return false;
            const auto a = reinterpret_cast<uintptr_t>(base), b = reinterpret_cast<uintptr_t>(other.base);
            return a <= b ? b-a < bytes : a-b < other.bytes;
        }
    };
    const auto spans = [](const mdl::ModelRecord& m) {
        const size_t count = m.morphCount;
        const auto capacity = mdl::MorphKeyPoolIdentity(m.morphKeys) ? mdl::MorphKeyCapacity(m.morphKeys) : count;
        return std::array<Span,4>{{
            {m.morphKeys,capacity * sizeof(mdl::MorphKey)}, {m.morphs,count * sizeof(mdl::MorphRecord)},
            {m.morphKeyCursors,count * sizeof(uint32_t)}, {m.morphTrackActive,count}}};
    };
    const auto owned = spans(*mdl::Mdl(app.ModelSlot(slot)));
    for (size_t i = 0; i < owned.size(); ++i)
        for (size_t j = 0; j < i; ++j) if (owned[i].overlaps(owned[j])) return false;
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        const auto* model = mdl::Mdl(app.ModelSlot(i));
        if (!model) continue;
        const auto other = i == slot ? owned : spans(*model);
        const auto bones = mdl::BoneKeyPoolIdentity(model->boneKeys) ? mdl::BoneKeyCapacity(*model) : model->boneCount;
        for (auto part : owned) {
            if (i != slot) for (auto span : other) if (part.overlaps(span)) return false;
            if (part.overlaps({model->boneTable,model->boneCount * sizeof(mdl::BoneRecord)}) ||
                part.overlaps({model->boneKeys,bones * sizeof(mdl::BoneKey)}) ||
                part.overlaps({model->bonePhysicsState,model->boneCount}) ||
                part.overlaps({model->boneSelection,model->boneCount})) return false;
        }
    }
    return true;
}
