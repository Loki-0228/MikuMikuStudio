// Included by scene_host.cpp. All entry points run on the editor thread.
#include "ui_selection.hpp"
#include "timeline_selection_signal.hpp"
#include "timeline_selection_rows.hpp"
#include "../animation/negative_selection.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/timeline_scroll.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/model_order_projection.hpp"
#include "mikumikustudio/build_profile.hpp"
#include <algorithm>
#include <cstdio>
#include <type_traits>

namespace mikumikustudio {
void RefreshAfterFrameApply(MMDApp*);
}

namespace mikumikustudio::plugins {
namespace timeline_selection {
using Key = MmsSelectionKeyV1;
using View = MmsTimelineSelectionV1;
using Keys = std::vector<Key>;
inline bool Compound(const Key& k) noexcept { return k.kind==MMS_TIMELINE_DISPLAY && k.frame<0; }

// Positive pools are traversed in kind, owner, track, frame order. Merge
// them with the ordered request once. Signed records retain storage order
// (including repeated display members) and use independent lookups.
struct Lookup {
    size_t cursor=0;
    size_t Find(const Keys& keys,const Key& key) {
        size_t pos;
        if (key.frame<0)
            pos=size_t(std::lower_bound(keys.begin(),keys.end(),key,SelectionLess)-keys.begin());
        else {
            while (cursor<keys.size() && SelectionLess(keys[cursor],key)) ++cursor;
            pos=cursor;
        }
        return pos<keys.size() && SelectionIdentity(keys[pos])==SelectionIdentity(key) ? pos : keys.size();
    }
};

// Compare exact source bytes and pool identities, including currently
// unselected owners. An accessory can disappear and reuse the same slot.
struct Track {
    uint32_t kind,slot,heads;
    uint64_t pool;
    const void* table;
    MmsObjectRef owner;
    bool operator==(const Track& b) const noexcept {
        return kind==b.kind && slot==b.slot && heads==b.heads && pool==b.pool && table==b.table &&
            owner.generation==b.owner.generation && owner.id.lo==b.owner.id.lo && owner.id.hi==b.owner.id.hi;
    }
};
struct Image {
    uint64_t generation=0, scene=0;
    uint32_t model=UINT32_MAX;
    std::vector<Track> tracks;
    Keys marks; // Internal flags are original bytes, including non-boolean selection.
    bool SameContext(const Image& b) const noexcept {
        return model==b.model && generation==b.generation && scene==b.scene && tracks==b.tracks;
    }
    bool SameMarks(const Image& b) const noexcept {
        return model==b.model && generation==b.generation && tracks==b.tracks && marks.size()==b.marks.size() &&
            (marks.empty() || !std::memcmp(marks.data(),b.marks.data(),marks.size()*sizeof(Key)));
    }
    bool Same(const Image& b) const noexcept { return scene==b.scene && SameMarks(b); }
    bool SameSelection(const Image& sparse) const noexcept {
        if (!SameContext(sparse)) return false;
        size_t i=0;
        for (const auto& k:marks) {
            if (!k.flags && !Compound(k)) continue;
            if (i==sparse.marks.size() || std::memcmp(&sparse.marks[i++],&k,sizeof(Key))) return false;
        }
        return i==sparse.marks.size();
    }
    void Export(Keys& out) const {
        out.clear();
        out.reserve(marks.size());
        // Visibility, IK and external parents at a negative frame form one
        // display key. Keep every member in the private image for rollback.
        std::map<int32_t,unsigned> display;
        for (auto k:marks) {
            if (Compound(k)) display[k.frame] |= k.flags ? 1u : 2u;
            else if (k.flags) { k.flags=0; out.push_back(k); }
        }
        for (const auto& [frame,mask]:display)
            if (mask&1) out.push_back({MMS_TIMELINE_DISPLAY,model,UINT32_MAX,frame,
                                      mask==3 ? MMS_SELECTION_PARTIAL : 0u});
    }
};

// Addresses exist only during a checked, non-reentrant publication. None
// crosses a window message, a plugin call or a change of key storage.
struct Address {
    uint8_t* positive;
    bool* negative;
    void Store(uint32_t raw) const noexcept {
        if (positive) *positive=uint8_t(raw);
        else *negative=raw!=0;
    }
};

// Freeze membership in the published rows, including empty cells. Only
// committed keys within the visible frame interval enter this index.
struct GridIndex {
    using Layout=MmsUiTimelineViewV1;
    SelectionRows rows;
    std::vector<Keys> cells;
    int32_t first=0;
    int64_t end=0;
    MmsResult Begin(MMDApp& app,const MmsUiTimelineViewV1& grid) {
        if (auto r=rows.Build(app,grid)) return r;
        first=grid.firstFrame;
        end=int64_t(first)+grid.columnCount;
        cells.resize(grid.rowCount);
        return MMS_OK;
    }
    void Add(Key k) {
        if (k.frame<first || k.frame>=end) return;
        k.flags=0;
        rows.ForEach(k,[&](uint32_t row){ cells[row].push_back(k); });
    }
    static bool Before(const Key& a,const Key& b) noexcept {
        return a.frame!=b.frame ? a.frame<b.frame : SelectionLess(a,b);
    }
    static bool Equal(const Key& a,const Key& b) noexcept { return SelectionIdentity(a)==SelectionIdentity(b); }
    void Finish() {
        for (auto& row:cells) {
            if (!std::is_sorted(row.begin(),row.end(),Before)) std::sort(row.begin(),row.end(),Before);
            row.erase(std::unique(row.begin(),row.end(),Equal),row.end());
        }
    }
    bool Same(const GridIndex& other) const noexcept {
        if (first!=other.first || end!=other.end || cells.size()!=other.cells.size()) return false;
        for (size_t i=0;i<cells.size();++i) {
            const auto& a=cells[i];
            const auto& b=other.cells[i];
            if (a.size()!=b.size() || (!a.empty() && std::memcmp(a.data(),b.data(),a.size()*sizeof(Key)))) return false;
        }
        return true;
    }
    MmsResult Collect(const MmsTimelineRangeV1& range,Keys& out) const {
        if (range.firstFrame>range.lastFrame || range.firstRow>range.lastRow) return MMS_E_ARGUMENT;
        if (range.firstFrame<first || range.lastFrame>=end || range.lastRow>=cells.size()) return MMS_E_NOT_FOUND;
        out.clear();
        for (uint32_t i=range.firstRow;i<=range.lastRow;++i) {
            const auto& row=cells[i];
            auto it=std::lower_bound(row.begin(),row.end(),range.firstFrame,
                [](const Key& k,int32_t frame){return k.frame<frame;});
            for (;it!=row.end() && it->frame<=range.lastFrame;++it) out.push_back(*it);
        }
        if (!std::is_sorted(out.begin(),out.end(),SelectionLess)) std::sort(out.begin(),out.end(),SelectionLess);
        out.erase(std::unique(out.begin(),out.end(),Equal),out.end());
        return MMS_OK;
    }
};
#include "timeline_panel_index.inc"

// Indices refer to the checked private image, never to pooled key slots.
// Comparing them alongside the image also catches a group membership
// change when all affected keys were already selected elsewhere.
struct FoldedAnchor {
    MmsUiTimelineCellV1 cell{};
    uint64_t revision=0;
    std::vector<size_t> members;
};
struct Scan {
    Image& out;
    const Keys* include=nullptr;
    std::vector<Address>* addresses=nullptr;
    Lookup lookup;
    GridIndex* grid=nullptr;
    PanelIndex* panel=nullptr;
    FoldedAnchor* folded=nullptr;
    std::unique_ptr<SelectionRows> foldedRows;
    void Add(Key k, Address address) {
        if (grid) grid->Add(k);
        else if (panel) panel->Add(k);
        bool member=false;
        if (folded && k.frame==folded->cell.frame)
            foldedRows->ForEach(k,[&](uint32_t row){member |= row==folded->cell.row;});
        if (member) folded->members.push_back(out.marks.size());
        else if (!k.flags && !Compound(k) && (!include || lookup.Find(*include,k)==include->size())) return;
        out.marks.push_back(k);
        if (addresses) addresses->push_back(address);
    }
    template<class T>
    MmsResult Pool(uint32_t kind,uint32_t slot,uint32_t heads,T* keys,size_t capacity,uint64_t identity,
                   uint8_t T::*mark,const void* table=nullptr,MmsObjectRef owner={}) {
        if (keys && !identity) return MMS_E_NOT_READY;
        out.tracks.push_back({kind,slot,heads,identity,table,owner});
        if (!keys) return MMS_OK;
        if (heads>capacity) return MMS_E_FAILED;
        for (uint32_t head=0;head<heads;++head) {
            const auto index=kind==MMS_TIMELINE_BONE || kind==MMS_TIMELINE_MORPH ? head : UINT32_MAX;
            if (keys[head].frame!=0) return MMS_E_FAILED;
            for (uint32_t pos=head;;) {
                auto& k=keys[pos];
                if (k.frame>uint32_t(frame_limits::maximum)) return MMS_E_FAILED;
                Add({kind,slot,index,int32_t(k.frame),k.*mark},{&(k.*mark),nullptr});
                const auto next=k.next;
                if (!next) break;
                if (next<heads || next>=capacity || keys[next].previous!=pos || keys[next].frame<=k.frame)
                    return MMS_E_FAILED;
                pos=next;
            }
        }
        return MMS_OK;
    }
    MmsResult Global(MMDApp& app) {
        const auto single=[&](uint32_t kind,auto* keys,uint32_t slot=UINT32_MAX,MmsObjectRef owner={}) {
            using T=std::remove_pointer_t<decltype(keys)>;
            return Pool(kind,slot,1,keys,mdl::KeyPoolCapacity(keys),mdl::KeyPoolIdentity(keys),&T::selected,nullptr,owner);
        };
        if (auto r=single(MMS_TIMELINE_CAMERA,app.CameraKeys())) return r;
        if (auto r=single(MMS_TIMELINE_LIGHT,app.LightKeys())) return r;
        if (auto r=single(MMS_TIMELINE_SHADOW,app.ShadowKeys())) return r;
        if (auto r=single(MMS_TIMELINE_GRAVITY,app.GravityKeys())) return r;
        std::array<const void*,kModelSlotCount> owners,pools;
        size_t objectCount=0,poolCount=0;
        for (uint32_t i=0;i<kModelSlotCount;++i) {
            const auto* object=app.AccessorySlot(i);
            if (!object) continue;
            auto* keys=app.AccessoryKeys(i);
            owners[objectCount++]=object;
            if (keys) pools[poolCount++]=keys;
            if (auto r=single(MMS_TIMELINE_ACCESSORY,keys,i,SceneObjectIdentity(object))) return r;
        }
        const auto aliases=[](auto& items,size_t count) {
            const auto end=items.begin()+count;
            std::sort(items.begin(),end,std::less<const void*>{});
            return std::adjacent_find(items.begin(),end)!=end;
        };
        if (aliases(owners,objectCount) || aliases(pools,poolCount)) return MMS_E_CONFLICT;
        return MMS_OK;
    }
    MmsResult Model(MMDApp& app) {
        const auto slot=out.model;
        if (slot>=kModelSlotCount || !app.ModelSlot(slot)) return MMS_E_NOT_READY;
        auto* model=mdl::Mdl(app.ModelSlot(slot));
        for (uint32_t i=0;i<kModelSlotCount;++i) {
            if (slot==i || !app.ModelSlot(i)) continue;
            const auto* other=mdl::Mdl(app.ModelSlot(i));
            if (model==other || (model->boneKeys && model->boneKeys==other->boneKeys) ||
                (model->morphKeys && model->morphKeys==other->morphKeys) ||
                (model->displayKeys && model->displayKeys==other->displayKeys)) return MMS_E_CONFLICT;
        }
        const auto owner=SceneObjectIdentity(app.ModelSlot(slot));
        if (auto r=Pool(MMS_TIMELINE_BONE,slot,model->boneCount,model->boneKeys,mdl::BoneKeyCapacity(*model),
                        mdl::BoneKeyPoolIdentity(model->boneKeys),&mdl::BoneKey::allocated,model->boneTable,owner)) return r;
        if (auto r=Pool(MMS_TIMELINE_MORPH,slot,model->morphCount,model->morphKeys,mdl::MorphKeyCapacity(*model),
                        mdl::MorphKeyPoolIdentity(model->morphKeys),&mdl::MorphKey::allocated,model->morphs,owner)) return r;
        return Pool(MMS_TIMELINE_DISPLAY,slot,1,model->displayKeys,mdl::KeyPoolCapacity(model->displayKeys),
                    mdl::KeyPoolIdentity(model->displayKeys),&mdl::DisplayKey::allocated,nullptr,owner);
    }
    MmsResult Run(MMDApp& app,FoldedAnchor* group=nullptr) {
        folded=group;
        if (folded) {
            foldedRows=std::make_unique<SelectionRows>();
            if (auto r=foldedRows->BuildCollapsed(app,folded->cell,folded->revision)) return r;
        }
        out.generation=app.SceneGeneration();
        out.scene=app.SceneRevision();
        out.model=app.CameraMode() ? UINT32_MAX : app.SelectedModelSlot();
        out.tracks.clear();
        out.marks.clear();
        if (auto r=app.CameraMode() ? Global(app) : Model(app)) return r;
        return negative_frames::VisitTimelineSelection(app,this,
            [](void* context,uint32_t kind,uint32_t slot,uint32_t index,int32_t frame,bool& mark)->MmsResult {
                static_cast<Scan*>(context)->Add({kind,slot,index,frame,uint32_t(mark)},{nullptr,&mark});
                return MMS_OK;
            });
    }
};

#include "model_selection_host.inc"
#include "row_selection_host.inc"

class Provider final : public TimelineSelectionProvider {
    MMDApp& app_;
    std::function<MmsResult()> access_;
    ModelMemberService members_{app_,access_};
    RowSelectionService rows_{app_,access_};
    Image last_,scratch_;
    View view_{};
    uint64_t serial_=0,contentRevision_=0;
    Keys exported_;
    bool Current(const View& expected) const noexcept {
        return view_.selectionRevision && !std::memcmp(&view_,&expected,sizeof(expected));
    }
    MmsResult Writable(bool pointer) {
        if (auto r=access_()) return r;
        if (app_.SelectionBoxDragging() || app_.PendingTimelineSelectionRow()!=TimelineSelectionRow::None ||
            negative_frames::BoundDragActive(&app_) ||
            !OrdinaryPluginSceneEditReady(app_,false,pointer ? app_.MainWindow() : nullptr)) return MMS_E_BUSY;
        return MMS_OK;
    }
    template<class Index>
    MmsResult CaptureIndex(const View& source,const typename Index::Layout& layout,Index& index) {
        if (!Current(source)) return MMS_E_STALE;
        if constexpr (std::is_same_v<Index,GridIndex>) {
            if (layout.modelSlot!=source.modelSlot || layout.target.projectEpoch!=source.projectEpoch)
                return MMS_E_STALE;
        }
        if (auto r=access_()) return r;
        Scan scan{scratch_};
        if constexpr (std::is_same_v<Index,GridIndex>) {
            if (auto r=index.Begin(app_,layout)) return r;
            scan.grid=&index;
        } else {
            if (auto r=index.Begin(last_,layout)) return r;
            scan.panel=&index;
        }
        if (auto r=scan.Run(app_)) return r;
        if (!scratch_.Same(last_)) {
            view_.selectionRevision=0;
            return MMS_E_STALE;
        }
        index.Finish();
        return MMS_OK;
    }
    template<class Index>
    struct Snapshot final : TimelineRangeSnapshot {
        Provider& service;
        View source;
        const typename Index::Layout layout;
        Index index;
        MmsTimelineRangeV1 previous{};
        bool ready=false;
        Keys matched;
        Snapshot(Provider& p,const View& v,typename Index::Layout g):service(p),source(v),layout(std::move(g)){}
        bool Current() const noexcept override {
            auto& app=service.app_;
            return service.Current(source) && service.last_.generation==app.SceneGeneration() &&
                source.sceneRevision==app.SceneRevision() && !app.SceneMutationInProgress() &&
                !app.sceneRecoveryPending && (app.CameraMode() ? UINT32_MAX : app.SelectedModelSlot())==source.modelSlot;
        }
        MmsResult Match(const MmsTimelineRangeV1& range,const Keys*& out) override {
            if (!Current()) return MMS_E_STALE;
            if (!ready || std::memcmp(&range,&previous,sizeof(range))) {
                ready=false;
                if (auto r=index.Collect(range,matched)) return r;
                previous=range;
                ready=true;
            }
            out=&matched;
            return MMS_OK;
        }
        MmsResult Prepare(const MmsTimelineRangeV1& range,uint32_t op,
                          std::unique_ptr<TimelineSelectionChange>& change) override {
            // Recheck unselected membership as well. A newly inserted key
            // must not silently become part of an already painted box.
            Index live;
            if (auto r=service.CaptureIndex(source,layout,live)) return r;
            if (!index.Same(live)) return MMS_E_STALE;
            const Keys* keys=nullptr;
            if (auto r=Match(range,keys)) return r;
            return service.Prepare(source,op,*keys,nullptr,change);
        }
    };
    struct Change final : TimelineSelectionChange {
        Provider& service;
        View view;
        bool pointer, restore=false, changed=false;
        Image source,check;
        Keys include;
        std::vector<uint8_t> target;
        std::vector<Address> addresses;
        std::unique_ptr<FoldedAnchor> folded;
        Change(Provider& p,const View& v,bool gesture):service(p),view(v),pointer(gesture) {}
        MmsResult Exchange() {
            struct Clear { std::vector<Address>& v; ~Clear(){ v.clear(); } } clear{addresses};
            FoldedAnchor live;
            if (folded) {
                live.cell=folded->cell;
                live.revision=folded->revision;
            }
            if (auto r=Scan{check,&include,&addresses}.Run(service.app_,folded ? &live : nullptr)) return r;
            if (!source.Same(check) || (folded && live.members!=folded->members)) return MMS_E_STALE;
            if (!changed) return MMS_OK;
            // The complete write set is verified. No allocation or callbacks
            // until both stores have been updated and the addresses dropped.
            for (size_t i=0;i<target.size();++i) {
                auto& raw=source.marks[i].flags;
                if (raw==target[i]) continue;
                addresses[i].Store(target[i]);
                const auto old=raw;
                raw=target[i];
                target[i]=uint8_t(old);
            }
            service.view_.selectionRevision=0;
            // Exchange also runs when cancelling a provisional selection.
            // Neither transition has to produce a settled selection event.
            InvalidateTimelineSnapshot(&service.app_);
            return MMS_OK;
        }
        MmsResult Publish() override {
            if (!service.Current(view)) return MMS_E_STALE;
            if (auto r=service.Writable(pointer)) return r;
            if (pointer && (!service.app_.MainWindow() || GetCapture()!=service.app_.MainWindow())) return MMS_E_BUSY;
            if (auto r=Exchange()) return r;
            // Rollback depends on the source marks, even after a row was
            // hidden or expanded. Nothing in MOVE needs the member index.
            folded.reset();
            restore=changed;
            return MMS_OK;
        }
        void Accept() noexcept override {
            if (restore) NotifyTimelineSelectionChanged(&service.app_);
            restore=false;
        }
        void Refresh() noexcept override {
            if (!changed) return;
            auto& app=service.app_;
            Boundary([&]() -> MmsResult {
                if (app.MainWindow() && app.Renderer() && app.PanelDC()) RefreshTimelineKeyUi(app);
                else SelectionReeval(&app);
                return MMS_OK;
            });
        }
        ~Change() override {
            if (!restore) return;
            auto& app=service.app_;
            if (app.SceneGeneration()!=source.generation || app.SceneRevision()!=source.scene ||
                app.SceneMutationInProgress() || app.sceneRecoveryPending || negative_frames::BoundDragActive(&app)) return;
            if (Boundary([&]{return Exchange();})==MMS_OK) Refresh();
        }
    };
public:
    Provider(MMDApp& app,std::function<MmsResult()> access):app_(app),access_(std::move(access)) {}
    MmsResult ReadRows(MmsRowSelectionV1& view, const std::vector<MmsObjectRef>*& result) override {
        return rows_.Read(view,result);
    }
    MmsResult PrepareRows(const MmsRowSelectionV1& expected, uint32_t op,
                         const std::vector<MmsTimelineRowV1>& rows,
                         std::unique_ptr<TimelineSelectionChange>& change) override {
        return rows_.Prepare(expected,op,rows,change);
    }
    MmsResult ObserveRows(MmsRowSelectionV1& view, RowSelectionBaseline& baseline, bool& changed) override {
        return rows_.Observe(view,baseline,changed);
    }
    MmsResult ReadMembers(MmsModelSelectionV1& view, const std::vector<MmsModelMemberV1>*& result) override {
        return members_.Read(view,result);
    }
    MmsResult ResolveMarkModel(const MmsObjectRef& expected, uint32_t& modelSlot, const mdl::ModelRecord*& model) {
        // Observation is independent of edit readiness, capture and the
        // active panel. Walk only published identities on object-only reads.
        if (app_.SceneMutationInProgress() || app_.sceneRecoveryPending || bake::UiLocked()) return MMS_E_BUSY;
        const auto match = [&](uint32_t slot) -> const mdl::ModelRecord* {
            const auto* raw = app_.ModelSlot(slot);
            MmsObjectRef object{};
            return raw && FindSceneObjectIdentity(raw,object) && Same(object,expected) ? mdl::Mdl(raw) : nullptr;
        };
        model = nullptr;
        if (modelSlot != UINT32_MAX) {
            if (modelSlot >= kModelSlotCount) return MMS_E_ARGUMENT;
            model = match(modelSlot);
        } else {
            for (uint32_t slot = 0; slot < kModelSlotCount; ++slot) {
                if (const auto* found = match(slot)) {
                    if (model) return MMS_E_CONFLICT;
                    modelSlot = slot;
                    model = found;
                }
            }
        }
        return model ? MMS_OK : MMS_E_STALE;
    }
    MmsResult ReadBoneEdits(MmsBoneEditsV1& view, const uint8_t*& flags) override {
        const mdl::ModelRecord* model = nullptr;
        if (auto r = ResolveMarkModel(view.object,view.modelSlot,model)) return r;
        view.sceneRevision = app_.SceneRevision();
        view.frame = app_.CurrentFrame();
        view.boneCount = model->boneCount;
        flags = model->boneCount ? model->bonePhysicsState : nullptr;
        view.available = flags ? 1u : 0u;
        return MMS_OK;
    }
    MmsResult ReadMarks(MmsModelMarksV1& view, const uint8_t*& marks) override {
        const mdl::ModelRecord* model = nullptr;
        if (auto r = ResolveMarkModel(view.object,view.modelSlot,model)) return r;
        if (model->boneCount && !model->boneSelection) return MMS_E_NOT_READY;
        view.sceneRevision = app_.SceneRevision();
        view.boneCount = model->boneCount;
        view.activeBone = model->boneCount ? model->selectedBone : -1;
        view.focusedBone = view.activeBone >= 0 ? view.activeBone : LastBoneFocus(model);
        // PMM stores focus separately from the bitmap. An inactive model
        // may not yet have passed through the editor's normalization sweep.
        if (view.activeBone >= 0 && uint32_t(view.activeBone) < model->boneCount &&
            !model->boneSelection[view.activeBone]) view.activeBone = -1;
        if (view.focusedBone >= 0 && uint32_t(view.focusedBone) >= model->boneCount) view.focusedBone = -1;
        view.displayMark = model->displayKeyframesPresent;
        view.morphCount = model->morphCount;
        std::copy_n(model->selectedMorphs, 4, view.morphPanel);
        marks = model->boneSelection;
        return MMS_OK;
    }
    MmsResult PrepareMembers(const MmsModelSelectionV1& expected, uint32_t op,
                             const std::vector<MmsModelMemberV1>& request,
                             std::unique_ptr<TimelineSelectionChange>& result) override {
        return members_.Prepare(expected,op,request,result);
    }
    MmsResult PrepareGroups(const MmsModelSelectionV1& expected, const MmsModelGroupStateV1* groups,
                            uint32_t count, std::unique_ptr<TimelineSelectionChange>& result) override {
        return members_.PrepareGroups(expected,groups,count,result);
    }
    struct ScrollChange final : TimelineSelectionChange {
        Provider& provider;
        MmsUiTimelineViewV1 expected{};
        bool cameraMode = false;
        const mdl::ModelRecord* modelOwner = nullptr;
        int orderCount = 0, boneListRows = 0;
        int32_t beforeFrame = 0, afterFrame = 0, beforeRow = 0, afterRow = 0;
        uint64_t beforeScrollRevision = 0;
        bool frameChanged = false, rowChanged = false, changed = false;
        bool published = false, accepted = false;
        explicit ScrollChange(Provider& p) : provider(p) {}
        bool MatchesLive() const noexcept {
            auto& app = provider.app_;
            const auto* current = timeline_rows::Current(&app);
            if (!current || current->revision != expected.rowsRevision ||
                current->modelSlot != expected.modelSlot || current->listScroll != beforeRow ||
                timeline_scroll::Revision(app) != beforeScrollRevision ||
                app.TimelineStartFrame() != beforeFrame || (app.CameraMode() != 0) != cameraMode)
                return false;
            if (cameraMode) {
                return expected.modelSlot == UINT32_MAX &&
                    app.DisplayObjectListScrollPosition() == beforeRow &&
                    timeline_rows::detail::published.order.Current(app) &&
                    timeline_rows::detail::published.order.count == orderCount;
            }
            const auto* model = mdl::Mdl(app.SelectedModel());
            return model && model == modelOwner && expected.modelSlot < kModelSlotCount &&
                app.SelectedModelSlot() == expected.modelSlot &&
                timeline_rows::ModelLayoutCurrent(app) &&
                model->boneListPos == beforeRow && model->boneListRows == boneListRows;
        }
        MmsResult Publish() override {
            if (published || accepted) return MMS_E_CONFLICT;
            if (auto r = provider.Writable(false)) return r;
            if (!MatchesLive()) return MMS_E_STALE;
            auto& app = provider.app_;
            if (frameChanged) timeline_scroll::Set(app, afterFrame);
            if (rowChanged) {
                if (cameraMode) app.DisplayObjectListScrollPosition() = afterRow;
                else mdl::Mdl(app.SelectedModel())->boneListPos = afterRow;
            }
            published = true;
            return MMS_OK;
        }
        void Accept() noexcept override {
            if (!published || accepted) return;
            accepted = true;
            if (changed) InvalidateTimelineSnapshot(&provider.app_);
        }
        void Refresh() noexcept override {
            if (!changed || !accepted) return;
            Boundary([&]() -> MmsResult {
                auto& app = provider.app_;
                if (app.MainWindow() && app.Renderer() && app.PanelDC()) {
                    bake::ScopedUiInputGate input;
                    if (rowChanged) {
                        PostLanguageSweep(&app);
                        PostLanguageSweep2(&app);
                    } else if (frameChanged) {
                        PanelPaint(&app);
                    }
                    if (frameChanged && app.state.waveEnabled != 0) {
                        TimelineDrawTicks(app.state.timelineStartFrame, app.SidebarWidth());
                        RECT rc = TimelineRulerDamage(&app);
                        InvalidateRect(app.MainWindow(), &rc, FALSE);
                    }
                }
                return MMS_OK;
            });
        }
        ~ScrollChange() override {
            if (!published || accepted || !changed) return;
            Boundary([&]() -> MmsResult {
                auto& app = provider.app_;
                if (frameChanged && app.TimelineStartFrame() == afterFrame)
                    timeline_scroll::Restore(app, beforeFrame, beforeScrollRevision);
                if (rowChanged) {
                    if (cameraMode && app.CameraMode() && app.DisplayObjectListScrollPosition() == afterRow)
                        app.DisplayObjectListScrollPosition() = beforeRow;
                    else if (!cameraMode && !app.CameraMode()) {
                        if (auto* model = mdl::Mdl(app.SelectedModel());
                            model == modelOwner && model->boneListPos == afterRow)
                            model->boneListPos = beforeRow;
                    }
                }
                return MMS_OK;
            });
        }
    };
    MmsResult PrepareScroll(const MmsUiTimelineViewV1& expected, const MmsUiTimelineScrollV1& request,
                            std::unique_ptr<TimelineSelectionChange>& result) override {
        if (auto r = Writable(false)) return r;
        const auto* current = timeline_rows::Current(&app_);
        if (!current || current->revision != expected.rowsRevision ||
            current->modelSlot != expected.modelSlot || current->listScroll != expected.listScroll ||
            timeline_scroll::Revision(app_) != expected.scrollRevision ||
            app_.TimelineStartFrame() != expected.firstFrame)
            return MMS_E_STALE;
        auto change = std::make_unique<ScrollChange>(*this);
        change->expected = expected;
        change->cameraMode = app_.CameraMode();
        change->beforeFrame = change->afterFrame = expected.firstFrame;
        change->beforeScrollRevision = expected.scrollRevision;
        change->beforeRow = change->afterRow = expected.listScroll;
        if (change->cameraMode) {
            if (expected.modelSlot != UINT32_MAX || !timeline_rows::detail::published.order.Current(app_))
                return MMS_E_STALE;
            change->orderCount = timeline_rows::detail::published.order.count;
        } else {
            const auto* model = mdl::Mdl(app_.SelectedModel());
            if (!model || expected.modelSlot >= kModelSlotCount || app_.SelectedModelSlot() != expected.modelSlot ||
                !timeline_rows::ModelLayoutCurrent(app_) || model->boneListPos != expected.listScroll)
                return MMS_E_STALE;
            change->modelOwner = model;
            change->boneListRows = model->boneListRows;
        }
        if (request.mask & MMS_UI_TIMELINE_SCROLL_FRAME) {
            const auto page = (std::max)(int64_t(1), int64_t(app_.state.timelineScrollNPage));
            change->afterFrame = int32_t(std::clamp(int64_t(request.firstFrame),
                int64_t(frame_limits::minimum), int64_t(frame_limits::maximum) - page));
        }
        if (request.mask & MMS_UI_TIMELINE_SCROLL_ROW) {
            change->afterRow = change->cameraMode
                ? timeline_rows::detail::published.order.Clamp(request.listScroll)
                : std::clamp(request.listScroll, 0, (std::max)(0, change->boneListRows - 2));
        }
        change->frameChanged = change->afterFrame != change->beforeFrame;
        change->rowChanged = change->afterRow != change->beforeRow;
        change->changed = change->frameChanged || change->rowChanged;
        if (!change->MatchesLive()) return MMS_E_STALE;
        result = std::move(change);
        return MMS_OK;
    }
    MmsResult PrepareSeek(const MmsUiTimelineViewV1& expected, int32_t targetFrame, uint32_t flags,
                          std::unique_ptr<TimelineSelectionChange>& result) override {
        if (auto r = Writable(false)) return r;
        if (app_.AutomaticFrameAdvanceEnabled() != 0) return MMS_E_BUSY;
        const auto* current = timeline_rows::Current(&app_);
        if (!current || current->revision != expected.rowsRevision ||
            current->modelSlot != expected.modelSlot || current->listScroll != expected.listScroll ||
            timeline_scroll::Revision(app_) != expected.scrollRevision ||
            app_.TimelineStartFrame() != expected.firstFrame)
            return MMS_E_STALE;
        struct SeekChange final : TimelineSelectionChange {
            Provider& provider;
            MmsUiTimelineViewV1 expected{};
            int32_t beforeFrame = 0, afterFrame = 0;
            uint32_t flags = 0;
            bool changed = false, published = false, accepted = false;
            explicit SeekChange(Provider& p) : provider(p) {}
            bool MatchesLive() const noexcept {
                auto& app = provider.app_;
                const auto* cur = timeline_rows::Current(&app);
                return cur && cur->revision == expected.rowsRevision &&
                    cur->modelSlot == expected.modelSlot && cur->listScroll == expected.listScroll &&
                    timeline_scroll::Revision(app) == expected.scrollRevision &&
                    app.TimelineStartFrame() == expected.firstFrame &&
                    app.CurrentFrame() == beforeFrame &&
                    app.AutomaticFrameAdvanceEnabled() == 0;
            }
            MmsResult Publish() override {
                if (published || accepted) return MMS_E_CONFLICT;
                if (auto r = provider.Writable(false)) return r;
                if (provider.app_.AutomaticFrameAdvanceEnabled() != 0) return MMS_E_BUSY;
                if (!MatchesLive()) return MMS_E_STALE;
                if (changed) provider.app_.CurrentFrame() = afterFrame;
                published = true;
                return MMS_OK;
            }
            void Accept() noexcept override {
                if (!published || accepted) return;
                accepted = true;
                if (changed) InvalidateTimelineSnapshot(&provider.app_);
            }
            void Refresh() noexcept override {
                if (!changed || !accepted) return;
                Boundary([&]() -> MmsResult {
                    auto& app = provider.app_;
                    if (app.MainWindow() && app.Renderer() && app.PanelDC()) {
                        bake::ScopedUiInputGate input;
                        const int32_t savedFirst = app.TimelineStartFrame();
                        const uint64_t savedRev = timeline_scroll::Revision(app);
                        RefreshAfterFrameApply(&app);
                        if (!(flags & MMS_UI_TIMELINE_SEEK_REVEAL) && app.TimelineStartFrame() != savedFirst) {
                            timeline_scroll::Restore(app, savedFirst, savedRev);
                            PanelPaint(&app);
                            if (app.state.waveEnabled != 0 && app.CurrentFrame() >= 0) {
                                TimelineDrawTicks(app.state.timelineStartFrame, app.SidebarWidth());
                                RECT rc = TimelineRulerDamage(&app);
                                InvalidateRect(app.MainWindow(), &rc, FALSE);
                            }
                        }
                        PostViewRefresh(&app);
                        char text[32]{};
                        sprintf_s(text, sizeof(text), "%d", app.CurrentFrame());
                        SetWindowTextA(GetDlgItem(app.MainWindow(), panel::kCurrentFrameEdit), text);
                    }
                    return MMS_OK;
                });
            }
            ~SeekChange() override {
                if (!published || accepted || !changed) return;
                Boundary([&]() -> MmsResult {
                    auto& app = provider.app_;
                    if (app.CurrentFrame() == afterFrame) app.CurrentFrame() = beforeFrame;
                    return MMS_OK;
                });
            }
        };
        auto change = std::make_unique<SeekChange>(*this);
        change->expected = expected;
        change->beforeFrame = app_.CurrentFrame();
        change->afterFrame = std::clamp(targetFrame, frame_limits::minimum, frame_limits::maximum);
        change->flags = flags;
        change->changed = change->afterFrame != change->beforeFrame;
        if (!change->MatchesLive()) return MMS_E_STALE;
        result = std::move(change);
        return MMS_OK;
    }
    MmsResult PrepareEditMode(const MmsUiTimelineViewV1& expected, int32_t editMode,
                              std::unique_ptr<TimelineSelectionChange>& result) override {
        if (auto r = Writable(false)) return r;
        if (app_.AutomaticFrameAdvanceEnabled() != 0) return MMS_E_BUSY;
#if MMD_ORIGINAL_PROFILE
        if (editMode == MMS_EDIT_MODE_SCALE) return MMS_E_UNSUPPORTED;
#else
        if (editMode == MMS_EDIT_MODE_BOX_SELECT) return MMS_E_UNSUPPORTED;
#endif
        if (app_.CameraMode() != 0 && editMode != MMS_EDIT_MODE_NONE) return MMS_E_CONFLICT;
        struct EditModeChange final : TimelineSelectionChange {
            Provider& provider;
            MmsUiTimelineViewV1 expected{};
            ViewportEditMode beforeMode = ViewportEditMode::None, afterMode = ViewportEditMode::None;
            bool wasCamera = false, changed = false, published = false, accepted = false;
            explicit EditModeChange(Provider& p) : provider(p) {}
            bool MatchesLive() const noexcept {
                auto& app = provider.app_;
                const auto* cur = timeline_rows::Current(&app);
                return cur && cur->revision == expected.rowsRevision &&
                    cur->modelSlot == expected.modelSlot && cur->listScroll == expected.listScroll &&
                    timeline_scroll::Revision(app) == expected.scrollRevision &&
                    app.TimelineStartFrame() == expected.firstFrame &&
                    (app.CameraMode() != 0) == wasCamera &&
                    app.EditMode() == beforeMode &&
                    app.AutomaticFrameAdvanceEnabled() == 0;
            }
            MmsResult Publish() override {
                if (published || accepted) return MMS_E_CONFLICT;
                if (auto r = provider.Writable(false)) return r;
                if (provider.app_.AutomaticFrameAdvanceEnabled() != 0) return MMS_E_BUSY;
                if (!MatchesLive()) return MMS_E_STALE;
                if (changed) provider.app_.EditMode() = afterMode;
                published = true;
                return MMS_OK;
            }
            void Accept() noexcept override {
                if (!published || accepted) return;
                accepted = true;
                if (changed) InvalidateTimelineSnapshot(&provider.app_);
            }
            void Refresh() noexcept override {
                if (!changed || !accepted) return;
                Boundary([&]() -> MmsResult {
                    auto& app = provider.app_;
                    if (app.MainWindow()) {
                        bake::ScopedUiInputGate input;
                        RefreshBoneModePanel(&app);
                        PostViewRefresh(&app);
                    }
                    return MMS_OK;
                });
            }
            ~EditModeChange() override {
                if (!published || accepted || !changed) return;
                Boundary([&]() -> MmsResult {
                    auto& app = provider.app_;
                    if (app.EditMode() == afterMode) app.EditMode() = beforeMode;
                    return MMS_OK;
                });
            }
        };
        auto change = std::make_unique<EditModeChange>(*this);
        change->expected = expected;
        change->wasCamera = app_.CameraMode() != 0;
        change->beforeMode = app_.EditMode();
        change->afterMode = static_cast<ViewportEditMode>(editMode);
        change->changed = change->afterMode != change->beforeMode;
        if (!change->MatchesLive()) return MMS_E_STALE;
        result = std::move(change);
        return MMS_OK;
    }
    MmsResult PrepareSelectModel(const MmsUiTimelineViewV1& expected, const MmsObjectRef* model,
                                 std::unique_ptr<TimelineSelectionChange>& result) override {
        if (auto r = Writable(false)) return r;
        if (app_.AutomaticFrameAdvanceEnabled() != 0) return MMS_E_BUSY;
        const bool targetCamera = model == nullptr;
        uint32_t targetSlot = UINT32_MAX;
        if (!targetCamera) {
            bool idMatched = false;
            for (uint32_t slot = 0; slot < kModelSlotCount; ++slot) {
                const auto* raw = app_.ModelSlot(static_cast<int>(slot));
                if (!raw) continue;
                MmsObjectRef current{};
                if (!FindSceneObjectIdentity(raw, current)) continue;
                if (current.id.lo == model->id.lo && current.id.hi == model->id.hi) {
                    if (current.generation != model->generation) return MMS_E_STALE;
                    targetSlot = slot;
                    idMatched = true;
                    break;
                }
            }
            if (!idMatched) return MMS_E_NOT_FOUND;
        }
        const auto findComboRow = [&]() noexcept -> int {
            if (targetCamera) return 0;
            HWND main = app_.MainWindow();
            if (!main) return -1;
            HWND combo = GetDlgItem(main, panel::kMainComboModel);
            if (!combo) return -1;
            const auto order = model_order::Project<kModelSlotCount>([&](std::size_t slot) noexcept {
                const auto* raw = app_.ModelSlot(static_cast<int>(slot));
                return raw ? int(mdl::Mdl(raw)->comboSelIndex) : -1;
            });
            const auto itemCount = SendMessageW(combo, CB_GETCOUNT, 0, 0);
            if (itemCount <= 1) return -1;
            const auto itemData = [&](std::size_t row) noexcept {
                return SendMessageW(combo, CB_GETITEMDATA, row, 0);
            };
            for (int row = 1; row < static_cast<int>(itemCount); ++row) {
                if (model_order::Resolve(order, row, itemCount, itemData) == static_cast<int>(targetSlot))
                    return row;
            }
            return -1;
        };
        const bool wasCamera = app_.CameraMode() != 0;
        const bool changed = wasCamera != targetCamera || (!targetCamera && app_.SelectedModelSlot() != targetSlot);
        int targetComboRow = 0;
        if (changed) {
            if (!app_.MainWindow() || !GetDlgItem(app_.MainWindow(), panel::kMainComboModel))
                return MMS_E_NOT_READY;
            targetComboRow = findComboRow();
            if (targetComboRow < 0) return MMS_E_NOT_READY;
        }
        struct SelectModelChange final : TimelineSelectionChange {
            Provider& provider;
            MmsUiTimelineViewV1 expected{};
            MmsObjectRef targetRef{};
            uint64_t sceneGeneration = 0, sceneRevision = 0;
            uint32_t beforeSlot = UINT32_MAX, targetSlot = UINT32_MAX;
            int targetComboRow = 0;
            bool wasCamera = false, targetCamera = false, changed = false, published = false, accepted = false;
            explicit SelectModelChange(Provider& p) : provider(p) {}
            bool MatchesLive() const noexcept {
                auto& app = provider.app_;
                const auto* cur = timeline_rows::Current(&app);
                if (!cur || cur->revision != expected.rowsRevision ||
                    cur->modelSlot != expected.modelSlot || cur->listScroll != expected.listScroll ||
                    timeline_scroll::Revision(app) == 0 ||
                    timeline_scroll::Revision(app) != expected.scrollRevision ||
                    app.TimelineStartFrame() != expected.firstFrame ||
                    app.SceneGeneration() != sceneGeneration ||
                    app.SceneRevision() != sceneRevision ||
                    (app.CameraMode() != 0) != wasCamera ||
                    (!wasCamera && app.SelectedModelSlot() != beforeSlot) ||
                    app.AutomaticFrameAdvanceEnabled() != 0)
                    return false;
                if (!targetCamera) {
                    const auto* raw = app.ModelSlot(static_cast<int>(targetSlot));
                    MmsObjectRef live{};
                    if (!raw || !FindSceneObjectIdentity(raw, live) || !Same(live, targetRef))
                        return false;
                }
                return true;
            }
            MmsResult Publish() override {
                if (published || accepted) return MMS_E_CONFLICT;
                if (auto r = provider.Writable(false)) return r;
                if (provider.app_.AutomaticFrameAdvanceEnabled() != 0) return MMS_E_BUSY;
                if (!MatchesLive()) return MMS_E_STALE;
                if (changed) {
                    HWND main = provider.app_.MainWindow();
                    HWND combo = main ? GetDlgItem(main, panel::kMainComboModel) : nullptr;
                    if (!combo) return MMS_E_NOT_READY;
                    if (!targetCamera) {
                        const auto order = model_order::Project<kModelSlotCount>([&](std::size_t slot) noexcept {
                            const auto* raw = provider.app_.ModelSlot(static_cast<int>(slot));
                            return raw ? int(mdl::Mdl(raw)->comboSelIndex) : -1;
                        });
                        const auto itemCount = SendMessageW(combo, CB_GETCOUNT, 0, 0);
                        const auto resolved = model_order::Resolve(order, targetComboRow, itemCount,
                            [&](std::size_t row) noexcept { return SendMessageW(combo, CB_GETITEMDATA, row, 0); });
                        if (resolved != static_cast<int>(targetSlot)) return MMS_E_STALE;
                    }
                }
                published = true;
                return MMS_OK;
            }
            void Accept() noexcept override {
                if (!published || accepted) return;
                accepted = true;
                if (changed) InvalidateTimelineSnapshot(&provider.app_);
            }
            void Refresh() noexcept override {
                if (!changed || !accepted) return;
                Boundary([&]() -> MmsResult {
                    auto& app = provider.app_;
                    HWND main = app.MainWindow();
                    HWND combo = main ? GetDlgItem(main, panel::kMainComboModel) : nullptr;
                    if (combo) {
                        bake::ScopedUiInputGate input;
                        SendMessageA(combo, CB_SETCURSEL, static_cast<WPARAM>(targetComboRow), 0);
                        ApplyModelComboSelection(&app);
                        InvalidateTimelineSnapshot(&app);
                        if (wasCamera != targetCamera) NotifyTimelineSelectionChanged(&app);
                        PostViewRefresh(&app);
                    }
                    return MMS_OK;
                });
            }
        };
        auto change = std::make_unique<SelectModelChange>(*this);
        change->expected = expected;
        if (!targetCamera) change->targetRef = *model;
        change->sceneGeneration = app_.SceneGeneration();
        change->sceneRevision = app_.SceneRevision();
        change->wasCamera = wasCamera;
        change->beforeSlot = wasCamera ? UINT32_MAX : app_.SelectedModelSlot();
        change->targetCamera = targetCamera;
        change->targetSlot = targetSlot;
        change->targetComboRow = targetComboRow;
        change->changed = changed;
        if (!change->MatchesLive()) return MMS_E_STALE;
        result = std::move(change);
        return MMS_OK;
    }
    MmsResult ObserveMembers(MmsModelSelectionV1& view, ModelSelectionBaseline& baseline, bool& changed) override {
        const std::vector<MmsModelMemberV1>* selected = nullptr;
        if (auto r = ReadMembers(view,selected)) return r;
        changed = false;
        const auto generation = app_.SceneGeneration();
        if (baseline.epoch == view.projectEpoch && baseline.generation == generation &&
            baseline.revision == view.selectionRevision) return MMS_OK;
        changed = !baseline.revision || baseline.epoch != view.projectEpoch || baseline.generation != generation ||
            baseline.activeBone != members_.ActiveBone() || baseline.panels != members_.Panels() ||
            !Same(baseline.object,view.object) || baseline.members.size() != selected->size() ||
            (!selected->empty() && std::memcmp(baseline.members.data(),selected->data(),
                                               selected->size()*sizeof(MmsModelMemberV1)));
        if (changed) baseline.members = *selected;
        baseline.activeBone = members_.ActiveBone();
        baseline.panels = members_.Panels();
        baseline.object = view.object;
        baseline.epoch = view.projectEpoch;
        baseline.generation = generation;
        baseline.revision = view.selectionRevision;
        return MMS_OK;
    }
    MmsResult CaptureGrid(const View& source,const MmsUiTimelineViewV1& grid,
                          std::unique_ptr<TimelineRangeSnapshot>& out) override {
        auto snapshot=std::make_unique<Snapshot<GridIndex>>(*this,source,grid);
        if (auto r=CaptureIndex(source,snapshot->layout,snapshot->index)) return r;
        out=std::move(snapshot);
        return MMS_OK;
    }
    MmsResult CapturePanel(const View& source,std::vector<MmsTimelinePanelTrackV1> tracks,
                           const MmsTimelineRangeV1& bounds,std::unique_ptr<TimelineRangeSnapshot>& out) override {
        if (!Current(source)) return MMS_E_STALE;
        auto snapshot=std::make_unique<Snapshot<PanelIndex>>(*this,source,PanelRows{std::move(tracks),bounds});
        if (auto r=CaptureIndex(source,snapshot->layout,snapshot->index)) return r;
        out=std::move(snapshot);
        return MMS_OK;
    }
    MmsResult Read(View& view,const Keys*& out) override {
        if (auto r=access_()) return r;
        if (auto r=Scan{scratch_}.Run(app_)) return r;
        const bool same=contentRevision_ && view.projectEpoch==view_.projectEpoch && scratch_.SameMarks(last_);
        if (!view_.selectionRevision || !same || scratch_.scene!=last_.scene) {
            if (serial_==UINT64_MAX) return MMS_E_NOT_READY;
            // Other scene edits retire write tokens, but need no new key
            // export, sorting or owner comparison for an unchanged set.
            if (same) last_.scene=scratch_.scene;
            else {
                Keys next;
                scratch_.Export(next);
                if (next.size()>UINT32_MAX) return MMS_E_MEMORY;
                std::swap(last_,scratch_);
                exported_.swap(next);
                contentRevision_=serial_+1;
            }
            view_={Header<View>(),view.projectEpoch,last_.scene,++serial_,last_.model,uint32_t(exported_.size())};
        }
        out=&exported_;
        view=view_;
        return MMS_OK;
    }
    MmsResult Observe(View& view,TimelineSelectionBaseline& baseline,bool& changed) override {
        // A native press can modify marks before release. A capture with
        // zero displacement still has to publish the final selection.
        if (app_.SelectionBoxDragging() || negative_frames::BoundDragActive(&app_) ||
            app_.PendingTimelineSelectionRow()!=TimelineSelectionRow::None) return MMS_E_BUSY;
        const Keys* keys=nullptr;
        if (auto r=Read(view,keys)) return r;
        changed=false;
        if (baseline.epoch==view.projectEpoch && baseline.generation==last_.generation &&
            baseline.revision==contentRevision_) return MMS_OK;

        // A new revision may mean only scene work, storage relocation or a
        // cancelled temporary choice. Compare the public set independently
        // of key order and pool addresses. Resolve a reused owner slot too.
        Keys ordered;
        if (!std::is_sorted(keys->begin(),keys->end(),SelectionLess)) {
            ordered=*keys;
            std::sort(ordered.begin(),ordered.end(),SelectionLess);
            keys=&ordered;
        }
        std::vector<TimelineSelectionBaseline::Owner> owners;
        const auto add=[&](const Track& track) {
            const auto& ref=track.owner;
            owners.emplace_back(track.slot,ref.id.lo,ref.id.hi,ref.generation);
        };
        if (view.modelSlot!=UINT32_MAX) {
            if (last_.tracks.empty()) return MMS_E_STALE;
            add(last_.tracks.front());
        } else if (!keys->empty() && keys->back().kind==MMS_TIMELINE_ACCESSORY) {
            auto it=std::lower_bound(keys->begin(),keys->end(),MMS_TIMELINE_ACCESSORY,
                [](const Key& k,uint32_t kind){return k.kind<kind;});
            for (const auto& track:last_.tracks) {
                if (track.kind!=MMS_TIMELINE_ACCESSORY) continue;
                if (it!=keys->end() && it->ownerSlot==track.slot) {
                    add(track);
                    do { ++it; } while (it!=keys->end() && it->ownerSlot==track.slot);
                }
            }
            if (it!=keys->end()) return MMS_E_STALE;
        }
        changed=baseline.epoch!=view.projectEpoch || baseline.generation!=last_.generation ||
            baseline.model!=view.modelSlot || baseline.owners!=owners || baseline.keys.size()!=keys->size() ||
            (!keys->empty() && std::memcmp(baseline.keys.data(),keys->data(),keys->size()*sizeof(Key)));
        if (changed) {
            if (keys==&ordered) baseline.keys.swap(ordered);
            else baseline.keys=*keys;
            baseline.owners.swap(owners);
            baseline.model=view.modelSlot;
            baseline.epoch=view.projectEpoch;
            baseline.generation=last_.generation;
        }
        baseline.revision=contentRevision_;
        return MMS_OK;
    }
    MmsResult Prepare(const View& expected,uint32_t op,const Keys& keys,const MmsUiTimelineCellV1* anchor,
                      std::unique_ptr<TimelineSelectionChange>& result) override {
        if (!Current(expected)) return MMS_E_STALE;
        if (auto r=Writable(anchor!=nullptr)) return r;
        auto change=std::make_unique<Change>(*this,expected,anchor!=nullptr);
        if (anchor && anchor->kind==MMS_UI_TIMELINE_GROUP) {
            if (!anchor->frame) return MMS_E_CONFLICT;
            change->folded=std::make_unique<FoldedAnchor>();
            change->folded->cell=*anchor;
        }
        auto& include=change->include;
        include.reserve(keys.size()+exported_.size());
        include.insert(include.end(),keys.begin(),keys.end());
        include.insert(include.end(),exported_.begin(),exported_.end());
        if (!std::is_sorted(include.begin(),include.end(),SelectionLess))
            std::sort(include.begin(),include.end(),SelectionLess);
        include.erase(std::unique(include.begin(),include.end(),[](const Key& a,const Key& b){
            return SelectionIdentity(a)==SelectionIdentity(b);
        }),include.end());
        change->source.marks.reserve(include.size());
        if (auto r=Scan{change->source,&include}.Run(app_,change->folded.get())) return r;
        if (!change->source.SameSelection(last_)) {
            view_.selectionRevision=0;
            return MMS_E_STALE;
        }
        const auto& marks=change->source.marks;
        change->target.reserve(marks.size());
        change->check.marks.reserve(marks.size());
        change->addresses.reserve(marks.size());
        std::vector<uint8_t> found(keys.size());
        Lookup requestedKeys;
        bool anchored=false;
        for (const auto& key:marks) {
            const auto pos=requestedKeys.Find(keys,key);
            const bool requested=pos<keys.size();
            if (requested) {
                auto& seen=found[pos];
                if (seen && !Compound(key)) return MMS_E_CONFLICT;
                seen=1;
            }
            const bool selected=op==MMS_SELECTION_REPLACE ? requested :
                op==MMS_SELECTION_ADD ? (key.flags || requested) :
                op==MMS_SELECTION_REMOVE ? (key.flags && !requested) : false;
            const auto next=uint8_t(selected ? (key.flags ? key.flags : 1u) : 0u);
            change->target.push_back(next);
            change->changed |= next!=key.flags;
            if (anchor && SelectionIdentity(key)==std::tie(anchor->kind,anchor->ownerSlot,anchor->index,anchor->frame)) {
                if (!next) return MMS_E_CONFLICT;
                anchored=true;
            }
        }
        if (std::find(found.begin(),found.end(),0)!=found.end()) return MMS_E_NOT_FOUND;
        if (change->folded) {
            if (change->folded->members.empty()) return MMS_E_NOT_FOUND;
            for (auto i:change->folded->members)
                if (!change->target[i]) return MMS_E_CONFLICT;
        } else if (anchor && !anchored) return MMS_E_CONFLICT;
        result=std::move(change);
        return MMS_OK;
    }
};
}
std::unique_ptr<TimelineSelectionProvider> CreateTimelineSelectionProvider(
    MMDApp& app,std::function<MmsResult()> access) {
    return std::make_unique<timeline_selection::Provider>(app,std::move(access));
}
}
