// The caller has verified the public model sample. Keep only owned native
// deltas and stable identities past this call. Never borrow the plugin rows.
MmsResult PlanMorphKeyPayload(MMDApp& app, SharedHistory& history, const MmsMorphKeyModelEditV1& input,
    std::shared_ptr<HistoryChange>& out, uint32_t& maximum, const MmsPoseModelEditV1* pose) noexcept {
    out.reset();
    maximum = 0;
    const auto& h = input.expected;
    const unsigned slot = h.modelSlot;
    if (slot >= kModelSlotCount || !input.changes || !input.count || input.reserved ||
        input.count > h.capacity || !h.morphCount) return MMS_E_ARGUMENT;
    if (!app.ModelSlot(slot)) return MMS_E_STALE;
    const auto& model = *mdl::Mdl(app.ModelSlot(slot));
    if (!model.morphs || !model.morphKeys || model.morphCount != h.morphCount || !h.poolGeneration ||
        mdl::MorphKeyPoolIdentity(model.morphKeys) != h.poolGeneration ||
        mdl::MorphKeyCapacity(model.morphKeys) != h.capacity) return MMS_E_STALE;
    if (!IsolatedMorphStorage(app,slot)) return MMS_E_UNSUPPORTED;
    return Boundary([&]() -> MmsResult {
        Owners owners;
        Chains(model,owners);
        auto change = std::make_shared<MorphDeletion>(app,slot);
        change->registered = std::make_unique<RegisteredMorphEdit>();
        auto& guard = *change->registered;
        guard.physicsMode = model.physicsMode;
        guard.members.reserve(input.count);
        change->patches.reserve(input.count);
        change->maxBefore = change->maxAfter = model.maxFrame;
        change->preserveEditedValues = true;
        std::set<unsigned> affected, retimed, replaced;
        MmsRegisteredMorphKeyV1 absent{};
        absent.slot = UINT32_MAX;
        unsigned last = 0;
        for (unsigned i = 0; i < input.count; ++i) {
            const auto& a = input.changes[i].before;
            const auto& b = input.changes[i].after;
            const bool insert = a.slot == UINT32_MAX, remove = b.slot == UINT32_MAX;
            const auto& present = insert ? b : a;
            const unsigned index = present.slot, track = present.morphIndex;
            if (index >= h.capacity || track >= h.morphCount || (i && index <= last) ||
                a.reserved[0] || a.reserved[1] || a.reserved[2] ||
                b.reserved[0] || b.reserved[1] || b.reserved[2]) return MMS_E_ARGUMENT;
            last = index;
            if (insert || remove) {
                const auto& missing = insert ? a : b;
                if (index < h.morphCount || std::memcmp(&missing,&absent,sizeof(absent))) return MMS_E_ARGUMENT;
            } else if (b.slot != index || b.morphIndex != track) return MMS_E_ARGUMENT;
            if (model.physicsMode != 2 && !track) return MMS_E_UNSUPPORTED;
            const auto found = owners.find(index);
            const auto& live = model.morphKeys[index];
            if (insert) {
                if (found != owners.end() || live.frame || live.allocated) return MMS_E_STALE;
            } else if (found == owners.end() || found->second != track || a.frame != live.frame ||
                a.previous != live.previous || a.next != live.next || !SameFloat(a.weight,live.value) ||
                a.selected != live.allocated) return MMS_E_STALE;
            mdl::MorphKey target{};
            if (!remove) {
                if (!std::isfinite(b.weight) || (b.selected > 1 && (insert || a.selected != b.selected)) ||
                    (index < h.morphCount && (b.frame || a.previous != b.previous))) return MMS_E_ARGUMENT;
                if (!insert) target = live;
                target.frame = b.frame;
                target.previous = b.previous;
                target.next = b.next;
                target.value = b.weight;
                target.allocated = b.selected;
            }
            if (!insert && !remove && SameKey(live,target,true)) continue;
            const bool data = insert || remove || !SameKey(live,target,false);
            guard.data |= data;
            guard.members.push_back({track,insert,remove,insert || remove || a.selected != b.selected});
            change->patches.push_back({index,live,target});
            affected.insert(track);
            if (insert || remove || a.previous != b.previous || a.next != b.next || !SameFloat(a.weight,b.weight))
                replaced.insert(track);
            else if (a.frame != b.frame) retimed.insert(track);
            if (!remove && (insert || a.frame != b.frame)) {
                maximum = (std::max)(maximum,b.frame);
                change->maxAfter = (std::max)(change->maxAfter,b.frame);
            }
        }
        if (change->patches.empty()) return MMS_OK;
        if (guard.data && morph_curve::DeletionPreparationBytes(change->model,h.capacity) > history.MaxBytes())
            return MMS_E_MEMORY;
        change->frameLine = change->maxAfter != change->maxBefore;
        MorphDeletion::Candidate projected(change,true);
        if (!guard.ValidTarget(change->patches,owners,h.morphCount,h.capacity,true,
                [&](unsigned s){ return *projected.Target(s); })) return MMS_E_ARGUMENT;
        for (auto track : replaced) retimed.erase(track);
        if (!retimed.empty()) {
            const morph_curve::NativeKeyView source{model.morphKeys,[](const void* context,uint32_t s) noexcept {
                return static_cast<const mdl::MorphKey*>(context) + s;
            },h.capacity};
            const morph_curve::NativeKeyView target{&projected,[](const void* context,uint32_t s) noexcept {
                return static_cast<const MorphDeletion::Candidate*>(context)->Target(s);
            },h.capacity};
            const std::vector<unsigned> tracks(retimed.begin(),retimed.end());
            change->author = std::make_unique<morph_curve::AuthoredReplacement>(
                morph_curve::AuthoredReplacement::RetimeNative(change->model,tracks,source,target));
        }
        // Merge the already validated index order. Only the ownership bit
        // survives the command, never the pose request or its row pointers.
        uint32_t weight = 0;
        for (unsigned track : affected) {
            const auto& m = model.morphs[track];
            Rule rule{track,{},m.panel,m.type};
            if (pose) {
                while (weight < pose->morphEditCount && pose->morphs[weight].index < track) ++weight;
                rule.explicitWeight = weight < pose->morphEditCount && pose->morphs[weight].index == track;
            }
            std::memcpy(rule.name.data(),m.name,rule.name.size());
            change->rules.push_back(rule);
        }
        out = std::move(change);
        return MMS_OK;
    });
}
