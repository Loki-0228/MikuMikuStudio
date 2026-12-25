namespace signed_key_move_checks {
namespace n=negative_model_delete_target_checks;
namespace m=model_delete_target_checks;
namespace nf=negative_frames;
namespace g=negative_global_delete_target_checks;
std::shared_ptr<plugins::HistoryChange> Plan(MMDApp& app,plugins::SharedHistory& history,int offset) {
    std::shared_ptr<plugins::HistoryChange> change;const auto result=plugins::PlanSignedKeyMove(app,history,offset,change);
    if(result)std::fprintf(stderr,"signed move plan=%d offset=%d\n",int(result),offset);
    Check(result==MMS_OK,"signed movement plans one transaction");return change;
}
void Commit(plugins::SharedHistory& history,const std::shared_ptr<plugins::HistoryChange>& change) {
    std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
    Check(history.PrepareNative("Move signed keys",change,token,plugins::SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&token,"stage signed movement");
    failAfter=0;const auto result=history.CommitNative(std::move(token));failAfter=-1;
    Check(result==MMS_OK,"signed movement commit allocates");
}
void ModelSelectorRoot(n::Fixture& f) {
    // This fixture reserves selector zero for the whole model. No individual
    // bone can name that row as its own window when sampled independently.
    for(auto* model:{&f.first,&f.second})for(auto& bone:model->bones)bone.slotIndex=-1;
}
void Models() {
    for(auto mode:{plugins::SharedHistory::RecordingMode::AllOperations,plugins::SharedHistory::RecordingMode::ExplicitOnly})
    for(unsigned mask=1;mask<4;++mask)for(bool display:{false,true})for(int frame:{-5,0,14}) {
        n::Fixture f,oracle;const auto selected=n::Seed(f,display),other=n::Seed(oracle,display);ModelSelectorRoot(f);ModelSelectorRoot(oracle);
        if(mask&1){signed_delete_model_checks::Mark(f,selected);signed_delete_model_checks::Mark(oracle,other);}
        if(!(mask&2)){nf::SelectRange(f.app.get(),0,0);nf::SelectRange(oracle.app.get(),0,0);}
        signed_delete_model_checks::Frame(f,frame);signed_delete_model_checks::Frame(oracle,frame);
        std::shared_ptr<plugins::ModelKeyDeletion> positive;
        if(mask&1)Check(plugins::PlanSignedModelKeyMove(*oracle.app,0,3,positive)==MMS_OK&&positive,"oracle native model move");
        std::shared_ptr<nf::SelectedDeletion> negative;
        Check(nf::PlanSignedSelectedMove(*oracle.app,3,negative,bool(positive))==MMS_OK&&negative,"oracle negative model move");
        n::Owner owner(f.app.get());plugins::NativePoseTestBinding binding(*f.app,f.history);
        Check(f.history.SetMode(mode)==MMS_OK,"signed move recording mode");auto change=Plan(*f.app,f.history,3);
        const auto sourceKeys=NegativeTestRecord(*f.app,nf::kPmmKey);
        for(unsigned step=0;step<3;++step) {
            const bool forward=step!=1;
            const int playhead=step? (step==1?-3:12):frame;
            if(step){signed_delete_model_checks::Frame(f,playhead);signed_delete_model_checks::Frame(oracle,playhead);}
            std::unique_ptr<plugins::PreparedModelKeyDeletion> p;std::unique_ptr<plugins::PreparedHistoryChange> q;
            if(positive)Check(positive->PrepareSigned(forward,p)==MMS_OK&&p->IsCurrent(),"oracle model direction");
            nf::DeletionTargets targets{nullptr,p.get(),0};auto budget=n::kPreparationBytes;
            const auto nr=negative->PrepareSigned(forward,step==0,targets,budget,q);
            if(nr||!q||!q->IsCurrent())std::fprintf(stderr,"negative move oracle result=%d mode=%d mask=%u display=%d initial=%d step=%u current=%d\n",int(nr),int(mode),mask,int(display),frame,step,playhead);
            Check(nr==MMS_OK&&q&&q->IsCurrent(),"oracle final negative pose target");
            failAfter=0;if(p)p->Publish();q->Publish();failAfter=-1;
            if(!step)Commit(f.history,change);else Check(f.history.History(forward)==MMS_OK,"replay signed model movement");
            m::PayloadsMatch(f,oracle);Check(m::Live(oracle).Matches(f)&&f.app->CurrentFrame()==playhead&&
                NegativeTestRecord(*f.app,nf::kPmmKey)==NegativeTestRecord(*oracle.app,nf::kPmmKey),"coordinator differs from independently prepared signed targets");
            Check(f.history.UndoCount()==(forward?1u:0u)&&f.history.RedoCount()==(forward?0u:1u),"signed move split common journal");
        }
        nf::SelectRange(f.app.get(),0,0);
        Check(f.history.History(false)==MMS_OK&&NegativeTestRecord(*f.app,nf::kPmmKey)==sourceKeys,"negative movement lost source on undo");
        Check(!nf::CellSelected(f.app.get(),-10,display?0:2),"moved negative key restored obsolete selection on undo");
        Check(f.history.History(true)==MMS_OK&&!nf::CellSelected(f.app.get(),-7,display?0:2),"moved negative key restored obsolete selection on redo");
    }
}
void GlobalsAndAnalyticPose() {
    for(unsigned mask=1;mask<4;++mask) {
        g::Fixture f;g::SeedMixed(f);f.ClearMarks();if(mask&1)f.Mark(1);
        nf::SelectRange(f.app.get(),(mask&2)?-10:0,(mask&2)?-10:0);
        plugins::NativePoseTestBinding binding(*f.app,f.history);
        f.app->CurrentFrame()=-5;nf::EvaluateGlobals(f.app.get(),-5);
        const auto old=NegativeTestRecord(*f.app,nf::kPmmKey);const global_key_delete_checks::Keys native(*f.app);
        const float sourceRoot=f.app->LightKeys()[0].direction[0];
        auto change=Plan(*f.app,f.history,3);Commit(f.history,change);
        if(mask&2) {
            const auto expected=sourceRoot+(6.f-sourceRoot)*(5.f/7.f);
            Check(std::abs(f.app->LightDirection()[0]-expected)<1e-5f,"signed light final pose does not use moved -7 key and immutable zero");
        }
        Check(f.history.History(false)==MMS_OK&&native.Same(*f.app)&&NegativeTestRecord(*f.app,nf::kPmmKey)==old,"signed global undo restores both halves");
        Check(f.history.History(true)==MMS_OK,"signed global redo");
        Check(f.history.History(false)==MMS_OK,"seed signed move redo");
        Check(!Plan(*f.app,f.history,0)&&f.history.RedoCount()==1,"zero signed move consumed redo");
    }
}
void ModelDrafts() {
    for(unsigned mask=1;mask<4;++mask)for(bool display:{false,true})for(bool draft:{false,true}) {
        n::Fixture f;const auto selected=n::Seed(f,display);ModelSelectorRoot(f);
        if(mask&1)signed_delete_model_checks::Mark(f,selected);
        nf::SelectRange(f.app.get(),(mask&2)?-20:0,(mask&2)?-10:0);
        n::Owner owner(f.app.get());plugins::NativePoseTestBinding binding(*f.app,f.history);
        std::shared_ptr<plugins::HistoryChange> change;
        for(unsigned step=0;step<3;++step) {
            signed_delete_model_checks::Frame(f,step==1?-3:-5);
            if(draft) {
                f.first.morphs[0].value=.25f+.125f*step;
                f.first.bones[0].trans[0]=123.f+step;f.first.dirty[0]=1;
                f.first.m->loadComplete=!f.first.m->loadComplete;f.firstIk[0].enabled=!f.firstIk[0].enabled;
                f.firstOrder[0].linkedModel=-1;f.firstOrder[0].linkedBone=0;
            }
            const float morph=f.first.morphs[0].value,bone=f.first.bones[0].trans[0];
            const auto visible=f.first.m->loadComplete,ik=f.firstIk[0].enabled;
            const auto parent=f.firstOrder[0];
            if(!step){change=Plan(*f.app,f.history,3);Commit(f.history,change);}
            else Check(f.history.History(step==2)==MMS_OK,"replay signed move with newly edited live drafts");
            if(draft) {
                Check(f.first.morphs[0].value==morph&&f.first.bones[0].trans[0]==bone&&f.first.dirty[0]==1,
                      "negative playhead move overwrote unregistered morph or dirty bone draft");
                Check(f.first.m->loadComplete==visible&&f.firstIk[0].enabled==ik&&
                      f.firstOrder[0].linkedModel==parent.linkedModel&&f.firstOrder[0].linkedBone==parent.linkedBone,
                      "negative playhead move overwrote live display IK or parent edits");
            } else {
                const float moved=f.first.morphs[0].value;const auto v=f.first.m->loadComplete,k=f.firstIk[0].enabled;
                const auto p=f.firstOrder[0];
                SeekModelFrame(f.first.raw(),f.app->CurrentFrame(),0);
                Check(moved==f.first.morphs[0].value&&v==f.first.m->loadComplete&&k==f.firstIk[0].enabled&&
                      p.linkedModel==f.firstOrder[0].linkedModel&&p.linkedBone==f.firstOrder[0].linkedBone,
                      "clean signed move pose differs from ordinary registered negative playback");
            }
        }
    }
}
void GlobalDrafts() {
    for(unsigned mask=1;mask<4;++mask)for(bool draft:{false,true}) {
        g::Fixture f;g::SeedMixed(f);f.ClearMarks();
        plugins::NativePoseTestBinding binding(*f.app,f.history);
        f.app->CurrentFrame()=-10;
        for(auto kind:{nf::Global::Camera,nf::Global::Light,nf::Global::Shadow,nf::Global::Gravity})
            Check(nf::RegisterGlobal(f.app.get(),kind,-10),"register complete negative global move families");
        for(int slot:{7,8})Check(nf::RegisterAccessory(f.app.get(),slot,-10),"register negative accessory move");
        Check(f.history.Reset()==MMS_OK,"isolate global movement from source registration");f.history.Collect();
        if(mask&1)f.Mark(1);
        nf::SelectRange(f.app.get(),(mask&2)?-20:0,(mask&2)?-10:0);
        std::shared_ptr<plugins::HistoryChange> change;
        for(unsigned step=0;step<3;++step) {
            f.app->CurrentFrame()=step==1?-3:-5;nf::EvaluateGlobals(f.app.get(),f.app->CurrentFrame());
            if(draft) {
                f.app->CameraPositionX()=123.f+step;f.app->LightColor()[2]=.137f+.1f*step;
                f.app->ShadowDistance()=.081f+.001f*step;f.app->GravityNoise()=16777217+int(step);
                for(auto& a:f.accessories)a.opacity=.23f+.1f*step;
            }
            const auto before=g::native::PosesOf(f);const auto word=f.app->GravityNoiseModeWord();
            if(!step){change=Plan(*f.app,f.history,3);Commit(f.history,change);}
            else Check(f.history.History(step==2)==MMS_OK,"replay all signed global families with current drafts");
            const auto after=g::native::PosesOf(f);
            if(draft)Check(before==after,"signed global movement overwrote a current family draft");
            else {
                nf::EvaluateGlobals(f.app.get(),f.app->CurrentFrame());
                Check(after==g::native::PosesOf(f),"clean global move differs from ordinary negative playback");
            }
            Check((word&0xffffff00u)==(f.app->GravityNoiseModeWord()&0xffffff00u),"negative move overwrote gravity reserved bytes");
        }
    }
}
void InvalidDrafts() {
    {
        g::Fixture f;g::SeedMixed(f);f.ClearMarks();
        plugins::NativePoseTestBinding binding(*f.app,f.history);
        f.app->LightColor()[0]=std::numeric_limits<float>::quiet_NaN();
        auto move=Plan(*f.app,f.history,3);std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
        const auto keys=NegativeTestRecord(*f.app,nf::kPmmKey);
        Check(f.history.PrepareNative("Invalid negative draft",move,token)==MMS_E_ARGUMENT&&!token&&
              NegativeTestRecord(*f.app,nf::kPmmKey)==keys&&f.history.UndoCount()==0,
              "movement published a non-finite global draft");
    }
    {
        n::Fixture f;n::Seed(f,false);ModelSelectorRoot(f);nf::SelectRange(f.app.get(),-20,-10);
        n::Owner owner(f.app.get());plugins::NativePoseTestBinding binding(*f.app,f.history);
        f.first.morphs[0].value=std::numeric_limits<float>::infinity();
        auto move=Plan(*f.app,f.history,3);std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
        const auto keys=NegativeTestRecord(*f.app,nf::kPmmKey);
        Check(f.history.PrepareNative("Invalid negative morph draft",move,token)==MMS_E_ARGUMENT&&!token&&
              NegativeTestRecord(*f.app,nf::kPmmKey)==keys&&f.history.UndoCount()==0,
              "movement published a non-finite morph draft");
    }
}
void RefusalAndBudget() {
    n::Fixture f;const auto marks=n::Seed(f,true);ModelSelectorRoot(f);signed_delete_model_checks::Mark(f,marks);
    n::Owner owner(f.app.get());plugins::NativePoseTestBinding binding(*f.app,f.history);
    const n::Snapshot before(f);std::shared_ptr<plugins::HistoryChange> change;
    for(int offset:{10,INT_MAX,INT_MIN})Check(plugins::PlanSignedKeyMove(*f.app,f.history,offset,change)==MMS_E_ARGUMENT&&!change&&before.Matches(f),"cross-zero or overflow partially moved one half");
    auto move=Plan(*f.app,f.history,3);bool success=false;
    change=move;
    Check(plugins::PlanSignedKeyMove(*f.app,f.history,INT_MAX,change)==MMS_E_ARGUMENT&&!change&&before.Matches(f),
          "failed signed movement retained a previous output plan");
    for(long i=0;i<4096&&!success;++i) {
        std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;std::string label="Move signed keys";
        failAfter=i;const auto result=f.history.PrepareNative(std::move(label),move,token);failAfter=-1;
        if(result==MMS_OK){success=true;Check(bool(token),"successful movement returned no token");}
        else Check(result==MMS_E_MEMORY&&!token,"failed signed movement returned partial token");
        token.reset();Check(before.Matches(f),"failed/cancelled preparation changed signed source");
    }
    Check(success,"signed move allocation sweep terminates");
    const auto fits=[&](std::uint64_t limit) {
        Check(f.history.Configure(f.history.Mode(),128,limit)==MMS_OK,"configure movement allowance");
        std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;const auto result=f.history.PrepareNative("Move signed keys",move,token);
        token.reset();Check(before.Matches(f),"movement budget check mutated scene");
        Check(result==MMS_OK||result==MMS_E_MEMORY,"unexpected signed move allowance status");return result==MMS_OK;
    };
    std::uint64_t low=1,high=64ull*1024*1024;Check(!fits(low)&&fits(high),"signed movement finite total budget");
    while(low+1<high){const auto mid=low+(high-low)/2;if(fits(mid))high=mid;else low=mid;}
    Check(!fits(high-1)&&fits(high),"signed move one-byte budget threshold");
    Check(f.history.Configure(f.history.Mode(),128,64ull*1024*1024)==MMS_OK,"restore fixture allowance");
    nf::SelectRange(f.app.get(),0,0);std::unique_ptr<plugins::SharedHistory::NativeTransaction> token;
    Check(f.history.PrepareNative("Move signed keys",move,token)==MMS_E_STALE&&!token,"changed negative selection admitted old initial movement");
    nf::SelectRange(f.app.get(),-10,-10);Commit(f.history,move);
    auto* parent=f.app->ModelSlot(1);f.app->ModelSlot(1)=nullptr;
    Check(f.history.History(false)==MMS_E_STALE&&f.history.UndoCount()==1,"retired negative parent admitted partial movement undo");
    f.app->ModelSlot(1)=parent;Check(f.history.History(false)==MMS_OK,"restore movement parent after refusal");
}
void OverwriteOnRelease() {
    n::Fixture f;const auto marks=n::Seed(f,true);ModelSelectorRoot(f);
    n::Owner owner(f.app.get());plugins::NativePoseTestBinding binding(*f.app,f.history);
    // Find a bone with at least one key, replace its chain with 0 -> 12 (selected) -> 13 (unselected) -> 14 (unselected).
    auto& m=*mdl::Mdl(f.first.raw());
    const unsigned bone=0;
    const auto cap=mdl::BoneKeyCapacity(m.boneKeys);
    std::vector<unsigned> pool;
    for(unsigned i=m.boneCount;i<cap&&pool.size()<3;++i)
        if(!m.boneKeys[i].frame&&!m.boneKeys[i].allocated)pool.push_back(i);
    Check(pool.size()==3,"bone overwrite test requires 3 free key slots");
    {
        nf::SelectRange(f.app.get(),0,0);
        const auto base=m.boneKeys[bone];
        // Clear existing bone 0 chain first.
        for(unsigned s=m.boneKeys[bone].next;s;) {
            const auto nxt=m.boneKeys[s].next;m.boneKeys[s]={};s=nxt;
        }
        if(m.boneKeyCursors)m.boneKeyCursors[bone]=bone;
        m.boneKeys[bone].next=pool[0];m.boneKeys[bone].previous=0;
        m.boneKeys[pool[0]]=base;m.boneKeys[pool[0]].frame=12;m.boneKeys[pool[0]].previous=bone;m.boneKeys[pool[0]].next=pool[1];m.boneKeys[pool[0]].allocated=1;m.boneKeys[pool[0]].position[0]=12.f;
        m.boneKeys[pool[1]]=base;m.boneKeys[pool[1]].frame=13;m.boneKeys[pool[1]].previous=pool[0];m.boneKeys[pool[1]].next=pool[2];m.boneKeys[pool[1]].allocated=0;m.boneKeys[pool[1]].position[0]=13.f;
        m.boneKeys[pool[2]]=base;m.boneKeys[pool[2]].frame=14;m.boneKeys[pool[2]].previous=pool[1];m.boneKeys[pool[2]].next=0;m.boneKeys[pool[2]].allocated=0;m.boneKeys[pool[2]].position[0]=14.f;
        const auto s0=m.boneKeys[pool[0]],s1=m.boneKeys[pool[1]],s2=m.boneKeys[pool[2]];
        auto change=Plan(*f.app,f.history,2);Commit(f.history,change);
        Check(m.boneKeys[pool[0]].frame==14&&m.boneKeys[pool[1]].frame==13&&m.boneKeys[pool[2]].frame==0,
              "bone move must keep passed-over frame 13 and overwrite exact destination frame 14");
        Check(m.boneKeys[bone].next==pool[1]&&m.boneKeys[pool[1]].next==pool[0]&&m.boneKeys[pool[0]].next==0&&
              m.boneKeys[pool[1]].previous==bone&&m.boneKeys[pool[0]].previous==pool[1],
              "bone move relink order must be 0 -> 13 -> 14");
        Check(f.history.History(false)==MMS_OK,"undo bone overwrite move");
        Check(!std::memcmp(&m.boneKeys[pool[0]],&s0,sizeof(s0))&&
              !std::memcmp(&m.boneKeys[pool[1]],&s1,sizeof(s1))&&
              !std::memcmp(&m.boneKeys[pool[2]],&s2,sizeof(s2)),
              "undo must restore overwritten frame 14 and original links");
        Check(f.history.History(true)==MMS_OK&&m.boneKeys[pool[0]].frame==14&&m.boneKeys[pool[2]].frame==0,
              "redo bone overwrite move");
        // Negative-offset (-2) pass-over + exact overwrite: 0 -> 10 -> 11 -> 12(sel) -> 0 -> 10(was 12) -> 11.
        Check(f.history.History(false)==MMS_OK,"reset bone chain for negative offset");
        m.boneKeys[pool[0]]=base;m.boneKeys[pool[0]].frame=10;m.boneKeys[pool[0]].previous=bone;m.boneKeys[pool[0]].next=pool[1];m.boneKeys[pool[0]].allocated=0;m.boneKeys[pool[0]].position[0]=10.f;
        m.boneKeys[pool[1]]=base;m.boneKeys[pool[1]].frame=11;m.boneKeys[pool[1]].previous=pool[0];m.boneKeys[pool[1]].next=pool[2];m.boneKeys[pool[1]].allocated=0;m.boneKeys[pool[1]].position[0]=11.f;
        m.boneKeys[pool[2]]=base;m.boneKeys[pool[2]].frame=12;m.boneKeys[pool[2]].previous=pool[1];m.boneKeys[pool[2]].next=0;m.boneKeys[pool[2]].allocated=1;m.boneKeys[pool[2]].position[0]=12.f;
        const auto n0=m.boneKeys[pool[0]],n1=m.boneKeys[pool[1]],n2=m.boneKeys[pool[2]];
        auto negChange=Plan(*f.app,f.history,-2);Commit(f.history,negChange);
        Check(m.boneKeys[pool[0]].frame==0&&m.boneKeys[pool[1]].frame==11&&m.boneKeys[pool[2]].frame==10,
              "negative bone move must overwrite frame 10 and keep passed-over frame 11");
        Check(m.boneKeys[bone].next==pool[2]&&m.boneKeys[pool[2]].next==pool[1]&&m.boneKeys[pool[1]].next==0&&
              m.boneKeys[pool[2]].previous==bone&&m.boneKeys[pool[1]].previous==pool[2],
              "negative bone move relink order must be 0 -> 10(was 12) -> 11");
        Check(f.history.History(false)==MMS_OK&&
              !std::memcmp(&m.boneKeys[pool[0]],&n0,sizeof(n0))&&
              !std::memcmp(&m.boneKeys[pool[1]],&n1,sizeof(n1))&&
              !std::memcmp(&m.boneKeys[pool[2]],&n2,sizeof(n2)),
              "undo negative bone overwrite must restore frame 10 and original links");
    }
    // Morph overwrite + passed-over preservation + single undo/redo.
    Check(m.morphCount>0&&m.morphKeys,"morph overwrite test requires morph keys");
    {
        nf::SelectRange(f.app.get(),0,0);
        const unsigned morph=0;
        const auto mcap=mdl::MorphKeyCapacity(m.morphKeys);
        std::vector<unsigned> mpool;
        for(unsigned i=m.morphCount;i<mcap&&mpool.size()<3;++i)
            if(!m.morphKeys[i].frame&&!m.morphKeys[i].allocated)mpool.push_back(i);
        Check(mpool.size()==3,"morph overwrite test requires 3 free key slots");
        {
            const auto mbase=m.morphKeys[morph];
            for(unsigned s=m.morphKeys[morph].next;s;) {
                const auto nxt=m.morphKeys[s].next;m.morphKeys[s]={};s=nxt;
            }
            if(m.morphKeyCursors)m.morphKeyCursors[morph]=morph;
            m.morphKeys[morph].next=mpool[0];m.morphKeys[morph].previous=0;
            m.morphKeys[mpool[0]]=mbase;m.morphKeys[mpool[0]].frame=12;m.morphKeys[mpool[0]].previous=morph;m.morphKeys[mpool[0]].next=mpool[1];m.morphKeys[mpool[0]].allocated=1;m.morphKeys[mpool[0]].value=0.2f;
            m.morphKeys[mpool[1]]=mbase;m.morphKeys[mpool[1]].frame=13;m.morphKeys[mpool[1]].previous=mpool[0];m.morphKeys[mpool[1]].next=mpool[2];m.morphKeys[mpool[1]].allocated=0;m.morphKeys[mpool[1]].value=0.5f;
            m.morphKeys[mpool[2]]=mbase;m.morphKeys[mpool[2]].frame=14;m.morphKeys[mpool[2]].previous=mpool[1];m.morphKeys[mpool[2]].next=0;m.morphKeys[mpool[2]].allocated=0;m.morphKeys[mpool[2]].value=0.9f;
            const auto ms0=m.morphKeys[mpool[0]],ms1=m.morphKeys[mpool[1]],ms2=m.morphKeys[mpool[2]];
            auto mchange=Plan(*f.app,f.history,2);Commit(f.history,mchange);
            Check(m.morphKeys[mpool[0]].frame==14&&m.morphKeys[mpool[1]].frame==13&&m.morphKeys[mpool[2]].frame==0,
                  "morph move must keep passed-over frame 13 and overwrite exact destination frame 14");
            Check(m.morphKeys[morph].next==mpool[1]&&m.morphKeys[mpool[1]].next==mpool[0]&&m.morphKeys[mpool[0]].next==0&&
                  m.morphKeys[mpool[1]].previous==morph&&m.morphKeys[mpool[0]].previous==mpool[1],
                  "morph move relink order must be 0 -> 13 -> 14");
            Check(f.history.History(false)==MMS_OK,"undo morph overwrite move");
            Check(!std::memcmp(&m.morphKeys[mpool[0]],&ms0,sizeof(ms0))&&
                  !std::memcmp(&m.morphKeys[mpool[1]],&ms1,sizeof(ms1))&&
                  !std::memcmp(&m.morphKeys[mpool[2]],&ms2,sizeof(ms2)),
                  "undo must restore overwritten morph frame 14 and original links");
            Check(f.history.History(true)==MMS_OK&&m.morphKeys[mpool[0]].frame==14&&m.morphKeys[mpool[2]].frame==0,
                  "redo morph overwrite move");
        }
    }
    // Display overwrite + passed-over preservation + single undo/redo.
    Check(m.displayKeys!=nullptr,"display overwrite test requires display keys");
    {
        nf::SelectRange(f.app.get(),0,0);
        if(m.morphKeys)for(std::size_t i=0;i<mdl::MorphKeyCapacity(m.morphKeys);++i)m.morphKeys[i].allocated=0;
        if(m.boneKeys)for(std::size_t i=0;i<mdl::BoneKeyCapacity(m.boneKeys);++i)m.boneKeys[i].allocated=0;
        for(unsigned s=m.displayKeys[0].next;s;) {
            const auto nxt=m.displayKeys[s].next;
            m.displayKeys[s].frame=0;m.displayKeys[s].previous=0;m.displayKeys[s].next=0;m.displayKeys[s].allocated=0;
            s=nxt;
        }
        m.displayKeys[0].next=0;m.displayKeys[0].previous=0;
        const auto dcap=mdl::KeyPoolCapacity(m.displayKeys);
        std::vector<unsigned> dpool;
        for(unsigned i=1;i<dcap&&dpool.size()<3;++i)
            if(!m.displayKeys[i].frame&&!m.displayKeys[i].allocated)dpool.push_back(i);
        Check(dpool.size()==3,"display overwrite test requires 3 free key slots");
        {
            m.displayKeys[0].next=dpool[0];m.displayKeys[0].previous=0;
            m.displayKeys[dpool[0]].frame=12;m.displayKeys[dpool[0]].previous=0;m.displayKeys[dpool[0]].next=dpool[1];m.displayKeys[dpool[0]].allocated=1;m.displayKeys[dpool[0]].visible=1;
            m.displayKeys[dpool[1]].frame=13;m.displayKeys[dpool[1]].previous=dpool[0];m.displayKeys[dpool[1]].next=dpool[2];m.displayKeys[dpool[1]].allocated=0;m.displayKeys[dpool[1]].visible=0;
            m.displayKeys[dpool[2]].frame=14;m.displayKeys[dpool[2]].previous=dpool[1];m.displayKeys[dpool[2]].next=0;m.displayKeys[dpool[2]].allocated=0;m.displayKeys[dpool[2]].visible=1;
            auto dchange=Plan(*f.app,f.history,2);Commit(f.history,dchange);
            Check(m.displayKeys[dpool[0]].frame==14&&m.displayKeys[dpool[1]].frame==13&&m.displayKeys[dpool[2]].frame==0,
                  "display move must keep passed-over frame 13 and overwrite exact destination frame 14");
            Check(m.displayKeys[0].next==dpool[1]&&m.displayKeys[dpool[1]].next==dpool[0]&&m.displayKeys[dpool[0]].next==0&&
                  m.displayKeys[dpool[1]].previous==0&&m.displayKeys[dpool[0]].previous==dpool[1],
                  "display move relink order must be 0 -> 13 -> 14");
            Check(f.history.History(false)==MMS_OK,"undo display overwrite move");
            Check(m.displayKeys[dpool[0]].frame==12&&m.displayKeys[dpool[1]].frame==13&&m.displayKeys[dpool[2]].frame==14&&
                  m.displayKeys[0].next==dpool[0]&&m.displayKeys[dpool[0]].next==dpool[1]&&m.displayKeys[dpool[1]].next==dpool[2],
                  "undo must restore overwritten display frame 14 and original links");
            Check(f.history.History(true)==MMS_OK&&m.displayKeys[dpool[0]].frame==14&&m.displayKeys[dpool[2]].frame==0,
                  "redo display overwrite move");
        }
    }
    (void)marks;
}
void Run(){Models();GlobalsAndAnalyticPose();ModelDrafts();GlobalDrafts();InvalidDrafts();RefusalAndBudget();OverwriteOnRelease();}
}
#include "native_signed_move_parent_checks.inc"
void NativeSignedKeyMoveChecks(){signed_key_move_checks::Run();signed_move_parent_checks::Run();}
