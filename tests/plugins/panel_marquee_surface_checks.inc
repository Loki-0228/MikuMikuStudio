// The panel uses sparse local row numbers. Camera is visible both alone
// and grouped with light. No native timeline or movement authority is set up.
struct PanelMarqueeProbe : PanelTimelineSurface {
    using Track = MmsTimelinePanelTrackV1;
    using Range = MmsTimelineRangeV1;
    enum class End { Pass, Escape, CaptureLost, Cancel, CancelRead, Stale, Revoke, Missing, Error,
                     RevokePlan, RevokePublish, Failed, Submit, Destroy,
                     ReflowUp, ReflowPrepare, ReflowPublish, CaptureAgain, MapUp, MapRelease } end = End::Pass;
    MmsUiTargetRefV1 panel{};
    uint64_t geometry = 0;
    MmsResult ChangeMapping() { return input.invalidatePanelMapping(input.context, &panel, geometry); }
    const std::array<Track, 3> tracks{{{MMS_TIMELINE_CAMERA, UINT32_MAX, UINT32_MAX, 42},
                                      {MMS_TIMELINE_LIGHT, UINT32_MAX, UINT32_MAX, 40},
                                      {MMS_TIMELINE_CAMERA, UINT32_MAX, UINT32_MAX, 40}}};
    const Range bounds{-3, 10, 40, 42};
    unsigned snapshots = 0, plans = 0, published = 0, restored = 0, accepted = 0, refreshed = 0;
    bool cancelRead = false, passed = false;

    struct Publication final : TimelineSelectionChange {
        PanelMarqueeProbe& p;
        Keys pending;
        bool live = false;
        Publication(PanelMarqueeProbe& panel, const Keys& keys) : p(panel), pending(keys) {}
        MmsResult Publish() override {
            CHECK(p.router.Completing() && !GetCapture() && !p.f.registry.InCallback() && p.Original());
            if (p.end == End::Failed) return MMS_E_BUSY;
            p.marked.swap(pending);
            ++p.revision;
            live = true;
            ++p.published;
            if (p.end == End::RevokePublish) p.f.owner.selectionEditAllowed = false;
            if (p.end == End::ReflowPublish) ShiftBack(GetParent(p.f.factory.child));
            return MMS_OK;
        }
        void Accept() noexcept override { CHECK(live); live = false; ++p.accepted; }
        void Refresh() noexcept override { CHECK(!live && p.accepted); ++p.refreshed; }
        ~Publication() override {
            if (!live) return;
            p.marked.swap(pending);
            ++p.revision;
            ++p.restored;
        }
    };
    struct Snapshot final : TimelineRangeSnapshot {
        PanelMarqueeProbe& p;
        const uint64_t revision;
        const std::vector<Track> map;
        Keys result;
        Snapshot(PanelMarqueeProbe& panel, const std::vector<Track>& rows)
            : p(panel), revision(p.revision), map(rows) { ++p.snapshots; }
        ~Snapshot() override { --p.snapshots; }
        bool Current() const noexcept override { return revision == p.revision; }
        MmsResult Match(const Range& box, const Keys*& out) override {
            result.clear();
            for (const auto& k : p.group) {
                if (k.frame < box.firstFrame || k.frame > box.lastFrame) continue;
                for (const auto& t : map) {
                    if (t.kind != k.kind || t.row < box.firstRow || t.row > box.lastRow) continue;
                    result.push_back(k);
                    break;
                }
            }
            out = &result;
            if (p.cancelRead) {
                p.cancelRead = false;
                p.router.Cancel(MMS_UI_CANCEL_HOST);
                CHECK(p.snapshots == 1);
            }
            return MMS_OK;
        }
        MmsResult Prepare(const Range& box, uint32_t op, std::unique_ptr<TimelineSelectionChange>& out) override {
            CHECK(!p.f.registry.InCallback() && !GetCapture() && p.router.Completing());
            CHECK(op == MMS_SELECTION_REPLACE && box.firstFrame == 8 && box.lastFrame == 10 &&
                  box.firstRow == 40 && box.lastRow == 42);
            ++p.plans;
            CHECK(p.ChangeMapping() == MMS_E_BUSY);
            const Keys* keys = nullptr;
            if (auto r = Match(box, keys)) return r;
            out = std::make_unique<Publication>(p, *keys);
            if (p.end == End::RevokePlan) p.f.owner.selectionEditAllowed = false;
            if (p.end == End::ReflowPrepare) ShiftBack(GetParent(p.f.factory.child));
            return MMS_OK;
        }
    };
    struct Provider final : TimelineSelectionProvider {
        PanelMarqueeProbe& p;
        explicit Provider(PanelMarqueeProbe& panel) : p(panel) {}
        MmsResult Read(View& out, const Keys*& result) override {
            out = {Header<View>(), p.f.queue.ProjectEpoch(), 12, p.revision, UINT32_MAX, uint32_t(p.marked.size())};
            result = &p.marked;
            return MMS_OK;
        }
        MmsResult Prepare(const View&, uint32_t, const Keys&, const MmsUiTimelineCellV1*,
                          std::unique_ptr<TimelineSelectionChange>&) override { return MMS_E_UNSUPPORTED; }
        MmsResult CapturePanel(const View& source, std::vector<Track> rows, const Range&,
                               std::unique_ptr<TimelineRangeSnapshot>& out) override {
            if (source.selectionRevision != p.revision) return MMS_E_STALE;
            out = std::make_unique<Snapshot>(p, rows);
            return MMS_OK;
        }
    };

    void Install() {
        router.SetSelectionProvider(std::make_unique<Provider>(*this));
        Mount(this, Pointer);
        CHECK(!f.owner.timelineEditAllowed && !f.owner.selectionCommandAllowed);
    }
    ~PanelMarqueeProbe() { router.Retire(f.owner); }
    void Queries() {
        CHECK(!selection.readTimeline(selection.context, &source, nullptr, 0));
        auto map = tracks;
        Key sentinel{88,72,41,-1,18};
        const auto before = sentinel;
        uint32_t n = 71;
        auto& s = selection;
        auto query = [&]{
            return s.readPanelRange(s.context, &source, map.data(), uint32_t(map.size()), &bounds, &sentinel, 1, &n);
        };
        f.owner.selectionEditAllowed = false;
        CHECK(query() == MMS_E_UNSUPPORTED && n == 71);
        f.owner.selectionReadAllowed = true;
        map[0].row = 43;
        CHECK(query() == MMS_E_NOT_FOUND && n == 71);
        map[0] = tracks[0];
        map[0].ownerSlot = 2;
        CHECK(query() == MMS_E_ARGUMENT && n == 71);
        map = tracks;
        ++source.selectionRevision;
        CHECK(query() == MMS_E_STALE && n == 71);
        --source.selectionRevision;
        CHECK(query() == MMS_E_MEMORY && n == 2 && !std::memcmp(&sentinel, &before, sizeof(before)));
        CHECK(!s.readPanelRange(s.context, &source, nullptr, 0, &bounds, nullptr, 0, &n) && !n);
        CHECK(!snapshots);
        f.owner.selectionReadAllowed = false;
        f.owner.selectionEditAllowed = true;
    }
    void RejectedRead(const MmsSelectionApiV1& s) const {
        Range box{13, 14, 17, 18};
        Key k{77, 88, 99, -1, 5};
        const auto oldBox = box;
        const auto oldKey = k;
        uint32_t n = 53;
        const auto r = s.readMarquee(s.context, token, &box, &k, 1, &n);
        CHECK(r != MMS_OK && r != MMS_E_MEMORY && n == 53 &&
              !std::memcmp(&box, &oldBox, sizeof(box)) && !std::memcmp(&k, &oldKey, sizeof(k)));
    }
    MmsResult Press() {
        auto map = tracks;
        auto area = bounds;
        auto& s = selection;
        CHECK(!s.readTimeline(s.context, &source, nullptr, 0));
        MmsHandle rejected = 31;
        const auto begin = [&](const MmsSelectionApiV1& api, MmsHandle target, int32_t frame, MmsHandle* out) {
            return api.beginPanelMarquee(api.context, target, &source, map.data(), uint32_t(map.size()),
                                          &area, frame, 42, MMS_SELECTION_REPLACE, out);
        };
        CHECK(begin(s, region, 10, &rejected) != MMS_OK && rejected == 31);
        CHECK(!input.capturePointer(input.context, region));
        if (end == End::Pass) {
            CHECK(begin(other, region, 10, &rejected) != MMS_OK && rejected == 31);
            CHECK(begin(s, fallback, 10, &rejected) != MMS_OK && rejected == 31);
            CHECK(f.registry.WithReadOnlyCallback([&] { return begin(s, region, 10, &rejected); }) != MMS_OK);
            f.owner.selectionEditAllowed = false;
            f.owner.selectionReadAllowed = true;
            CHECK(begin(s, region, 10, &rejected) == MMS_E_UNSUPPORTED && rejected == 31);
            f.owner.selectionReadAllowed = false;
            f.owner.selectionEditAllowed = true;
            CHECK(begin(s, region, 11, &rejected) == MMS_E_NOT_FOUND && rejected == 31);
            CHECK(s.beginMarquee(s.context, region, &source, MMS_SELECTION_REPLACE, &rejected) != MMS_OK);
            CHECK(rejected == 31 && !snapshots);
        }
        if (auto r = begin(s, region, 10, &token)) return r;
        map[0].row = map[1].row = 500;
        area = {};
        CHECK(snapshots == 1 && token && !GetCapture() && Original());
        CHECK(s.updatePanelMarquee(s.context, token, 8, 40) != MMS_OK);
        CHECK(s.commitMarquee(s.context, token) != MMS_OK);
        return MMS_OK;
    }
    static MmsResult MMS_CALL Pointer(void* user, const MmsUiPointerEventV1* e, uint32_t* disposition) {
        auto& p = *static_cast<PanelMarqueeProbe*>(user);
        auto& s = p.selection;
        *disposition = MMS_UI_INPUT_HANDLED;
        if (e->region == p.fallback) {
            CHECK(p.end == End::Pass && !p.snapshots && !p.router.TimelineEditing());
            p.passed = true;
            return MMS_OK;
        }
        if (e->kind == MMS_UI_POINTER_CANCEL) return MMS_OK;
        if (e->kind == MMS_UI_POINTER_DOWN) {
            p.panel = e->target;
            p.geometry = e->geometryRevision;
            if (p.end == End::Pass) *disposition = MMS_UI_INPUT_PASS;
            return p.Press();
        }
        CHECK(GetCapture() == p.f.host && p.Original());
        const auto update = [&](int frame, unsigned row) { return s.updatePanelMarquee(s.context, p.token, frame, row); };
        if (e->kind == MMS_UI_POINTER_MOVE) {
            CHECK(p.other.updatePanelMarquee(p.other.context, p.token, 8, 40) != MMS_OK);
            CHECK(p.f.registry.WithReadOnlyCallback([&] { return update(8, 40); }) != MMS_OK);
            CHECK(!update(-3, 40) && update(-4, 40) == MMS_E_NOT_FOUND && update(8, 43) == MMS_E_NOT_FOUND);
            CHECK(s.commitMarquee(s.context, p.token) != MMS_OK);
            return MMS_OK;
        }
        CHECK(e->kind == MMS_UI_POINTER_UP);
        if (p.end == End::Cancel) return s.cancelMarquee(s.context, p.token);
        CHECK(s.commitMarquee(s.context, p.token) != MMS_OK);
        if (p.end == End::Missing) return MMS_OK;
        CHECK(!update(8, 40));
        Range box{};
        Key only{};
        uint32_t n = 0;
        CHECK(!s.readMarquee(s.context, p.token, &box, &only, 1, &n) && n == 1 &&
              SelectionIdentity(only) == SelectionIdentity(p.group[1]));
        const auto before = p.plans;
        CHECK(!s.commitMarquee(s.context, p.token) && p.plans == before && p.Original());
        if (p.end == End::Revoke) p.f.owner.selectionEditAllowed = false;
        if (p.end == End::ReflowUp) ShiftBack(GetParent(p.f.factory.child));
        if (p.end == End::MapUp) {
            CHECK(p.f.registry.WithReadOnlyCallback([&] { return p.ChangeMapping(); }) == MMS_E_BUSY);
            CHECK(!p.ChangeMapping());
            p.RejectedRead(s);
        }
        return p.end == End::Error ? MMS_E_FAILED : MMS_OK;
    }
    unsigned releases = 0;
    static LRESULT CALLBACK OnRelease(HWND host, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR user) {
        auto& p = *reinterpret_cast<PanelMarqueeProbe*>(user);
        if (msg == WM_CAPTURECHANGED) {
            ++p.releases;
            CHECK(p.router.Dispatch(host, msg, wp, lp, true));
            if (p.end == End::MapRelease) CHECK(!p.ChangeMapping());
            if (p.releases == 1 && p.end == End::CaptureAgain) {
                SetCapture(host);
                SetCapture(p.f.factory.edit);
                CHECK(GetCapture() == p.f.factory.edit);
                ReleaseCapture();
            }
        }
        return DefSubclassProc(host, msg, wp, lp);
    }
};

void PanelMarqueeGestures() {
    using End = PanelMarqueeProbe::End;
    PanelMarqueeProbe p;
    p.Install();
    p.Queries();
    auto& s = p.selection;
    const auto prior = p.marked;
    for (auto action : {End::Pass, End::Escape, End::CaptureLost, End::Cancel, End::CancelRead, End::Stale,
                        End::Revoke, End::Missing, End::Error, End::RevokePlan, End::RevokePublish, End::Failed,
                        End::Submit, End::Destroy}) {
        p.end = action;
        const auto old = p.token;
        SendMessageW(p.f.factory.child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(170, 35));
        CHECK(p.token && p.token != old);
        MmsResult outcome = 92;
        if (action == End::Pass) CHECK(p.passed && !p.snapshots && !p.router.Active());
        else {
            CHECK(p.router.TimelineEditing() && GetCapture() == p.f.host && p.snapshots == 1);
            CHECK(s.readMarqueeResult(s.context, old, &outcome) == MMS_E_STALE && outcome == 92);
            CHECK(s.readMarqueeResult(s.context, p.token, &outcome) == MMS_E_BUSY && outcome == 92);
            CHECK(p.other.readMarqueeResult(p.other.context, p.token, &outcome) == MMS_E_STALE && outcome == 92);
            CHECK(s.updatePanelMarquee(s.context, p.token, 8, 40) != MMS_OK);
            p.RejectedRead(p.other);
            PanelMarqueeProbe::Range box{};
            uint32_t n = 99;
            CHECK(!s.readMarquee(s.context, p.token, &box, nullptr, 0, &n) && !n &&
                  box.firstFrame == 10 && box.lastFrame == 10 && box.firstRow == 42 && box.lastRow == 42);
            CHECK(p.router.Dispatch(p.f.host, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(180, 35), true));
            CHECK(!s.readMarquee(s.context, p.token, &box, nullptr, 0, &n) && n == 2 &&
                  !std::memcmp(&box, &p.bounds, sizeof(box)) && p.snapshots == 1 && p.Original());
            if (action == End::Escape) {
                CHECK(p.router.Dispatch(p.f.host, WM_KEYDOWN, VK_ESCAPE, 0, true));
            } else if (action == End::CaptureLost) {
                SetCapture(p.f.factory.edit);
                p.RejectedRead(s);
                CHECK(p.router.Dispatch(p.f.host, WM_CAPTURECHANGED, 0, reinterpret_cast<LPARAM>(p.f.factory.edit), true));
                CHECK(GetCapture() == p.f.factory.edit);
                ReleaseCapture();
            } else if (action == End::CancelRead) {
                p.cancelRead = true;
                p.RejectedRead(s);
                CHECK(!p.cancelRead && !p.snapshots);
            } else if (action == End::Destroy) {
                CHECK(DestroyWindow(p.f.factory.child));
            } else {
                if (action == End::Stale) ++p.revision;
                CHECK(p.router.Dispatch(p.f.host, WM_LBUTTONUP, 0, MAKELPARAM(190, 35), true));
            }
        }
        p.f.owner.selectionEditAllowed = true;
        CHECK(!p.router.Active() && !p.router.TimelineEditing() && !GetCapture() && !p.snapshots);
        p.RejectedRead(s);
        CHECK(!s.readMarqueeResult(s.context, p.token, &outcome));
        if (action == End::Submit) {
            CHECK(outcome == MMS_OK && p.marked.size() == 1 &&
                  SelectionIdentity(p.marked[0]) == SelectionIdentity(p.group[1]));
            p.marked = prior;
            ++p.revision;
        } else {
            CHECK(outcome != MMS_OK && p.Original());
            if (action == End::Failed) CHECK(outcome == MMS_E_BUSY);
            if (action == End::RevokePlan || action == End::RevokePublish) CHECK(outcome == MMS_E_STALE);
        }
    }
    CHECK(p.plans == 4 && p.published == 2 && p.restored == 1 && p.accepted == 1 && p.refreshed == 1);
    std::printf("PANEL marquee: %u planned, %u published, %u restored, %u accepted, %u refreshed\n",
                p.plans, p.published, p.restored, p.accepted, p.refreshed);
    for (auto phase : {End::ReflowUp, End::ReflowPrepare, End::ReflowPublish, End::CaptureAgain,
                       End::MapUp, End::MapRelease, End::Submit}) {
        PanelMarqueeProbe test;
        test.Install();
        test.end = phase;
        CHECK(SetWindowSubclass(test.f.host, test.OnRelease, 1, reinterpret_cast<DWORD_PTR>(&test)));
        SendMessageW(test.f.factory.child, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(170, 35));
        CHECK(GetCapture() == test.f.host && test.router.TimelineEditing());
        CHECK(test.router.Dispatch(test.f.host, WM_LBUTTONUP, 0, MAKELPARAM(190, 35), true));
        CHECK(RemoveWindowSubclass(test.f.host, test.OnRelease, 1));
        CHECK(!GetCapture() && !test.router.Active() && !test.snapshots);
        CHECK(test.releases == (phase == End::CaptureAgain ? 2u : 1u));
        MmsResult outcome = 92;
        CHECK(!test.selection.readMarqueeResult(test.selection.context, test.token, &outcome));
        const bool submit = phase == End::Submit;
        CHECK((outcome == MMS_OK) == submit && test.Original() == !submit);
        CHECK(test.accepted == unsigned(submit) && test.refreshed == unsigned(submit));
        CHECK(test.plans == unsigned(submit || phase == End::ReflowPrepare || phase == End::ReflowPublish));
        CHECK(test.restored == unsigned(phase == End::ReflowPublish));
    }
}
