// Included by native_display_keys.cpp inside mikumikustudio::plugins.
namespace {
// Keep all live pose channels, including previous IK and physics results. File
// strings and PMX link pointers have no role in the runtime transform kernel.
void CopyDisplayDraftBone(const mdl::BoneRecord& src, mdl::BoneRecord& bone) noexcept {
    const auto copy = [](auto& to, const auto& from) {
        static_assert(sizeof(to) == sizeof(from));
        std::memcpy(to,from,sizeof(to));
    };
    copy(bone.name,src.name);
    copy(bone.nameEn,src.nameEn);
    bone.parent = src.parent;
    copy(bone.matInit,src.matInit);
    copy(bone.matLocal,src.matLocal);
    copy(bone.matWorld,src.matWorld);
    copy(bone.matExtra,src.matExtra);
    copy(bone.position,src.position);
    copy(bone.trans,src.trans);
    copy(bone.rotQuat,src.rotQuat);
    copy(bone.rotQuat2,src.rotQuat2);
    copy(bone.ikBackup,src.ikBackup);
    bone.rigidIdx = src.rigidIdx;
    copy(bone.ikWorkingPos,src.ikWorkingPos);
    copy(bone.ikWorkingQuat,src.ikWorkingQuat);
    bone.tailBone = src.tailBone;
    copy(bone.tailOffset,src.tailOffset);
    bone.type = src.type;
    bone.tailIdx = src.tailIdx;
    bone.hasRigidBody = src.hasRigidBody;
    bone.physicsDisabled = src.physicsDisabled;
    bone.layer = src.layer;
    bone.flags = src.flags;
    bone.inheritRatio = src.inheritRatio;
    copy(bone.axis,src.axis);
    copy(bone.localAxes,src.localAxes);
    bone.extParent = src.extParent;
    bone.twistEnable = src.twistEnable;
    copy(bone.ikLimitMin,src.ikLimitMin);
    copy(bone.ikLimitMax,src.ikLimitMax);
    bone.hasFlag = src.hasFlag;
    bone.slotIndex = src.slotIndex;
}

// Mirror DisplayDeletion::PrepareCandidate. Only clean, selector-bound bones
// resample their keys. No seek, authoring lease or live scale restore is used.
MmsResult SampleDisplayDraftLocals(const unsigned char* raw, const DisplayDeletionTarget& target,
                                   int frame, int physicsMode, std::vector<mdl::BoneRecord>& bones,
                                   bone_scale::Values& pose) {
    const auto& model = *mdl::Mdl(raw);
    if (!model.bonePhysicsState || !mdl::BoneKeyPoolIdentity(model.boneKeys)) return MMS_E_NOT_READY;
    const auto clean = [&](unsigned i) { return bones[i].slotIndex >= 0 && !model.bonePhysicsState[i]; };
    unsigned first = 0;
    while (first < model.boneCount && !clean(first)) ++first;
    if (first == model.boneCount) return MMS_OK;
    const auto scale = bone_scale::AuthoringState::Capture(raw);
    const auto curves = bone_curve::AuthoringState::Capture(raw);
    struct Track { const mdl::BoneKey* keys; std::size_t count; };
    const Track track{model.boneKeys,mdl::BoneKeyCapacity(model.boneKeys)};
    BoneEvaluationView view;
    view.context = &track;
    view.keyCapacity = track.count;
    view.key = [](const void* context, std::uint32_t i) noexcept {
        const auto& source = *static_cast<const Track*>(context);
        return i < source.count ? source.keys + i : nullptr;
    };
    view.scale = &scale;
    view.curves = curves.get();
    view.selectors = target.selectors.data();
    view.selectorCount = target.selectors.size();
    for (unsigned i = first; i < model.boneCount; ++i) {
        if (!clean(i)) continue;
        auto& bone = bones[i];
        BoneEvaluationSample sample;
        if (auto r = SampleBoneEvaluation(bone,i,model.boneCount,physicsMode,frame,view,sample)) return r;
        if (sample.writePose) {
            std::memcpy(bone.trans,sample.position.data(),sizeof(bone.trans));
            std::memcpy(bone.rotQuat,sample.rotation.data(),sizeof(bone.rotQuat));
        }
        if (bone_scale::Identity(sample.scale)) pose.erase(int(i));
        else pose[int(i)] = sample.scale;
    }
    return MMS_OK;
}

template<std::size_t N> bool DisplayDraftFinite(const float (&values)[N]) noexcept {
    for (float value : values) if (!std::isfinite(value)) return false;
    return true;
}

// A stopped playhead does not imply a stationary external bone. Only a
// selector used by this palette contributes an external pose dependency.
struct DisplayDraftDependencies {
    struct Attachment {
        unsigned slot, index, count;
        const mdl::BoneRecord* table;
        MmsObjectRef owner;
        MmsId bone;
        float position[3], matExtra[16];
    };
    std::vector<Attachment> parents;

    bool Current(MMDApp& app) const noexcept {
        for (const auto& ref : parents) {
            const auto* raw = app.ModelSlot(ref.slot);
            MmsObjectRef owner{};
            MmsId bone{};
            if (!raw || !FindSceneObjectIdentity(raw,owner) ||
                std::memcmp(&owner,&ref.owner,sizeof(owner)) ||
                !FindSceneElementIdentity(raw,MMS_CHANNEL_BONES,ref.index,bone) ||
                std::memcmp(&bone,&ref.bone,sizeof(bone))) return false;
            const auto& model = *mdl::Mdl(raw);
            if (model.boneTable != ref.table || model.boneCount != ref.count) return false;
            const auto& live = model.boneTable[ref.index];
            if (std::memcmp(live.position,ref.position,sizeof(ref.position)) ||
                std::memcmp(live.matExtra,ref.matExtra,sizeof(ref.matExtra))) return false;
        }
        return true;
    }
};

// ResolveBoneWorld reads only position and matExtra on external owners. Freeze
// those attachments in one compact model. Self references follow the ongoing
// private sweep, as they do in the native model-slot table.
MmsResult BindDisplayDraftParents(MMDApp& app, unsigned slot, std::vector<mdl::BoneOrderEntry>& selectors,
                                  std::vector<mdl::BoneRecord>& attachments, DisplayDraftDependencies& deps) {
    for (auto& parent : selectors) {
        if (parent.linkedModel < -2 || parent.linkedModel >= int(kModelSlotCount)) return MMS_E_ARGUMENT;
        if (parent.linkedModel < 0) continue;
        const auto owner = unsigned(parent.linkedModel);
        const auto* raw = app.ModelSlot(owner);
        if (!raw) return MMS_E_NOT_READY;
        const auto& model = *mdl::Mdl(raw);
        if (!model.boneTable) return MMS_E_NOT_READY;
        if (parent.linkedBone < 0 || unsigned(parent.linkedBone) >= model.boneCount) return MMS_E_ARGUMENT;
        if (owner == slot) {
            parent.linkedModel = 0;
            continue;
        }
        const auto& source = model.boneTable[parent.linkedBone];
        if (!DisplayDraftFinite(source.position) || !DisplayDraftFinite(source.matExtra) ||
            source.matExtra[15] == 0) return MMS_E_NOT_READY;
        auto& ref = deps.parents.emplace_back();
        ref.slot = owner;
        ref.index = unsigned(parent.linkedBone);
        ref.table = model.boneTable;
        ref.count = model.boneCount;
        if (!FindSceneObjectIdentity(raw,ref.owner)) return MMS_E_STALE;
        if (!FindSceneElementIdentity(raw,MMS_CHANNEL_BONES,ref.index,ref.bone)) {
            // An unchanged registered attachment need not have been queried by
            // this plugin. Resolve its single ID here, never while drawing.
            MmsLocalPoseViewV1 view{{sizeof(view),1,0}};
            view.object = ref.owner;
            view.modelSlot = owner;
            MmsLocalBonePoseV1 pose{};
            if (auto r = ReadLocalBonePoses(app,view,&pose,1,ref.index,&ref.bone)) return r;
        }
        std::memcpy(ref.position,source.position,sizeof(ref.position));
        std::memcpy(ref.matExtra,source.matExtra,sizeof(ref.matExtra));
        parent.linkedModel = 1;
        parent.linkedBone = int(attachments.size());
        auto& frozen = attachments.emplace_back();
        std::memcpy(frozen.position,ref.position,sizeof(frozen.position));
        std::memcpy(frozen.matExtra,ref.matExtra,sizeof(frozen.matExtra));
    }
    return MMS_OK;
}
}

// Called at a serialized editor safe point for nonnegative IK/parent changes.
// The previous palette remains usable on every failure, including allocation.
MmsResult BuildDisplayDraftBones(MMDApp& app, unsigned slot, const DisplayDeletionTarget& target,
                                 std::vector<mdl::BoneRecord>& out, DisplayDraftDependencies& deps) noexcept {
    const int frame = app.CurrentFrame();
    if (slot >= kModelSlotCount || frame < 0 || frame > frame_limits::maximum) return MMS_E_ARGUMENT;
    const auto* raw = app.ModelSlot(slot);
    if (!raw) return MMS_E_NOT_READY;
    const auto& live = *mdl::Mdl(raw);
    if (target.ik.size() != live.ikChainCount || target.selectors.size() != live.boneOrderCount)
        return MMS_E_STALE;
    if (!live.boneCount || !live.boneTable || !live.boneOrderCount || !live.boneOrderTable ||
        (live.ikChainCount && !live.ikChains)) return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        // Reuse the loaded-model validator for hierarchy cycles, selector back
        // references, active constraints, runtime IK indices and nested links.
        const auto definitions = BoneDefinitionSnapshot::Capture(raw);
        for (unsigned i = 0; i < definitions->SelectorCount(); ++i) {
            std::int32_t bone = -1;
            if (!definitions->SelectorBone(i,bone) || target.selectors[i].boneIndex != bone)
                return MMS_E_STALE;
        }
        auto owned = std::make_unique<mdl::ModelRecord>();
        owned->physicsMode = definitions->PhysicsMode();
        owned->maxBoneLayer = definitions->MaxBoneLayer();
        owned->boneCount = definitions->BoneCount();
        std::vector<mdl::BoneRecord> bones(owned->boneCount);
        owned->boneTable = bones.data();
        std::vector<int> layers;
        layers.reserve(bones.size());
        for (unsigned i = 0; i < owned->boneCount; ++i) {
            CopyDisplayDraftBone(live.boneTable[i],bones[i]);
            const int layer = bones[i].layer;
            if (layer >= 0 && layer <= owned->maxBoneLayer) layers.push_back(layer);
        }
        std::sort(layers.begin(),layers.end());
        layers.erase(std::unique(layers.begin(),layers.end()),layers.end());
        // Key sampling follows the editor's authored mode. The transform pass
        // follows PhysicsFrame, including the native physics override.
        auto pose = bone_scale::PoseValues(raw);
        if (auto r = SampleDisplayDraftLocals(raw,target,frame,app.PlaybackPhysicsMode(),bones,pose)) return r;
        // The editor can already have applied its scale to matInit. Obtain the
        // corresponding rigid basis by a read-only identity-scale build.
        std::vector<bone_scale::Transform> rigid;
        if (bone_scale::TransformsApplied(raw)) {
            bone_scale::BuildTransforms(raw,{},rigid);
            if (rigid.size() != bones.size()) return MMS_E_NOT_READY;
            for (unsigned i = 0; i < owned->boneCount; ++i)
                std::memcpy(bones[i].matInit,rigid[i].data(),sizeof(bones[i].matInit));
        }

        owned->ikChainCount = definitions->IkCount();
        std::vector<mdl::IkChain> chains(owned->ikChainCount);
        std::size_t total = 0;
        for (unsigned i = 0; i < owned->ikChainCount; ++i) total += live.ikChains[i].linkCount;
        std::vector<std::uint16_t> links(total);
        std::size_t cursor = 0;
        for (unsigned i = 0; i < owned->ikChainCount; ++i) {
            BoneDefinitionIk source;
            if (!definitions->IkAt(i,source) || source.linkCount != live.ikChains[i].linkCount)
                return MMS_E_STALE;
            auto& chain = chains[i];
            chain.boneIndex = source.bone;
            chain.targetBone = source.target;
            chain.iterations = source.iterations;
            chain.maxAngle = source.maxAngle;
            chain.enabled = target.ik[i];
            chain.linkCount = std::uint8_t(source.linkCount);
            if (chain.linkCount) chain.links = links.data() + cursor;
            for (unsigned j = 0; j < source.linkCount; ++j) {
                std::uint32_t link = 0;
                if (!definitions->IkLinkAt(i,j,link) || link > UINT16_MAX) return MMS_E_ARGUMENT;
                links[cursor++] = std::uint16_t(link);
            }
        }
        owned->ikChains = chains.data();
        std::vector<mdl::BoneMorphOffsetRecord> morphs;
        if (owned->physicsMode == 2 && live.boneMorphCount) {
            if (live.boneMorphCount < 0 || !live.boneMorphTable) return MMS_E_NOT_READY;
            morphs.assign(live.boneMorphTable,live.boneMorphTable+live.boneMorphCount);
            owned->boneMorphCount = live.boneMorphCount;
            owned->boneMorphTable = morphs.data();
        }
        auto selectors = target.selectors;
        std::vector<mdl::BoneRecord> attachments;
        DisplayDraftDependencies candidate;
        if (auto r = BindDisplayDraftParents(app,slot,selectors,attachments,candidate)) return r;
        owned->boneOrderCount = definitions->SelectorCount();
        owned->boneOrderTable = selectors.data();
        std::unique_ptr<mdl::ModelRecord> proxy;
        std::array<unsigned char*,2> slots{reinterpret_cast<unsigned char*>(owned.get()),nullptr};
        if (!attachments.empty()) {
            proxy = std::make_unique<mdl::ModelRecord>();
            proxy->boneCount = unsigned(attachments.size());
            proxy->boneTable = attachments.data();
            slots[1] = reinterpret_cast<unsigned char*>(proxy.get());
        }

        // Hold the immutable CPU exports across pointer moves. Physics remains
        // at the current live result, with no simulation step or readback.
        static thread_local std::shared_ptr<const BoneTransformContext> math;
        if (!math) math = BoneTransformContext::Create();
        if (!math) return MMS_E_NOT_READY;
        const int physicsMode = app.NativePhysicsMode();
        const bool poles = viewport_corner_settings::LegIkPoleEnabled();
        for (unsigned char phase = 0; phase < 2; ++phase) {
            BonePreparePosePrivate(*owned,physicsMode,*math);
            for (int layer : layers)
                BoneFrameTransformPrivate(*owned,phase,layer,slots.data(),physicsMode,*math,poles);
        }
        if (!pose.empty()) {
            for (const auto& entry : pose) if (!bone_scale::Valid(entry.second)) return MMS_E_ARGUMENT;
            rigid.resize(bones.size());
            for (unsigned i = 0; i < owned->boneCount; ++i)
                std::memcpy(rigid[i].data(),bones[i].matInit,sizeof(bones[i].matInit));
            std::vector<bone_scale::Transform> scaled;
            bone_scale::BuildTransformsPrivate(*owned,pose,rigid,scaled);
            for (unsigned i = 0; i < owned->boneCount; ++i)
                std::memcpy(bones[i].matInit,scaled[i].data(),sizeof(bones[i].matInit));
        }
        for (const auto& bone : bones) {
            if (!DisplayDraftFinite(bone.matInit) || !DisplayDraftFinite(bone.matExtra) ||
                bone.matInit[15] == 0) return MMS_E_NOT_READY;
        }
        deps.parents.swap(candidate.parents);
        out.swap(bones);
        return MMS_OK;
    });
}
