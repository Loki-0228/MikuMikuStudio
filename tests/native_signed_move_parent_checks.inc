namespace signed_move_parent_checks {
namespace s=signed_key_move_checks;
namespace nf=negative_frames;
namespace g=negative_global_delete_target_checks;
namespace n=negative_model_delete_target_checks;
struct Parents {
    MMDApp& app;plugins::SharedHistory& history;
    std::unique_ptr<std::array<mdl::ModelRecord,2>> records=std::make_unique<std::array<mdl::ModelRecord,2>>();
    std::array<std::array<mdl::BoneRecord,4>,2> bones{};
    Parents(MMDApp& a,plugins::SharedHistory& h):app(a),history(h) {
        for(unsigned i=0;i<2;++i){(*records)[i].boneTable=bones[i].data();(*records)[i].boneCount=4;app.ModelSlot(3+i)=raw(i);}
        plugins::SceneObjectIdentity(raw(0));
    }
    unsigned char* raw(unsigned i){return reinterpret_cast<unsigned char*>(&(*records)[i]);}
    ~Parents(){history.Reset();history.Collect();for(unsigned i=0;i<2;++i){plugins::ForgetSceneObject(raw(i));app.ModelSlot(3+i)=nullptr;}}
    void RegisterNew(){plugins::SceneObjectIdentity(raw(1));}
    void CheckFrozen(plugins::PreparedHistoryChange& candidate) {
        Check(candidate.IsCurrent(),"late parent candidate starts current");
        app.ModelSlot(4)=nullptr;Check(!candidate.IsCurrent(),"late parent removal admitted publication");app.ModelSlot(4)=raw(1);
        app.ModelSlot(4)=raw(0);Check(!candidate.IsCurrent(),"same slot replacement admitted publication");app.ModelSlot(4)=raw(1);
        auto& model=(*records)[1];model.boneTable=bones[0].data();
        Check(!candidate.IsCurrent(),"late parent bone table replacement admitted publication");model.boneTable=bones[1].data();
        ++model.boneCount;Check(!candidate.IsCurrent(),"late parent bone extent change admitted publication");--model.boneCount;
        Check(candidate.IsCurrent(),"restoring exact late-parent source did not restore candidate validity");
    }
};
template<class Value>std::size_t Owners(const Value& value) {
    std::set<const plugins::RetainedSceneObject*> seen;
    value.VisitRetainedOwners(&seen,[](void* raw,const std::shared_ptr<plugins::RetainedSceneObject>& owner){
        Check(owner&&owner->Present(),"signed candidate exposed an absent owner");
        static_cast<std::set<const plugins::RetainedSceneObject*>*>(raw)->insert(owner.get());
    });
    return seen.size();
}
void Globals() {
    g::Fixture f;g::SeedMixed(f);f.ClearMarks();Parents parents(*f.app,f.history);
    plugins::NativePoseTestBinding binding(*f.app,f.history);
    f.app->CurrentFrame()=-10;f.app->CameraParentModel()=3;f.app->CameraParentBone()=2;
    Check(nf::RegisterGlobal(f.app.get(),nf::Global::Camera,-10),"seed negative camera parent");
    for(unsigned slot:{7u,8u}) {
        auto* a=f.app->AccessorySlot(slot);a->parentModel=3;a->parentBone=int(slot-6);
        Check(nf::RegisterAccessory(f.app.get(),int(slot),-10),"seed shared negative accessory parent");
    }
    Check(f.history.Reset()==MMS_OK,"isolate negative parent fixture");f.history.Collect();
    nf::SelectRange(f.app.get(),-20,-10);f.app->CurrentFrame()=-5;nf::EvaluateGlobals(f.app.get(),-5);
    auto move=s::Plan(*f.app,f.history,3);
    std::shared_ptr<nf::SelectedDeletion> negative;
    Check(nf::PlanSignedSelectedMove(*f.app,3,negative)==MMS_OK&&negative,"plan detached parent candidate");
    const auto fixedOwners=Owners(*negative);
    Check(fixedOwners==3,"negative camera and two accessories did not share the retained source parent");
    for(unsigned step=0;step<3;++step) {
        const bool forward=step!=1,initial=step==0;
        f.app->CameraParentModel()=4;f.app->CameraParentBone()=3;
        for(unsigned slot:{7u,8u}){f.app->AccessorySlot(slot)->parentModel=4;f.app->AccessorySlot(slot)->parentBone=1;}
        const g::Snapshot before(f);std::unique_ptr<nf::PreparedSelectedChange> candidate;
        std::uint64_t remaining=UINT64_MAX;
        if(!step)for(unsigned attempt=0;attempt<2;++attempt) {
            MmsObjectRef identity{};
            Check(negative->PrepareSigned(forward,initial,{},remaining,candidate)==MMS_E_NOT_READY&&!candidate&&remaining==UINT64_MAX&&
                  !plugins::FindSceneObjectIdentity(parents.raw(1),identity)&&before.Same(f),
                  "cancellable preparation registered an unknown parent or consumed source/budget");
        }
        parents.RegisterNew();
        Check(negative->PrepareSigned(forward,initial,{},remaining,candidate)==MMS_OK&&candidate&&candidate->IsCurrent(),
              "new negative pose parent preparation");
        Check(Owners(*candidate)==fixedOwners+1&&Owners(*negative)==fixedOwners,
              "late parent was omitted, duplicated or added to the immutable record");
        parents.CheckFrozen(*candidate);candidate.reset();
        // Warmed owner registry entry is now stable; measure exact allowance.
        remaining=UINT64_MAX;
        Check(negative->PrepareSigned(forward,initial,{},remaining,candidate)==MMS_OK,"measure prepared parent bytes");
        const auto charge=UINT64_MAX-remaining;candidate.reset();remaining=charge-1;
        Check(negative->PrepareSigned(forward,initial,{},remaining,candidate)==MMS_E_MEMORY&&!candidate&&remaining==charge-1&&before.Same(f),
              "one-byte-short negative parent preparation changed source or caller budget");
        remaining=charge;
        Check(negative->PrepareSigned(forward,initial,{},remaining,candidate)==MMS_OK&&candidate&&!remaining&&before.Same(f),
              "exact negative parent allowance not respected");candidate.reset();
        bool complete=false;
        for(long allocation=0;allocation<2048&&!complete;++allocation) {
            remaining=charge;failAfter=allocation;
            const auto result=negative->PrepareSigned(forward,initial,{},remaining,candidate);failAfter=-1;
            if(result==MMS_OK){complete=true;Check(candidate&&candidate->IsCurrent()&&!remaining,"complete late-parent allocation sweep result");}
            else Check(result==MMS_E_MEMORY&&!candidate&&remaining==charge,"parent allocation failure returned partial candidate or debited budget");
            candidate.reset();Check(before.Same(f),"late-parent allocation cancellation modified keys pose or journal");
        }
        Check(complete,"late-parent allocation sweep did not finish");
        std::unique_ptr<plugins::PreparedHistoryChange> aggregate;
        const auto result=initial?move->PrepareInitial(f.history,true,aggregate):move->Prepare(forward,aggregate);
        Check(result==MMS_OK&&aggregate&&aggregate->IsCurrent(),"coordinator includes late parent");
        parents.CheckFrozen(*aggregate);std::uint64_t retained=0;
        Check(aggregate->TargetRetainedBytes(retained)&&retained>move->RetainedBytes(),"coordinator omitted shared owner ledger");
        if(!step) {
            auto retainedParent=plugins::RetainSceneObject(*f.app,MMS_OBJECT_MODEL,4);
            auto park=retainedParent->PreparePresence(false);
            Check(park->IsCurrent(),"prepare real late-parent retirement");park->Publish();park.reset();
            Check(!aggregate->IsCurrent(),"retired parent admitted prepared signed publication");
            auto restore=retainedParent->PreparePresence(true);
            Check(restore->IsCurrent(),"prepare exact late-parent restoration");restore->Publish();restore.reset();
            Check(!aggregate->IsCurrent(),"parent generation change admitted an old prepared candidate");
        }
        aggregate.reset();
        if(!step) {
            const auto fits=[&](std::uint64_t limit) {
                Check(f.history.Configure(f.history.Mode(),128,limit)==MMS_OK,"configure late parent total allowance");
                std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
                const auto result=f.history.PrepareNative("Move with new parent",move,token);
                token.reset();Check(before.Same(f),"total late parent budget test changed source");
                Check(result==MMS_OK||result==MMS_E_MEMORY,"unexpected late parent total allowance result");
                return result==MMS_OK;
            };
            std::uint64_t low=1,high=64ull*1024*1024;
            Check(!fits(low)&&fits(high),"finite coordinator allowance includes late parent");
            while(low+1<high){const auto middle=low+(high-low)/2;if(fits(middle))high=middle;else low=middle;}
            Check(!fits(high-1)&&fits(high),"late parent total one-byte threshold");
            Check(f.history.Configure(f.history.Mode(),128,64ull*1024*1024)==MMS_OK,"restore late parent total allowance");
            bool ready=false;
            for(long allocation=0;allocation<4096&&!ready;++allocation) {
                std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;std::string label="Move with new parent";
                failAfter=allocation;const auto result=f.history.PrepareNative(std::move(label),move,token);failAfter=-1;
                if(result==MMS_OK){ready=true;Check(bool(token),"late parent journal returned empty success");}
                else Check(result==MMS_E_MEMORY&&!token,"late parent journal returned partial failure");
                token.reset();Check(before.Same(f),"late parent journal allocation cancellation changed scene");
            }
            Check(ready,"late parent journal allocation sweep did not terminate");
        }
        if(!step)s::Commit(f.history,move);else Check(f.history.History(forward)==MMS_OK,"late parent common undo redo");
        Check(f.app->CameraParentModel()==4&&f.app->AccessorySlot(7)->parentModel==4&&f.app->AccessorySlot(8)->parentModel==4,
              "replay replaced a current parent draft with the original one");
    }
}
void DisplayAndInvalidReferences() {
    n::Fixture f;n::Seed(f,true);s::ModelSelectorRoot(f);n::Owner owner(f.app.get());Parents parents(*f.app,f.history);
    plugins::NativePoseTestBinding binding(*f.app,f.history);
    // There is no positive selection: all late-parent protection must come
    // from the negative participant, not a native display candidate.
    auto move=s::Plan(*f.app,f.history,3);parents.RegisterNew();
    f.firstOrder[0].linkedModel=4;f.firstOrder[0].linkedBone=3;
    for(unsigned step=0;step<3;++step) {
        std::unique_ptr<plugins::PreparedHistoryChange> candidate;
        const auto prepare=[&](){return step?move->Prepare(step==2,candidate):move->PrepareInitial(f.history,true,candidate);};
        const n::Snapshot source(f);
        Check(prepare()==MMS_OK&&candidate,"negative selector new parent candidate");parents.CheckFrozen(*candidate);candidate.reset();
        f.firstOrder[0].linkedBone=4;
        Check(prepare()==MMS_E_ARGUMENT&&!candidate,"out-of-range negative selector draft admitted");f.firstOrder[0].linkedBone=3;
        f.app->ModelSlot(4)=nullptr;
        Check(prepare()==MMS_E_ARGUMENT&&!candidate,"missing negative selector draft parent admitted");f.app->ModelSlot(4)=parents.raw(1);
        Check(source.Matches(f),"invalid parent attempt changed native or negative state");
        if(!step)s::Commit(f.history,move);else Check(f.history.History(step==2)==MMS_OK,"selector late parent replay");
        Check(f.firstOrder[0].linkedModel==4&&f.firstOrder[0].linkedBone==3,"selector draft lost on replay");
    }
    // Invalid references inside moved source keys must fail during planning.
    f.firstOrder[0].linkedModel=3;f.firstOrder[0].linkedBone=4;
    Check(nf::RegisterDisplay(f.first.raw(),-20),"seed malformed reference record for admission check");
    nf::SelectRange(f.app.get(),-20,-20);move.reset();
    Check(plugins::PlanSignedKeyMove(*f.app,f.history,1,move)==MMS_E_ARGUMENT&&!move,"moved key with out-of-range parent bone admitted");
}
void Run(){Globals();DisplayAndInvalidReferences();}
}
