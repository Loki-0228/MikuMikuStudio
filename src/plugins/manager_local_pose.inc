// Included inside Manager::Impl. Validate all spans before borrowing any
// native state. The UI thread does not yield between sampling and copying.
    static bool ValidPoseHeader(const MmsLocalPoseViewV1* view, bool allowContext = false) noexcept {
        if (!PoseSpan(view,1) || !Valid(view) || view->h.size != sizeof(*view) || view->reserved) return false;
        if (!view->object.id.lo && !view->object.id.hi)
            return allowContext && !view->object.generation && view->modelSlot == UINT32_MAX;
        return view->object.generation && (view->modelSlot == UINT32_MAX || view->modelSlot < 255);
    }
    static MmsResult MMS_CALL ReadLocalBones(void* context, MmsLocalPoseViewV1* view,
        MmsLocalBonePoseV1* poses, uint32_t count, uint32_t first, MmsId* ids) {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& i = *static_cast<Instance*>(context);
            auto& host = *i.host;
            if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
            if (host.closing || i.stopping || i.ui.stopping || !host.readLocalBones) return MMS_E_NOT_READY;
            if (!i.poseRead && !i.poseEdit) return MMS_E_UNSUPPORTED;
            if (host.samplingPose || host.registry.Input().Completing()) return MMS_E_BUSY;
            if (!ValidPoseHeader(view,!count) || (!count && first) || first > UINT32_MAX - count ||
                !PoseSpan(poses,count) || (ids && !PoseSpan(ids,count)) ||
                PoseOverlap(view,1,poses,count) || (ids &&
                (PoseOverlap(view,1,ids,count) || PoseOverlap(poses,count,ids,count)))) return MMS_E_ARGUMENT;
            host.samplingPose = true;
            struct Reset { bool& flag; ~Reset() { flag = false; } } reset{host.samplingPose};
            MmsLocalPoseViewV1 sample{Header<MmsLocalPoseViewV1>(), view->object,
                host.registry.Refresh().ProjectEpoch(), 0, view->modelSlot};
            if (auto r = host.readLocalBones(sample,poses,count,first,ids)) return r;
            *view = sample;
            return MMS_OK;
        });
    }
    static bool ValidDisplayPayloads(const MmsDisplayKeySetV1* view, const MmsRegisteredDisplayKeyV1* rows,
        uint32_t count, const uint8_t* ik, uint32_t ikCount, const MmsDisplayParentV1* parents, uint32_t parentCount) {
        return !view->reserved && (rows || (!ik && !parents)) && PoseSpan(ik,ikCount) && PoseSpan(parents,parentCount) &&
            !PoseOverlap(view,1,ik,ikCount) && !PoseOverlap(view,1,parents,parentCount) &&
            !PoseOverlap(rows,count,ik,ikCount) && !PoseOverlap(rows,count,parents,parentCount) &&
            !PoseOverlap(ik,ikCount,parents,parentCount);
    }
    template<class View, class Row, class Reader, class... Extra>
    static MmsResult ReadPoseArray(void* context, View* view, Row* rows, uint32_t capacity, Reader reader, Extra... extra) {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& i = *static_cast<Instance*>(context);
            auto& host = *i.host;
            if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
            const auto& read = host.*reader;
            if (host.closing || i.stopping || i.ui.stopping || !read) return MMS_E_NOT_READY;
            if (!i.poseRead && !i.poseEdit) return MMS_E_UNSUPPORTED;
            if (host.samplingPose || host.registry.Input().Completing()) return MMS_E_BUSY;
            if (!PoseSpan(view,1) || !Valid(view) || view->h.size != sizeof(*view) ||
                !view->object.generation || (!view->object.id.lo && !view->object.id.hi) ||
                (view->modelSlot != UINT32_MAX && view->modelSlot >= 255) ||
                !PoseSpan(rows,capacity) || PoseOverlap(view,1,rows,capacity)) return MMS_E_ARGUMENT;
            if constexpr (std::is_same_v<View,MmsLocalMorphViewV1> || std::is_same_v<View,MmsPoseTrackViewV1>)
                if (view->reserved) return MMS_E_ARGUMENT;
            if constexpr (std::is_same_v<View,MmsPoseTrackViewV1>)
                if (view->reserved2) return MMS_E_ARGUMENT;
            if constexpr (std::is_same_v<View,MmsDisplayKeySetV1>)
                if (!ValidDisplayPayloads(view,rows,capacity,extra...)) return MMS_E_ARGUMENT;
            host.samplingPose = true;
            struct Reset { bool& flag; ~Reset() { flag = false; } } reset{host.samplingPose};
            View sample{Header<View>(), view->object};
            sample.projectEpoch = host.registry.Refresh().ProjectEpoch();
            sample.modelSlot = view->modelSlot;
            if (auto r = read(sample,rows,capacity,extra...)) return r;
            *view = sample;
            return MMS_OK;
        });
    }
    static MmsResult MMS_CALL ReadBoneKeys(void* context, MmsBoneKeySetV1* view,
        MmsRegisteredBoneKeyV1* rows, uint32_t capacity) {
        return ReadPoseArray(context,view,rows,capacity,&Impl::readBoneKeys);
    }
    static MmsResult MMS_CALL ReadMorphKeys(void* context, MmsMorphKeySetV1* view,
        MmsRegisteredMorphKeyV1* rows, uint32_t capacity) {
        return ReadPoseArray(context,view,rows,capacity,&Impl::readMorphKeys);
    }
    static MmsResult MMS_CALL ReadLocalMorphs(void* context, MmsLocalMorphViewV1* view,
                                              float* weights, uint32_t capacity) {
        return ReadPoseArray(context,view,weights,capacity,&Impl::readLocalMorphs);
    }
    static MmsResult MMS_CALL ReadTrackStates(void* context, MmsPoseTrackViewV1* view,
                                             MmsPoseTrackStateV1* rows, uint32_t capacity) {
        return ReadPoseArray(context,view,rows,capacity,&Impl::readTrackStates);
    }
    static MmsResult MMS_CALL ReadDisplayKeys(void* context, MmsDisplayKeySetV1* view,
        MmsRegisteredDisplayKeyV1* rows, uint32_t capacity, uint8_t* ik, uint32_t ikCapacity,
        MmsDisplayParentV1* parents, uint32_t parentCapacity) {
        return ReadPoseArray(context,view,rows,capacity,&Impl::readDisplayKeys,ik,ikCapacity,parents,parentCapacity);
    }
    static MmsResult MMS_CALL PreviewDisplayKeys(void* context, const MmsDisplayKeyModelEditV1* request,
        MmsDisplayKeyPreviewV1* out, uint8_t* ik, uint32_t ikCapacity,
        MmsDisplayParentStateV1* parents, uint32_t parentCapacity) {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& i = *static_cast<Instance*>(context);
            auto& host = *i.host;
            if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
            if (host.closing || i.stopping || i.ui.stopping || !host.previewDisplayKeys) return MMS_E_NOT_READY;
            if (!i.poseRead && !i.poseEdit) return MMS_E_UNSUPPORTED;
            if (host.samplingPose || host.registry.Input().Completing()) return MMS_E_BUSY;
            if (!PoseSpan(request,1) || !ValidDisplayOutput(out,ik,ikCapacity,parents,parentCapacity))
                return MMS_E_ARGUMENT;
            const auto input = *request;
            const auto& h = input.expected;
            if (!Valid(&h) || h.h.size != sizeof(h) || h.reserved || !h.object.generation ||
                (!h.object.id.lo && !h.object.id.hi) || h.modelSlot >= 255 || input.reserved ||
                !PoseSpan(input.changes,input.count)) return MMS_E_ARGUMENT;
            const auto aliasesInput = [&](const auto* dst, uint32_t n) {
                return PoseOverlap(request,1,dst,n) || PoseOverlap(input.changes,input.count,dst,n);
            };
            if (PoseOverlap(request,1,input.changes,input.count) || aliasesInput(out,1) ||
                aliasesInput(ik,ikCapacity) || aliasesInput(parents,parentCapacity)) return MMS_E_ARGUMENT;
            if (h.projectEpoch != host.registry.Refresh().ProjectEpoch()) return MMS_E_STALE;
            if (input.count > (64u * 1024u * 1024u) / sizeof(MmsDisplayKeyDeltaV1)) return MMS_E_MEMORY;
            // This read never yields, stores caller buffers or invokes a command.
            host.samplingPose = true;
            struct Reset { bool& flag; ~Reset() { flag = false; } } reset{host.samplingPose};
            return host.previewDisplayKeys(input,*out,ik,ikCapacity,parents,parentCapacity);
        });
    }
    template<class Batch, class Provider, class Permission, class Run>
    static MmsResult RunPoseCommand(void* context, const Batch* request, Provider provider,
                                    Permission permitted, Run run) {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& i = *static_cast<Instance*>(context);
            auto& host = *i.host;
            if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
            if (host.closing || i.stopping || i.ui.stopping) return MMS_E_NOT_READY;
            if (!(host.*provider) || (i.trustedHostBridge ? !i.poseRead :
                (!permitted(i) || !i.ui.selectionCommandAllowed))) return MMS_E_UNSUPPORTED;
            if (host.registry.CommandOwner() != &i.ui || host.samplingPose || GetCapture() ||
                host.registry.Input().Busy() || host.registry.Input().Completing() ||
                host.registry.Input().Active()) return MMS_E_BUSY;
            return host.SceneEditCall(i,[&]() -> MmsResult {
                if (!PoseSpan(request,1) || !Valid(request) || request->h.size != sizeof(*request))
                    return MMS_E_ARGUMENT;
                auto batch = *request;
                if (i.trustedHostBridge != bool(batch.source)) return MMS_E_UNSUPPORTED;
                std::shared_ptr<SceneEditSourceProof> proof;
                if (batch.source) {
                    if (auto r = host.ResolveSceneEditSource(i,batch.source,proof)) return r;
                }
                if (!batch.modelCount || batch.modelCount > 255 || !PoseSpan(batch.models,batch.modelCount))
                    return MMS_E_ARGUMENT;
                return run(host,i,batch,proof);
            });
        });
    }
    // Each destination has already reserved its full row count. Earlier
    // model pointers must stay valid when the next model appends its rows.
    template<class T>
    static void OwnPoseRows(std::vector<T>& rows, const T*& source, uint32_t count) {
        if (!count) return;
        const auto offset = rows.size();
        rows.insert(rows.end(),source,source+count);
        source = rows.data()+offset;
    }
    template<class ModelEdit, class Delta, class Batch, class Provider>
    static MmsResult ApplyRegisteredKeys(void* context, const Batch* request, Provider provider) {
        return RunPoseCommand(context, request, provider,
            [](const Instance& i) { return i.poseKeysEdit; },
            [provider](Impl& host, const Instance&, Batch& batch, const auto& proof) -> MmsResult {
                if (batch.reserved) return MMS_E_ARGUMENT;
                std::vector<ModelEdit> models(batch.models,batch.models+batch.modelCount);
                const auto epoch = host.registry.Refresh().ProjectEpoch();
                size_t count = 0;
                for (uint32_t n = 0; n < batch.modelCount; ++n) {
                    const auto& model = models[n];
                    const auto& h = model.expected;
                    if (!Valid(&h) || h.h.size != sizeof(h) || !h.object.generation ||
                        (!h.object.id.lo && !h.object.id.hi) || h.modelSlot >= 255 ||
                        (n && h.modelSlot <= models[n-1].expected.modelSlot) ||
                        model.reserved || !model.count || !PoseSpan(model.changes,model.count))
                        return MMS_E_ARGUMENT;
                    if constexpr (std::is_same_v<ModelEdit,MmsDisplayKeyModelEditV1>)
                        if (h.reserved) return MMS_E_ARGUMENT;
                    if (h.projectEpoch != epoch) return MMS_E_STALE;
                    count += model.count;
                }
                if (count > (64u * 1024u * 1024u) / sizeof(Delta)) return MMS_E_MEMORY;
                std::vector<Delta> rows;
                rows.reserve(count);
                for (auto& model : models) OwnPoseRows(rows,model.changes,model.count);
                batch.models = models.data();
                return (host.*provider)(batch,proof);
            });
    }
    static MmsResult MMS_CALL ApplyBoneKeys(void* context, const MmsBoneKeyBatchV1* request) {
        return ApplyRegisteredKeys<MmsBoneKeyModelEditV1,MmsBoneKeyDeltaV1>(context,request,&Impl::applyBoneKeys);
    }
    static MmsResult MMS_CALL ApplyMorphKeys(void* context, const MmsMorphKeyBatchV1* request) {
        return ApplyRegisteredKeys<MmsMorphKeyModelEditV1,MmsMorphKeyDeltaV1>(context,request,&Impl::applyMorphKeys);
    }
    static MmsResult MMS_CALL ApplyDisplayKeys(void* context, const MmsDisplayKeyBatchV1* request) {
        return ApplyRegisteredKeys<MmsDisplayKeyModelEditV1,MmsDisplayKeyDeltaV1>(context,request,&Impl::applyDisplayKeys);
    }
    static MmsResult MMS_CALL ApplyPoseBatch(void* context, const MmsPoseBatchV1* request) {
        return RunPoseCommand(context, request, &Impl::applyPoseBatch,
            [](const Instance& i) { return i.poseBatchEdit || i.poseFlagsEdit || i.poseKeysEdit; },
            [](Impl& host, const Instance& i, MmsPoseBatchV1& batch, const auto& proof) -> MmsResult {
                if (batch.reserved) return MMS_E_ARGUMENT;
                if (!i.trustedHostBridge && batch.morphKeyCount && !i.poseKeysEdit) return MMS_E_UNSUPPORTED;
                constexpr size_t limit = 64u * 1024u * 1024u;
                if (batch.morphKeyCount > limit / sizeof(MmsMorphKeyDeltaV1)) return MMS_E_MEMORY;
                if (batch.projectEpoch != host.registry.Refresh().ProjectEpoch()) return MMS_E_STALE;
                // Own the nested input before the first possible window callback.
                std::vector<MmsPoseModelEditV1> models(batch.models,batch.models+batch.modelCount);
                std::vector<MmsMorphKeyModelEditV1> keyModels;
                size_t bones = 0, morphs = 0, flags = 0, keys = 0;
                for (uint32_t n = 0; n < batch.modelCount; ++n) {
                    auto& model = models[n];
                    if (!i.trustedHostBridge && ((model.flagEditCount && !i.poseFlagsEdit) ||
                        (model.morphKeys && !i.poseKeysEdit) ||
                        ((model.boneEditCount || model.morphEditCount) && !i.poseBatchEdit)))
                        return MMS_E_UNSUPPORTED;
                    if (!model.object.generation || (!model.object.id.lo && !model.object.id.hi) ||
                        model.modelSlot >= 255 || (n && model.modelSlot <= models[n-1].modelSlot) ||
                        (!model.boneEditCount && !model.morphEditCount && !model.flagEditCount && !model.morphKeys) ||
                        (model.boneEditCount || model.flagEditCount) != bool(model.bonePoolGeneration) ||
                        (model.morphEditCount || model.morphKeys) != bool(model.morphPoolGeneration) ||
                        !PoseSpan(model.bones,model.boneEditCount) ||
                        !PoseSpan(model.flags,model.flagEditCount) ||
                        !PoseSpan(model.morphs,model.morphEditCount)) return MMS_E_ARGUMENT;
                    if (model.morphKeys) {
                        if (!PoseSpan(model.morphKeys,1)) return MMS_E_ARGUMENT;
                        if (keyModels.empty()) keyModels.reserve(batch.modelCount);
                        const auto& input = keyModels.emplace_back(*model.morphKeys);
                        model.morphKeys = &input;
                        const auto& h = input.expected;
                        if (!Valid(&h) || h.h.size != sizeof(h) || input.reserved || !input.count ||
                            !PoseSpan(input.changes,input.count)) return MMS_E_ARGUMENT;
                        if (h.object.id.lo != model.object.id.lo || h.object.id.hi != model.object.id.hi ||
                            h.object.generation != model.object.generation || h.modelSlot != model.modelSlot ||
                            h.poolGeneration != model.morphPoolGeneration || h.projectEpoch != batch.projectEpoch ||
                            h.sceneRevision != batch.sceneRevision || h.frame != batch.frame) return MMS_E_STALE;
                        keys += input.count;
                    }
                    bones += model.boneEditCount;
                    morphs += model.morphEditCount;
                    flags += model.flagEditCount;
                }
                if (bones * sizeof(MmsKeyedBoneEditV1) + morphs * sizeof(MmsMorphWeightEditV1) +
                    flags * sizeof(MmsBoneEditFlagV1) + keys * sizeof(MmsMorphKeyDeltaV1) > limit)
                    return MMS_E_MEMORY;
                if (keys != batch.morphKeyCount || (!flags && batch.physicsMode)) return MMS_E_ARGUMENT;
                std::vector<MmsKeyedBoneEditV1> boneRows;
                std::vector<MmsMorphWeightEditV1> morphRows;
                std::vector<MmsBoneEditFlagV1> flagRows;
                std::vector<MmsMorphKeyDeltaV1> keyRows;
                boneRows.reserve(bones);
                morphRows.reserve(morphs);
                flagRows.reserve(flags);
                keyRows.reserve(keys);
                for (auto& input : keyModels) OwnPoseRows(keyRows,input.changes,input.count);
                for (auto& model : models) {
                    OwnPoseRows(flagRows,model.flags,model.flagEditCount);
                    OwnPoseRows(boneRows,model.bones,model.boneEditCount);
                    OwnPoseRows(morphRows,model.morphs,model.morphEditCount);
                }
                batch.models = models.data();
                return host.applyPoseBatch(batch,proof);
            });
    }
    static MmsResult MMS_CALL ApplyLocalBones(void* context, const MmsLocalPoseViewV1* view,
        const MmsLocalBoneEditV1* rows, uint32_t count) {
        return Boundary([&]() -> MmsResult {
            if (!context) return MMS_E_ARGUMENT;
            auto& i = *static_cast<Instance*>(context);
            auto& host = *i.host;
            if (GetCurrentThreadId() != host.thread) return MMS_E_THREAD;
            if (host.closing || i.stopping || i.ui.stopping) return MMS_E_NOT_READY;
            if (!i.poseEdit || !i.ui.selectionCommandAllowed || !host.applyLocalBones) return MMS_E_UNSUPPORTED;
            if (host.registry.CommandOwner() != &i.ui || host.samplingPose || GetCapture() ||
                host.registry.Input().Busy() || host.registry.Input().Completing() ||
                host.registry.Input().Active()) return MMS_E_BUSY;
            return host.SceneEditCall(i,[&]() -> MmsResult {
                if (!ValidPoseHeader(view) || view->modelSlot == UINT32_MAX || !count ||
                    count > view->boneCount || count > UINT16_MAX || !PoseSpan(rows,count) ||
                    PoseOverlap(view,1,rows,count)) return MMS_E_ARGUMENT;
                const auto expected = *view;
                if (expected.projectEpoch != host.registry.Refresh().ProjectEpoch()) return MMS_E_STALE;
                // A synchronous native publication can run window callbacks.
                // Keep the common one-bone command on the stack.
                if (count == 1) {
                    const auto row = *rows;
                    return host.applyLocalBones(expected,&row,1);
                }
                const std::vector<MmsLocalBoneEditV1> copy(rows,rows+count);
                return host.applyLocalBones(expected,copy.data(),count);
            });
        });
    }
