// Synthetic service backend, real pointer dispatch and geometry validation.
// The input fixture uses 144 DPI with a clipped first and last column.
struct MarqueeFixture : TimelineEditFixture {
    using Source = MmsTimelineSelectionV1;
    using Key = MmsSelectionKeyV1;
    using Keys = std::vector<Key>;
    using Rect = MmsTimelineRangeV1;
    const MmsSelectionApiV1 select = router.SelectionApi(reader);
    Source source{Header<Source>(), refresh.ProjectEpoch(), 0, 12, 9, 1};
    const Keys all{{MMS_TIMELINE_BONE, 9, 42, -2, 0}, {MMS_TIMELINE_BONE, 9, 42, -1, 0},
                   {MMS_TIMELINE_BONE, 9, 42, 0, 0}, {MMS_TIMELINE_MORPH, 9, 7, 1, 0}};
    Keys marked{all.front()};
    Rect prepared{};
    unsigned captured = 0, snapshots = 0, plans = 0, publications = 0, accepted = 0, refreshed = 0;
    uint32_t operation = MMS_SELECTION_REPLACE, plannedOp = 0;
    MmsResult captureStatus = MMS_OK, matchStatus = MMS_OK, planStatus = MMS_OK, publishStatus = MMS_OK;
    std::function<void()> duringCapture, duringMatch, duringPlan;
    std::function<void(const MmsUiPointerEventV1&)> onMove;

    struct Publication final : TimelineSelectionChange {
        MarqueeFixture& f;
        explicit Publication(MarqueeFixture& owner) : f(owner) {}
        MmsResult Publish() override {
            Check(!f.registry.InCallback() && !GetCapture() && f.router.Completing(),
                  "publish only after capture and callback exit");
            ++f.publications;
            return f.publishStatus;
        }
        void Accept() noexcept override { ++f.accepted; }
        void Refresh() noexcept override { ++f.refreshed; }
    };
    struct Snapshot final : TimelineRangeSnapshot {
        MarqueeFixture& f;
        const Source captured;
        Keys result;
        explicit Snapshot(MarqueeFixture& owner) : f(owner), captured(owner.source) { ++f.snapshots; }
        ~Snapshot() override { --f.snapshots; }
        bool Current() const noexcept override { return SameBytes(f.source, captured); }
        MmsResult Match(const Rect& r, const Keys*& out) override {
            if (!Current()) return MMS_E_STALE;
            result.clear();
            for (const auto& key : f.all) {
                const unsigned row = key.kind == MMS_TIMELINE_BONE ? 0u : 1u;
                if (row >= r.firstRow && row <= r.lastRow && key.frame >= r.firstFrame && key.frame <= r.lastFrame)
                    result.push_back(key);
            }
            out = &result;
            if (f.duringMatch) f.duringMatch();
            return f.matchStatus;
        }
        MmsResult Prepare(const Rect& r, uint32_t op, std::unique_ptr<TimelineSelectionChange>& out) override {
            Check(!f.registry.InCallback() && !GetCapture() && f.router.Completing(),
                  "prepare marquee only after successful UP and capture release");
            if (!Current()) return MMS_E_STALE;
            ++f.plans;
            f.prepared = r;
            f.plannedOp = op;
            out = std::make_unique<Publication>(f);
            if (f.duringPlan) f.duringPlan();
            return f.planStatus;
        }
    };
    struct Provider final : TimelineSelectionProvider {
        MarqueeFixture& f;
        explicit Provider(MarqueeFixture& owner) : f(owner) {}
        MmsResult Read(Source& out, const Keys*& keys) override {
            out = f.source;
            keys = &f.marked;
            return MMS_OK;
        }
        MmsResult CaptureGrid(const Source& expected, const MmsUiTimelineViewV1& grid,
                              std::unique_ptr<TimelineRangeSnapshot>& out) override {
            if (!SameBytes(expected, f.source) || grid.rowsRevision != f.rows || grid.scrollRevision != f.scroll)
                return MMS_E_STALE;
            ++f.captured;
            out = std::make_unique<Snapshot>(f);
            if (f.duringCapture) f.duringCapture();
            return f.captureStatus;
        }
        MmsResult Prepare(const Source&, uint32_t, const Keys&, const MmsUiTimelineCellV1*,
                          std::unique_ptr<TimelineSelectionChange>&) override {
            Check(false, "a live marquee cannot simultaneously prepare a command or timeline move");
            return MMS_E_FAILED;
        }
    };

    MarqueeFixture() {
        reader.selectionEditAllowed = sameNameReader.selectionEditAllowed = true;
        reader.selectionCommandAllowed = sameNameReader.selectionCommandAllowed = true;
        reader.timelineEditAllowed = false;
        router.SetCurveCommandGate([] { return true; });
        router.SetSelectionProvider(std::make_unique<Provider>(*this));
        Check(SameBytes(select.h, Header<MmsSelectionApiV1>()) && select.context && select.readTimelineRange &&
              select.beginMarquee && select.readMarquee && select.commitMarquee &&
              select.cancelMarquee && select.readMarqueeResult, "complete marquee table");
        MmsUiInputRegionV1 desc{Header<MmsUiInputRegionV1>(), view.target, view.geometryRevision,
                              0, 0, 160, 80, this, Pointer};
        Check(pointer.updateRegion(pointer.context, region, &desc) == MMS_OK, "use the real registered grid");
    }
    ~MarqueeFixture() { router.Retire(reader); }
    MmsResult Begin(MmsHandle* out, uint32_t op) const {
        return select.beginMarquee(select.context, region, &source, op, out);
    }
    MmsResult Preview(Rect* r, Key* keys, uint32_t capacity, uint32_t* count) const {
        return select.readMarquee(select.context, draft, r, keys, capacity, count);
    }
    MmsResult Result(MmsResult* out) const { return select.readMarqueeResult(select.context, draft, out); }
    MmsResult Commit() const { return select.commitMarquee(select.context, draft); }
    MmsResult Abandon() const { return select.cancelMarquee(select.context, draft); }

    static MmsResult MMS_CALL Pointer(void* user, const MmsUiPointerEventV1* event, uint32_t* disposition) {
        auto& f = *static_cast<MarqueeFixture*>(user);
        *disposition = f.action == Pass ? MMS_UI_INPUT_PASS : MMS_UI_INPUT_HANDLED;
        return f.Handle(*event);
    }
    MmsResult Handle(const MmsUiPointerEventV1& e) {
        Check(registry.DirectCallback() && e.region == region, "marquee dispatch retains the owning region");
        if (e.kind == MMS_UI_POINTER_CANCEL) { cancelled = e.cancelReason; return MMS_OK; }
        if (e.kind == MMS_UI_POINTER_DOWN) {
            MmsHandle sentinel = 321;
            Check(Begin(&sentinel, operation) != MMS_OK && sentinel == 321, "bare DOWN does not authorize a marquee");
            Check(pointer.capturePointer(pointer.context, region) == MMS_OK && Begin(&sentinel, operation) != MMS_OK &&
                  sentinel == 321, "binding the grid is mandatory");
            Check(timeline.bindPointer(timeline.context, &view, region) == MMS_OK, "bind the live grid for a marquee");
            Check(registry.WithReadOnlyCallback([&] { return Begin(&sentinel, operation); }) != MMS_OK &&
                  Begin(&sentinel, MMS_SELECTION_CLEAR) != MMS_OK && sentinel == 321,
                  "nested readers and CLEAR cannot start a marquee");
            const auto r = Begin(&draft, operation);
            if (r) return r;
            Check(draft && Begin(&sentinel, operation) != MMS_OK && sentinel == 321 &&
                  Commit() != MMS_OK && Abandon() != MMS_OK, "one marquee per press and no early terminal request");
            return MMS_OK;
        }
        Check(GetCapture() == window, "marquee moves and releases require actual capture");
        if (e.kind == MMS_UI_POINTER_MOVE) {
            Check(Commit() != MMS_OK &&
                  registry.WithReadOnlyCallback([&] { return Abandon(); }) != MMS_OK,
                  "MOVE cannot commit, nested read cannot cancel");
            if (onMove) onMove(e);
            return action == Cancel ? Abandon() : MMS_OK;
        }
        Check(e.kind == MMS_UI_POINTER_UP, "release a live marquee");
        if (action == Omit) return MMS_OK;
        const auto before = plans;
        Check(registry.WithReadOnlyCallback([&] { return Commit(); }) != MMS_OK &&
              Commit() == MMS_OK && Commit() != MMS_OK && plans == before,
              "exactly one direct UP request, deferred until the callback succeeds");
        if (action == Invalidate) ++rows;
        return action == Fail ? MMS_E_FAILED : MMS_OK;
    }
    void Press(Action what = Save) {
        RefreshView();
        action = what;
        cancelled = 0;
        const auto prev = draft;
        Check(Send(WM_LBUTTONDOWN, 52, 80) && router.Active() && GetCapture() == window &&
              draft && draft != prev && snapshots == 1, "capture a marquee on the collapsed frame-zero cell");
        MmsResult marker = 73;
        Check(Result(&marker) == MMS_E_BUSY && marker == 73, "no result during capture");
        if (prev) Check(select.readMarqueeResult(select.context, prev, &marker) == MMS_E_STALE && marker == 73,
                        "the next marquee supersedes the terminal token");
    }
    MmsResult Terminal() const {
        MmsResult outcome = 77;
        Rect range{17, 21, 44, 45};
        const auto before = range;
        uint32_t count = 99;
        Check(!GetCapture() && !router.Active() && !router.Completing() && !snapshots &&
              Result(&outcome) == MMS_OK && outcome != 77 && Preview(&range, nullptr, 0, &count) != MMS_OK &&
              SameBytes(range, before) && count == 99, "only the last outcome remains after a marquee");
        return outcome;
    }
};

void TimelineRangeContracts() {
    using F = MarqueeFixture;
    F f;
    const auto& s = f.select;
    F::Rect whole{-2, 2, 0, 2};
    std::array<F::Key, 5> out;
    std::memset(out.data(), 0xa5, sizeof(out));
    const auto before = out;
    uint32_t count = 81;
    const auto read = [&](const F::Rect& rect, uint32_t capacity = 5) {
        return s.readTimelineRange(s.context, &f.source, &f.view, &rect, out.data(), capacity, &count);
    };
    MmsHandle draft = 901;
    f.reader.selectionEditAllowed = false;
    Check(read(whole) == MMS_E_UNSUPPORTED && !f.captured && SameBytes(out, before) && count == 81,
          "range reads require selection capability");
    f.reader.selectionReadAllowed = true;
    Check(f.Begin(&draft, MMS_SELECTION_REPLACE) == MMS_E_UNSUPPORTED && draft == 901 &&
          s.readTimelineRange(s.context, &f.source, &f.view, &whole, nullptr, 0, &count) == MMS_OK &&
          count == 4 && !f.snapshots, "read-only clients can count full grid matches without capture");
    count = 81;
    Check(read(whole, 3) == MMS_E_MEMORY && count == 4 && SameBytes(out, before) && !f.snapshots,
          "a short range buffer publishes only the required count");
    Check(read(whole) == MMS_OK && count == 4 && SameBytes(out.back(), before.back()),
          "range query leaves unused capacity intact");
    for (const auto& key : f.all)
        Check(std::count_if(out.begin(), out.begin()+4, [&](const auto& k){ return SameBytes(k,key); }) == 1,
              "include unselected and collapsed keys once");
    Check(read({-1, 0, 0, 0}) == MMS_OK && count == 2 &&
          ((out[0].frame == -1 && out[1].frame == 0) || (out[0].frame == 0 && out[1].frame == -1)),
          "both signed rectangle bounds are inclusive");
    Check(read({-2, 2, 2, 2}) == MMS_OK && !count, "an empty row has no logical keys");
    out = before;
    count = 81;
    auto badSource = f.source;
    ++badSource.h.minor;
    auto badGrid = f.view;
    ++badGrid.h.minor;
    Check(s.readTimelineRange(s.context, &badSource, &f.view, &whole, out.data(), 5, &count) != MMS_OK &&
          s.readTimelineRange(s.context, &f.source, &badGrid, &whole, out.data(), 5, &count) != MMS_OK &&
          s.readTimelineRange(s.context, &f.source, &f.view, nullptr, out.data(), 5, &count) != MMS_OK &&
          s.readTimelineRange(s.context, &f.source, &f.view, &whole, nullptr, 5, &count) != MMS_OK &&
          s.readTimelineRange(s.context, &f.source, &f.view, &whole, out.data(), 5, nullptr) != MMS_OK,
          "bad versions, missing bounds and invalid buffers are rejected");
    for (const auto& rect : {F::Rect{1,-1,0,2}, F::Rect{-2,2,2,1}, F::Rect{-3,0,0,1},
                             F::Rect{0,3,0,1}, F::Rect{-2,2,0,3}, F::Rect{INT32_MIN,INT32_MAX,0,UINT32_MAX}})
        Check(read(rect) != MMS_OK, "explicit cell ranges must fit the current grid");
    ++f.rows;
    Check(read(whole) == MMS_E_STALE, "retire stale row mappings");
    f.RefreshView();
    f.captureStatus = MMS_E_MEMORY;
    Check(read(whole) == MMS_E_MEMORY && !f.snapshots, "drop a failed acquisition without publishing a count");
    f.captureStatus = MMS_OK;
    f.matchStatus = MMS_E_BUSY;
    Check(read(whole) == MMS_E_BUSY && !f.snapshots, "failed lookups cannot expose provider storage");
    f.matchStatus = MMS_OK;
    f.duringMatch = [] { throw std::bad_alloc(); };
    Check(read(whole) == MMS_E_MEMORY && !f.snapshots, "allocation failures stay inside the ABI boundary");
    f.duringMatch = {};
    f.duringCapture = [&] { f.router.Retire(f.reader); };
    Check(read(whole) != MMS_OK && !f.snapshots, "retirement during acquisition revokes the read");
    f.duringCapture = {};
    f.duringMatch = [&] { f.refresh.AdvanceProjectEpoch(); };
    Check(read(whole) != MMS_OK && !f.snapshots && count == 81 && SameBytes(before, out),
          "epoch replacement during matching and all other errors preserve both outputs");
}

void TimelineMarqueeContracts() {
    using F = MarqueeFixture;
    F f;
    const auto& s = f.select;
    F::Rect rect{14, 18, 72, 73};
    F::Key key{55,66,77,88,99};
    const auto original = rect;
    const auto savedKey = key;
    MmsHandle token = 42;
    MmsResult outcome = 14;
    uint32_t count = 59;
    std::array<MmsResult,6> results{};
    std::thread worker([&] {
        results = {s.readTimelineRange(s.context, &f.source, &f.view, &rect, &key, 1, &count),
                   f.Begin(&token, MMS_SELECTION_ADD), f.Preview(&rect, &key, 1, &count), f.Commit(),
                   f.Abandon(), f.Result(&outcome)};
    });
    worker.join();
    for (auto r : results) Check(r == MMS_E_THREAD, "all range and marquee operations require the UI thread");
    Check(f.Begin(&token, MMS_SELECTION_ADD) != MMS_OK && token == 42 && outcome == 14 && count == 59 &&
          SameBytes(key, savedKey) && SameBytes(rect, original), "denied requests leave outputs unchanged");
    f.Press();
    Check(f.Preview(&rect, nullptr, 0, &count) == MMS_OK && !count && SameBytes(rect, F::Rect{0,0,1,1}),
          "a press on an empty aggregate starts at the physical anchor");
    const auto captures = f.captured;
    const auto other = f.router.SelectionApi(f.sameNameReader);
    rect = original;
    count = 59;
    Check(other.readMarquee(other.context, f.draft, &rect, &key, 1, &count) != MMS_OK &&
          other.commitMarquee(other.context, f.draft) != MMS_OK &&
          other.cancelMarquee(other.context, f.draft) != MMS_OK &&
          other.readMarqueeResult(other.context, f.draft, &outcome) != MMS_OK &&
          SameBytes(rect,original) && SameBytes(key,savedKey) && count == 59 && outcome == 14,
          "a same-name plugin cannot borrow the active marquee");
    Check(f.Commit() != MMS_OK && f.Abandon() != MMS_OK,
          "a token alone does not authorize changes between pointer callbacks");
    f.onMove = [&](const MmsUiPointerEventV1&) {
        Check(f.Preview(&rect, &key, 1, &count) == MMS_E_MEMORY && count == 3 && SameBytes(rect, original) &&
              SameBytes(key, savedKey), "a short live buffer publishes no rectangle or partial keys");
    };
    Check(f.Send(WM_MOUSEMOVE, -70, -48), "deliver a captured move beyond the upper left");
    f.onMove = {};
    std::array<F::Key, 4> matches{};
    Check(f.Preview(&rect, matches.data(), 4, &count) == MMS_OK && SameBytes(rect,F::Rect{-2,0,0,1}) &&
          count == 3, "clamp reverse motion to the visible signed grid");
    Check(f.Send(WM_MOUSEMOVE, 300, 300) && f.Preview(&rect, &key, 1, &count) == MMS_OK &&
          SameBytes(rect,F::Rect{0,2,1,2}) && count == 1 && SameBytes(key, f.all.back()) &&
          f.captured == captures && !f.plans && !f.publications,
          "clamp to clipped lower right using the original snapshot, without modifying selection");
    Check(f.Send(WM_LBUTTONUP, 32, 32) && f.Terminal() == MMS_OK && f.plans == 1 && f.publications == 1 &&
          f.accepted == 1 && f.refreshed == 1 && SameBytes(f.prepared,F::Rect{-1,0,0,1}) &&
          f.plannedOp == MMS_SELECTION_REPLACE, "only the real UP rectangle is published once");
    for (const auto op : {MMS_SELECTION_ADD, MMS_SELECTION_REMOVE}) {
        f.operation = op;
        f.Press();
        Check(f.Send(WM_LBUTTONUP, 88, 80) && f.Terminal() == MMS_OK &&
              f.plannedOp == op && SameBytes(f.prepared,F::Rect{0,1,1,1}),
              "ADD and REMOVE can complete on release without intermediate moves");
    }
    f.operation = MMS_SELECTION_REPLACE;
    f.Press();
    Check(f.Send(WM_LBUTTONUP, 52, 80) && f.Terminal() == MMS_OK &&
          SameBytes(f.prepared,F::Rect{0,0,1,1}) && f.accepted == 4 && f.refreshed == 4,
          "an empty replacement still reaches the selection provider");
}

void TimelineMarqueeFailures() {
    using F = MarqueeFixture;
    F f;
    auto ui = f.registry.Api(f.reader);
    auto command = f.Command("example.catalog.reader.clear");
    command.info.ownerPlugin = Text(f.reader.id);
    command.context = &f;
    command.getState = [](void*, MmsObjectRef, MmsCommandStateV1* out) -> MmsResult {
        *out = {Header<MmsCommandStateV1>(), 1, 0, 1, 0, {}};
        return MMS_OK;
    };
    command.invoke = [](void* user, MmsObjectRef, MmsSpan, MmsHandle) -> MmsResult {
        auto& owner = *static_cast<F*>(user);
        ++owner.invokes;
        return owner.select.applyTimeline(owner.select.context, &owner.source, MMS_SELECTION_CLEAR, nullptr, 0);
    };
    MmsHandle handle = 0;
    Check(ui.registerCommand(ui.context, &command, &handle) == MMS_OK && handle, "register a selection command");
    f.action = F::Pass;
    Check(!f.Send(WM_LBUTTONDOWN, 52, 80) && f.Terminal() == MMS_E_CANCELLED && !f.plans,
          "a passed press relinquishes its provisional snapshot");
    for (const auto action : {F::Omit, F::Fail, F::Invalidate}) {
        f.Press(action);
        Check(f.Send(WM_LBUTTONUP, 32, 32) && f.Terminal() != MMS_OK && !f.plans,
              "omission, callback failure and stale geometry cannot reach the planner");
    }
    f.Press(F::Cancel);
    Check(f.Send(WM_MOUSEMOVE, 32, 32) && f.Terminal() == MMS_E_CANCELLED &&
          f.cancelled == MMS_UI_CANCEL_RELEASE && f.Send(WM_LBUTTONUP),
          "MOVE cancellation releases capture and consumes the trailing release");
    f.Press();
    Check(ui.invoke(ui.context, command.info.id, {}, {}) == MMS_E_BUSY && f.invokes == 1 &&
          GetCapture() == f.window && f.router.Active() && !f.plans,
          "a direct selection command cannot preempt a live marquee");
    Check(f.pointer.releasePointer(f.pointer.context, f.region) == MMS_OK &&
          f.Terminal() == MMS_E_CANCELLED && f.Send(WM_LBUTTONUP),
          "the owning client may release capture between callbacks");
    for (bool duringMove : {false, true}) {
        f.Press();
        const auto acquired = f.captured;
        F::Rect bounds{31, 34, 71, 74};
        std::array<F::Key, 3> keys{};
        const auto savedBounds = bounds;
        const auto savedKeys = keys;
        uint32_t count = 83;
        unsigned matches = 0;
        f.duringMatch = [&] {
            ++matches;
            f.router.Cancel(MMS_UI_CANCEL_HOST);
            Check(f.snapshots == 1, "a synchronously cancelled query retains its snapshot until Match returns");
        };
        const auto query = [&] {
            const auto result = f.Preview(&bounds, keys.data(), duringMove ? 1 : 3, &count);
            Check(result != MMS_OK && result != MMS_E_MEMORY && count == 83 &&
                  SameBytes(bounds, savedBounds) && SameBytes(keys, savedKeys),
                  "cancellation during Match suppresses the range, keys and short-buffer count");
        };
        if (duringMove) f.onMove = [&](const MmsUiPointerEventV1&) { query(); };
        Check(f.Send(WM_MOUSEMOVE, -70, -48), "drive a three-key marquee before cancelling its query");
        if (!duringMove) query();
        f.onMove = {};
        f.duringMatch = {};
        Check(matches == 1 && f.captured == acquired && f.Terminal() == MMS_E_CANCELLED &&
              f.cancelled == MMS_UI_CANCEL_HOST && f.Send(WM_LBUTTONUP) && !f.plans,
              "end exactly one snapshot after synchronous or deferred cancellation");
    }
    f.Press();
    ++f.scroll;
    f.router.Validate();
    Check(f.cancelled == MMS_UI_CANCEL_STALE && f.Terminal() != MMS_OK && f.Send(WM_LBUTTONUP),
          "a scroll revision revokes a held marquee");
    f.Press();
    ++f.source.selectionRevision;
    Check(f.Send(WM_LBUTTONUP, 32, 32) && f.Terminal() != MMS_OK && !f.plans,
          "a foreign selection change cannot be overwritten by a stale gesture");

    f.planStatus = MMS_E_MEMORY;
    f.Press();
    Check(f.Send(WM_LBUTTONUP, 32, 32) && f.Terminal() == MMS_E_MEMORY && f.plans == 1 && !f.publications,
          "failed planning discards even a returned change");
    f.planStatus = MMS_OK;
    f.duringPlan = [&] { ++f.source.selectionRevision; };
    f.Press();
    Check(f.Send(WM_LBUTTONUP, 32, 32) && f.Terminal() == MMS_E_STALE && f.plans == 2 && !f.publications,
          "revalidate the selection revision after planning");
    f.duringPlan = {};
    f.publishStatus = MMS_E_BUSY;
    f.Press();
    Check(f.Send(WM_LBUTTONUP, 32, 32) && f.Terminal() == MMS_E_BUSY && f.publications == 1 &&
          !f.accepted && !f.refreshed, "publication failure cannot accept a change or schedule a redraw");
    f.Press();
    f.router.Retire(f.reader);
    Check(!f.router.Active() && !f.snapshots && !GetCapture() && !f.accepted && !f.refreshed,
          "retiring the client releases its marquee without committing");
}
