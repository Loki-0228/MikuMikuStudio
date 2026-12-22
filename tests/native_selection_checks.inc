// Include after negative_model_delete_target_checks.inc. Exercise the real
// selection provider independently of the command and pointer adapters.
#include "../src/plugins/ui_selection.hpp"
#include "native_panel_marquee_checks.inc"

namespace {
void NativeTimelineSelectionChecks() {
    namespace fixture = negative_model_delete_target_checks;
    namespace nf = negative_frames;
    using Key = MmsSelectionKeyV1;
    using Keys = std::vector<Key>;
    using View = MmsTimelineSelectionV1;
    using Change = std::unique_ptr<plugins::TimelineSelectionChange>;
    panel_marquee_checks::Global();
    fixture::Fixture f;
    fixture::Seed(f,true);
    auto& app=*f.app;
    plugins::NativePoseTestBinding binding(app,f.history);

    // The PMM selection record is independent of authored key bytes.
    // Split visibility, IK and the parent at the very same display frame.
    const auto payload=NegativeTestRecord(app,nf::kPmmKey);
    auto partial=NegativeTestRecord(app,nf::kPmmSelectionKey);
    Check(payload.size()==8+5*164 && partial.size()==12+5,"mixed negative model fixture has five physical records");
    auto whole=partial;
    auto alternate=partial;
    unsigned members=0;
    for(unsigned i=0;i<5;++i) {
        const auto* row=payload.data()+8+i*164;
        const bool display=NegativeTestU32(row+4)==3;
        if(display) {
            Check(int32_t(NegativeTestU32(row+12))==-10,"all display members share one signed frame");
            ++members;
        }
        whole[12+i]=display;
        partial[12+i]=display && members!=2;
        alternate[12+i]=display && members!=1;
    }
    Check(members==3,"one model display cell contains visibility, IK and parent");
    const auto load=[&](const std::vector<uint8_t>& marks) {
        pmm_extension::Document doc;
        pmm_extension::Set(doc,nf::kPmmKey,payload);
        pmm_extension::Set(doc,nf::kPmmSelectionKey,marks);
        Check(nf::Load(app,doc) && NegativeTestRecord(app,nf::kPmmSelectionKey)==marks,
              "load exact per-member marks from a PMM selection record");
    };
    load(partial);
    auto& root=f.first.m->displayKeys[0].allocated;
    root=0x45;
    f.second.m->displayKeys[0].allocated=0x23;
    const auto scene=app.SceneRevision(),generation=app.SceneGeneration();
    const auto frame=app.CurrentFrame();
    const auto dirty=app.SceneModified();
    const auto undo=f.history.UndoCount(),redo=f.history.RedoCount();
    uint64_t history=0;
    Check(f.history.Revision(history)==MMS_OK,"read the source journal revision");
    const auto untouched=[&] {
        uint64_t now=0;
        Check(f.history.Revision(now)==MMS_OK && now==history && f.history.UndoCount()==undo &&
              f.history.RedoCount()==redo && app.SceneRevision()==scene && app.SceneGeneration()==generation &&
              app.SceneModified()==dirty && app.CurrentFrame()==frame &&
              f.second.m->displayKeys[0].allocated==0x23 && NegativeTestRecord(app,nf::kPmmKey)==payload,
              "pure selection preserves both history branches, scene, signed data and inactive model");
    };
    auto service=plugins::CreateTimelineSelectionProvider(app,[]{return MMS_OK;});
    const Key display{MMS_TIMELINE_DISPLAY,0,UINT32_MAX,-10,0};
    const Key mixed{MMS_TIMELINE_DISPLAY,0,UINT32_MAX,-10,MMS_SELECTION_PARTIAL};
    const Key zero{MMS_TIMELINE_DISPLAY,0,UINT32_MAX,0,0};
    const auto read=[&](const Keys& expected) {
        View view{{sizeof(View),1,0},1};
        const Keys* keys=nullptr;
        Check(service->Read(view,keys)==MMS_OK && keys && view.modelSlot==0 && view.sceneRevision==scene &&
              view.selectionRevision && view.keyCount==expected.size() && keys->size()==expected.size(),
              "read a complete selection of logical keys from the production provider");
        for(const auto& wanted:expected)
            Check(std::count_if(keys->begin(),keys->end(),[&](const Key& k){
                return !std::memcmp(&k,&wanted,sizeof(k));
            })==1,"each expected identity and partial flag occurs once");
        return view;
    };
    panel_marquee_checks::Model(f,*service,read({mixed,zero}));
    Check(root==0x45 && NegativeTestRecord(app,nf::kPmmSelectionKey)==partial,
          "rolling back a panel selection restores the original root byte and mixed display bits");
    untouched();
    const auto original=read({mixed,zero});
    plugins::TimelineSelectionBaseline observed;
    const auto observe=[&](uint64_t epoch, bool expected) {
        View view{{sizeof(View),1,0},epoch};
        bool changed=!expected;
        Check(service->Observe(view,observed,changed)==MMS_OK && changed==expected &&
              view.projectEpoch==epoch && view.selectionRevision && view.keyCount==observed.keys.size(),
              "settled notifications compare actual keys, mixed selection and project identity");
        return view;
    };
    observe(1,true);
    observe(1,false);
    app.SelectionBoxDragging()=1;
    auto blocked=original;
    bool suppressed=false;
    Check(service->Observe(blocked,observed,suppressed)==MMS_E_BUSY && !suppressed,
          "a native marquee cannot publish temporary marks");
    app.SelectionBoxDragging()=0;
    read({mixed,zero}); // warm the second scan buffer
    auto repeated=original;
    const Keys* cached=nullptr;
    failAfter=0;
    const auto status=plugins::Boundary([&]{return service->Read(repeated,cached);});
    failAfter=-1;
    Check(status==MMS_OK && cached && cached->size()==2 && repeated.selectionRevision==original.selectionRevision,
          "unchanged selection reads reuse the provider cache without allocating");

    MmsUiTimelineCellV1 anchor{{sizeof(MmsUiTimelineCellV1),1,0}};
    anchor.frame=display.frame;anchor.kind=display.kind;anchor.ownerSlot=display.ownerSlot;anchor.index=display.index;
    const auto preview=[&](const View& source) {
        Change change;
        Check(service->Prepare(source,MMS_SELECTION_REPLACE,{display},&anchor,change)==MMS_OK && change &&
              root==0x45 && NegativeTestRecord(app,nf::kPmmSelectionKey)==partial,
              "preparing a display gesture cannot change either sign");
        SetCapture(app.MainWindow());
        Check(GetCapture()==app.MainWindow() && change->Publish()==MMS_OK,"publish under the real host capture");
        Check(ReleaseCapture() && !GetCapture(),"release the fixture capture before retiring the gesture");
        Check(!root && NegativeTestRecord(app,nf::kPmmSelectionKey)==whole,
              "a selection request covers every member and removes the unrelated positive mark");
        read({display});
        return change;
    };
    auto change=preview(original);
    failAfter=0;
    change.reset();
    failAfter=-1;
    Check(root==0x45 && NegativeTestRecord(app,nf::kPmmSelectionKey)==partial,
          "cancellation restores exact positive bytes and all separate display bits under allocation failure");
    const auto restored=read({mixed,zero});
    Check(restored.selectionRevision!=original.selectionRevision,"rollback retires the old selection snapshot");
    observe(1,false);
    untouched();

    Check(service->Prepare(restored,MMS_SELECTION_ADD,{display},nullptr,change)==MMS_OK && change,
          "prepare an explicit whole-display selection");
    load(alternate);
    Check(change->Publish()==MMS_E_STALE,"an equal-size external partial selection invalidates the pending write");
    change.reset();
    Check(root==0x45 && NegativeTestRecord(app,nf::kPmmSelectionKey)==alternate,
          "a rejected publication preserves all of the external marks");
    const auto other=read({mixed,zero});
    Check(other.selectionRevision!=restored.selectionRevision,"changing individual members retires the logical snapshot");
    Check(service->Prepare(other,MMS_SELECTION_ADD,{display},nullptr,change)==MMS_OK && change &&
          change->Publish()==MMS_OK,"explicit add completes a mixed display selection");
    change->Accept();change.reset();
    Check(root==0x45 && NegativeTestRecord(app,nf::kPmmSelectionKey)==whole,
          "accepted selection retains the original positive mark and fills all display members");
    read({display,zero});
    observe(1,true);
    observe(1,false);
    untouched();

    load(partial);
    change=preview(read({mixed,zero}));
    load(alternate);
    change.reset();
    Check(!root && NegativeTestRecord(app,nf::kPmmSelectionKey)==alternate,
          "an external change during preview prevents rollback of either storage half");
    read({mixed});
    untouched();
    observe(1,true);
    const auto previous=observe(1,false);
    app.SceneModified()=app.state.sceneModified;
    View revised{{sizeof(View),1,0},1};
    bool changed=true;
    failAfter=0;
    const auto observeStatus=plugins::Boundary([&]{return service->Observe(revised,observed,changed);});
    failAfter=-1;
    Check(!observeStatus && !changed && revised.selectionRevision!=previous.selectionRevision &&
          revised.sceneRevision!=previous.sceneRevision,
          "a scene-only change expires edit tokens without allocation or a redundant event");
    observe(2,true);
    observe(2,false);
}
}
