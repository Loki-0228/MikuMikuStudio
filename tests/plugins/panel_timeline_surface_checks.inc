// A mounted workspace panel with no native timeline, grid or key reader.
// The provider and planner record when the router publishes or rolls back.
#include <array>
namespace {
struct PanelTimelineSurface {
    using View = MmsTimelineSelectionV1;
    using Key = MmsSelectionKeyV1;
    using Keys = std::vector<Key>;
    Fixture f;
    UiInputRouter& router = f.registry.Input();
    UiClient peer{&f.registry, f.owner.id};
    MmsUiInputApiV1 input = router.Api(f.owner);
    MmsSelectionApiV1 selection = router.SelectionApi(f.owner), other = router.SelectionApi(peer);
    MmsUiTimelineEditApiV1 edit = router.TimelineEditApi(f.owner), foreignEdit = router.TimelineEditApi(peer);
    MmsHandle region = 0, fallback = 0, token = 0;
    View source{Header<View>()};
    const Keys group{{MMS_TIMELINE_CAMERA, UINT32_MAX, UINT32_MAX, 4, 0},
                     {MMS_TIMELINE_LIGHT, UINT32_MAX, UINT32_MAX, 9, 0}};
    Keys marked{{MMS_TIMELINE_SHADOW, UINT32_MAX, UINT32_MAX, 3, 0}};
    uint64_t revision = 1;

    bool Original() const {
        return marked.size() == 1 && marked[0].kind == MMS_TIMELINE_SHADOW && marked[0].frame == 3;
    }
    bool Pair(int delta) const {
        return marked.size() == 2 && marked[0].kind == MMS_TIMELINE_CAMERA && marked[0].frame == 4 + delta &&
               marked[1].kind == MMS_TIMELINE_LIGHT && marked[1].frame == 9 + delta;
    }
    void Mount(void* user, MmsUiPointerCallbackV1 callback) {
        f.owner.inputActive = peer.inputActive = true;
        f.owner.selectionEditAllowed = peer.selectionEditAllowed = true;
        router.SetPanelDispatcher([this](HWND host, HWND panel, UINT message, WPARAM wp, LPARAM lp) {
            return router.Dispatch(host, message, wp, lp, true, panel);
        });
        ShowWindow(f.host, SW_SHOWNA);
        SetActiveWindow(f.host);
        auto geometry = f.registry.Catalog().GeometryApi(f.owner);
        MmsUiTargetRefV1 target{Header<MmsUiTargetRefV1>()};
        MmsUiGeometrySnapshotV1 view{Header<MmsUiGeometrySnapshotV1>()};
        CHECK(!geometry.resolve(geometry.context, S("example.surfacefailure.panel"), &target));
        CHECK(!geometry.acquire(geometry.context, &target, 0, &view));
        CHECK(!geometry.releaseSnapshot(geometry.context, view.handle));
        MmsUiInputRegionV1 area{Header<MmsUiInputRegionV1>(), target, view.geometryRevision,
            0, 0, view.widthDip, view.heightDip, user, callback};
        CHECK(!input.registerRegion(input.context, &area, &region));
        CHECK(!input.registerRegion(input.context, &area, &fallback));
    }
};

struct PanelTimelineProbe : PanelTimelineSurface {
    enum class End { Pass, OpenFailure, CaptureLost, Escape, Cancel, Stale, RevokeSelection,
                     RevokeMove, CallbackError, MissingSample, CommitFailure, Submit } end = End::Pass;
    unsigned prepared = 0, published = 0, restored = 0, accepted = 0, opened = 0, closed = 0, writes = 0;
    bool current = true, passed = false;
    struct Change final : TimelineSelectionChange {
        PanelTimelineProbe& p;
        Keys pending;
        bool live = false;
        Change(PanelTimelineProbe& owner, const Keys& keys) : p(owner), pending(keys) { ++p.prepared; }
        MmsResult Publish() override {
            CHECK(!p.f.registry.InCallback() && GetCapture() == p.f.host && p.Original());
            if (p.source.selectionRevision != p.revision) return MMS_E_STALE;
            pending.swap(p.marked);
            live = true;
            ++p.revision;
            ++p.published;
            return MMS_OK;
        }
        void Refresh() noexcept override { CHECK(live && p.Pair(0)); }
        void Accept() noexcept override {
            CHECK(live && p.writes == 1 && p.Pair(3));
            live = false;
            ++p.accepted;
        }
        ~Change() override {
            if (!live) return;
            CHECK(p.opened == p.closed && p.Pair(0));
            pending.swap(p.marked);
            ++p.revision;
            ++p.restored;
        }
    };
    struct Provider final : TimelineSelectionProvider {
        PanelTimelineProbe& p;
        explicit Provider(PanelTimelineProbe& owner) : p(owner) {}
        MmsResult Read(View& out, const Keys*& result) override {
            out = {Header<View>(), p.f.queue.ProjectEpoch(), 12, p.revision, UINT32_MAX, uint32_t(p.marked.size())};
            result = &p.marked;
            return MMS_OK;
        }
        MmsResult Prepare(const View& expected, uint32_t op, const Keys& keys, const MmsUiTimelineCellV1* anchor,
                          std::unique_ptr<TimelineSelectionChange>& out) override {
            if (expected.selectionRevision != p.revision) return MMS_E_STALE;
            CHECK(p.f.registry.DirectCallback() && !GetCapture() && op == MMS_SELECTION_REPLACE);
            if (!anchor || keys.size() != 2) return MMS_E_CONFLICT;
            CHECK(p.Anchor(*anchor) && SelectionIdentity(keys[0]) == SelectionIdentity(p.group[0]) &&
                  SelectionIdentity(keys[1]) == SelectionIdentity(p.group[1]));
            out = std::make_unique<Change>(p, keys);
            return MMS_OK;
        }
    };
    struct Draft final : UiTimelineDraft {
        PanelTimelineProbe& p;
        int32_t applied = 9;
        explicit Draft(PanelTimelineProbe& owner) : p(owner) { ++p.opened; }
        ~Draft() override { ++p.closed; }
        bool Current() const noexcept override { return p.current; }
        MmsResult Update(int32_t target, int32_t& frame) override {
            CHECK(p.router.PlanningTimeline() && p.Pair(0));
            // Constrain the requested preview, then use a distinct release sample.
            frame = applied = target > 13 ? 13 : target;
            return MMS_OK;
        }
        void Paint() const noexcept override {}
        MmsResult Commit() override {
            CHECK(!GetCapture() && p.router.Completing() && !p.f.registry.InCallback() && applied == 12);
            if (p.end == End::CommitFailure) return MMS_E_FAILED;
            for (auto& key : p.marked) key.frame += applied - 9;
            ++p.writes;
            return MMS_OK;
        }
    };
    bool Anchor(const MmsUiTimelineCellV1& cell) const {
        return std::tie(cell.kind, cell.ownerSlot, cell.index, cell.frame) == SelectionIdentity(group[1]);
    }
    void Install() {
        f.owner.timelineEditAllowed = peer.timelineEditAllowed = true;
        router.SetSelectionProvider(std::make_unique<Provider>(*this));
        router.SetTimelineDraftFactory({}, [this](const MmsUiTimelineCellV1& cell, std::unique_ptr<UiTimelineDraft>& out) {
            CHECK(router.PlanningTimeline() && GetCapture() == f.host && Pair(0) && Anchor(cell));
            if (end == End::OpenFailure) return MMS_E_FAILED;
            out = std::make_unique<Draft>(*this);
            return MMS_OK;
        });
        Mount(this, Pointer);
    }
    MmsResult Press() {
        CHECK(!selection.readTimeline(selection.context, &source, nullptr, 0) && source.keyCount == 1);
        auto keys = group;
        const auto reject = [&](const MmsSelectionApiV1& api, const Key* anchor, unsigned count = 2) {
            MmsHandle untouched = 991;
            CHECK(api.beginPanelMove(api.context, region, &source, anchor, MMS_SELECTION_REPLACE,
                                     keys.data(), count, &untouched) != MMS_OK && untouched == 991);
        };
        reject(selection, &keys[1]);
        CHECK(!input.capturePointer(input.context, region));
        if (end == End::Pass) {
            reject(other, &keys[1]);
            CHECK(!f.registry.WithReadOnlyCallback([&] { reject(selection, &keys[1]); return MMS_OK; }));
            f.owner.selectionEditAllowed = false;
            reject(selection, &keys[1]);
            f.owner.selectionEditAllowed = true;
            f.owner.timelineEditAllowed = false;
            reject(selection, &keys[1]);
            f.owner.timelineEditAllowed = true;
            MmsHandle untouched = 991;
            CHECK(edit.beginDraft(edit.context, region, &untouched) != MMS_OK && untouched == 991);
            CHECK(selection.beginTimelineMove(selection.context, region, &source, MMS_SELECTION_REPLACE,
                                               keys.data(), 2, &untouched) != MMS_OK && untouched == 991);
            reject(selection, nullptr);
            auto malformed = keys[1];
            malformed.flags = MMS_SELECTION_PARTIAL;
            reject(selection, &malformed);
            malformed = keys[1];
            malformed.frame = 0;
            reject(selection, &malformed);
            reject(selection, &keys[1], 1);
            ++source.selectionRevision;
            reject(selection, &keys[1]);
            --source.selectionRevision;
            CHECK(!prepared);
        }
        const auto result = selection.beginPanelMove(selection.context, region, &source, &keys[1],
                                                      MMS_SELECTION_REPLACE, keys.data(), 2, &token);
        keys[0].frame = keys[1].frame = 77;
        CHECK(result == MMS_OK && Original() && !GetCapture());
        return result;
    }
    static MmsResult MMS_CALL Pointer(void* user, const MmsUiPointerEventV1* event, uint32_t* disposition) {
        auto& p = *static_cast<PanelTimelineProbe*>(user);
        *disposition = MMS_UI_INPUT_HANDLED;
        if (event->region == p.fallback) {
            p.passed = true;
            CHECK(p.end == End::Pass && !p.router.TimelineEditing() && !p.published && p.Original());
            return MMS_OK;
        }
        if (event->kind == MMS_UI_POINTER_CANCEL) return MMS_OK;
        if (event->kind == MMS_UI_POINTER_DOWN) {
            if (p.end == End::Pass) *disposition = MMS_UI_INPUT_PASS;
            return p.Press();
        }
        const auto& api = p.edit;
        CHECK(p.Pair(0) && GetCapture() == p.f.host);
        if (event->kind == MMS_UI_POINTER_MOVE) {
            CHECK(p.foreignEdit.updateDraft(p.foreignEdit.context, p.token, 18) != MMS_OK);
            CHECK(api.commitDraft(api.context, p.token) != MMS_OK);
            return api.updateDraft(api.context, p.token, 18);
        }
        if (p.end == End::Cancel) return api.cancelDraft(api.context, p.token);
        CHECK(api.commitDraft(api.context, p.token) != MMS_OK);
        if (p.end == End::MissingSample) return MMS_OK;
        CHECK(!api.updateDraft(api.context, p.token, 12));
        CHECK(!api.commitDraft(api.context, p.token) && !p.writes);
        if (p.end == End::RevokeSelection) p.f.owner.selectionEditAllowed = false;
        if (p.end == End::RevokeMove) p.f.owner.timelineEditAllowed = false;
        return p.end == End::CallbackError ? MMS_E_FAILED : MMS_OK;
    }
    ~PanelTimelineProbe() { router.Retire(f.owner); }
};

void PanelTimelineMoves() {
    PanelTimelineProbe p;
    p.Install();
    using End = PanelTimelineProbe::End;
    for (auto action : {End::Pass, End::OpenFailure, End::CaptureLost, End::Escape, End::Cancel, End::Stale,
                        End::RevokeSelection, End::RevokeMove, End::CallbackError, End::MissingSample,
                        End::CommitFailure, End::Submit}) {
        p.end = action;
        p.current = true;
        const auto old = p.token;
        SendMessageW(p.f.factory.child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(170, 35));
        CHECK(p.token && p.token != old);
        MmsResult outcome = 991;
        if (action == End::Pass) CHECK(p.passed && !p.opened && !p.published);
        else if (action != End::OpenFailure) {
            CHECK(p.router.TimelineEditing() && GetCapture() == p.f.host && p.Pair(0));
            CHECK(p.edit.readResult(p.edit.context, p.token, &outcome) == MMS_E_BUSY && outcome == 991);
            int32_t frame = 991;
            CHECK(p.foreignEdit.readDraft(p.foreignEdit.context, p.token, &frame) != MMS_OK && frame == 991);
            CHECK(!p.edit.readDraft(p.edit.context, p.token, &frame) && frame == 9);
            CHECK(p.router.Dispatch(p.f.host, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(180, 35), true));
            CHECK(!p.edit.readDraft(p.edit.context, p.token, &frame) && frame == 13 && p.Pair(0));
            if (action == End::CaptureLost) {
                SetCapture(p.f.factory.edit);
                frame = 991;
                CHECK(p.edit.readDraft(p.edit.context, p.token, &frame) == MMS_E_STALE && frame == 991);
                CHECK(p.router.Dispatch(p.f.host, WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(p.f.factory.edit), true));
                CHECK(GetCapture() == p.f.factory.edit);
                ReleaseCapture();
            } else if (action == End::Escape) {
                CHECK(p.router.Dispatch(p.f.host, WM_KEYDOWN, VK_ESCAPE, 0, true));
            } else {
                if (action == End::Stale) p.current = false;
                CHECK(p.router.Dispatch(p.f.host, WM_LBUTTONUP, 0, MAKELPARAM(190, 35), true));
            }
        }
        p.f.owner.selectionEditAllowed = p.f.owner.timelineEditAllowed = true;
        CHECK(!p.router.Active() && !p.router.TimelineEditing() && !GetCapture() && p.opened == p.closed);
        CHECK(!p.edit.readResult(p.edit.context, p.token, &outcome));
        int32_t committed = 992;
        CHECK(p.edit.readCommittedFrame(p.edit.context, p.token, &committed) == outcome &&
              committed == (action == End::Submit ? 12 : 992));
        if (action == End::OpenFailure || action == End::CommitFailure) CHECK(outcome == MMS_E_FAILED);
        if (action != End::Submit) CHECK(outcome != MMS_OK && p.Original() && !p.writes && !p.accepted);
        else CHECK(outcome == MMS_OK && p.writes == 1 && p.accepted == 1 && p.Pair(3));
    }
    CHECK(p.prepared == 12 && p.published == 11 && p.restored == 10 && p.opened == 10);
    std::printf("PANEL timeline: %u prepared, %u published, %u restored, %u closed, %u committed\n",
                p.prepared, p.published, p.restored, p.closed, p.writes);
}
#include "panel_marquee_surface_checks.inc"

void PanelTimelineGestures() {
    BOOL interactive = TRUE;
    CHECK(GetUserObjectInformationW(GetThreadDesktop(GetCurrentThreadId()), UOI_IO, &interactive, sizeof(interactive), nullptr));
    if (interactive) return;
    PanelTimelineMoves();
    PanelMarqueeGestures();
}
}
