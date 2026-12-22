// Included by native_key_commands.cpp inside the plugins namespace.
namespace signed_key_delete {
using Ledger=resource_budget::Collector;
struct Failure {MmsResult result;};
constexpr std::uint64_t preparationLimit=64ull*1024*1024;
struct Change final:HistoryChange,std::enable_shared_from_this<Change> {
    MMDApp& app;SharedHistory& history;
    const std::uint64_t binding,scene,epoch;
    const int initialFrame;
    unsigned modelSlot=0;
    std::shared_ptr<GlobalKeyDeletion> globals;
    std::shared_ptr<ModelKeyDeletion> model;
    std::shared_ptr<negative_frames::SelectedDeletion> negative;
    std::uint64_t serial=1;
    bool published=false,applied=false,gestureBound=false;
    bool ordinaryCamera=false;
    unsigned char* pluginModel=nullptr;
    legacy_undo::Receipt pluginUndoCursor;
    std::uint64_t legacyNegativeCursor=0;
    std::weak_ptr<const negative_frames::MoveGesture> gesture;
    std::uint64_t gestureBytes=0;
    Change(MMDApp& a,SharedHistory& h):app(a),history(h),binding(BoundNativePoseGeneration(&a)),
        scene(a.SceneGeneration()),epoch(h.NativeEpoch()),initialFrame(a.CurrentFrame()){}
    void UseOrdinaryModelTimeline(unsigned slot) {
        modelSlot = slot;
        pluginModel = app.ModelSlot(slot);
        if (!BoundNativePoseHistory(&app)) {
            pluginUndoCursor = legacy_undo::Capture(*mdl::Mdl(pluginModel));
            if (!pluginUndoCursor) throw std::bad_alloc();
        }
        legacyNegativeCursor = negative_frames::LegacyHistoryCursor(app);
    }
    void UseOrdinaryCameraTimeline() noexcept {
        ordinaryCamera = true;
        legacyNegativeCursor = negative_frames::LegacyHistoryCursor(app);
    }
    bool PluginTimelineCurrent() const noexcept {
        if (ordinaryCamera) return app.CameraMode() && negative_frames::LegacyHistoryCursor(app) == legacyNegativeCursor;
        if(!pluginModel)return true;
        if(app.ModelSlot(modelSlot)!=pluginModel)return false;
        const bool bound=BoundNativePoseHistory(&app)==&history;
        if(bound&&published)return true;
        return !app.CameraMode()&&app.SelectedModelSlot()==modelSlot&&
            (bound || (legacy_undo::Matches(*mdl::Mdl(pluginModel), pluginUndoCursor) &&
                       negative_frames::LegacyHistoryCursor(app) == legacyNegativeCursor));
    }
    bool MatchesCurrentTimeline() const noexcept override {
        return app.SceneGeneration() == scene && history.NativeEpoch() == epoch && PluginTimelineCurrent();
    }
    bool Current() const noexcept {
        if (app.SceneGeneration() != scene || history.NativeEpoch() != epoch) return false;
        if (ordinaryCamera || pluginModel) {
            if (NativeHistory(&app) != &history || !PluginTimelineCurrent()) return false;
            if (!published && gestureBound) {
                const auto active = gesture.lock();
                return active && active->IsCurrent();
            }
            return OrdinaryPluginSceneEditReady(app, published) &&
                (!ordinaryCamera || negative_frames::DeletionInteractionReady(app, published));
        }
        if (BoundNativePoseHistory(&app) != &history || (!published && BoundNativePoseGeneration(&app) != binding))
            return false;
        if (!published && gestureBound) {
            const auto active = gesture.lock();
            return active && active->IsCurrent();
        }
        return negative_frames::DeletionInteractionReady(app, published);
    }
    void VisitOwners(void* context,ModelDeletionOwnerVisitor visit)const {
        if(globals)globals->VisitRetainedOwners(context,visit);
        if(model)model->VisitRetainedModels(context,visit);
        if(negative)negative->VisitRetainedOwners(context,visit);
    }
    struct Candidate final:PreparedHistoryChange {
        std::shared_ptr<Change> source;
        const std::uint64_t serial,binding;
        const int frame;
        const bool forward,initial;
        bool consumed=false;
        std::unique_ptr<PreparedGlobalKeyDeletion> globals;
        std::unique_ptr<PreparedModelKeyDeletion> model;
        std::unique_ptr<negative_frames::PreparedSelectedChange> negative;
        mutable Ledger owners;
        std::uint64_t bytes=0;
        Candidate(std::shared_ptr<Change> s,bool f,bool i):source(std::move(s)),serial(source->serial),binding(BoundNativePoseGeneration(&source->app)),
            frame(source->app.CurrentFrame()),forward(f),initial(i){}
        void VisitOwners(void* context,ModelDeletionOwnerVisitor visit)const {
            source->VisitOwners(context,visit);
            if(globals)globals->VisitRetainedOwners(context,visit);
            if(model)model->VisitRetainedModels(context,visit);
            if(negative)negative->VisitRetainedOwners(context,visit);
        }
        MmsResult Measure() {
            MmsResult result=MMS_OK;
            struct Context {Ledger& ledger;MmsResult& result;} context{owners,result};
            VisitOwners(&context,[](void* raw,const std::shared_ptr<RetainedSceneObject>& owner){
                auto& c=*static_cast<Context*>(raw);
                if(c.result==MMS_OK)c.result=owner?owner->MeasureBookkeeping(c.ledger):MMS_E_STALE;
            });
            if(result)return result;
            return owners.Result().Complete()?MMS_OK:MMS_E_NOT_READY;
        }
        bool IsCurrent()const noexcept override {
            const auto& s=*source;
            if(consumed||serial!=s.serial||binding!=BoundNativePoseGeneration(&s.app)||forward==s.applied||initial==s.published||!s.Current()||
                frame!=s.app.CurrentFrame()||(initial&&frame!=s.initialFrame)||
                (globals&&!globals->IsCurrent())||(model&&!model->IsCurrent())||
                !negative||!negative->IsCurrent()||!owners.Result().Complete())return false;
            bool covered=true;
            struct Context {Ledger& ledger;bool& covered;} context{owners,covered};
            VisitOwners(&context,[](void* raw,const std::shared_ptr<RetainedSceneObject>& owner){
                auto& c=*static_cast<Context*>(raw);
                if(c.covered)c.covered=owner&&owner->CoversBookkeeping(c.ledger);
            });
            return covered;
        }
        void Publish()noexcept override {
            if(!IsCurrent())std::terminate();
            // Both guards refer to the old source. Native publication changes
            // its zero-frame dependency, so the negative half publishes the
            // already prepared result without revalidating that old baseline.
            if(globals)globals->Publish();
            if(model)model->Publish();
            negative->Publish();
            source->applied=forward;source->published=true;++source->serial;consumed=true;
        }
        bool TargetRetainedBytes(std::uint64_t& out)const noexcept override {out=bytes;return true;}
    };
    MmsResult PrepareImpl(bool forward,bool initial,std::unique_ptr<PreparedHistoryChange>& out) noexcept {
        out.reset();
        try {
            if(!PluginTimelineCurrent())return MMS_E_CONFLICT;
            if(!Current()||initial==published||forward==applied||(initial&&app.CurrentFrame()!=initialFrame))return MMS_E_STALE;
            if(serial==UINT64_MAX)return MMS_E_NOT_READY;
            const auto fixed=RetainedBytes(),limit=history.MaxBytes();
            if(fixed>=limit)return MMS_E_MEMORY;
            std::uint64_t spent=sizeof(Candidate),ledgerBytes=0;
            if(spent>(std::min)(preparationLimit,limit-fixed))return MMS_E_MEMORY;
            auto candidate=std::make_unique<Candidate>(shared_from_this(),forward,initial);
            const auto available=[&]()->std::uint64_t {
                const auto retained=Ledger::Sum(fixed,candidate->owners.Result().totalBytes);
                if(retained>limit)throw Failure{MMS_E_MEMORY};
                const auto cap=(std::min)(preparationLimit,limit-retained);
                if(spent>cap)throw Failure{MMS_E_MEMORY};
                return cap-spent;
            };
            const auto measure=[&] {
                if(const auto result=candidate->Measure())throw Failure{result};
                const auto current=candidate->owners.StorageBytes();
                spent=Ledger::Sum(spent,current-ledgerBytes);ledgerBytes=current;
                (void)available();
            };
            measure();
            auto remaining=available();const auto granted=remaining;
            if(globals){if(auto result=globals->PrepareSignedBudgeted(forward,remaining,candidate->globals))return result;}
            if(model){if(auto result=model->PrepareSignedBudgeted(forward,remaining,candidate->model))return result;}
            spent=Ledger::Sum(spent,granted-remaining);
            // Late pose parents are charged before the negative participant can
            // consume the remainder. Shared model/parent holders count once.
            measure();
            negative_frames::DeletionTargets targets{candidate->globals.get(),candidate->model.get(),modelSlot};
            remaining=available();const auto negativeGranted=remaining;
            if(auto result=negative->PrepareSigned(forward,initial,targets,remaining,candidate->negative))return result;
            spent=Ledger::Sum(spent,negativeGranted-remaining);
            measure();
            candidate->bytes=Ledger::Sum(fixed,candidate->owners.Result().totalBytes);
            if(!candidate->IsCurrent())return MMS_E_STALE;
            out=std::move(candidate);return MMS_OK;
        }catch(const Failure& f){return f.result;}
        catch(const std::bad_alloc&){return MMS_E_MEMORY;}
        catch(const std::length_error&){return MMS_E_MEMORY;}
        catch(const std::invalid_argument&){return MMS_E_ARGUMENT;}
        catch(...){return MMS_E_FAILED;}
    }
    MmsResult Prepare(bool forward,std::unique_ptr<PreparedHistoryChange>& out)override{return PrepareImpl(forward,false,out);}
    MmsResult PrepareInitial(SharedHistory& requested,bool,std::unique_ptr<PreparedHistoryChange>& out)override {
        out.reset();if(&requested!=&history)return MMS_E_ARGUMENT;
        return PrepareImpl(true,true,out);
    }
    std::uint64_t RetainedBytes()const noexcept override {
        std::uint64_t bytes=Ledger::Sum(sizeof(*this)+4*sizeof(void*),gestureBytes);
        const auto add=[&](const auto& part){if(part){const auto amount=part->RetainedBytes();bytes=amount>UINT64_MAX-bytes?UINT64_MAX:bytes+amount;}};
        add(globals);add(model);add(negative);return bytes;
    }
    bool RequiresPhysicsReset()const noexcept override {
        return (globals&&globals->RequiresPhysicsReset())||(model&&model->RequiresPhysicsReset())||(negative&&negative->RequiresPhysicsReset());
    }
    HistoryEffects Effects()const noexcept override {
        auto effects=HistoryEffects::None;
        if(globals)effects=effects|globals->Effects();if(model)effects=effects|model->Effects();
        if(negative)effects=effects|negative->Effects();return effects;
    }
};
}
MmsResult PlanSignedBoneMotionRange(MMDApp& app,SharedHistory& history,unsigned slot,int first,int last,
    const std::vector<BoneMotionRangeTrack>& tracks,std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    return Boundary([&]() -> MmsResult {
        if(slot>=kModelSlotCount||!app.ModelSlot(slot)||app.CurrentFrame()<frame_limits::minimum||
           app.CurrentFrame()>frame_limits::maximum)return MMS_E_NOT_READY;
        std::vector<BoneMotionRangeTrack> positive,negative;
        if (auto status = SplitSignedBoneMotionRange(first, last, tracks, positive, negative)) return status;
        auto change=std::make_shared<signed_key_delete::Change>(app,history);
        change->UseOrdinaryModelTimeline(slot);
        if(!positive.empty())if(auto result=PlanSignedModelBoneRange(app,slot,(std::max)(0,first),last,positive,change->model))return result;
        if(auto result=negative_frames::PlanBoneMotionRange(app,slot,first,(std::min)(last,-1),negative,bool(change->model),change->negative))return result;
        if(!change->negative)return MMS_OK;
        out=std::move(change);return MMS_OK;
    });
}
namespace {
template<class PlanPositive>
MmsResult PlanCameraMotionChange(MMDApp& app, SharedHistory& history, int first, int last,
    const std::vector<CameraMotionRangeKey>& keys, PlanPositive positive, std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if(!app.CameraMode()||app.CurrentFrame()<frame_limits::minimum||app.CurrentFrame()>frame_limits::maximum)
        return MMS_E_NOT_READY;
    if(first<frame_limits::minimum||last>frame_limits::maximum||first>last)return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        auto change=std::make_shared<signed_key_delete::Change>(app,history);
        change->UseOrdinaryCameraTimeline();
        const auto budget=(std::min)(signed_key_delete::preparationLimit,history.MaxBytes());
        if(last>=0)if(auto result=positive(budget,change->globals))
            return result;
        if(auto result=negative_frames::PlanCameraMotionRange(app,first,(std::min)(last,-1),keys,
            bool(change->globals),budget,change->negative))return result;
        if(change->globals&&!change->negative)return MMS_E_FAILED;
        if(change->negative)out=std::move(change);
        return MMS_OK;
    });
}
}
MmsResult PlanSignedCameraMotionRange(MMDApp& app,SharedHistory& history,int first,int last,
    const std::vector<CameraMotionRangeKey>& keys,std::shared_ptr<HistoryChange>& out) noexcept {
    return PlanCameraMotionChange(app, history, first, last, keys, [&](auto budget, auto& prepared) {
        return PlanPositiveCameraMotionRange(app, (std::max)(0, first), last, keys, budget, prepared);
    }, out);
}
MmsResult PlanNegativeCameraPoseRegistration(MMDApp& app, SharedHistory& history, const std::array<double,11>& values,
    std::uint32_t fields, std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if (!app.CameraMode() || NativeHistory(&app) != &history) return MMS_E_NOT_READY;
    return Boundary([&]() -> MmsResult {
        auto change = std::make_shared<signed_key_delete::Change>(app, history);
        change->UseOrdinaryCameraTimeline();
        const auto budget = (std::min)(signed_key_delete::preparationLimit, history.MaxBytes());
        if (const auto result = negative_frames::PlanCameraPoseRegistration(app, values, fields, budget, change->negative))
            return result;
        if (change->negative) out = std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanLegacyCameraSlots(MMDApp& app, SharedHistory& history, const std::vector<LegacyCameraKeySlot>& slots,
    std::shared_ptr<HistoryChange>& out) noexcept {
    return PlanCameraMotionChange(app, history, 0, 0, {}, [&](auto budget, auto& prepared) {
        return PlanPositiveLegacyCameraSlots(app, slots, budget, prepared);
    }, out);
}
MmsResult PlanSignedEnvironmentMotionRange(MMDApp& app,SharedHistory& history,curve_host::Kind kind,
    int first,int last,const std::vector<EnvironmentMotionRangeKey>& keys,
    std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if(NativeHistory(&app)!=&history||!app.CameraMode()||!negative_frames::DeletionInteractionReady(app))
        return MMS_E_NOT_READY;
    if(const auto result=history.CheckNativeEdit())return result;
    using Kind=curve_host::Kind;
    if(kind!=Kind::Light&&kind!=Kind::Shadow&&kind!=Kind::Gravity)return MMS_E_ARGUMENT;
    if(first<frame_limits::minimum||last>frame_limits::maximum||first>last)return MMS_E_ARGUMENT;
    int previous=first-1;
    bool hasZero=false;
    const auto integer=[](double value,double minimum,double maximum){
        return value>=minimum&&value<=maximum&&std::trunc(value)==value;
    };
    for(const auto& key:keys){
        if(key.frame<=previous||key.frame>last)return MMS_E_ARGUMENT;
        previous=key.frame;
        hasZero|=key.frame==0;
        const auto& value=key.values;
        for(double lane:value)
            if(!std::isfinite(lane)||std::abs(lane)>(std::numeric_limits<float>::max)())return MMS_E_ARGUMENT;
        if(kind==Kind::Shadow&&(!integer(value[0],0,2)||value[1]<0||value[1]>1))return MMS_E_ARGUMENT;
        if(kind==Kind::Gravity&&(!integer(value[4],INT32_MIN,INT32_MAX)||!integer(value[5],0,1)))return MMS_E_ARGUMENT;
    }
    if(first<=0&&last>=0&&!hasZero)return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        auto change=std::make_shared<signed_key_delete::Change>(app,history);
        change->UseOrdinaryCameraTimeline();
        if(!change->Current())return MMS_E_NOT_READY;
        const auto budget=(std::min)(signed_key_delete::preparationLimit,history.MaxBytes());
        if(last>=0)if(const auto result=PlanPositiveEnvironmentMotionRange(app,kind,(std::max)(0,first),last,
            keys,budget,change->globals))return result;
        if(const auto result=negative_frames::PlanEnvironmentMotionRange(app,kind,first,(std::min)(last,-1),
            keys,bool(change->globals),budget,change->negative))return result;
        if(change->globals&&!change->negative)return MMS_E_FAILED;
        if(change->negative)out=std::move(change);
        return MMS_OK;
    });
}
MmsResult PlanSignedAccessoryMotionRange(MMDApp& app,SharedHistory& history,unsigned slot,
    int first,int last,const std::vector<AccessoryMotionRangeKey>& keys,std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if(slot>=kModelSlotCount||!app.AccessorySlot(slot)||NativeHistory(&app)!=&history||
        !app.CameraMode()||!negative_frames::DeletionInteractionReady(app))return MMS_E_NOT_READY;
    if(const auto result=history.CheckNativeEdit())return result;
    if(first<frame_limits::minimum||last>frame_limits::maximum||first>last)return MMS_E_ARGUMENT;
    return Boundary([&]() -> MmsResult {
        auto change=std::make_shared<signed_key_delete::Change>(app,history);
        change->UseOrdinaryCameraTimeline();
        if(!change->Current())return MMS_E_NOT_READY;
        const auto budget=(std::min)(signed_key_delete::preparationLimit,history.MaxBytes());
        if(last>=0)if(const auto result=PlanPositiveAccessoryMotionRange(app,slot,(std::max)(0,first),last,
            keys,budget,change->globals))return result;
        if(const auto result=negative_frames::PlanAccessoryMotionRange(app,slot,first,(std::min)(last,-1),
            keys,bool(change->globals),budget,change->negative))return result;
        if(change->globals&&!change->negative)return MMS_E_FAILED;
        if(change->negative)out=std::move(change);
        return MMS_OK;
    });
}
namespace signed_key_delete {
template<class Planner>
MmsResult PlanAuthorEdit(MMDApp& app,SharedHistory& history,Planner plan,
    std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();
    if(!app.CameraMode()||NativeHistory(&app)!=&history||!negative_frames::DeletionInteractionReady(app))
        return MMS_E_NOT_READY;
    if(const auto result=history.CheckNativeEdit())return result;
    return Boundary([&]() -> MmsResult {
        auto change=std::make_shared<Change>(app,history);
        change->UseOrdinaryCameraTimeline();
        if(!change->Current())return MMS_E_NOT_READY;
        const auto budget=(std::min)(preparationLimit,history.MaxBytes());
        if(const auto result=plan(budget,change->negative))return result;
        if(change->negative)out=std::move(change);
        return MMS_OK;
    });
}
}
MmsResult PlanSignedCameraAuthorEdit(MMDApp& app,SharedHistory& history,
    const std::vector<NegativeCameraAuthorEdit>& edits,std::shared_ptr<HistoryChange>& out) noexcept {
    return signed_key_delete::PlanAuthorEdit(app,history,[&](auto budget,auto& change){
        return negative_frames::PlanCameraAuthorEdit(app,edits,budget,change);
    },out);
}
MmsResult PlanSignedEnvironmentAuthorEdit(MMDApp& app,SharedHistory& history,curve_host::Kind kind,
    const std::vector<NegativeEnvironmentAuthorEdit>& edits,std::shared_ptr<HistoryChange>& out) noexcept {
    return signed_key_delete::PlanAuthorEdit(app,history,[&](auto budget,auto& change){
        return negative_frames::PlanEnvironmentAuthorEdit(app,kind,edits,budget,change);
    },out);
}
MmsResult PlanSignedAccessoryTailEdit(MMDApp& app,SharedHistory& history,unsigned slot,
    int first,unsigned mode,std::shared_ptr<const negative_frames::authoring::Curves> curves,
    std::shared_ptr<HistoryChange>& out) noexcept {
    return signed_key_delete::PlanAuthorEdit(app,history,[&](auto budget,auto& change){
        return negative_frames::PlanAccessoryTailEdit(app,slot,first,mode,std::move(curves),budget,change);
    },out);
}
MmsResult PlanSignedEnvironmentTailEdit(MMDApp& app,SharedHistory& history,curve_host::Kind kind,
    int first,unsigned mode,std::shared_ptr<const negative_frames::authoring::Curves> curves,
    std::shared_ptr<HistoryChange>& out) noexcept {
    return signed_key_delete::PlanAuthorEdit(app,history,[&](auto budget,auto& change){
        return negative_frames::PlanEnvironmentTailEdit(app,kind,first,mode,std::move(curves),budget,change);
    },out);
}
MmsResult PlanSignedAccessoryAuthorEdit(MMDApp& app,SharedHistory& history,unsigned slot,
    const std::vector<NegativeAccessoryAuthorEdit>& replacement,std::shared_ptr<HistoryChange>& out) noexcept {
    return signed_key_delete::PlanAuthorEdit(app,history,[&](auto budget,auto& change){
        return negative_frames::PlanAccessoryAuthorEdit(app,slot,replacement,budget,change);
    },out);
}
MmsResult PlanSignedKeyDeletion(MMDApp& app,SharedHistory& history,bool automaticInterpolation,
    bool selectedAtCurrentFrame,std::shared_ptr<HistoryChange>& out) noexcept {
    out.reset();negative_frames::DeletionSelection selection;
    if(auto result=negative_frames::QueryDeletionSelection(app,history,selection))return result;
    return Boundary([&]()->MmsResult {
        auto change=std::make_shared<signed_key_delete::Change>(app,history);
        const bool fallback=selectedAtCurrentFrame&&!selection.negative&&!selection.positive;
        if(app.CameraMode()) {
            if (!BoundNativePoseHistory(&app)) change->UseOrdinaryCameraTimeline();
            if(auto result=PlanSignedGlobalKeyDeletion(app,change->globals,fallback))return result;
        }else {
            change->modelSlot=app.SelectedModelSlot();
            if (!BoundNativePoseHistory(&app)) change->UseOrdinaryModelTimeline(change->modelSlot);
            if(auto result=PlanSignedModelKeyDeletion(app,change->modelSlot,automaticInterpolation,change->model,fallback))return result;
        }
        if(auto result=negative_frames::PlanSignedSelectedDeletion(app,change->negative,bool(change->globals||change->model)))return result;
        if(!change->globals&&!change->model&&!change->negative)return MMS_OK;
        if(!change->negative)return MMS_E_FAILED;
        out=std::move(change);return MMS_OK;
    });
}

// Preserve native accessory slots (including holes) for ordinary retiming.
// A storage transfer is needed only after passing a selected key's root.
static bool NeedsEnvironmentExchange(const SignedEnvironmentMove& move,int offset) noexcept {
    if(move.accessories.empty())return true;
    const auto& roots=move.zeroOffsets;
    const auto split=std::lower_bound(roots.begin(),roots.end(),0);
    return offset>0 ? split!=roots.end()&&*split<=offset :
                      split!=roots.begin()&&*(split-1)>=offset;
}
static MmsResult PlanSignedKeyMoveImpl(MMDApp& app,SharedHistory& history,int offset,std::shared_ptr<HistoryChange>& out,bool mouse) noexcept {
    out.reset();
    negative_frames::DeletionSelection selection;
    std::shared_ptr<const negative_frames::MoveGesture> gesture;
    if(auto result=mouse?negative_frames::QueryMoveGestureSelection(app,history,selection,gesture):
        negative_frames::QueryDeletionSelection(app,history,selection))return result;
    if(!offset||(!selection.positive&&!selection.negative)){out.reset();return MMS_OK;}
    return Boundary([&]()->MmsResult {
        auto change=std::make_shared<signed_key_delete::Change>(app,history);
        if(gesture){change->gestureBound=true;change->gesture=gesture;change->gestureBytes=gesture->RetainedBytes();}
        const bool ordinary = !BoundNativePoseHistory(&app);
        if (app.CameraMode()) {
            if (ordinary) change->UseOrdinaryCameraTimeline();
            const auto* environment=gesture ? gesture->EnvironmentMove() : nullptr;
            if (environment && NeedsEnvironmentExchange(*environment,offset)) {
                const auto budget = (std::min)(history.MaxBytes(), signed_key_delete::preparationLimit);
                if (auto result = negative_frames::PlanEnvironmentGestureMove(app, offset, *gesture, budget,
                    change->globals, change->negative)) return result;
                if (change->globals || change->negative) out = std::move(change);
                return MMS_OK;
            }
            if (selection.positive)
                if (auto result = PlanSignedGlobalKeyMove(app, offset, change->globals)) return result;
        } else {
            change->modelSlot = app.SelectedModelSlot();
            if (ordinary) {
                if (change->modelSlot >= kModelSlotCount || !app.ModelSlot(change->modelSlot)) return MMS_E_NOT_READY;
                change->UseOrdinaryModelTimeline(change->modelSlot);
            }
            if (selection.positive)
                if (auto result = PlanSignedModelKeyMove(app, change->modelSlot, offset, change->model)) return result;
        }
        if(auto result=gesture?negative_frames::PlanSignedSelectedGestureMove(app,offset,*gesture,change->negative,bool(change->globals||change->model)):
            negative_frames::PlanSignedSelectedMove(app,offset,change->negative,bool(change->globals||change->model)))return result;
        if(!change->globals&&!change->model&&!change->negative){out.reset();return MMS_OK;}
        if(!change->negative)return MMS_E_FAILED;
        out=std::move(change);return MMS_OK;
    });
}

MmsResult PlanSignedKeyMove(MMDApp& app,SharedHistory& history,int offset,std::shared_ptr<HistoryChange>& out) noexcept {
    return PlanSignedKeyMoveImpl(app,history,offset,out,false);
}
MmsResult PlanSignedGestureKeyMove(MMDApp& app,SharedHistory& history,int offset,std::shared_ptr<HistoryChange>& out) noexcept {
    return PlanSignedKeyMoveImpl(app,history,offset,out,true);
}
