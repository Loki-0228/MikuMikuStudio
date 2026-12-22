// Included in scene_host.cpp. The model and element IDs belong to the same
// registry used for live discovery, motion exports and persisted identities.
namespace {
const SceneIdentity::Entry* PoseOwner(MMDApp& app, unsigned slot, const MmsObjectRef& object) noexcept {
    const auto* raw = app.ModelSlot(slot);
    const auto* entry = raw ? identities.Retained(raw) : nullptr;
    return entry && entry->present && entry->published && Same(entry->object,object) ? entry : nullptr;
}
void CopyLocalPose(const mdl::ModelRecord& model, uint32_t index, int32_t physicsMode,
                   MmsLocalBonePoseV1& pose) noexcept {
    CopyBoneSample(model.boneTable[index],model.bonePhysicsState ? model.bonePhysicsState[index] : 0,
                   physicsMode,pose);
}
constexpr uint64_t PoseBoneKey(uint32_t index) noexcept {
    return kBoneElementPrefix | index;
}
bool OverlappingPoseStorage(const void* a, size_t na, const void* b, size_t nb) noexcept {
    if (!a || !b || !na || !nb) return false;
    const auto x = reinterpret_cast<uintptr_t>(a), y = reinterpret_cast<uintptr_t>(b);
    return x <= y ? y - x < na : x - y < nb;
}
}

MmsResult ReadLocalBonePoses(MMDApp& app, MmsLocalPoseViewV1& view, MmsLocalBonePoseV1* out,
                             uint32_t count, uint32_t first, MmsId* ids) {
    if (app.SceneMutationInProgress() || app.sceneRecoveryPending || bake::UiLocked()) return MMS_E_BUSY;
    view.frame = app.CurrentFrame();
    view.sceneRevision = app.SceneRevision();
    view.physicsMode = app.PlaybackPhysicsMode();
    if (!view.object.id.lo && !view.object.id.hi) {
        if (view.object.generation || view.modelSlot != UINT32_MAX || count || first || out || ids)
            return MMS_E_ARGUMENT;
        view.boneCount = view.flags = 0;
        return MMS_OK;
    }
    const SceneIdentity::Entry* owner = nullptr;
    if (view.modelSlot == UINT32_MAX) {
        for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
            const auto* match = PoseOwner(app,slot,view.object);
            if (!match) continue;
            if (owner) return MMS_E_CONFLICT;
            owner = match;
            view.modelSlot = slot;
        }
    } else {
        if (view.modelSlot >= kModelSlotCount) return MMS_E_ARGUMENT;
        owner = PoseOwner(app,view.modelSlot,view.object);
    }
    if (!owner) return MMS_E_STALE;
    const auto* raw = app.ModelSlot(view.modelSlot);
    const auto& model = *mdl::Mdl(raw);
    if (first > model.boneCount || count > model.boneCount - first) return MMS_E_ARGUMENT;
    if (model.boneCount && !model.boneTable) return MMS_E_NOT_READY;
    view.boneCount = model.boneCount;
    view.flags = model.boneCount && model.bonePhysicsState ? MMS_POSE_HAS_EDITS : 0;
    if (ids) {
        // Complete lazy registration before touching either output. A warm
        // contiguous range takes two ordered walks, with no temporary array.
        const auto& elements = owner->elements;
        auto it = elements.lower_bound(PoseBoneKey(first));
        for (uint32_t n = 0; n < count; ++n) {
            if (it != elements.end() && it->first == PoseBoneKey(first+n)) ++it;
            else identities.Element(raw,MMS_CHANNEL_BONES,first+n);
        }
        it = elements.lower_bound(PoseBoneKey(first));
        for (uint32_t n = 0; n < count; ++n, ++it) ids[n] = it->second;
    }
    for (uint32_t n = 0; n < count; ++n) CopyLocalPose(model,first+n,view.physicsMode,out[n]);
    return MMS_OK;
}

MmsResult ReadLocalMorphWeights(MMDApp& app, MmsLocalMorphViewV1& view, float* weights, uint32_t capacity) {
    MmsLocalPoseViewV1 pose{{sizeof(pose),1,0},view.object,view.projectEpoch,0,view.modelSlot};
    if (auto r = ReadLocalBonePoses(app,pose,nullptr,0,0,nullptr)) return r;
    if (pose.modelSlot >= kModelSlotCount) return MMS_E_ARGUMENT;
    const auto& model = *mdl::Mdl(app.ModelSlot(pose.modelSlot));
    const auto count = model.morphCount;
    if (count && !model.morphs) return MMS_E_NOT_READY;
    if (weights && capacity < count) return MMS_E_MEMORY;
    view.modelSlot = pose.modelSlot;
    view.frame = pose.frame;
    view.sceneRevision = pose.sceneRevision;
    view.morphCount = count;
    view.poolGeneration = count ? mdl::MorphKeyPoolIdentity(model.morphKeys) : 0;
    if (count && !view.poolGeneration) return MMS_E_NOT_READY;
    if (weights) for (uint32_t i = 0; i < count; ++i) weights[i] = model.morphs[i].value;
    return MMS_OK;
}

MmsResult ReadPoseTrackStates(MMDApp& app, MmsPoseTrackViewV1& view, MmsPoseTrackStateV1* rows,
                              uint32_t capacity) {
    MmsLocalPoseViewV1 pose{{sizeof(pose),1,0},view.object,view.projectEpoch,0,view.modelSlot};
    if (auto r = ReadLocalBonePoses(app,pose,nullptr,0,0,nullptr)) return r;
    if (pose.modelSlot >= kModelSlotCount) return MMS_E_ARGUMENT;
    const auto& model = *mdl::Mdl(app.ModelSlot(pose.modelSlot));
    const auto bones = pose.boneCount, morphs = model.morphCount;
    if (morphs > UINT32_MAX - bones) return MMS_E_CONFLICT;
    if (rows && capacity < bones + morphs) return MMS_E_MEMORY;
    const auto bonePool = bones ? mdl::BoneKeyPoolIdentity(model.boneKeys) : 0;
    const auto morphPool = morphs ? mdl::MorphKeyPoolIdentity(model.morphKeys) : 0;
    if ((bones && !bonePool) || (morphs && !morphPool)) return MMS_E_NOT_READY;

    view.modelSlot = pose.modelSlot;
    view.sceneRevision = pose.sceneRevision;
    view.frame = pose.frame;
    view.boneCount = bones;
    view.morphCount = morphs;
    view.bonePoolGeneration = bonePool;
    view.morphPoolGeneration = morphPool;
    view.display = {model.displayKeyCursor, model.displayTrackActive, {}};
    view.displayPoolGeneration = mdl::KeyPoolIdentity(model.displayKeys);
    view.keyframeSlotCursor = model.searchCursor;
    view.flags = (bones && model.boneKeyCursors ? MMS_POSE_HAS_BONE_CURSORS : 0u) |
                 (bones && model.boneTrackActive ? MMS_POSE_HAS_BONE_ACTIVE : 0u) |
                 (morphs && model.morphKeyCursors ? MMS_POSE_HAS_MORPH_CURSORS : 0u) |
                 (morphs && model.morphTrackActive ? MMS_POSE_HAS_MORPH_ACTIVE : 0u);
    if (!rows) return MMS_OK;
    // A stopped or inert track can retain an old slot. Copy its bits
    // without following the cursor into either key pool.
    const auto copy = [](MmsPoseTrackStateV1* out, uint32_t count, const uint32_t* cursors,
                         const uint8_t* active) noexcept {
        for (uint32_t i = 0; i < count; ++i)
            out[i] = {cursors ? cursors[i] : 0u, active ? active[i] : uint8_t{}, {}};
    };
    copy(rows, bones, model.boneKeyCursors, model.boneTrackActive);
    copy(rows + bones, morphs, model.morphKeyCursors, model.morphTrackActive);
    return MMS_OK;
}

// Each non-root must name its unique predecessor and have a larger
// frame. This excludes cycles and shared tails without a bitmap or a
// scan of free slots. Validate before touching any caller-owned rows.
template<class View, class Key, class Row, class Convert>
static MmsResult ReadKeyChains(View& view, uint32_t tracks, const Key* keys, size_t limit,
                               Row* rows, uint32_t capacity, Convert convert,
                               const mdl::ModelRecord* displayOwner = nullptr) {
    if (!keys || !view.poolGeneration || limit < tracks || limit > INT32_MAX) return MMS_E_NOT_READY;
    view.capacity = uint32_t(limit);
    for (uint32_t track = 0; track < tracks; ++track) {
        uint32_t slot = track;
        for (;;) {
            const auto& key = keys[slot];
            if constexpr (std::is_same_v<Key,mdl::MorphKey>)
                if (!std::isfinite(key.value)) return MMS_E_CONFLICT;
            if constexpr (std::is_same_v<Key,mdl::DisplayKey>) {
                if (!displayOwner || (!slot && key.frame) || key.frame > uint32_t(frame_limits::maximum) ||
                    key.previous >= limit) return MMS_E_CONFLICT;
                const auto separate = [&](const auto* payload, uint32_t width) {
                    if (!width || !payload) return true;
                    const auto address = reinterpret_cast<uintptr_t>(payload);
                    if (address % alignof(std::remove_pointer_t<decltype(payload)>) ||
                        width > (UINTPTR_MAX-address) / sizeof(*payload)) return false;
                    const auto bytes = size_t(width)*sizeof(*payload);
                    const auto& m = *displayOwner;
                    // Do not export record bytes through a damaged nested array.
                    return !OverlappingPoseStorage(keys,limit*sizeof(Key),payload,bytes) &&
                        !OverlappingPoseStorage(&m,sizeof(m),payload,bytes) &&
                        !OverlappingPoseStorage(m.boneTable,m.boneCount*sizeof(mdl::BoneRecord),payload,bytes) &&
                        !OverlappingPoseStorage(m.morphs,m.morphCount*sizeof(mdl::MorphRecord),payload,bytes) &&
                        !OverlappingPoseStorage(m.ikChains,m.ikChainCount*sizeof(mdl::IkChain),payload,bytes) &&
                        !OverlappingPoseStorage(m.boneOrderTable,m.boneOrderCount*sizeof(mdl::BoneOrderEntry),payload,bytes);
                };
                if (!separate(key.ikStates,view.ikCount) || !separate(key.selectorStates,view.parentCount))
                    return MMS_E_CONFLICT;
            }
            ++view.keyCount;
            view.slotCount = (std::max)(view.slotCount,slot+1);
            const auto next = key.next;
            if (!next) break;
            if (next < tracks || next >= limit || keys[next].previous != slot ||
                keys[next].frame <= key.frame) return MMS_E_CONFLICT;
            slot = next;
        }
    }
    if constexpr (std::is_same_v<Key,mdl::DisplayKey>) {
        if (view.keyCount && (view.ikCount > UINT32_MAX / view.keyCount ||
                             view.parentCount > UINT32_MAX / view.keyCount)) return MMS_E_MEMORY;
    }
    if (!rows) return MMS_OK;
    if (capacity < view.keyCount) return MMS_E_MEMORY;
    for (uint32_t track = 0; track < tracks; ++track) {
        uint32_t slot = track;
        do {
            const auto& key = keys[slot];
            auto& row = *rows++;
            row.slot = slot;
            row.frame = key.frame;
            row.previous = key.previous;
            row.next = key.next;
            row.selected = key.allocated;
            std::memset(&row.reserved,0,sizeof(row.reserved));
            convert(row,track,key);
            slot = key.next;
        } while (slot);
    }
    return MMS_OK;
}

MmsResult ReadRegisteredBoneKeys(MMDApp& app, MmsBoneKeySetV1& view, MmsRegisteredBoneKeyV1* rows,
                                 uint32_t capacity) {
    MmsLocalPoseViewV1 pose{{sizeof(pose),1,0},view.object,view.projectEpoch,0,view.modelSlot};
    if (auto r = ReadLocalBonePoses(app,pose,nullptr,0,0,nullptr)) return r;
    if (pose.modelSlot >= kModelSlotCount) return MMS_E_ARGUMENT;
    view.modelSlot = pose.modelSlot;
    view.boneCount = pose.boneCount;
    view.frame = pose.frame;
    view.sceneRevision = pose.sceneRevision;
    view.poolGeneration = view.capacity = view.slotCount = view.keyCount = 0;
    if (!pose.boneCount) return MMS_OK;
    const auto* keys = mdl::Mdl(app.ModelSlot(pose.modelSlot))->boneKeys;
    view.poolGeneration = mdl::BoneKeyPoolIdentity(keys);
    return ReadKeyChains(view,view.boneCount,keys,mdl::BoneKeyCapacity(keys),rows,capacity,
        [](auto& row, uint32_t bone, const mdl::BoneKey& key) {
            row.boneIndex = bone;
            std::memcpy(row.translation,key.position,sizeof(row.translation));
            std::memcpy(row.rotation,key.rotation,sizeof(row.rotation));
            std::memcpy(row.interpolation,key.interpolation,sizeof(row.interpolation));
            row.physicsDisabled = key.physicsDisabled;
        });
}

MmsResult ReadRegisteredMorphKeys(MMDApp& app, MmsMorphKeySetV1& view, MmsRegisteredMorphKeyV1* rows,
                                  uint32_t capacity) {
    MmsLocalPoseViewV1 pose{{sizeof(pose),1,0},view.object,view.projectEpoch,0,view.modelSlot};
    if (auto r = ReadLocalBonePoses(app,pose,nullptr,0,0,nullptr)) return r;
    if (pose.modelSlot >= kModelSlotCount) return MMS_E_ARGUMENT;
    const auto& model = *mdl::Mdl(app.ModelSlot(pose.modelSlot));
    view.modelSlot = pose.modelSlot;
    view.morphCount = model.morphCount;
    view.frame = pose.frame;
    view.sceneRevision = pose.sceneRevision;
    view.poolGeneration = view.capacity = view.slotCount = view.keyCount = 0;
    if (!view.morphCount) return MMS_OK;
    const auto* keys = model.morphKeys;
    view.poolGeneration = mdl::MorphKeyPoolIdentity(keys);
    return ReadKeyChains(view,view.morphCount,keys,mdl::MorphKeyCapacity(keys),rows,capacity,
        [](auto& row, uint32_t morph, const mdl::MorphKey& key) {
            row.morphIndex = morph;
            row.weight = key.value;
        });
}

MmsResult ReadRegisteredDisplayKeys(MMDApp& app, MmsDisplayKeySetV1& view,
    MmsRegisteredDisplayKeyV1* rows, uint32_t capacity, uint8_t* ik, uint32_t ikCapacity,
    MmsDisplayParentV1* parents, uint32_t parentCapacity) {
    MmsLocalPoseViewV1 pose{{sizeof(pose),1,0},view.object,view.projectEpoch,0,view.modelSlot};
    if (auto r = ReadLocalBonePoses(app,pose,nullptr,0,0,nullptr)) return r;
    if (pose.modelSlot >= kModelSlotCount) return MMS_E_ARGUMENT;
    const auto& model = *mdl::Mdl(app.ModelSlot(pose.modelSlot));
    if (model.ikChainCount > pose.boneCount || model.boneOrderCount > uint64_t(pose.boneCount)+1)
        return MMS_E_CONFLICT;
    view.modelSlot = pose.modelSlot;
    view.frame = pose.frame;
    view.sceneRevision = pose.sceneRevision;
    view.ikCount = model.ikChainCount;
    view.parentCount = model.boneOrderCount;
    view.poolGeneration = view.capacity = view.keyCount = view.slotCount = 0;
    const auto* keys = model.displayKeys;
    if (!keys) return MMS_OK;
    view.poolGeneration = mdl::KeyPoolIdentity(keys);
    if (!view.poolGeneration) return MMS_E_NOT_READY;

    // Reduce all three spans to a single row budget. The common walker
    // validates the entire chain and this budget before its first write.
    if (view.ikCount) capacity = (std::min)(capacity, ikCapacity / view.ikCount);
    if (view.parentCount) capacity = (std::min)(capacity, parentCapacity / view.parentCount);
    return ReadKeyChains(view,1,keys,mdl::KeyPoolCapacity(keys),rows,capacity,
        [&](auto& row, uint32_t, const mdl::DisplayKey& key) {
            row.visible = key.visible;
            row.flags = 0;
            if (view.ikCount) {
                if (key.ikStates) {
                    row.flags |= MMS_DISPLAY_KEY_HAS_IK;
                    std::memcpy(ik,key.ikStates,view.ikCount);
                } else std::memset(ik,0,view.ikCount);
                ik += view.ikCount;
            }
            if (view.parentCount) {
                if (key.selectorStates) {
                    row.flags |= MMS_DISPLAY_KEY_HAS_PARENTS;
                    for (uint32_t i = 0; i < view.parentCount; ++i) {
                        const auto& p = key.selectorStates[i];
                        parents[i] = {p.modelIndex,p.boneIndex};
                    }
                } else std::fill_n(parents,view.parentCount,MmsDisplayParentV1{});
                parents += view.parentCount;
            }
        }, &model);
}

// A shared bind resource is legal, a shared writable pose or editor bitmap
// is not. Check the complete affected spans again before undo and redo.
bool LocalPoseStorageIsolated(MMDApp& app, unsigned slot) noexcept {
    const auto* target = mdl::Mdl(app.ModelSlot(slot));
    if (!target || !target->boneCount || !target->boneTable || !target->bonePhysicsState) return false;
    const size_t bones = size_t(target->boneCount) * sizeof(mdl::BoneRecord);
    const auto overlaps = [&](const void* other, size_t bytes) {
        return OverlappingPoseStorage(target->boneTable,bones,other,bytes) ||
            OverlappingPoseStorage(target->bonePhysicsState,target->boneCount,other,bytes);
    };
    const auto overlapsPool = [&](const auto* pool, size_t roots, size_t limit, size_t fallback,
                                  auto capacity, auto identity) {
        // Exclude unreachable spans before touching the pool registry. Its
        // fallback capacity is not a bound on a borrowed array of root keys.
        if (!overlaps(pool,limit * sizeof(*pool))) return false;
        const auto count = capacity();
        if (!overlaps(pool,count * sizeof(*pool))) return false;
        return count != fallback || overlaps(pool,roots * sizeof(*pool)) || identity(pool);
    };
    if (OverlappingPoseStorage(target->boneTable,bones,target->bonePhysicsState,target->boneCount)) return false;
    for (unsigned i = 0; i < kModelSlotCount; ++i) {
        const auto* model = mdl::Mdl(app.ModelSlot(i));
        if (!model) continue;
        // Morph-only models and unused slots in a live key pool still own
        // their storage. No pose or edit byte may alias another participant.
        if (overlaps(model->morphs,size_t(model->morphCount)*sizeof(mdl::MorphRecord)) ||
            overlapsPool(model->boneKeys,model->boneCount,mdl::kBoneKeyCapacityLimit,mdl::kBoneKeyCapacity,
                         [&] { return mdl::BoneKeyCapacity(*model); },mdl::BoneKeyPoolIdentity) ||
            overlapsPool(model->morphKeys,model->morphCount,mdl::kMorphKeyCapacityLimit,mdl::kMorphKeyCapacity,
                         [&] { return mdl::MorphKeyCapacity(*model); },mdl::MorphKeyPoolIdentity)) return false;
        if (!model->boneCount) continue;
        if (overlaps(model->boneSelection,model->boneCount)) return false;
        if (i != slot && (overlaps(model->boneTable,size_t(model->boneCount)*sizeof(mdl::BoneRecord)) ||
                          overlaps(model->bonePhysicsState,model->boneCount))) return false;
    }
    return true;
}

namespace {
// The plugin has already supplied a bounded write set. Keep only the changed
// rows in the ordinary journal and prepare all results before the first write.
struct LocalPoseChange final : HistoryChange {
    struct Row {
        uint32_t index, fields;
        MmsLocalBonePoseV1 before, after;
        bone_scale::Matrix scale;
    };
    MMDApp& app;
    const unsigned slot;
    const int32_t frame;
    const int32_t initialMode;
    unsigned char* const raw;
    const std::shared_ptr<RetainedSceneObject> lifetime;
    const mdl::BoneRecord* const bones;
    const unsigned char* const flags;
    const uint32_t count;
    std::vector<Row> rows;

    LocalPoseChange(MMDApp& a, const MmsLocalPoseViewV1& view, const mdl::ModelRecord& m)
        : app(a), slot(view.modelSlot), frame(view.frame), initialMode(view.physicsMode), raw(a.ModelSlot(slot)),
          lifetime(RetainSceneObject(a,MMS_OBJECT_MODEL,slot)), bones(m.boneTable),
          flags(m.bonePhysicsState), count(m.boneCount) {}
    bool MatchesCurrentTimeline() const noexcept override { return app.CurrentFrame()==frame; }
    bool Present() const noexcept {
        if (!MatchesCurrentTimeline() || !lifetime || !lifetime->Present() || app.ModelSlot(slot)!=raw ||
            !SceneObjectPresent(raw,lifetime->Id())) return false;
        const auto& m=*mdl::Mdl(raw);
        return m.boneCount==count && m.boneTable==bones && m.bonePhysicsState==flags &&
               LocalPoseStorageIsolated(app,slot);
    }
    uint64_t RetainedBytes() const noexcept override {
        return sizeof(*this)+4*sizeof(void*)+rows.capacity()*sizeof(Row);
    }
    struct Candidate final : PreparedHistoryChange {
        struct Sample { MmsLocalBonePoseV1 live, target; bone_scale::Matrix scale; };
        const LocalPoseChange& owner;
        const int32_t mode;
        std::vector<Sample> samples;
        explicit Candidate(const LocalPoseChange& c) : owner(c), mode(c.app.PlaybackPhysicsMode()) {
            samples.reserve(c.rows.size());
        }
        bool IsCurrent() const noexcept override {
            if (!owner.Present() || owner.app.PlaybackPhysicsMode()!=mode) return false;
            const auto& m=*mdl::Mdl(owner.raw);
            for (size_t i=0;i<samples.size();++i) {
                const auto index=owner.rows[i].index;
                MmsLocalBonePoseV1 live;
                CopyLocalPose(m,index,mode,live);
                if (std::memcmp(&live,&samples[i].live,sizeof(live)) ||
                    bone_scale::Pose(owner.raw,index)!=samples[i].scale) return false;
            }
            return true;
        }
        void Publish() noexcept override {
            auto& m=*mdl::Mdl(owner.raw);
            for (size_t i=0;i<samples.size();++i) {
                const auto& row=owner.rows[i];
                const auto& target=samples[i].target;
                auto& bone=m.boneTable[row.index];
                for (unsigned axis=0;axis<3;++axis) if (row.fields&(1u<<axis))
                    bone.trans[axis]=target.translation[axis];
                if (row.fields&MMS_POSE_ROTATION)
                    std::memcpy(bone.rotQuat,target.rotation,sizeof(bone.rotQuat));
                m.bonePhysicsState[row.index]=target.edited;
            }
        }
    };
    MmsResult PrepareInitial(SharedHistory&,bool,std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareRows(true,true,out);
    }
    MmsResult Prepare(bool forward,std::unique_ptr<PreparedHistoryChange>& out) override {
        return PrepareRows(forward,false,out);
    }
    MmsResult PrepareRows(bool forward,bool initial,std::unique_ptr<PreparedHistoryChange>& out) {
        if (!Present()) return MMS_E_STALE;
        auto next=std::make_unique<Candidate>(*this);
        if (initial && initialMode!=next->mode) return MMS_E_STALE;
        for (const auto& row:rows) {
            auto& sample=next->samples.emplace_back();
            CopyLocalPose(*mdl::Mdl(raw),row.index,next->mode,sample.live);
            sample.scale=bone_scale::Pose(raw,row.index);
            if (initial && std::memcmp(&sample.live,&row.before,sizeof(row.before))) return MMS_E_STALE;
            sample.target=forward?row.after:row.before;
            // Explicit-only adjustments share one edited byte across all axes
            // and scale. Undoing X cannot release an unrelated Y to evaluation.
            if (!sample.target.edited && sample.live.edited) {
                bool other=sample.scale!=row.scale;
                for (unsigned axis=0;axis<3;++axis) if (!(row.fields&(1u<<axis)))
                    other |= std::memcmp(&sample.live.translation[axis],&row.before.translation[axis],sizeof(float))!=0;
                if (!(row.fields&MMS_POSE_ROTATION))
                    other |= std::memcmp(sample.live.rotation,row.before.rotation,sizeof(row.before.rotation))!=0;
                if (other) sample.target.edited=sample.live.edited;
            }
        }
        out=std::move(next);
        return MMS_OK;
    }
};
}

MmsResult ApplyLocalBonePoses(MMDApp& app, const MmsLocalPoseViewV1& expected,
                              const MmsLocalBoneEditV1* edits, uint32_t count) {
    auto* history = NativeHistory(&app);
    if (!history || BoundNativePoseHistory(&app) || !app.WindowLayoutReady() || app.sceneRecoveryPending)
        return MMS_E_NOT_READY;
    if (!OrdinaryPluginSceneEditReady(app)) return MMS_E_BUSY;
    if (auto result = history->CheckNativeEdit()) return result;
    const auto slot = expected.modelSlot;
    if (slot >= kModelSlotCount || app.CurrentFrame() != expected.frame ||
        app.PlaybackPhysicsMode() != expected.physicsMode ||
        app.SceneRevision() != expected.sceneRevision) return MMS_E_STALE;
    const auto* owner = PoseOwner(app,slot,expected.object);
    if (!owner) return MMS_E_STALE;
    auto& model = *mdl::Mdl(app.ModelSlot(slot));
    if (!model.bonePhysicsState || !model.boneTable) return MMS_E_NOT_READY;
    if (expected.boneCount != model.boneCount || expected.flags != MMS_POSE_HAS_EDITS ||
        !LocalPoseStorageIsolated(app,slot)) return MMS_E_STALE;

    constexpr unsigned channels = MMS_POSE_TRANSLATION_X | MMS_POSE_TRANSLATION_Y |
        MMS_POSE_TRANSLATION_Z | MMS_POSE_ROTATION;
    uint32_t changed = 0;
    for (uint32_t n = 0; n < count; ++n) {
        bool any = false;
        const auto& edit = edits[n];
        if (!(edit.components & channels) || (edit.components & ~(channels | MMS_POSE_TAKEOVER)) ||
            edit.reserved || edit.before.reserved ||
            edit.index >= model.boneCount || (n && edits[n-1].index >= edit.index)) return MMS_E_ARGUMENT;
        const auto id = owner->elements.find(PoseBoneKey(edit.index));
        if (id == owner->elements.end() || !Same(id->second,edit.bone)) return MMS_E_STALE;
        MmsLocalBonePoseV1 live;
        CopyLocalPose(model,edit.index,expected.physicsMode,live);
        if (std::memcmp(&live,&edit.before,sizeof(live))) return MMS_E_STALE;
        if (edit.components & MMS_POSE_TAKEOVER) {
            if (!(live.flags & MMS_POSE_READOUT_PHYSICS)) return MMS_E_CONFLICT;
            any = true;
        }
        for (unsigned axis = 0; axis < 3; ++axis) if (edit.components & (1u << axis)) {
            if (!std::isfinite(edit.translation[axis])) return MMS_E_ARGUMENT;
            any |= edit.translation[axis] != live.translation[axis];
        }
        if (edit.components & MMS_POSE_ROTATION) {
            double norm = 0;
            for (float component : edit.rotation) norm += double(component)*component;
            if (!std::isfinite(norm) || std::abs(norm-1.0) > 0.00001) return MMS_E_ARGUMENT;
            any |= std::memcmp(edit.rotation,live.rotation,sizeof(live.rotation)) != 0;
        }
        changed += any;
    }
    if (!changed) return MMS_OK;
    auto pose = std::make_shared<LocalPoseChange>(app,expected,model);
    pose->rows.reserve(changed);
    for (uint32_t n = 0; n < count; ++n) {
        const auto& edit = edits[n];
        auto after = edit.before;
        unsigned fields = 0;
        for (unsigned axis = 0; axis < 3; ++axis) {
            if ((edit.components & (1u << axis)) && edit.translation[axis] != after.translation[axis]) {
                fields |= 1u << axis;
                after.translation[axis] = edit.translation[axis];
            }
        }
        if ((edit.components & MMS_POSE_ROTATION) &&
            std::memcmp(edit.rotation,after.rotation,sizeof(edit.rotation))) {
            fields |= MMS_POSE_ROTATION;
            std::memcpy(after.rotation,edit.rotation,sizeof(edit.rotation));
        }
        // A requested handoff can own just the edited byte. No numerical
        // channel is replayed unless the submitted value actually changed.
        if (!fields && !(edit.components & MMS_POSE_TAKEOVER)) continue;
        after.edited = 1;
        after.flags = 0;
        pose->rows.push_back({edit.index,fields,edit.before,after,bone_scale::Pose(pose->raw,edit.index)});
    }
    std::shared_ptr<HistoryChange> change = std::move(pose);
    if (auto result = GuardPluginPoseChange(app,*history,change)) return result;
    std::unique_ptr<SharedHistory::NativeTransaction> transaction;
    if (auto result = history->PrepareNative({"Plugin local bone pose",HistoryKind::PluginMotion},
        std::move(change),transaction,SharedHistory::NativeIntent::ExplicitCommit)) return result;
    if (auto result = history->CommitNative(std::move(transaction))) return result;
    PublishBoundHistoryEffects(app,*history,history->LastPublicationEffects(),
                               history->LastPublicationRequiresPhysicsReset());
    return MMS_OK;
}
