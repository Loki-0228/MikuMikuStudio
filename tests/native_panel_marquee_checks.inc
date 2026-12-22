// The provider sees only business identities and inclusive panel bounds.
// None of these checks requires published native rows or a grid viewport.
namespace panel_marquee_checks {
using View=MmsTimelineSelectionV1;
using Tracks=std::vector<MmsTimelinePanelTrackV1>;
using Keys=std::vector<MmsSelectionKeyV1>;
using Range=MmsTimelineRangeV1;
using Provider=plugins::TimelineSelectionProvider;
using Snapshot=std::unique_ptr<plugins::TimelineRangeSnapshot>;
using Change=std::unique_ptr<plugins::TimelineSelectionChange>;

void Expect(const Snapshot& snapshot,Range box,Keys expected) {
    const Keys* actual=nullptr;
    std::sort(expected.begin(),expected.end(),plugins::SelectionLess);
    Check(snapshot->Match(box,actual)==MMS_OK && actual && actual->size()==expected.size() &&
          (actual->empty() || !std::memcmp(actual->data(),expected.data(),actual->size()*sizeof(MmsSelectionKeyV1))),
          "panel rectangle contains exactly the ordered unique business keys with writable flags");
}

void Global() {
    namespace g=negative_global_delete_target_checks;
    g::Fixture f;
    g::SeedMixed(f);
    auto& app=*f.app;
    plugins::NativePoseTestBinding binding(app,f.history);
    auto service=plugins::CreateTimelineSelectionProvider(app,[]{return MMS_OK;});
    const auto read=[&]{
        View view{{sizeof(View),1,0},1};
        const Keys* keys=nullptr;
        Check(service->Read(view,keys)==MMS_OK && keys && view.modelSlot==UINT32_MAX,
              "read global panel source without a native grid");
        return view;
    };
    const auto source=read();
    constexpr uint32_t none=UINT32_MAX;
    constexpr Range bounds{-20,12,0,UINT32_MAX};
    Snapshot snapshot;
    Check(service->CapturePanel(source,{{MMS_TIMELINE_ACCESSORY,9,none,0}},bounds,snapshot)==MMS_E_NOT_FOUND &&
          !snapshot,"an allocated pool with no accessory owner cannot be mapped");
    Tracks tracks{
        {MMS_TIMELINE_LIGHT,none,none,UINT32_MAX},
        {MMS_TIMELINE_ACCESSORY,8,none,1},
        {MMS_TIMELINE_CAMERA,none,none,1},
        {MMS_TIMELINE_GRAVITY,none,none,0},
        {MMS_TIMELINE_ACCESSORY,7,none,0},
        {MMS_TIMELINE_SHADOW,none,none,UINT32_MAX},
        {MMS_TIMELINE_CAMERA,none,none,0},
        {MMS_TIMELINE_ACCESSORY,8,none,UINT32_MAX}};
    Check(service->CapturePanel(source,tracks,bounds,snapshot)==MMS_OK && snapshot && snapshot->Current(),
          "map globals and offscreen accessories in arbitrary sparse panel order");
    tracks.clear();
    Expect(snapshot,{-20,-1,0,UINT32_MAX},{{MMS_TIMELINE_CAMERA,none,none,-20},{MMS_TIMELINE_LIGHT,none,none,-10}});
    Expect(snapshot,{12,12,0,0},{{MMS_TIMELINE_CAMERA,none,none,12},{MMS_TIMELINE_GRAVITY,none,none,12},
                                 {MMS_TIMELINE_ACCESSORY,7,none,12}});
    Expect(snapshot,{0,0,UINT32_MAX,UINT32_MAX},{{MMS_TIMELINE_LIGHT,none,none,0},
           {MMS_TIMELINE_SHADOW,none,none,0},{MMS_TIMELINE_ACCESSORY,8,none,0}});
    Expect(snapshot,{12,12,0,UINT32_MAX},{{MMS_TIMELINE_CAMERA,none,none,12},{MMS_TIMELINE_LIGHT,none,none,12},
           {MMS_TIMELINE_SHADOW,none,none,12},{MMS_TIMELINE_GRAVITY,none,none,12},
           {MMS_TIMELINE_ACCESSORY,7,none,12},{MMS_TIMELINE_ACCESSORY,8,none,12}});
    const Range gap{-20,12,2,UINT32_MAX-1};
    Expect(snapshot,gap,{});
    const Keys* rejected=nullptr;
    Check(snapshot->Match({-21,12,0,1},rejected)==MMS_E_NOT_FOUND && !rejected &&
          snapshot->Match({-20,13,0,1},rejected)==MMS_E_NOT_FOUND && !rejected &&
          snapshot->Match({-20,12,1,0},rejected)==MMS_E_ARGUMENT && !rejected,
          "out-of-bounds and inverted queries cannot expose a stale result");
    const g::Snapshot before(f);
    for(auto op:{MMS_SELECTION_ADD,MMS_SELECTION_REMOVE}) {
        Change change;
        Check(snapshot->Prepare(gap,op,change)==MMS_OK && change && change->Publish()==MMS_OK,
              "adding or removing an empty rectangle is a valid no-op");
        change->Accept();
        Check(before.Same(f) && snapshot->Current(),"empty add/remove retains source bytes and revision");
    }
    Snapshot empty;
    Check(service->CapturePanel(source,{},bounds,empty)==MMS_OK && empty,
          "an empty panel has a valid frozen selection domain");
    Expect(empty,bounds,{});
    Change clear;
    Check(source.keyCount && empty->Prepare(bounds,MMS_SELECTION_REPLACE,clear)==MMS_OK && clear &&
          clear->Publish()==MMS_OK,"replacing with an empty panel selection clears both signs");
    clear->Accept();
    Check(!empty->Current() && !snapshot->Current() && !read().keyCount && !f.history.UndoCount(),
          "accepted panel selection retires prior snapshots without history");
}

void Model(negative_model_delete_target_checks::Fixture& f,Provider& service,const View& source) {
    constexpr uint32_t farRow=1000000000;
    constexpr Range bounds{-20,30,0,farRow};
    Tracks tracks{
        {MMS_TIMELINE_MORPH,0,0,farRow},
        {MMS_TIMELINE_BONE,0,0,0},
        {MMS_TIMELINE_DISPLAY,0,UINT32_MAX,1},
        {MMS_TIMELINE_MORPH,0,0,0},
        {MMS_TIMELINE_MORPH,0,0,0}};
    Snapshot snapshot;
    for(auto kind:{MMS_TIMELINE_BONE,MMS_TIMELINE_MORPH}) {
        const uint32_t count=kind==MMS_TIMELINE_BONE ? f.first.m->boneCount : f.first.m->morphCount;
        Check(service.CapturePanel(source,{{kind,0,count,0}},bounds,snapshot)==MMS_E_NOT_FOUND && !snapshot,
              "a nonexistent model member cannot silently turn into an empty row");
    }
    Check(service.CapturePanel(source,tracks,bounds,snapshot)==MMS_OK && snapshot && snapshot->Current(),
          "freeze a folded mixed row and a repeated morph without native display groups");
    tracks.front().index=1;
    const MmsSelectionKeyV1 bone{MMS_TIMELINE_BONE,0,0,-20},morph{MMS_TIMELINE_MORPH,0,0,-20},
        display{MMS_TIMELINE_DISPLAY,0,UINT32_MAX,-10};
    Expect(snapshot,{-20,-20,0,0},{bone,morph});
    Expect(snapshot,{-20,-20,farRow,farRow},{morph});
    Expect(snapshot,{-20,-20,1,farRow-1},{});
    Expect(snapshot,{0,0,0,farRow},{{MMS_TIMELINE_BONE,0,0,0},{MMS_TIMELINE_MORPH,0,0,0},
           {MMS_TIMELINE_DISPLAY,0,UINT32_MAX,0}});
    Expect(snapshot,{10,30,1,1},{{MMS_TIMELINE_DISPLAY,0,UINT32_MAX,10},{MMS_TIMELINE_DISPLAY,0,UINT32_MAX,30}});
    const Range negative{-20,-10,0,farRow};
    Expect(snapshot,negative,{bone,morph,display});
    const Keys* cached=nullptr;
    failAfter=0;
    const auto status=plugins::Boundary([&]{return snapshot->Match(negative,cached);});
    failAfter=-1;
    Check(status==MMS_OK && cached && cached->size()==3,"a repeated panel preview allocates nothing");

    // The unselected member lies outside the requested box but inside the
    // frozen panel. No selection revision or key count changes in this edit.
    auto& tail=f.first.m->displayKeys[2].frame;
    tail=29;
    Change change;
    Check(snapshot->Prepare(negative,MMS_SELECTION_REPLACE,change)==MMS_E_STALE && !change,
          "a retimed unselected member invalidates the frozen panel before release");
    tail=30;
    tracks.front().index=0;
    Check(service.CapturePanel(source,tracks,bounds,snapshot)==MMS_OK && snapshot,
          "capture the restored source again");
    Check(snapshot->Prepare(negative,MMS_SELECTION_REPLACE,change)==MMS_OK && change &&
          change->Publish()==MMS_OK && !snapshot->Current(),"publish one logical choice over both signs");
    auto view=source;
    const Keys* selected=nullptr;
    Check(service.Read(view,selected)==MMS_OK && selected && selected->size()==3 &&
          !f.first.m->displayKeys[0].allocated,"replacement clears the previous positive root");
    for(const auto& key:{bone,morph,display})
        Check(std::count_if(selected->begin(),selected->end(),[&](const auto& actual){
            return !std::memcmp(&key,&actual,sizeof(key));
        })==1,"each signed key is wholly selected once including the mixed display cell");
    // Drop without accepting. The caller verifies exact raw restoration.
}
}
