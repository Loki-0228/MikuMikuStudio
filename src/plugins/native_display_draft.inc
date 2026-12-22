// Included in native_display_keys.cpp. The input router owns this object.
// No caller buffers or writable views of the scene survive a service call.
namespace {
struct DisplaySample {
    MmsDisplayKeyPreviewV1 preview{};
    std::vector<uint8_t> ik;
    std::vector<MmsDisplayParentStateV1> parents;
    std::vector<MmsDisplayKeyDeltaV1> changes;

    // Evaluation already resolved each ID uniquely. Subsequent pointer reads
    // can use the registered channel/index pair without scanning every bone.
    bool TargetsCurrent(MMDApp& app) const noexcept {
        for (const auto& d : changes) {
            if (d.field != MMS_DISPLAY_EDIT_PARENT || d.afterParent.modelIndex < 0) continue;
            const auto* raw = app.ModelSlot(unsigned(d.afterParent.modelIndex));
            const auto index = unsigned(d.afterParent.boneIndex);
            MmsObjectRef owner{};
            MmsId bone{};
            if (!raw || !FindSceneObjectIdentity(raw,owner) || owner.generation != d.afterObject.generation ||
                owner.id.lo != d.afterObject.id.lo || owner.id.hi != d.afterObject.id.hi ||
                !mdl::Mdl(raw)->boneTable || index >= mdl::Mdl(raw)->boneCount ||
                !FindSceneElementIdentity(raw,MMS_CHANNEL_BONES,index,bone) ||
                bone.lo != d.afterBone.lo || bone.hi != d.afterBone.hi) return false;
        }
        return true;
    }

    MmsResult Evaluate(MMDApp& app, const MmsDisplayKeyModelEditV1& request) {
        const auto& h = request.expected;
        ik.resize(h.ikCount);
        parents.resize(h.parentCount);
        if (auto r = PreviewDisplayKeyPayload(app,request,preview,ik.data(),h.ikCount,parents.data(),h.parentCount))
            return r;
        changes.assign(request.changes,request.changes+request.count);
        return MMS_OK;
    }
    bool SameImage(const DisplaySample& other) const noexcept {
        return preview.visible == other.preview.visible && ik == other.ik &&
            parents.size() == other.parents.size() && (parents.empty() ||
                !std::memcmp(parents.data(),other.parents.data(),parents.size()*sizeof(parents[0])));
    }
};

struct DisplayGesture final : UiDisplayDraft, display_preview::Source {
    MMDApp& app;
    const MmsDisplayKeySetV1 expected;
    const std::function<MmsResult()> access;
    SharedHistory* const history = NativeHistory(&app);
    const uint64_t generation = app.SceneGeneration();
    const unsigned selection = app.SelectedModelSlot();
    const int physics = app.PlaybackPhysicsMode();
    const int nativePhysics = app.NativePhysicsMode();
    const bool overridden = app.NativePhysicsOverridden();
    const bool poles = viewport_corner_settings::LegIkPoleEnabled();
    std::unique_ptr<PreparedDisplayKeyDeletion> guard;
    const mdl::BoneRecord* bones = nullptr;
    uint32_t boneCount = 0;
    std::vector<unsigned> ikBones;
    DisplaySample applied, staged;
    bool pending = false, repeat = false;
    HWND previewCapture = nullptr;
    DisplayDraftDependencies dependencies;
    std::shared_ptr<const display_preview::State> view;

    DisplayGesture(MMDApp& a, const MmsDisplayKeySetV1& h, std::function<MmsResult()> check)
        : app(a), expected(h), access(std::move(check)) {}
    ~DisplayGesture() override { WithdrawPreview(); }

    // A dropped or failed gesture only removes its own render source.
    void WithdrawPreview() noexcept override {
        if (display_preview::source == this) display_preview::source = nullptr;
        if (view) {
            view.reset();
            if (history && NativeHistory(&app) == history) updates::RequestViewport(&app,false);
        }
    }
    bool Current() const noexcept override {
        if (access() || !history || history != NativeHistory(&app) || app.SceneGeneration() != generation ||
            app.SceneRevision() != expected.sceneRevision || app.SelectedModelSlot() != selection ||
            app.CurrentFrame() != expected.frame || app.PlaybackPhysicsMode() != physics ||
            app.NativePhysicsMode() != nativePhysics || app.NativePhysicsOverridden() != overridden ||
            viewport_corner_settings::LegIkPoleEnabled() != poles ||
            app.RecordingWindow() || app.CameraMode() || !guard || !guard->IsCurrent()) return false;
        const auto& model = *mdl::Mdl(app.ModelSlot(expected.modelSlot));
        if (model.boneTable != bones || model.boneCount != boneCount) return false;
        for (unsigned i=0; i<ikBones.size(); ++i)
            if (model.ikChains[i].boneIndex != ikBones[i]) return false;
        return dependencies.Current(app) && applied.TargetsCurrent(app) &&
            (!pending || repeat || staged.TargetsCurrent(app));
    }
    std::shared_ptr<const display_preview::State> Acquire(const MMDApp& owner) const noexcept override {
        return &owner == &app && view && GetCapture() == previewCapture && Current() ? view : nullptr;
    }
    MmsResult Begin(const MmsDisplayKeyModelEditV1& request) {
        if (auto r = access()) return r;
        if (!history || app.RecordingWindow()) return MMS_E_NOT_READY;
        if (app.CameraMode()) return MMS_E_UNSUPPORTED;
        if (display_preview::source) return MMS_E_BUSY;
        const auto* raw = app.ModelSlot(expected.modelSlot);
        if (!raw) return MMS_E_STALE;
        const auto& model = *mdl::Mdl(raw);
        if (expected.ikCount != model.ikChainCount || expected.parentCount != model.boneOrderCount)
            return MMS_E_STALE;
        if (expected.ikCount > model.boneCount || expected.parentCount > uint64_t(model.boneCount)+1)
            return MMS_E_CONFLICT;
        for (uint32_t i=0; i<request.count; ++i) {
            const auto& d = request.changes[i];
            if (d.after != d.before || std::memcmp(&d.afterParent,&d.beforeParent,sizeof(d.afterParent)) ||
                std::memcmp(&d.afterObject,&d.beforeObject,sizeof(d.afterObject)) ||
                std::memcmp(&d.afterBone,&d.beforeBone,sizeof(d.afterBone))) return MMS_E_ARGUMENT;
        }
        if (auto r = applied.Evaluate(app,request)) return r;
        if (auto r = PrepareDisplayKeyZeroRead(app,expected.modelSlot,guard)) return r;
        bones = model.boneTable;
        boneCount = model.boneCount;
        ikBones.reserve(expected.ikCount);
        for (unsigned i=0; i<expected.ikCount; ++i) ikBones.push_back(model.ikChains[i].boneIndex);
        return MMS_OK;
    }
    MmsResult Read(MmsDisplayKeyPreviewV1& out, uint8_t* ik, uint32_t ikCapacity,
                   MmsDisplayParentStateV1* parents, uint32_t parentCapacity) const override {
        if (!Current()) return MMS_E_STALE;
        if (ikCapacity < expected.ikCount || parentCapacity < expected.parentCount) return MMS_E_MEMORY;
        if (expected.ikCount) std::copy(applied.ik.begin(),applied.ik.end(),ik);
        if (expected.parentCount) std::copy(applied.parents.begin(),applied.parents.end(),parents);
        out = applied.preview;
        return MMS_OK;
    }
    MmsResult Stage(const MmsDisplayKeyModelEditV1& request) override {
        if (!Current() || request.count != applied.changes.size() ||
            std::memcmp(&request.expected,&expected,sizeof(expected))) return MMS_E_STALE;
        bool same = true;
        for (uint32_t i=0; i<request.count; ++i) {
            const auto& old = applied.changes[i];
            auto fixed = request.changes[i];
            fixed.after = old.after;
            fixed.afterParent = old.afterParent;
            fixed.afterObject = old.afterObject;
            fixed.afterBone = old.afterBone;
            if (std::memcmp(&old,&fixed,sizeof(old))) return MMS_E_STALE;
            same &= !std::memcmp(&old,&request.changes[i],sizeof(old));
        }
        // Keep the previous candidate intact if a second update in this
        // callback fails. Identical pointer samples need no new allocation.
        if (!same) {
            if (!pending || repeat) {
                if (auto r = staged.Evaluate(app,request)) return r;
            } else {
                DisplaySample next;
                if (auto r = next.Evaluate(app,request)) return r;
                staged = std::move(next);
            }
        }
        repeat = same;
        pending = true;
        return MMS_OK;
    }
    MmsResult BuildView(std::shared_ptr<const display_preview::State>& next, DisplayDraftDependencies& refs) {
        if (!(staged.preview.flags & MMS_DISPLAY_PREVIEW_LIVE_CHANGED)) return MMS_OK;
        const auto& model = *mdl::Mdl(app.ModelSlot(expected.modelSlot));
        auto state = std::make_shared<display_preview::State>();
        state->model = &model;
        state->visible = staged.preview.visible;
        state->ik = staged.ik;
        // The viewport skips live initialization while a draft is active.
        // A model first revealed by this gesture still needs an affine pose.
        bool changed = state->visible && model.boneCount && model.boneTable &&
            std::all_of(std::begin(model.boneTable[0].matInit),std::end(model.boneTable[0].matInit),
                        [](float v) { return v == 0; });
        for (uint32_t i=0; i<expected.ikCount; ++i) changed |= staged.ik[i] != model.ikChains[i].enabled;
        const auto* order = static_cast<const mdl::BoneOrderEntry*>(model.boneOrderTable);
        DisplayDeletionTarget target;
        target.selectors.reserve(expected.parentCount);
        for (uint32_t i=0; i<expected.parentCount; ++i) {
            const auto& p = staged.parents[i];
            auto& t = target.selectors.emplace_back(order[i]);
            t.linkedModel = p.parent.modelIndex;
            t.linkedBone = p.parent.boneIndex;
            t.windowStart = p.windowStart;
            t.windowEnd = p.windowEnd;
            changed |= std::memcmp(&t,&order[i],sizeof(t)) != 0;
        }
        if (changed) {
            target.visible = state->visible;
            target.ik = staged.ik;
            if (auto r = BuildDisplayDraftBones(app,expected.modelSlot,target,state->bones,refs)) return r;
        }
        next = std::move(state);
        return MMS_OK;
    }
    MmsResult Accept(bool final) override {
        if (!pending) return MMS_E_NOT_READY;
        if (!Current()) return MMS_E_STALE;
        pending = false;
        if (repeat) return MMS_OK;
        const bool repaint = !final && !staged.SameImage(applied);
        if (repaint) {
            if (display_preview::source && display_preview::source != this) return MMS_E_BUSY;
            std::shared_ptr<const display_preview::State> next;
            DisplayDraftDependencies refs;
            if (auto r = BuildView(next,refs)) return r;
            dependencies = std::move(refs);
            previewCapture = GetCapture();
            view = std::move(next);
            display_preview::source = view ? this : nullptr;
        }
        std::swap(applied,staged);
        if (repaint) updates::RequestViewport(&app,false);
        return MMS_OK;
    }
    MmsResult Commit() override {
        if (!Current()) return MMS_E_STALE;
        WithdrawPreview();
        const MmsDisplayKeyModelEditV1 request{expected,uint32_t(applied.changes.size()),0,applied.changes.data()};
        const MmsDisplayKeyBatchV1 batch{{sizeof(batch),1,0},0,1,0,&request};
        return ApplyDisplayKeysFromPlugin(app,batch,{});
    }
};
}

MmsResult CreateDisplayDraft(MMDApp& app, const MmsDisplayKeyModelEditV1& baseline,
                             std::function<MmsResult()> access, std::unique_ptr<UiDisplayDraft>& out) {
    if (!access || baseline.expected.modelSlot >= kModelSlotCount || !baseline.count || !baseline.changes)
        return MMS_E_ARGUMENT;
    auto draft = std::make_unique<DisplayGesture>(app,baseline.expected,std::move(access));
    if (auto r = draft->Begin(baseline)) return r;
    out = std::move(draft);
    return MMS_OK;
}
