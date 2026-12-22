// A workspace canvas uses the published negative X origin and 144 DPI of
// CurveFixture. All pixel assertions inspect a private memory bitmap.
struct WorkspaceFixture : CurveEditFixture {
    static constexpr MmsUiCanvasPartV1 first{MMS_UI_CURVE_FIRST, 0, {88.25, 50.5}, 84.25, 46.5, 92.25, 54.5};
    static constexpr MmsUiCanvasPartV1 second{MMS_UI_CURVE_SECOND, 0, {96, 50}, 92.25, 46.5, 100, 54.5};
    static constexpr MmsUiCanvasPartV1 sentinel{UINT32_MAX, 19, {-2, -1}, -3, -4, -5, -6};
    MmsUiWorkspaceApiV1 workspace{}, peer{};
    MmsUiCanvasGeometryApiV1 observer = router.CanvasGeometryApi(foreign);
    MmsHandle canvas = 0, ordinary = 0;
    MmsUiPaintCommandV1 background{MMS_UI_PAINT_FILL_RECT, 0xff302010u, 0, 0, 170, 170};
    MmsUiCanvasFrameV1 frame{Header<MmsUiCanvasFrameV1>(), id, map.revision};
    MmsUiPointerEventV1 event{};
    unsigned calls = 0, ordinaryDowns = 0;
    enum Mode { Ignore, Capture, Reject, Parameter, Uncaptured, Mapped, Plain } mode = Ignore;
    HDC surface = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = nullptr;
    HGDIOBJ previous = nullptr;

    WorkspaceFixture() {
        reader.workspaceAllowed = sameNameReader.workspaceAllowed = true;
        registry.Paint().Bind(window);
        router.SetWorkspaceEnabled(true);
        workspace = router.WorkspaceApi(reader);
        peer = router.WorkspaceApi(sameNameReader);
        Check(!std::strcmp(MMS_UI_WORKSPACE_SERVICE, "mms.ui.workspace") &&
              SameBytes(workspace.h, Header<MmsUiWorkspaceApiV1>()) && workspace.context &&
              workspace.queryCanvas && workspace.mountCanvas && workspace.presentCanvas && workspace.releaseCanvas &&
              workspace.previewCanvas && workspace.queryRegions && workspace.acquireRegion && workspace.releaseRegion,
              "complete 1.0 workspace contract");
        Check(!std::strcmp(MMS_UI_CANVAS_GEOMETRY_SERVICE, "mms.ui.canvas.geometry") &&
              SameBytes(observer.h, Header<MmsUiCanvasGeometryApiV1>()) && observer.context &&
              observer.readMap && observer.locate && observer.hitTest, "complete 1.0 canvas geometry contract");
        Check(pointer.unregisterRegion(pointer.context, region) == MMS_OK, "remove default native-plot binding");
        region = 0;
        frame.paint.commands = &background;
        frame.paint.count = 1;
        BITMAPINFO info{};
        info.bmiHeader = {sizeof(BITMAPINFOHEADER), 320, -320, 1, 32, BI_RGB};
        void* bits = nullptr;
        bitmap = CreateDIBSection(surface, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        previous = SelectObject(surface, bitmap);
        Check(surface && bitmap && bits && previous && previous != HGDI_ERROR, "allocate workspace memory bitmap");
    }
    ~WorkspaceFixture() {
        registry.Retire(reader);
        registry.Retire(sameNameReader);
        registry.Paint().Bind(nullptr);
        SelectObject(surface, previous);
        DeleteObject(bitmap);
        DeleteDC(surface);
    }

    static MmsResult MMS_CALL Ordinary(void* user, const MmsUiPointerEventV1* e, uint32_t* result) {
        auto& f = *static_cast<WorkspaceFixture*>(user);
        if (e->kind == MMS_UI_POINTER_DOWN) ++f.ordinaryDowns;
        *result = MMS_UI_INPUT_HANDLED;
        return MMS_OK;
    }
    void AddOrdinary() {
        const auto input = router.Api(sameNameReader);
        const MmsUiInputRegionV1 desc{Header<MmsUiInputRegionV1>(), id.target, id.geometryRevision,
                                      0, 0, 170, 170, this, Ordinary};
        Check(input.registerRegion(input.context, &desc, &ordinary) == MMS_OK, "install earlier ordinary handler");
        auto layers = registry.Paint().Api(sameNameReader);
        MmsHandle layer = 0;
        const MmsUiPaintCommandV1 green{MMS_UI_PAINT_FILL_RECT, 0xff00ff00u, 0, 0, 170, 170};
        auto list = frame.paint;
        list.commands = &green;
        Check(layers.createLayer(layers.context, &id.target, id.geometryRevision, &layer) == MMS_OK &&
              layers.submit(layers.context, layer, &list) == MMS_OK, "install ordinary same-name peer layer");
    }
    static MmsResult MMS_CALL Replacement(void* user, const MmsUiPointerEventV1* e, uint32_t* result) {
        auto& f = *static_cast<WorkspaceFixture*>(user);
        Check(f.registry.DirectCallback() && e->region == f.canvas && SameRef(e->target, f.frame.paint.target) &&
              e->geometryRevision == f.frame.paint.geometryRevision, "owner receives the exact mounted region");
        ++f.calls;
        f.event = *e;
        *result = f.mode == Ignore ? MMS_UI_INPUT_PASS : MMS_UI_INPUT_HANDLED;
        if (f.mode == Uncaptured || f.mode == Mapped || f.mode == Plain) return f.Stage(e->kind);
        if (e->kind == MMS_UI_POINTER_CANCEL) return MMS_OK;
        if (e->kind == MMS_UI_POINTER_DOWN) {
            Check(f.workspace.releaseCanvas(f.workspace.context, f.canvas) == MMS_E_BUSY,
                  "a pointer callback cannot dispose its own registration");
            if (f.mode == Ignore) return MMS_OK;
            if (f.mode == Reject) return MMS_E_FAILED;
            Check(f.pointer.capturePointer(f.pointer.context, f.canvas) == MMS_OK, "capture owned region");
            if (f.mode == Parameter) {
                MmsUiCurveParametersV1 source{Header<MmsUiCurveParametersV1>()};
                Check(f.edit.readParameters(f.edit.context, &source) == MMS_OK &&
                      source.curveRevision == f.view.curveRevision, "read the mounted business revision at DOWN");
                Check(f.edit.beginDraft(f.edit.context, f.canvas, MMS_UI_CURVE_FIRST, &f.draft) == MMS_OK &&
                      f.draft != f.canvas, "custom handle starts a parameter draft independently of native coordinates");
            }
        } else if (f.mode == Parameter) {
            MmsUiGeometryPointV1 point{42, 66};
            Check(f.edit.updateDraft(f.edit.context, f.draft, &point) == MMS_OK, "stage a custom handle update");
            if (e->kind == MMS_UI_POINTER_UP) return f.edit.commitDraft(f.edit.context, f.draft);
        }
        return MMS_OK;
    }
    void Parameters() {
        reader.curveParametersAllowed = true;
        router.SetCurveCommandGate([] { return true; });
        router.SetCurveParameters([this](MmsUiCurveParametersV1& s, CurveRead) -> MmsResult {
            s.sceneRevision = 9;
            s.curveRevision = map.revision;
            s.mode = view.mode; s.flags = view.flags;
            s.kind = view.kind; s.channel = view.channel; s.axis = view.axis;
            s.ownerSlot = view.ownerSlot; s.boneIndex = view.boneIndex; s.selectedCount = view.selectedCount;
            s.xMax = s.yMax = s.endValue = 127;
            s.controls[0] = view.controls[0].value; s.controls[1] = view.controls[1].value;
            s.weights[0] = s.controls[0].x / 127; s.weights[1] = 1 - s.controls[1].x / 127;
            return MMS_OK;
        }, {}, {});
        router.SetParameterDraftFactory([this](const MmsUiCurveParametersV1& s, unsigned grip,
                                             std::unique_ptr<UiCurveDraft>& out) -> MmsResult {
            Check(!registry.InCallback() && !GetCapture() && grip == MMS_UI_CURVE_FIRST &&
                  s.curveRevision == map.revision, "freeze parameter draft after callback");
            out = std::make_unique<Draft>(*this);
            return MMS_OK;
        }, [] { return MMS_OK; });
    }
    void Expect(const MmsUiWorkspaceApiV1& api, uint32_t status, MmsHandle expected = 0) {
        MmsUiCanvasStateV1 s{Header<MmsUiCanvasStateV1>()};
        Check(api.queryCanvas(api.context, &frame.paint.target, frame.paint.geometryRevision, &s) == MMS_OK &&
              SameBytes(s.h, Header<MmsUiCanvasStateV1>()) && !s.reserved &&
              s.status == status && s.region == expected &&
              (status == MMS_UI_CANVAS_DISABLED || s.contentRevision == map.revision),
              "canvas query reports current content and exposes the token only to its owner");
    }
    void Mount() {
        canvas = 0;
        frame.contentRevision = map.revision;
        Check(workspace.mountCanvas(workspace.context, &frame, this, Replacement, &canvas) == MMS_OK &&
              canvas && canvas != ordinary, "mount canvas and input together");
        Expect(workspace, MMS_UI_CANVAS_OWNED, canvas);
    }
    MmsUiCanvasMapV1 ReadMap() const {
        auto out = OutputMarker<MmsUiCanvasMapV1>();
        Check(observer.readMap(observer.context, &frame.paint.target, frame.paint.geometryRevision,
              frame.contentRevision, &out) == MMS_OK && SameBytes(out.h, Header<MmsUiCanvasMapV1>()) &&
              SameRef(out.target, frame.paint.target) && out.geometryRevision == frame.paint.geometryRevision &&
              out.contentRevision == frame.contentRevision && out.presentationRevision,
              "read-only observer resolves the exact published canvas");
        return out;
    }
    void RejectMap(uint64_t geometryRevision, uint64_t contentRevision, MmsResult expected) const {
        auto out = OutputMarker<MmsUiCanvasMapV1>();
        const auto before = out;
        Check(observer.readMap(observer.context, &frame.paint.target, geometryRevision, contentRevision, &out) == expected &&
              SameBytes(out, before), "a failed read leaves the caller's map untouched");
    }
    void ExpectPart(const MmsUiCanvasMapV1& snapshot, const MmsUiCanvasPartV1& expected) const {
        MmsUiCanvasPartV1 located{}, hitPart{};
        Check(observer.locate(observer.context, &snapshot, expected.id, &located) == MMS_OK &&
              observer.hitTest(observer.context, &snapshot, &expected.center, &hitPart) == MMS_OK &&
              SameBytes(located, expected) && SameBytes(hitPart, expected),
              "hit and locate agree on every field of a copied semantic part");
    }
    void RejectPart(const MmsUiCanvasMapV1& snapshot, const MmsUiCanvasPartV1& part, MmsResult expected) const {
        auto out = sentinel;
        Check(observer.locate(observer.context, &snapshot, part.id, &out) == expected && SameBytes(out, sentinel) &&
              observer.hitTest(observer.context, &snapshot, &part.center, &out) == expected && SameBytes(out, sentinel),
              "missing or stale geometry cannot change either part output");
    }
    MmsResult Stage(uint32_t kind) {
        if (kind != MMS_UI_POINTER_DOWN && kind != MMS_UI_POINTER_MOVE) {
            Check(workspace.previewCanvas(workspace.context, canvas, &frame) != MMS_OK,
                  "release and cancellation cannot create previews");
            return MMS_OK;
        }
        const auto prior = ReadMap();
        auto part = kind == MMS_UI_POINTER_DOWN ? second : first;
        auto color = background;
        color.rgba = kind == MMS_UI_POINTER_DOWN ? 0xff332211u : 0xff665544u;
        auto candidate = frame;
        candidate.paint.commands = &color;
        candidate.parts = &part;
        candidate.partCount = 1;
        if (mode == Plain) {
            Check(paint.preview(paint.context, canvas, &candidate.paint) == MMS_OK, "stage an ordinary paint preview");
        } else {
            Check(peer.previewCanvas(peer.context, canvas, &candidate) != MMS_OK,
                  "another instance cannot publish a preview under this capture");
            Check(workspace.previewCanvas(workspace.context, canvas, &candidate) == MMS_OK,
                  "stage an atomic replacement preview");
            part.center.x = part.right;
            Check(workspace.previewCanvas(workspace.context, canvas, &candidate) == MMS_E_ARGUMENT,
                  "reject invalid hit geometry without clearing a staged preview");
            part = first;
            color.rgba = 0xfe332211u;
            Check(workspace.previewCanvas(workspace.context, canvas, &candidate) == MMS_E_ARGUMENT,
                  "a mapped preview must be opaque");
        }
        part = {};
        color = {};
        if (kind == MMS_UI_POINTER_DOWN && mode != Uncaptured)
            Check(pointer.capturePointer(pointer.context, canvas) == MMS_OK, "request capture for the staged preview");
        Check(SameBytes(ReadMap(), prior), "neither staging nor a capture request publishes a preview inside the callback");
        return MMS_OK;
    }
    void Collect(MmsHandle old) {
        const auto r = workspace.releaseCanvas(workspace.context, old);
        Check(r == MMS_OK || r == MMS_E_NOT_FOUND, "dispose a retired token without affecting its successor");
    }
    bool Press(UINT message = WM_LBUTTONDOWN) {
        return router.Dispatch(window, message, message == WM_LBUTTONUP ? 0 : MK_LBUTTON, MAKELPARAM(120, 99), true);
    }
    void Render(bool owned, COLORREF color) {
        const RECT bounds{item.leftPx, item.topPx, item.rightPx, item.bottomPx};
        const RECT dirty{4, 42, 180, 150};
        Check(PatBlt(surface, 0, 0, 320, 320, BLACKNESS) != FALSE, "clear the private presentation bitmap");
        Check(router.PaintWorkspaceCanvas(surface, dirty, bounds) == owned, "exactly one presenter owns the plot");
        registry.Paint().Replay(surface, dirty);
        Check(GetPixel(surface, 4, 42) == color && GetPixel(surface, 179, 149) == color &&
              GetPixel(surface, 3, 42) == 0 && GetPixel(surface, 180, 149) == 0,
              "replay respects damage, previous layers and the half-open clipped plot");
    }
};

void WorkspaceCanvasContracts() {
    WorkspaceFixture f;
    const auto& ws = f.workspace;
    f.Expect(ws, MMS_UI_CANVAS_AVAILABLE);
    const auto before = f.registry.Revision();
    MmsHandle marker = 445;
    const auto tryMount = [&](const MmsUiWorkspaceApiV1& service) {
        return service.mountCanvas(service.context, &f.frame, &f, WorkspaceFixture::Replacement, &marker);
    };
    f.foreign.inputActive = true;
    Check(tryMount(f.router.WorkspaceApi(f.foreign)) == MMS_E_UNSUPPORTED && marker == 445,
          "pointer permission alone cannot replace native content");
    auto state = OutputMarker<MmsUiCanvasStateV1>();
    state.reserved = 0;
    const auto unchanged = state;
    Check(ws.queryCanvas(ws.context, &f.id.target, f.id.geometryRevision + 1, &state) == MMS_E_STALE &&
          SameBytes(state, unchanged), "query refuses stale geometry without changing caller state");
    auto stale = f.frame;
    ++stale.contentRevision;
    Check(ws.mountCanvas(ws.context, &stale, &f, WorkspaceFixture::Replacement, &marker) == MMS_E_STALE &&
          ws.mountCanvas(ws.context, &f.frame, &f, nullptr, &marker) == MMS_E_ARGUMENT && marker == 445,
          "workspace mount needs current content and a callback");
    f.background.rgba = 0xfe302010u;
    Check(tryMount(ws) == MMS_E_ARGUMENT && marker == 445, "translucent first frame cannot hide native pixels");
    f.background.rgba = 0xff302010u;
    f.background.x1 = 169;
    Check(tryMount(ws) == MMS_E_ARGUMENT && marker == 445, "partial first frame cannot own the entire plot");
    f.background.x1 = 170;
    f.Expect(ws, MMS_UI_CANVAS_AVAILABLE);
    f.Render(false, 0);
    Check(!f.Press(), "failed mount did not leave an input registration");
    f.Mount();
    f.Expect(f.peer, MMS_UI_CANVAS_OCCUPIED);
    Check(tryMount(f.peer) != MMS_OK && marker == 445 &&
          f.peer.presentCanvas(f.peer.context, f.canvas, &f.frame) == MMS_E_ARGUMENT &&
          f.peer.releaseCanvas(f.peer.context, f.canvas) == MMS_E_ARGUMENT,
          "same-name peer cannot acquire, replace or release the live canvas");
    const MmsUiInputRegionV1 region{Header<MmsUiInputRegionV1>(), f.id.target, f.id.geometryRevision,
                                     0, 0, 170, 170, &f, WorkspaceFixture::Ordinary};
    Check(f.pointer.updateRegion(f.pointer.context, f.canvas, &region) == MMS_E_CONFLICT &&
          f.pointer.unregisterRegion(f.pointer.context, f.canvas) == MMS_E_CONFLICT,
          "ordinary region mutations cannot split the canvas and callback");
    std::array<MmsResult, 5> results{};
    std::thread worker([&] {
        results = {ws.queryCanvas(ws.context, &f.id.target, f.id.geometryRevision, &state), tryMount(ws),
                   ws.presentCanvas(ws.context, f.canvas, &f.frame), ws.releaseCanvas(ws.context, f.canvas),
                   ws.previewCanvas(ws.context, f.canvas, &f.frame)};
    });
    worker.join();
    for (auto r : results) Check(r == MMS_E_THREAD, "workspace calls are UI-thread operations");
    Check(marker == 445 && SameBytes(state, unchanged), "worker attempts preserve all outputs");

    f.background.rgba = 0xff332211u;
    f.Render(true, RGB(16, 32, 48));
    Check(ws.presentCanvas(ws.context, f.canvas, &stale) == MMS_E_STALE,
          "incorrect content stamp cannot replace the current frame");
    auto invalid = f.frame;
    const MmsUiPaintCommandV1 broken[]{f.background, {MMS_UI_PAINT_POP_CLIP}};
    invalid.paint.commands = broken;
    invalid.paint.count = 2;
    Check(ws.presentCanvas(ws.context, f.canvas, &invalid) == MMS_E_ARGUMENT,
          "an opaque prefix cannot publish a malformed tail");
    f.Render(true, RGB(16, 32, 48));
    Check(ws.presentCanvas(ws.context, f.canvas, &f.frame) == MMS_OK, "publish a complete new frame");
    f.Render(true, RGB(17, 34, 51));
    Check(ws.releaseCanvas(ws.context, f.canvas) == MMS_OK && !f.Press(),
          "release restores native hit testing");
    f.Render(false, 0);
    f.Expect(ws, MMS_UI_CANVAS_AVAILABLE);
    Check(before == f.registry.Revision(), "presentation does not edit the element registry");
    f.NoCallbacks();
}

void WorkspaceCanvasMaps() {
    WorkspaceFixture f;
    const auto& ws = f.workspace;
    const auto& api = f.observer;
    const auto& a = WorkspaceFixture::first;
    const auto& b = WorkspaceFixture::second;
    const auto& paint = f.frame.paint;
    const auto revision = f.map.revision;
    f.RejectMap(paint.geometryRevision, revision, MMS_E_NOT_FOUND);
    MmsUiCanvasPartV1 parts[]{b, a, {}};
    f.frame.parts = parts;
    f.frame.partCount = 2;
    MmsHandle marker = 401;
    const auto invalid = [&] {
        if (!f.canvas) {
            Check(ws.mountCanvas(ws.context, &f.frame, &f, WorkspaceFixture::Replacement, &marker) == MMS_E_ARGUMENT &&
                  marker == 401 && !f.router.HasWorkspaceCanvas(), "bad first-frame geometry publishes nothing");
            f.RejectMap(paint.geometryRevision, revision, MMS_E_NOT_FOUND);
        } else {
            const auto prior = f.ReadMap();
            Check(ws.presentCanvas(ws.context, f.canvas, &f.frame) == MMS_E_ARGUMENT &&
                  SameBytes(prior, f.ReadMap()), "a rejected frame cannot change the presentation stamp");
            f.ExpectPart(prior, a);
            f.Render(true, RGB(16, 32, 48));
        }
    };
    const auto malformed = [&] {
        f.frame.reserved = 1; invalid(); f.frame.reserved = 0;
        f.frame.partCount = 3; invalid(); f.frame.partCount = 2;
        f.frame.parts = nullptr; invalid(); f.frame.parts = parts;
        parts[1].reserved = 1; invalid(); parts[1] = a;
        parts[1].id = MMS_UI_CURVE_NONE; invalid();
        parts[1].id = MMS_UI_CURVE_SECOND; invalid(); parts[1] = a;
        parts[1].left = -0.01; invalid(); parts[1] = a;
        parts[1].bottom = 170.01; invalid(); parts[1] = a;
        parts[1].center.x = a.right; invalid(); parts[1] = a;
        parts[1].center.y = a.bottom; invalid(); parts[1] = a;
        parts[1].top = a.bottom; invalid(); parts[1] = a;
        parts[1].center.y = std::numeric_limits<double>::quiet_NaN(); invalid(); parts[1] = a;
        parts[1].right = std::numeric_limits<double>::infinity(); invalid(); parts[1] = a;
    };
    malformed();
    Check(!f.Press(), "invalid first-frame geometry leaves no live pointer binding");
    f.Mount();
    const auto base = f.ReadMap();
    Check(!f.foreign.workspaceAllowed && !f.foreign.inputActive && base.partCount == 2 && !base.flags,
          "public canvas geometry needs neither input nor replacement permission");
    const auto denied = f.router.WorkspaceApi(f.foreign);
    Check(denied.presentCanvas(denied.context, f.canvas, &f.frame) == MMS_E_UNSUPPORTED &&
          denied.releaseCanvas(denied.context, f.canvas) == MMS_E_UNSUPPORTED, "reading never grants ownership");
    parts[0] = parts[1] = {};
    f.ExpectPart(base, a);
    f.ExpectPart(base, b);
    f.RejectMap(paint.geometryRevision + 1, revision, MMS_E_STALE);
    f.RejectMap(paint.geometryRevision, revision + 1, MMS_E_STALE);
    auto mapOut = OutputMarker<MmsUiCanvasMapV1>();
    const auto before = mapOut;
    auto partOut = WorkspaceFixture::sentinel;
    std::array<MmsResult, 3> results{};
    std::thread worker([&] {
        results = {api.readMap(api.context, &paint.target, paint.geometryRevision, revision, &mapOut),
                   api.locate(api.context, &base, a.id, &partOut),
                   api.hitTest(api.context, &base, &a.center, &partOut)};
    });
    worker.join();
    for (auto result : results) Check(result == MMS_E_THREAD, "canvas geometry is UI-thread only");
    Check(SameBytes(mapOut, before) && SameBytes(partOut, WorkspaceFixture::sentinel),
          "worker requests preserve map and part outputs");
    const auto faults = allocationFaults;
    allocationCountdown = 0;
    const bool resolved = api.readMap(api.context, &paint.target, paint.geometryRevision, revision, &mapOut) == MMS_OK &&
        api.locate(api.context, &mapOut, a.id, &partOut) == MMS_OK &&
        api.hitTest(api.context, &mapOut, &a.center, &partOut) == MMS_OK;
    allocationCountdown = -1;
    Check(resolved && faults == allocationFaults && SameBytes(partOut, a) && SameBytes(mapOut, base),
          "read, locate and hit a live canvas without heap allocation");
    const auto hit = [&](const MmsUiCanvasMapV1& snapshot, MmsUiGeometryPointV1 p,
                         MmsResult result, uint32_t id = 0) {
        auto out = WorkspaceFixture::sentinel;
        Check(api.hitTest(api.context, &snapshot, &p, &out) == result &&
              (result == MMS_OK ? out.id == id : SameBytes(out, WorkspaceFixture::sentinel)),
              "half-open DIP hit or unchanged output");
    };
    hit(base, {a.left, a.top}, MMS_OK, a.id);
    hit(base, {a.right, a.top}, MMS_OK, b.id);
    hit(base, {b.right, b.top}, MMS_E_NOT_FOUND);
    hit(base, {a.left, a.bottom}, MMS_E_NOT_FOUND);
    hit(base, {a.left, std::numeric_limits<double>::quiet_NaN()}, MMS_E_ARGUMENT);
    parts[0] = b; parts[1] = a;
    f.background.rgba = 0xff332211u;
    malformed();
    parts[0].left = a.left;
    Check(ws.presentCanvas(ws.context, f.canvas, &f.frame) == MMS_OK, "overlap permits semantic lookup by id");
    const auto overlap = f.ReadMap();
    f.RejectPart(base, a, MMS_E_STALE);
    const auto expanded = parts[0];
    parts[0] = b;
    partOut = a;
    Check(api.locate(api.context, &overlap, b.id, &partOut) == MMS_OK && SameBytes(partOut, expanded),
          "a presented frame also copies its borrowed geometry");
    hit(overlap, a.center, MMS_E_CONFLICT);
    f.Render(true, RGB(17, 34, 51));
    f.frame.partCount = 1;
    Check(ws.presentCanvas(ws.context, f.canvas, &f.frame) == MMS_OK, "publish only the second handle");
    const auto partial = f.ReadMap();
    Check(partial.partCount == 1 && !partial.flags, "partial map preserves sparse semantic ids");
    f.ExpectPart(partial, b);
    f.RejectPart(partial, a, MMS_E_NOT_FOUND);
    f.frame.parts = nullptr;
    f.frame.partCount = 0;
    Check(ws.presentCanvas(ws.context, f.canvas, &f.frame) == MMS_OK, "publish an empty map");
    const auto empty = f.ReadMap();
    Check(!empty.partCount && !empty.flags, "a replacement with no parts remains observable");
    f.RejectPart(empty, a, MMS_E_NOT_FOUND);
    f.RejectPart(partial, b, MMS_E_STALE);
    Check(ws.releaseCanvas(ws.context, f.canvas) == MMS_OK, "release the mapped canvas");
    f.RejectPart(empty, a, MMS_E_STALE);
    f.RejectMap(paint.geometryRevision, revision, MMS_E_NOT_FOUND);
    f.Mount();
    f.RejectPart(empty, a, MMS_E_STALE);
    // Keep the full frame at 170 DIP. Only its visible right and bottom
    // edges change at 144 DPI, with the second grip beyond the client edge.
    const auto prior = f.ReadMap();
    f.item.curve = HostCurveClip{f.item.leftPx + 135, f.item.topPx + 78};
    const auto smaller = f.Publish();
    f.router.Validate();
    f.RejectPart(prior, a, MMS_E_STALE);
    f.Collect(f.canvas);
    f.frame.paint.geometryRevision = smaller.geometryRevision;
    f.frame.paint.target = smaller.target;
    f.frame.parts = parts;
    f.frame.partCount = 2;
    f.Mount();
    const auto visible = f.ReadMap();
    Check(visible.geometryRevision != prior.geometryRevision && visible.partCount == 1,
          "a clip-only reflow rejects the prior map and omits hidden centers");
    auto clipped = a;
    clipped.right = 90;
    clipped.bottom = 52;
    f.ExpectPart(visible, clipped);
    f.RejectPart(visible, b, MMS_E_NOT_FOUND);
    hit(visible, {89.75, 51.75}, MMS_OK, a.id);
    hit(visible, {90, 51.75}, MMS_E_NOT_FOUND);
    hit(visible, {89.75, 52}, MMS_E_NOT_FOUND);
    Check(!f.router.Dispatch(f.window, WM_LBUTTONDOWN, MK_LBUTTON,
                            MAKELPARAM(f.item.leftPx + 135, f.item.topPx + 75), true) && !f.calls,
          "a press outside the published clip cannot activate the replacement");
    f.NoCallbacks();
}

void WorkspaceCanvasPreview() {
    WorkspaceFixture f;
    const auto& a = WorkspaceFixture::first;
    const auto& b = WorkspaceFixture::second;
    f.frame.parts = &a;
    f.frame.partCount = 1;
    f.Mount();
    const auto base = f.ReadMap();
    Check(f.workspace.previewCanvas(f.workspace.context, f.canvas, &f.frame) != MMS_OK,
          "the canvas token alone does not authorize previews");
    f.mode = WorkspaceFixture::Uncaptured;
    Check(f.Press() && !GetCapture() && f.Press(WM_LBUTTONUP) && SameBytes(base, f.ReadMap()),
          "discard unaccepted staging without advancing the presentation");
    f.Render(true, RGB(16, 32, 48));
    f.mode = WorkspaceFixture::Mapped;
    Check(f.Press() && GetCapture() == f.window, "accept a staged DOWN frame");
    const auto down = f.ReadMap();
    Check(down.partCount == 1 && down.flags == MMS_UI_CANVAS_MAP_PREVIEW, "captured DOWN publishes its own geometry");
    f.ExpectPart(down, b);
    f.RejectPart(base, a, MMS_E_STALE);
    f.Render(true, RGB(17, 34, 51));
    Check(f.Press(WM_MOUSEMOVE), "accept a staged MOVE frame");
    const auto move = f.ReadMap();
    Check(move.partCount == 1 && move.flags == MMS_UI_CANVAS_MAP_PREVIEW, "captured MOVE replaces the preview");
    f.ExpectPart(move, a);
    f.RejectPart(down, b, MMS_E_STALE);
    f.Render(true, RGB(68, 85, 102));
    Check(f.router.Dispatch(f.window, WM_KEYDOWN, VK_ESCAPE, 0, true) && !GetCapture() && f.Press(WM_LBUTTONUP),
          "Escape dismisses the preview");
    const auto restored = f.ReadMap();
    Check(!restored.flags && restored.partCount == 1, "cancel republishes the base geometry");
    f.ExpectPart(restored, a);
    f.RejectPart(move, a, MMS_E_STALE);
    f.RejectPart(base, a, MMS_E_STALE);
    f.Render(true, RGB(16, 32, 48));
    f.mode = WorkspaceFixture::Plain;
    Check(f.Press() && GetCapture() == f.window, "allow ordinary paint previews on the mounted canvas");
    const auto hidden = f.ReadMap();
    Check(!hidden.partCount && hidden.flags == MMS_UI_CANVAS_MAP_PREVIEW, "paint-only feedback hides the base handles");
    f.RejectPart(hidden, a, MMS_E_NOT_FOUND);
    f.RejectPart(restored, a, MMS_E_STALE);
    f.Render(true, RGB(17, 34, 51));
    Check(f.Press(WM_LBUTTONUP) && !GetCapture(), "release ends paint-only feedback");
    f.ExpectPart(f.ReadMap(), a);
    f.RejectPart(hidden, a, MMS_E_STALE);
    f.RejectPart(restored, a, MMS_E_STALE);
    f.Render(true, RGB(16, 32, 48));
    f.NoCallbacks();
}

void WorkspaceCanvasHandoff() {
    WorkspaceFixture f;
    f.AddOrdinary();
    f.Render(false, RGB(0, 255, 0));
    Check(f.Press() && f.ordinaryDowns == 1 && f.Press(WM_LBUTTONUP), "earlier handler works before takeover");
    f.Mount();
    f.Render(true, RGB(16, 32, 48));
    for (auto message : {WM_LBUTTONDOWN, WM_LBUTTONDBLCLK}) {
        const auto calls = f.calls;
        Check(f.Press(message) && f.calls == calls + 1 && f.event.kind == MMS_UI_POINTER_DOWN &&
              f.event.localDip.x == 88 && f.event.localDip.y == 50 &&
              bool(f.event.modifiers & MMS_UI_POINTER_DOUBLE) == (message == WM_LBUTTONDBLCLK),
              "exclusive callback receives each press at its exact local point");
        Check(!GetCapture() && !f.router.Active() && f.Press(WM_MOUSEMOVE) && f.Press(WM_LBUTTONUP) &&
              f.calls == calls + 1 && f.ordinaryDowns == 1, "PASS cannot leak a drag or click into a lower layer");
    }
    f.Parameters();
    f.mode = WorkspaceFixture::Parameter;
    Check(f.Hit({88, 50}) == MMS_OK && !f.hit.handle, "custom handle lies outside both native grips");
    Check(f.Press() && GetCapture() == f.window && f.created == 1 &&
          f.Press(WM_MOUSEMOVE) && f.updated == 1 && !f.attempts, "preview a custom handle under capture");
    MmsUiGeometryPointV1 point{};
    Check(f.edit.readDraft(f.edit.context, f.draft, &point) == MMS_OK && point.x == 41 && point.y == 67,
          "read effective constrained preview");
    Check(f.router.Dispatch(f.window, WM_KEYDOWN, VK_ESCAPE, 0, true) && f.event.kind == MMS_UI_POINTER_CANCEL &&
          f.event.cancelReason == MMS_UI_CANCEL_ESCAPE && f.Outcome() == MMS_E_CANCELLED &&
          !f.attempts && f.Press(WM_LBUTTONUP), "Escape restores the baseline without a command");
    f.Expect(f.workspace, MMS_UI_CANVAS_OWNED, f.canvas);
    Check(f.Press() && f.Press(WM_LBUTTONUP) && f.Outcome() == MMS_OK && f.attempts == 1 &&
          f.published.x == 41 && f.published.y == 67, "one authorized custom-handle publication after release");
    f.mode = WorkspaceFixture::Capture;
    Check(f.Press() && GetCapture() == f.window &&
          f.workspace.releaseCanvas(f.workspace.context, f.canvas) == MMS_OK &&
          !GetCapture() && !f.router.Active() && f.event.kind == MMS_UI_POINTER_CANCEL,
          "explicit release cancels capture before disposing the callback");
    f.Render(false, RGB(0, 255, 0));
    Check(f.Press(WM_LBUTTONUP) && f.ordinaryDowns == 1 && f.Press() &&
          f.ordinaryDowns == 2 && f.Press(WM_LBUTTONUP), "restore ordinary input only for a fresh press");
}

void WorkspaceCanvasRecovery() {
    WorkspaceFixture f;
    const auto& part = WorkspaceFixture::first;
    f.frame.parts = &part;
    f.frame.partCount = 1;
    f.Mount();
    f.mode = WorkspaceFixture::Reject;
    Check(f.Press() && !GetCapture() && !f.router.Active() && f.Press(WM_LBUTTONUP),
          "a failed callback consumes its press and release");
    f.Render(false, 0);
    f.Expect(f.workspace, MMS_UI_CANVAS_AVAILABLE);
    f.Collect(f.canvas);

    f.Mount();
    f.mode = WorkspaceFixture::Capture;
    Check(f.Press() && GetCapture() == f.window, "capture before safety override");
    f.router.SetWorkspaceEnabled(false);
    Check(!GetCapture() && !f.router.Active() && f.Press(WM_LBUTTONUP), "safety override ends the gesture");
    f.Expect(f.workspace, MMS_UI_CANVAS_DISABLED);
    MmsHandle marker = 445;
    Check(f.workspace.mountCanvas(f.workspace.context, &f.frame, &f,
                                  WorkspaceFixture::Replacement, &marker) == MMS_E_UNSUPPORTED && marker == 445,
          "safe mode rejects remount without altering caller storage");
    f.Render(false, 0);
    f.router.SetWorkspaceEnabled(true);
    f.Expect(f.workspace, MMS_UI_CANVAS_AVAILABLE);
    const auto old = f.canvas;
    f.Mount();
    Check(f.canvas != old, "re-enable cannot revive a previous handle");
    f.Collect(old);
    f.Expect(f.workspace, MMS_UI_CANVAS_OWNED, f.canvas);

    Check(f.Press() && GetCapture() == f.window, "capture before a failed workspace copy");
    const auto beforeCopy = f.calls;
    const RECT area{f.item.leftPx, f.item.topPx, f.item.rightPx, f.item.bottomPx};
    Check(!f.router.PaintWorkspaceCanvas(nullptr, area, area) && f.calls == beforeCopy &&
          !f.router.HasWorkspaceCanvas(), "restore the native frame without entering a plugin from paint");
    f.router.Validate();
    Check(f.calls == beforeCopy + 1 && f.event.kind == MMS_UI_POINTER_CANCEL &&
          f.event.cancelReason == MMS_UI_CANCEL_STALE && !GetCapture() && !f.router.Active() &&
          f.Press(WM_LBUTTONUP), "a failed copy cancels once at the next safe point and consumes release");
    f.Collect(f.canvas);
    f.Mount();
    RECT shifted = area;
    OffsetRect(&shifted, 1, 0);
    Check(!f.router.PaintWorkspaceCanvas(f.surface, area, shifted) && !f.Press(),
          "a pending layout cannot paint or dispatch through the old rectangle");
    f.Collect(f.canvas);
    f.Mount();

    const auto beforeContent = f.ReadMap();
    ++f.map.revision;
    f.Render(false, 0);
    f.RejectPart(beforeContent, part, MMS_E_STALE);
    Check(!f.Press() && !GetCapture(), "unchanged geometry cannot authorize an obsolete curve");
    f.Collect(f.canvas);
    f.Mount();
    Check(f.Press() && GetCapture() == f.window, "capture before reflow");
    const auto beforeReflow = f.ReadMap();
    f.item.topPx += 2;
    f.item.bottomPx += 2;
    f.item.curve = HostCurveClip{f.item.rightPx, f.item.bottomPx};
    const auto moved = f.Publish();
    f.router.Validate();
    f.RejectPart(beforeReflow, part, MMS_E_STALE);
    Check(moved.geometryRevision != f.frame.paint.geometryRevision && !f.router.Active() && !GetCapture() &&
          f.Press(WM_LBUTTONUP), "geometry replacement cancels an active canvas");
    f.Render(false, 0);
    f.Collect(f.canvas);
    f.frame.paint.geometryRevision = moved.geometryRevision;
    f.frame.paint.target = moved.target;
    f.Mount();
    const auto beforeProject = f.ReadMap();
    f.refresh.AdvanceProjectEpoch();
    f.Render(false, 0);
    f.RejectPart(beforeProject, part, MMS_E_STALE);
    Check(!f.Press(), "project change retires both presentation and input");
    f.Collect(f.canvas);
    f.frame.paint.target = f.geometry.Resolve(f.item.id.c_str());
    f.Mount();
    Check(f.Press() && GetCapture() == f.window, "capture before unload");
    const auto beforeUnload = f.ReadMap();
    f.registry.Retire(f.reader);
    f.Render(false, 0);
    f.RejectPart(beforeUnload, part, MMS_E_STALE);
    const auto calls = f.calls;
    Check(!GetCapture() && !f.router.Active() && f.Press(WM_LBUTTONUP) &&
          !f.Press() && f.calls == calls, "retired callback cannot receive stale release or new input");
    f.Expect(f.peer, MMS_UI_CANVAS_AVAILABLE);
}

void WorkspaceTimelineGridContracts() {
    WorkspaceFixture f;
    uint64_t scrollRev = 3, rowsRev = 9;
    f.registry.Catalog().SetTimelineSource([&](MmsUiTimelineViewV1& v, MmsUiTimelineCellV1*) {
        v.scrollRevision = scrollRev;
        v.rowsRevision = rowsRev;
        v.firstFrame = 0;
        v.listScroll = 0;
        v.modelSlot = UINT32_MAX;
        return MMS_OK;
    });
    f.publication.coordinateDpi = 96;
    f.item.leftPx = 0; f.item.topPx = 0; f.item.rightPx = 100; f.item.bottomPx = 100;
    f.item.bounds = {0, 0, 100, 100};
    f.item.curve = HostCurveClip{100, 100};
    f.background = {MMS_UI_PAINT_FILL_RECT, 0xff302010u, 0, 0, 100, 100};
    const std::string curveId = f.item.id;
    const HostUiCatalogEntry baseEntry = f.item;
    const auto addTimeline = [&](uint32_t part, const char* id, int left, int top, int right, int bottom) {
        HostUiCatalogEntry e = baseEntry;
        e.id = id;
        e.curve.reset();
        e.pixelBounds = true;
        e.leftPx = left; e.topPx = top; e.rightPx = right; e.bottomPx = bottom;
        e.bounds = {float(left), float(top), float(right - left), float(bottom - top)};
        e.paintLayer = true;
        e.pointerInput = true;
        e.state = MMS_UI_CATALOG_STATE_VISIBLE | MMS_UI_CATALOG_STATE_ENABLED;
        auto axes = std::make_shared<HostTimelinePart>();
        axes->part = part;
        if (part != MMS_UI_TIMELINE_TRACKS) axes->columns = {left + 20};
        if (part != MMS_UI_TIMELINE_RULER) axes->rows = {top + 20};
        axes->rightPx = right; axes->bottomPx = bottom;
        e.timeline = axes;
        f.publication.entries.push_back(std::move(e));
    };
    addTimeline(MMS_UI_TIMELINE_GRID, "mms.catalog.main.hotspot.timeline.grid", 110, 0, 210, 80);
    addTimeline(MMS_UI_TIMELINE_RULER, "mms.catalog.main.hotspot.timeline.ruler", 110, 85, 210, 105);
    addTimeline(MMS_UI_TIMELINE_TRACKS, "mms.catalog.main.hotspot.timeline.tracks", 0, 110, 100, 190);
    Check(f.registry.Catalog().Publish(f.publication) == MMS_OK, "publish curve and timeline parts");

    const auto geom = f.registry.Catalog().GeometryApi(f.reader);
    const auto acquire = [&](const char* id) {
        MmsUiTargetRefV1 t{Header<MmsUiTargetRefV1>()};
        MmsUiGeometrySnapshotV1 s{Header<MmsUiGeometrySnapshotV1>()};
        Check(geom.resolve(geom.context, {id, std::strlen(id)}, &t) == MMS_OK &&
              geom.acquire(geom.context, &t, 0, &s) == MMS_OK &&
              geom.releaseSnapshot(geom.context, s.handle) == MMS_OK, "acquire part snapshot");
        return s;
    };
    const auto curveSnap = acquire(curveId.c_str());
    const auto gridSnap = acquire("mms.catalog.main.hotspot.timeline.grid");
    const auto rulerSnap = acquire("mms.catalog.main.hotspot.timeline.ruler");
    const auto tracksSnap = acquire("mms.catalog.main.hotspot.timeline.tracks");

    MmsUiCanvasStateV1 st{Header<MmsUiCanvasStateV1>()};
    MmsUiCanvasStateV1 rst{Header<MmsUiCanvasStateV1>()}, tst{Header<MmsUiCanvasStateV1>()};
    Check(f.workspace.queryCanvas(f.workspace.context, &gridSnap.target, gridSnap.geometryRevision, &st) == MMS_OK &&
          st.status == MMS_UI_CANVAS_AVAILABLE && st.contentRevision != 0 && st.region == 0 &&
          f.workspace.queryCanvas(f.workspace.context, &rulerSnap.target, rulerSnap.geometryRevision, &rst) == MMS_OK &&
          rst.status == MMS_UI_CANVAS_AVAILABLE && rst.contentRevision == st.contentRevision &&
          f.workspace.queryCanvas(f.workspace.context, &tracksSnap.target, tracksSnap.geometryRevision, &tst) == MMS_OK &&
          tst.status == MMS_UI_CANVAS_AVAILABLE && tst.contentRevision == st.contentRevision,
          "all three timeline parts report AVAILABLE with matching nonzero contentRevision");

    // Mount all 4 slots simultaneously: curve with reader, grid/ruler/tracks with peer & reader.
    f.frame.paint.target = curveSnap.target;
    f.frame.paint.geometryRevision = curveSnap.geometryRevision;
    f.frame.contentRevision = f.map.revision;
    MmsHandle curveHandle = 0, gridHandle = 0, rulerHandle = 0, tracksHandle = 0;
    const auto dummyCb = [](void*, const MmsUiPointerEventV1*, uint32_t* action) -> MmsResult {
        *action = MMS_UI_INPUT_HANDLED;
        return MMS_OK;
    };
    Check(f.workspace.mountCanvas(f.workspace.context, &f.frame, &f, dummyCb, &curveHandle) == MMS_OK && curveHandle,
          "reader mounts curve canvas");

    MmsUiPaintCommandV1 gridBg{MMS_UI_PAINT_FILL_RECT, 0xff104080u, 0, 0, 100, 80};
    const MmsUiCanvasPartV1 rulerPart{MMS_UI_TIMELINE_PART_PLAYHEAD, 0, {20, 10}, 15, 0, 25, 20};
    const MmsUiCanvasPartV1 gridParts[3]{
        {MMS_UI_TIMELINE_PART_GRID_PLAYHEAD, 0, {20, 40}, 18, 0, 22, 80},
        {MMS_UI_TIMELINE_PART_ANCHOR_KEY, 0, {50, 30}, 45, 25, 55, 35},
        {MMS_UI_TIMELINE_PART_SELECTION_BOX, 0, {50, 30}, 40, 20, 60, 40},
    };
    const MmsUiCanvasPartV1 dupGridParts[2]{gridParts[0], gridParts[0]};
    const MmsUiCanvasPartV1 trackPart{MMS_UI_TIMELINE_PART_ACTIVE_TRACK, 0, {50, 16}, 0, 8, 100, 24};
    MmsUiCanvasFrameV1 gridFrame{Header<MmsUiCanvasFrameV1>(),
        {Header<MmsUiPaintListV1>(), gridSnap.target, gridSnap.geometryRevision, &gridBg, 1, 0},
        st.contentRevision, &f.first, 1, 0};
    Check(f.peer.mountCanvas(f.peer.context, &gridFrame, &f, dummyCb, &gridHandle) == MMS_E_ARGUMENT && !gridHandle,
          "timeline grid rejects curve part ID");
    gridFrame.parts = &rulerPart;
    Check(f.peer.mountCanvas(f.peer.context, &gridFrame, &f, dummyCb, &gridHandle) == MMS_E_ARGUMENT && !gridHandle,
          "timeline grid rejects ruler part ID");
    gridFrame.parts = dupGridParts; gridFrame.partCount = 2;
    Check(f.peer.mountCanvas(f.peer.context, &gridFrame, &f, dummyCb, &gridHandle) == MMS_E_ARGUMENT && !gridHandle,
          "timeline grid rejects duplicate part IDs");
    gridFrame.parts = gridParts; gridFrame.partCount = 3;
    Check(f.peer.mountCanvas(f.peer.context, &gridFrame, &f, dummyCb, &gridHandle) == MMS_OK && gridHandle,
          "peer mounts timeline grid with 3 semantic parts simultaneously with curve canvas");

    MmsUiPaintCommandV1 rulerBg{MMS_UI_PAINT_FILL_RECT, 0xff205090u, 0, 0, 100, 20};
    MmsUiCanvasFrameV1 rulerFrame{Header<MmsUiCanvasFrameV1>(),
        {Header<MmsUiPaintListV1>(), rulerSnap.target, rulerSnap.geometryRevision, &rulerBg, 1, 0},
        rst.contentRevision, &trackPart, 1, 0};
    Check(f.workspace.mountCanvas(f.workspace.context, &rulerFrame, &f, dummyCb, &rulerHandle) == MMS_E_ARGUMENT && !rulerHandle,
          "timeline ruler rejects tracks part ID");
    rulerFrame.parts = &rulerPart; rulerFrame.partCount = 1;
    Check(f.workspace.mountCanvas(f.workspace.context, &rulerFrame, &f, dummyCb, &rulerHandle) == MMS_OK && rulerHandle,
          "reader mounts timeline ruler with playhead part simultaneously");

    MmsUiPaintCommandV1 tracksBg{MMS_UI_PAINT_FILL_RECT, 0xff3060a0u, 0, 0, 100, 80};
    MmsUiCanvasFrameV1 tracksFrame{Header<MmsUiCanvasFrameV1>(),
        {Header<MmsUiPaintListV1>(), tracksSnap.target, tracksSnap.geometryRevision, &tracksBg, 1, 0},
        tst.contentRevision, &gridParts[0], 1, 0};
    Check(f.peer.mountCanvas(f.peer.context, &tracksFrame, &f, dummyCb, &tracksHandle) == MMS_E_ARGUMENT && !tracksHandle,
          "timeline tracks reject grid part ID");
    tracksFrame.parts = &trackPart; tracksFrame.partCount = 1;
    Check(f.peer.mountCanvas(f.peer.context, &tracksFrame, &f, dummyCb, &tracksHandle) == MMS_OK && tracksHandle,
          "peer mounts timeline tracks with active-track part simultaneously (all 4 slots active)");

    MmsUiCanvasStateV1 qPeer{Header<MmsUiCanvasStateV1>()}, qReader{Header<MmsUiCanvasStateV1>()};
    Check(f.peer.queryCanvas(f.peer.context, &gridSnap.target, gridSnap.geometryRevision, &qPeer) == MMS_OK &&
          qPeer.status == MMS_UI_CANVAS_OWNED && qPeer.region == gridHandle &&
          f.workspace.queryCanvas(f.workspace.context, &gridSnap.target, gridSnap.geometryRevision, &qReader) == MMS_OK &&
          qReader.status == MMS_UI_CANVAS_OCCUPIED && qReader.region == 0 &&
          f.workspace.queryCanvas(f.workspace.context, &rulerSnap.target, rulerSnap.geometryRevision, &qReader) == MMS_OK &&
          qReader.status == MMS_UI_CANVAS_OWNED && qReader.region == rulerHandle &&
          f.peer.queryCanvas(f.peer.context, &tracksSnap.target, tracksSnap.geometryRevision, &qPeer) == MMS_OK &&
          qPeer.status == MMS_UI_CANVAS_OWNED && qPeer.region == tracksHandle,
          "all three timeline parts report accurate OWNED/OCCUPIED states");

    MmsUiCanvasMapV1 gmap{Header<MmsUiCanvasMapV1>()}, rmap{Header<MmsUiCanvasMapV1>()}, tmap{Header<MmsUiCanvasMapV1>()};
    MmsUiCanvasPartV1 outPart{};
    const MmsUiGeometryPointV1 hitPlayhead{20, 40}, hitOverlap{50, 30}, hitMiss{5, 5}, hitRuler{20, 10}, hitTrack{50, 16};
    Check(f.observer.readMap(f.observer.context, &gridSnap.target, gridSnap.geometryRevision, st.contentRevision, &gmap) == MMS_OK &&
          gmap.partCount == 3 &&
          f.observer.readMap(f.observer.context, &rulerSnap.target, rulerSnap.geometryRevision, rst.contentRevision, &rmap) == MMS_OK &&
          rmap.partCount == 1 &&
          f.observer.readMap(f.observer.context, &tracksSnap.target, tracksSnap.geometryRevision, tst.contentRevision, &tmap) == MMS_OK &&
          tmap.partCount == 1 &&
          f.observer.locate(f.observer.context, &gmap, MMS_UI_TIMELINE_PART_GRID_PLAYHEAD, &outPart) == MMS_OK &&
          outPart.id == MMS_UI_TIMELINE_PART_GRID_PLAYHEAD &&
          f.observer.locate(f.observer.context, &gmap, MMS_UI_TIMELINE_PART_DRAG_PREVIEW, &outPart) == MMS_E_NOT_FOUND &&
          f.observer.locate(f.observer.context, &gmap, MMS_UI_TIMELINE_PART_PLAYHEAD, &outPart) == MMS_E_ARGUMENT &&
          f.observer.hitTest(f.observer.context, &gmap, &hitPlayhead, &outPart) == MMS_OK &&
          outPart.id == MMS_UI_TIMELINE_PART_GRID_PLAYHEAD &&
          f.observer.hitTest(f.observer.context, &gmap, &hitOverlap, &outPart) == MMS_E_CONFLICT &&
          f.observer.hitTest(f.observer.context, &gmap, &hitMiss, &outPart) == MMS_E_NOT_FOUND &&
          f.observer.hitTest(f.observer.context, &rmap, &hitRuler, &outPart) == MMS_OK &&
          outPart.id == MMS_UI_TIMELINE_PART_PLAYHEAD &&
          f.observer.hitTest(f.observer.context, &tmap, &hitTrack, &outPart) == MMS_OK &&
          outPart.id == MMS_UI_TIMELINE_PART_ACTIVE_TRACK,
          "observer reads, locates and hit-tests semantic parts on all three timeline canvases");
    gridFrame.parts = nullptr; gridFrame.partCount = 0;
    Check(f.peer.presentCanvas(f.peer.context, gridHandle, &gridFrame) == MMS_OK &&
          f.observer.readMap(f.observer.context, &gridSnap.target, gridSnap.geometryRevision, st.contentRevision, &gmap) == MMS_OK &&
          gmap.partCount == 0,
          "presenting zero parts clears timeline semantic map");

    // Scroll invalidates all three timeline slots; curve canvas stays mounted.
    const uint64_t oldRev = st.contentRevision;
    ++scrollRev;
    f.router.Validate();
    Check(f.peer.queryCanvas(f.peer.context, &gridSnap.target, gridSnap.geometryRevision, &st) == MMS_OK &&
          st.status == MMS_UI_CANVAS_AVAILABLE && st.contentRevision != oldRev &&
          f.workspace.queryCanvas(f.workspace.context, &rulerSnap.target, rulerSnap.geometryRevision, &rst) == MMS_OK &&
          rst.status == MMS_UI_CANVAS_AVAILABLE && rst.contentRevision != oldRev &&
          f.peer.queryCanvas(f.peer.context, &tracksSnap.target, tracksSnap.geometryRevision, &tst) == MMS_OK &&
          tst.status == MMS_UI_CANVAS_AVAILABLE && tst.contentRevision != oldRev &&
          f.workspace.queryCanvas(f.workspace.context, &curveSnap.target, curveSnap.geometryRevision, &qReader) == MMS_OK &&
          qReader.status == MMS_UI_CANVAS_OWNED && qReader.region == curveHandle,
          "scrolling retires all three timeline canvases without disturbing the curve canvas");
    Check(f.workspace.releaseCanvas(f.workspace.context, curveHandle) == MMS_OK, "release curve canvas");
}

void WorkspaceRegionLeaseContracts() {
    WorkspaceFixture f;
    uint32_t hostMask = 0, calls = 0;
    bool failHost = false;
    f.router.SetWorkspaceRegionHandler([&](uint32_t mask) -> MmsResult {
        ++calls;
        if (failHost) return MMS_E_FAILED;
        hostMask = mask;
        return MMS_OK;
    });
    uint32_t sup = 0, hid = 0, own = 0;
    Check(f.workspace.queryRegions(f.workspace.context, &sup, &hid, &own) == MMS_OK &&
          sup == (MMS_UI_WORKSPACE_REGION_SIDEBAR | MMS_UI_WORKSPACE_REGION_BOTTOM) && hid == 0 && own == 0,
          "initial queryRegions reports SIDEBAR and BOTTOM supported and nothing hidden");
    Check(f.workspace.queryRegions(f.workspace.context, nullptr, nullptr, nullptr) == MMS_E_ARGUMENT,
          "queryRegions rejects all-null outputs");
    MmsHandle lease = 0, second = 0;
    Check(f.workspace.acquireRegion(f.workspace.context, 0, &lease) == MMS_E_ARGUMENT &&
          f.workspace.acquireRegion(f.workspace.context, 3, &lease) == MMS_E_ARGUMENT &&
          f.workspace.acquireRegion(f.workspace.context, 8, &lease) == MMS_E_ARGUMENT &&
          f.workspace.acquireRegion(f.workspace.context, MMS_UI_WORKSPACE_REGION_BOTTOM, nullptr) == MMS_E_ARGUMENT,
          "acquireRegion rejects invalid, multi-bit, or null-out calls");
    MmsHandle sideLease = 0;
    Check(f.workspace.acquireRegion(f.workspace.context, MMS_UI_WORKSPACE_REGION_SIDEBAR, &sideLease) == MMS_OK &&
          sideLease != 0 && hostMask == MMS_UI_WORKSPACE_REGION_SIDEBAR,
          "acquireRegion(SIDEBAR) succeeds and invokes host");
    Check(f.workspace.releaseRegion(f.workspace.context, sideLease) == MMS_OK && hostMask == 0,
          "releaseRegion(SIDEBAR) restores mask");
    failHost = true;
    Check(f.workspace.acquireRegion(f.workspace.context, MMS_UI_WORKSPACE_REGION_BOTTOM, &lease) == MMS_E_FAILED && !lease,
          "host rejection rolls back region lease");
    failHost = false;
    Check(f.workspace.acquireRegion(f.workspace.context, MMS_UI_WORKSPACE_REGION_BOTTOM, &lease) == MMS_OK &&
          lease != 0 && hostMask == MMS_UI_WORKSPACE_REGION_BOTTOM,
          "acquireRegion(BOTTOM) succeeds and invokes host");
    Check(f.workspace.acquireRegion(f.workspace.context, MMS_UI_WORKSPACE_REGION_BOTTOM, &second) == MMS_E_CONFLICT &&
          f.peer.acquireRegion(f.peer.context, MMS_UI_WORKSPACE_REGION_BOTTOM, &second) == MMS_E_CONFLICT,
          "region lease is exclusive across self and peers");
    Check(f.peer.queryRegions(f.peer.context, &sup, &hid, &own) == MMS_OK &&
          hid == MMS_UI_WORKSPACE_REGION_BOTTOM && own == 0,
          "peer sees hidden mask without owning it");
    Check(f.peer.releaseRegion(f.peer.context, lease) == MMS_E_ARGUMENT &&
          f.workspace.releaseRegion(f.workspace.context, 0) == MMS_E_ARGUMENT &&
          f.workspace.releaseRegion(f.workspace.context, lease + 999) == MMS_E_NOT_FOUND,
          "releaseRegion validates ownership and handle");
    // Auto-release on SetWorkspaceEnabled(false).
    f.router.SetWorkspaceEnabled(false);
    Check(hostMask == 0 && f.workspace.queryRegions(f.workspace.context, &sup, &hid, &own) == MMS_OK &&
          sup == 0 && hid == 0 && own == 0 &&
          f.workspace.acquireRegion(f.workspace.context, MMS_UI_WORKSPACE_REGION_BOTTOM, &lease) == MMS_E_UNSUPPORTED,
          "disabling workspace releases and restores all region leases");
    f.router.SetWorkspaceEnabled(true);
    // Auto-release on Retire(client): peer's SIDEBAR stays hidden when reader retires.
    MmsHandle peerSide = 0;
    Check(f.workspace.acquireRegion(f.workspace.context, MMS_UI_WORKSPACE_REGION_BOTTOM, &lease) == MMS_OK &&
          f.peer.acquireRegion(f.peer.context, MMS_UI_WORKSPACE_REGION_SIDEBAR, &peerSide) == MMS_OK &&
          hostMask == (MMS_UI_WORKSPACE_REGION_SIDEBAR | MMS_UI_WORKSPACE_REGION_BOTTOM),
          "reacquire BOTTOM and SIDEBAR simultaneously across two clients");
    f.router.Retire(f.reader);
    Check(hostMask == MMS_UI_WORKSPACE_REGION_SIDEBAR &&
          f.peer.queryRegions(f.peer.context, &sup, &hid, &own) == MMS_OK &&
          hid == MMS_UI_WORKSPACE_REGION_SIDEBAR && own == MMS_UI_WORKSPACE_REGION_SIDEBAR,
          "retiring reader releases only its BOTTOM lease and keeps peer SIDEBAR lease");
    Check(f.peer.releaseRegion(f.peer.context, peerSide) == MMS_OK && hostMask == 0,
          "peer releases SIDEBAR lease cleanly");
    // Verify MMS_UI_GEOMETRY_SCREEN_PX round-trip.
    const auto geom = f.registry.Catalog().GeometryApi(f.sameNameReader);
    MmsUiGeometrySnapshotV1 snap{Header<MmsUiGeometrySnapshotV1>()};
    Check(geom.acquire(geom.context, &f.id.target, 0, &snap) == MMS_OK, "acquire curve geometry for SCREEN_PX");
    const MmsUiGeometryPointV1 local{12.5, 24.0};
    MmsUiGeometryPointV1 screen{}, back{}, clientPx{};
    POINT origin{0, 0};
    Check(ClientToScreen(f.window, &origin) != FALSE &&
          geom.mapPoints(geom.context, snap.handle, MMS_UI_GEOMETRY_LOCAL_DIP, MMS_UI_GEOMETRY_CLIENT_PX, &local, 1, &clientPx) == MMS_OK &&
          geom.mapPoints(geom.context, snap.handle, MMS_UI_GEOMETRY_LOCAL_DIP, MMS_UI_GEOMETRY_SCREEN_PX, &local, 1, &screen) == MMS_OK &&
          std::abs(screen.x - (clientPx.x + origin.x)) < 1e-6 &&
          std::abs(screen.y - (clientPx.y + origin.y)) < 1e-6 &&
          geom.mapPoints(geom.context, snap.handle, MMS_UI_GEOMETRY_SCREEN_PX, MMS_UI_GEOMETRY_LOCAL_DIP, &screen, 1, &back) == MMS_OK &&
          std::abs(back.x - local.x) < 1e-6 && std::abs(back.y - local.y) < 1e-6,
          "MMS_UI_GEOMETRY_SCREEN_PX round-trips accurately with ClientToScreen");
    Check(geom.releaseSnapshot(geom.context, snap.handle) == MMS_OK, "release geometry snapshot");
}

void WorkspaceFloatingWindowContracts() {
    WorkspaceFixture f;
    // Register an owned panel + surface for reader and another for peer.
    const auto makePanel = [&](UiClient& owner, const std::string& surfId, const std::string& elemId) {
        auto surfApi = f.registry.SurfaceApi(owner);
        auto uiApi = f.registry.Api(owner);
        MmsUiSurfaceDescV1 sd{Header<MmsUiSurfaceDescV1>(), S(surfId.c_str()), &owner};
        sd.createView = [](void*, const MmsUiMountV1*, void**, uintptr_t*) { return MMS_OK; };
        sd.resizeView = [](void*, const MmsUiRectV1*, uint32_t) {};
        sd.showView = [](void*, uint32_t) {};
        sd.focusView = [](void*) { return MMS_OK; };
        sd.destroyView = [](void*) {};
        MmsHandle sh = 0, eh = 0;
        Check(surfApi.registerSurface(surfApi.context, &sd, &sh) == MMS_OK, "register test surface");
        MmsUiElementV1 ed{Header<MmsUiElementV1>()};
        ed.id = S(elemId.c_str()); ed.ownerPlugin = S(owner.id.c_str());
        ed.parentId = S("mms.workspace.tabs.extensions");
        ed.label = S("Floating Panel"); ed.surfaceId = S(surfId.c_str());
        ed.kind = MMS_UI_PANEL; ed.capabilities = MMS_UI_HIDE | MMS_UI_RESIZE;
        Check(uiApi.registerElement(uiApi.context, &ed, &eh) == MMS_OK, "register test panel element");
    };
    const std::string rSurf = f.reader.id + ".float.surf1", rPanel = f.reader.id + ".float.panel1";
    const std::string pSurf = f.sameNameReader.id + ".float.surf2", pPanel = f.sameNameReader.id + ".float.panel2";
    makePanel(f.reader, rSurf, rPanel);
    makePanel(f.sameNameReader, pSurf, pPanel);

    // Without host handler, openFloatingWindow returns MMS_E_UNSUPPORTED.
    MmsUiFloatingWindowDescV1 desc{Header<MmsUiFloatingWindowDescV1>(), S(rPanel.c_str()),
        S("My Float"), -320, -180, 300, 200, MMS_UI_FLOATING_RESIZABLE | MMS_UI_FLOATING_PER_MONITOR_DPI, 0};
    MmsHandle win = 0;
    Check(f.workspace.openFloatingWindow(f.workspace.context, &desc, &win) == MMS_E_UNSUPPORTED && !win,
          "openFloatingWindow returns UNSUPPORTED without host");

    struct FakeWin {
        std::string id;
        int32_t x = 0, y = 0;
        uint32_t w = 0, h = 0, dpi = 144, flags = 0;
        uint64_t rev = 1;
    };
    std::map<MmsHandle, FakeWin> live;
    bool failOpen = false;
    WorkspaceFloatingHost host;
    host.open = [&](MmsHandle h, const std::string& id, const std::string&,
                    int32_t x, int32_t y, uint32_t w, uint32_t hgt, uint32_t flags) -> MmsResult {
        if (failOpen) return MMS_E_FAILED;
        live.emplace(h, FakeWin{id, x, y, w, hgt, 144,
            ((flags & MMS_UI_FLOATING_HIDDEN) ? 0u : MMS_UI_FLOATING_STATE_VISIBLE) |
            ((flags & MMS_UI_FLOATING_PER_MONITOR_DPI) ? MMS_UI_FLOATING_STATE_PER_MONITOR_V2 : 0u), 1});
        return MMS_OK;
    };
    host.close = [&](MmsHandle h) -> MmsResult { return live.erase(h) ? MMS_OK : MMS_E_NOT_FOUND; };
    host.setBounds = [&](MmsHandle h, int32_t x, int32_t y, uint32_t w, uint32_t hgt, uint32_t flags) -> MmsResult {
        auto it = live.find(h); if (it == live.end()) return MMS_E_NOT_FOUND;
        if (flags & MMS_UI_FLOATING_BOUNDS_POS) { it->second.x = x; it->second.y = y; }
        if (flags & MMS_UI_FLOATING_BOUNDS_SIZE) { it->second.w = w; it->second.h = hgt; }
        ++it->second.rev;
        return MMS_OK;
    };
    host.query = [&](MmsHandle h, MmsUiFloatingWindowStateV1& out) -> MmsResult {
        auto it = live.find(h); if (it == live.end()) return MMS_E_NOT_FOUND;
        out.x = it->second.x; out.y = it->second.y;
        out.width = it->second.w; out.height = it->second.h;
        out.dpi = it->second.dpi; out.flags = it->second.flags;
        out.geometryRevision = it->second.rev;
        return MMS_OK;
    };
    f.router.SetWorkspaceFloatingHost(std::move(host));

    // Argument & ownership validation.
    auto bad = desc; bad.width = 0;
    Check(f.workspace.openFloatingWindow(f.workspace.context, &bad, &win) == MMS_E_ARGUMENT, "reject zero width");
    bad = desc; bad.flags = 0x8000u;
    Check(f.workspace.openFloatingWindow(f.workspace.context, &bad, &win) == MMS_E_ARGUMENT, "reject unknown flags");
    bad = desc; bad.reserved = 1;
    Check(f.workspace.openFloatingWindow(f.workspace.context, &bad, &win) == MMS_E_ARGUMENT, "reject nonzero reserved");
    bad = desc; bad.elementId = S(pPanel.c_str());
    Check(f.workspace.openFloatingWindow(f.workspace.context, &bad, &win) == MMS_E_ARGUMENT, "reject peer-owned panel");
    bad = desc; bad.elementId = S("no.such.panel");
    Check(f.workspace.openFloatingWindow(f.workspace.context, &bad, &win) == MMS_E_NOT_FOUND, "reject missing panel");
    failOpen = true;
    Check(f.workspace.openFloatingWindow(f.workspace.context, &desc, &win) == MMS_E_FAILED && !win && live.empty(),
          "host open failure rolls back floating lease");
    failOpen = false;

    // Open, query, conflict, bounds update, peer isolation, close.
    Check(f.workspace.openFloatingWindow(f.workspace.context, &desc, &win) == MMS_OK && win != 0 && live.size() == 1,
          "openFloatingWindow succeeds");
    MmsHandle dup = 0;
    Check(f.workspace.openFloatingWindow(f.workspace.context, &desc, &dup) == MMS_E_CONFLICT && !dup,
          "same panel cannot open two floating windows");
    MmsUiFloatingWindowStateV1 st{Header<MmsUiFloatingWindowStateV1>()};
    Check(f.workspace.queryFloatingWindow(f.workspace.context, win, &st) == MMS_OK &&
          st.x == -320 && st.y == -180 && st.width == 300 && st.height == 200 && st.dpi == 144 &&
          (st.flags & MMS_UI_FLOATING_STATE_VISIBLE) && (st.flags & MMS_UI_FLOATING_STATE_PER_MONITOR_V2) &&
          st.geometryRevision == 1, "queryFloatingWindow reports negative screen coords and PMv2 state");
    Check(f.peer.queryFloatingWindow(f.peer.context, win, &st) == MMS_E_ARGUMENT &&
          f.peer.setFloatingBounds(f.peer.context, win, 0, 0, 100, 100, MMS_UI_FLOATING_BOUNDS_POS) == MMS_E_ARGUMENT &&
          f.peer.closeFloatingWindow(f.peer.context, win) == MMS_E_ARGUMENT,
          "peer cannot query, move, or close reader floating window");
    Check(f.workspace.setFloatingBounds(f.workspace.context, win, -100, -50, 420, 260,
          MMS_UI_FLOATING_BOUNDS_POS | MMS_UI_FLOATING_BOUNDS_SIZE) == MMS_OK &&
          f.workspace.queryFloatingWindow(f.workspace.context, win, &st) == MMS_OK &&
          st.x == -100 && st.y == -50 && st.width == 420 && st.height == 260 && st.geometryRevision == 2,
          "setFloatingBounds updates position, size, and revision");
    Check(f.workspace.setFloatingBounds(f.workspace.context, win, 0, 0, 0, 100, MMS_UI_FLOATING_BOUNDS_SIZE) == MMS_E_ARGUMENT,
          "setFloatingBounds rejects zero size");

    // External close notification cleans lease.
    live.erase(win);
    f.router.NotifyFloatingWindowClosed(win);
    Check(f.workspace.queryFloatingWindow(f.workspace.context, win, &st) == MMS_E_NOT_FOUND,
          "NotifyFloatingWindowClosed retires lease");

    // Reopen for both reader and peer; verify SetWorkspaceEnabled(false) and Retire(client).
    MmsHandle peerWin = 0;
    auto peerDesc = desc; peerDesc.elementId = S(pPanel.c_str());
    Check(f.workspace.openFloatingWindow(f.workspace.context, &desc, &win) == MMS_OK &&
          f.peer.openFloatingWindow(f.peer.context, &peerDesc, &peerWin) == MMS_OK && live.size() == 2,
          "reader and peer open independent floating windows");
    f.router.Retire(f.reader);
    Check(live.size() == 1 && live.count(peerWin) == 1 &&
          f.peer.queryFloatingWindow(f.peer.context, peerWin, &st) == MMS_OK,
          "Retire(reader) closes only reader floating window");
    f.router.SetWorkspaceEnabled(false);
    Check(live.empty() && f.peer.queryFloatingWindow(f.peer.context, peerWin, &st) == MMS_E_NOT_FOUND,
          "SetWorkspaceEnabled(false) closes remaining floating windows");
}

void WorkspacePresetContracts() {
    WorkspaceFixture f;
    auto surfApi = f.registry.SurfaceApi(f.reader);
    auto uiApi = f.registry.Api(f.reader);
    const std::string surfId = f.reader.id + ".preset.surf";
    const std::string elemId = f.reader.id + ".preset.panel";
    MmsUiSurfaceDescV1 sd{Header<MmsUiSurfaceDescV1>(), S(surfId.c_str()), &f.reader};
    sd.createView = [](void*, const MmsUiMountV1*, void**, uintptr_t*) { return MMS_OK; };
    sd.resizeView = [](void*, const MmsUiRectV1*, uint32_t) {};
    sd.showView = [](void*, uint32_t) {};
    sd.focusView = [](void*) { return MMS_OK; };
    sd.destroyView = [](void*) {};
    MmsHandle sh = 0, eh = 0;
    Check(surfApi.registerSurface(surfApi.context, &sd, &sh) == MMS_OK, "register preset surface");
    const auto registerPanel = [&]() {
        MmsUiElementV1 ed{Header<MmsUiElementV1>()};
        ed.id = S(elemId.c_str()); ed.ownerPlugin = S(f.reader.id.c_str());
        ed.parentId = S("mms.workspace.tabs.extensions");
        ed.label = S("Preset Panel"); ed.surfaceId = S(surfId.c_str());
        ed.kind = MMS_UI_PANEL; ed.capabilities = MMS_UI_HIDE | MMS_UI_RESIZE | MMS_UI_DOCK;
        Check(uiApi.registerElement(uiApi.context, &ed, &eh) == MMS_OK, "register preset panel");
    };
    registerPanel();

    // Apply dock & size via standard layout transaction.
    auto setDockAndSize = [&](uint32_t edge, uint32_t order, float weight, float w, float h) {
        const auto gen = f.registry.elements.at(elemId).desc.generation;
        MmsHandle tx = 0;
        Check(uiApi.beginLayout(uiApi.context, f.registry.Revision(), &tx) == MMS_OK, "begin layout");
        MmsLayoutOpV1 dockOp{Header<MmsLayoutOpV1>(), MMS_LAYOUT_DOCK, 0, S(elemId.c_str()), {}, {}, gen};
        dockOp.value.dock = {edge, order, weight};
        MmsLayoutOpV1 sizeOp{Header<MmsLayoutOpV1>(), MMS_LAYOUT_SIZE, 0, S(elemId.c_str()), {}, {}, gen};
        sizeOp.value.size = {w, h};
        Check(uiApi.applyLayout(uiApi.context, tx, &dockOp) == MMS_OK &&
              uiApi.applyLayout(uiApi.context, tx, &sizeOp) == MMS_OK &&
              uiApi.commitLayout(uiApi.context, tx) == MMS_OK, "commit dock & size");
    };
    setDockAndSize(MMS_DOCK_RIGHT, 2u, 0.35f, 340.0f, 220.0f);

    // Save preset, validate list/query/buffer-too-small, export JSON.
    Check(f.workspace.savePreset(f.workspace.context, S("")) == MMS_E_ARGUMENT &&
          f.workspace.savePreset(f.workspace.context, S("bad\nname")) == MMS_E_ARGUMENT,
          "reject invalid preset names");
    Check(f.workspace.savePreset(f.workspace.context, S("Anim")) == MMS_OK, "save Anim preset");
    uint32_t count = 99;
    Check(f.workspace.listPresets(f.workspace.context, nullptr, 0, &count) == MMS_OK && count == 1,
          "listPresets reports count=1");
    MmsUiWorkspacePresetInfoV1 info[2]{};
    Check(f.workspace.listPresets(f.workspace.context, info, 1, &count) == MMS_OK && count == 1 &&
          std::string(info[0].name, info[0].nameBytes) == "Anim" && info[0].revision >= 1,
          "listPresets returns saved Anim metadata");

    uint32_t jsonLen = 0;
    Check(f.workspace.exportPresetJson(f.workspace.context, S("Anim"), nullptr, 0, &jsonLen) == MMS_OK && jsonLen > 10,
          "exportPresetJson reports required length");
    char tiny[4]{};
    Check(f.workspace.exportPresetJson(f.workspace.context, S("Anim"), tiny, 4, &jsonLen) == MMS_E_MEMORY,
          "exportPresetJson returns MMS_E_MEMORY when buffer too small");
    std::string exported(jsonLen, '\0');
    Check(f.workspace.exportPresetJson(f.workspace.context, S("Anim"), exported.data(), jsonLen, &jsonLen) == MMS_OK &&
          exported.find(elemId) != std::string::npos, "exportPresetJson returns full JSON containing panel");

    // Change live dock/size, then applyPreset restores original dock/size.
    setDockAndSize(MMS_DOCK_LEFT, 5u, 0.75f, 500.0f, 400.0f);
    Check(f.registry.elements.at(elemId).dockEdge == MMS_DOCK_LEFT, "live dock changed to LEFT");
    Check(f.workspace.applyPreset(f.workspace.context, S("Anim")) == MMS_OK, "applyPreset restores Anim");
    const auto& restored = f.registry.elements.at(elemId);
    Check(restored.dockEdge == MMS_DOCK_RIGHT && restored.dockOrder == 2u &&
          std::abs(restored.dockWeight - 0.35f) < 1e-5f &&
          std::abs(restored.width - 340.0f) < 1e-5f && std::abs(restored.height - 220.0f) < 1e-5f,
          "applyPreset restored dock edge, order, weight and size");

    // Tombstone round-trip: unregister panel (simulate disabled/unloaded plugin),
    // import JSON into a new preset, apply it while panel is absent, then re-register panel!
    Check(uiApi.unregisterItem(uiApi.context, eh) == MMS_OK, "unregister panel to simulate unloaded plugin");
    Check(f.workspace.importPresetJson(f.workspace.context, S("Bad"), S("{\"schemaVersion\":99,\"elements\":[]}")) == MMS_E_VERSION &&
          f.workspace.importPresetJson(f.workspace.context, S("Bad"), S("not json")) == MMS_E_ARGUMENT,
          "importPresetJson rejects invalid schema or malformed JSON");
    Check(f.workspace.importPresetJson(f.workspace.context, S("Imported"), S(exported.c_str())) == MMS_OK,
          "importPresetJson validates and stores preset with dormant Tombstone");
    Check(f.workspace.listPresets(f.workspace.context, info, 1, &count) == MMS_E_MEMORY && count == 2,
          "listPresets returns MMS_E_MEMORY when capacity < count");
    Check(f.workspace.applyPreset(f.workspace.context, S("Imported")) == MMS_OK,
          "applyPreset succeeds while panel is unloaded (Tombstone preserved)");
    registerPanel();
    const auto& revived = f.registry.elements.at(elemId);
    Check(revived.dockEdge == MMS_DOCK_RIGHT && revived.dockOrder == 2u &&
          std::abs(revived.dockWeight - 0.35f) < 1e-5f &&
          std::abs(revived.width - 340.0f) < 1e-5f && std::abs(revived.height - 220.0f) < 1e-5f,
          "re-registered panel automatically restored from dormant Tombstone");

    // Delete & disabled workspace enforcement.
    Check(f.workspace.deletePreset(f.workspace.context, S("Anim")) == MMS_OK &&
          f.workspace.deletePreset(f.workspace.context, S("Anim")) == MMS_E_NOT_FOUND &&
          f.workspace.applyPreset(f.workspace.context, S("Anim")) == MMS_E_NOT_FOUND,
          "deletePreset removes preset cleanly");
    f.router.SetWorkspaceEnabled(false);
    Check(f.workspace.savePreset(f.workspace.context, S("Blocked")) == MMS_E_UNSUPPORTED &&
          f.workspace.applyPreset(f.workspace.context, S("Imported")) == MMS_E_UNSUPPORTED &&
          f.workspace.deletePreset(f.workspace.context, S("Imported")) == MMS_E_UNSUPPORTED &&
          f.workspace.importPresetJson(f.workspace.context, S("Blocked"), S(exported.c_str())) == MMS_E_UNSUPPORTED,
          "disabled workspace blocks all preset mutations");
}

void WorkspaceShellContracts() {
    WorkspaceFixture f;
    f.reader.shellAllowed = f.sameNameReader.shellAllowed = true;
    auto shell = f.router.ShellApi(f.reader);
    auto peer = f.router.ShellApi(f.sameNameReader);

    bool hostActive = false, hostHasVp = false;
    uint32_t hostFlags = 0;
    MmsUiShellViewportV1 hostVp{};
    WorkspaceShellHost host;
    host.mainWindow = [&]() { return reinterpret_cast<uintptr_t>(f.window); };
    host.apply = [&](bool active, uint32_t flags, bool hasVp, const MmsUiShellViewportV1& vp) -> MmsResult {
        hostActive = active; hostFlags = flags; hostHasVp = hasVp; hostVp = vp;
        return MMS_OK;
    };
    f.router.SetWorkspaceShellHost(std::move(host));

    struct ShellCb {
        MmsResult activateResult = MMS_OK;
        bool throwOnActivate = false;
        uintptr_t seenMain = 0;
        uint32_t deactivateCount = 0;
        uint32_t lastReason = 0;
    } cb1, cb2;
    const auto makeDesc = [&](const std::string& id, ShellCb& cb, uint32_t flags) {
        MmsUiShellDescV1 d{Header<MmsUiShellDescV1>(), S(id.c_str()), &cb, flags, 0};
        d.onActivate = [](void* u, uintptr_t mw) -> MmsResult {
            auto& s = *static_cast<ShellCb*>(u);
            s.seenMain = mw;
            if (s.throwOnActivate) throw std::runtime_error("shell boom");
            return s.activateResult;
        };
        d.onDeactivate = [](void* u, uint32_t reason) {
            auto& s = *static_cast<ShellCb*>(u);
            ++s.deactivateCount; s.lastReason = reason;
        };
        return d;
    };

    // Validation & registration.
    const std::string id1 = f.reader.id + ".shell.main";
    const std::string id2 = f.sameNameReader.id + ".shell.peer";
    auto d1 = makeDesc(id1, cb1, MMS_UI_SHELL_HIDE_NATIVE_CHROME | MMS_UI_SHELL_CUSTOM_VIEWPORT);
    auto d2 = makeDesc(id2, cb2, MMS_UI_SHELL_HIDE_NATIVE_CHROME);
    MmsHandle s1 = 0, s2 = 0;
    auto bad = d1; bad.id = S("foreign.shell");
    Check(shell.registerShell(shell.context, &bad, &s1) == MMS_E_ARGUMENT, "reject non-namespace shell id");
    bad = d1; bad.flags = 0x80u;
    Check(shell.registerShell(shell.context, &bad, &s1) == MMS_E_ARGUMENT, "reject unknown shell flags");
    Check(shell.registerShell(shell.context, &d1, &s1) == MMS_OK && s1 != 0 &&
          peer.registerShell(peer.context, &d2, &s2) == MMS_OK && s2 != 0,
          "register shells for reader and peer");
    MmsHandle dup = 0;
    Check(shell.registerShell(shell.context, &d1, &dup) == MMS_E_CONFLICT && !dup, "reject duplicate shell id");

    // Failing or throwing onActivate rolls back atomically.
    cb1.activateResult = MMS_E_FAILED;
    Check(shell.activateShell(shell.context, s1) == MMS_E_FAILED && !hostActive,
          "failing onActivate rolls back host shell state");
    cb1.activateResult = MMS_OK;
    cb1.throwOnActivate = true;
    Check(shell.activateShell(shell.context, s1) == MMS_E_FAILED && !hostActive,
          "throwing onActivate rolls back host shell state");
    cb1.throwOnActivate = false;

    // Activate s1, check exclusivity, viewport override, peer isolation, and deactivate.
    Check(shell.activateShell(shell.context, s1) == MMS_OK && hostActive &&
          cb1.seenMain == reinterpret_cast<uintptr_t>(f.window) &&
          hostFlags == (MMS_UI_SHELL_HIDE_NATIVE_CHROME | MMS_UI_SHELL_CUSTOM_VIEWPORT),
          "activateShell succeeds and passes mainWindow");
    Check(peer.activateShell(peer.context, s2) == MMS_E_CONFLICT &&
          shell.unregisterShell(shell.context, s1) == MMS_E_BUSY,
          "active shell is exclusive and cannot be unregistered while active");
    MmsUiShellStateV1 st{Header<MmsUiShellStateV1>()}, peerSt{Header<MmsUiShellStateV1>()};
    Check(shell.queryState(shell.context, &st) == MMS_OK && st.active == 1 && st.enabled == 1 &&
          st.activeShell == s1 && peer.queryState(peer.context, &peerSt) == MMS_OK &&
          peerSt.active == 1 && peerSt.activeShell == 0,
          "queryState hides active handle from non-owner");

    MmsUiShellViewportV1 badVp{Header<MmsUiShellViewportV1>(), 100, 50, 100, 200, MMS_UI_SHELL_VIEWPORT_VISIBLE, 0};
    Check(shell.setViewport(shell.context, s1, &badVp) == MMS_E_ARGUMENT, "reject empty visible viewport");
    MmsUiShellViewportV1 vp{Header<MmsUiShellViewportV1>(), 40, 30, 440, 330,
                            MMS_UI_SHELL_VIEWPORT_VISIBLE | MMS_UI_SHELL_VIEWPORT_EXACT, 0};
    Check(peer.setViewport(peer.context, s1, &vp) == MMS_E_ARGUMENT &&
          shell.setViewport(shell.context, s1, &vp) == MMS_OK && hostHasVp &&
          hostVp.left == 40 && hostVp.right == 440,
          "owner setViewport updates host viewport");
    MmsUiShellViewportV1 hiddenVp{Header<MmsUiShellViewportV1>(), 0, 0, 0, 0, 0, 0};
    Check(shell.setViewport(shell.context, s1, &hiddenVp) == MMS_OK && hostHasVp && hostVp.flags == 0,
          "hidden viewport allows zero rect");

    // Safe-UI / workspace disable deactivates with SAFE_UI reason.
    f.router.SetWorkspaceEnabled(false);
    Check(!hostActive && cb1.deactivateCount == 1 && cb1.lastReason == MMS_UI_SHELL_DEACTIVATE_SAFE_UI &&
          shell.activateShell(shell.context, s1) == MMS_E_UNSUPPORTED,
          "SetWorkspaceEnabled(false) deactivates shell with SAFE_UI and blocks activation");
    f.router.SetWorkspaceEnabled(true);

    // Retire deactivates active shell with STOPPING reason and cleans up registration.
    Check(shell.activateShell(shell.context, s1) == MMS_OK && hostActive, "re-activate shell");
    f.router.Retire(f.reader);
    Check(!hostActive && cb1.deactivateCount == 2 && cb1.lastReason == MMS_UI_SHELL_DEACTIVATE_STOPPING,
          "Retire(reader) deactivates shell with STOPPING");
    Check(peer.activateShell(peer.context, s2) == MMS_OK && hostActive &&
          peer.deactivateShell(peer.context, s2) == MMS_OK && !hostActive &&
          cb2.deactivateCount == 1 && cb2.lastReason == MMS_UI_SHELL_DEACTIVATE_REQUESTED &&
          peer.unregisterShell(peer.context, s2) == MMS_OK,
          "peer can activate, deactivate and unregister after reader retires");
}

void WorkspaceShellPanelHostingContracts() {
    WorkspaceFixture f;
    f.reader.shellAllowed = f.sameNameReader.shellAllowed = true;
    auto shell = f.router.ShellApi(f.reader);
    auto peer = f.router.ShellApi(f.sameNameReader);

    // Register a third-party panel owned by sameNameReader (NOT reader).
    auto surfApi = f.registry.SurfaceApi(f.sameNameReader);
    auto uiApi = f.registry.Api(f.sameNameReader);
    const std::string surfId = f.sameNameReader.id + ".hosted.surf";
    const std::string panelId = f.sameNameReader.id + ".hosted.panel";
    MmsUiSurfaceDescV1 sd{Header<MmsUiSurfaceDescV1>(), S(surfId.c_str()), &f.sameNameReader};
    sd.createView = [](void*, const MmsUiMountV1*, void**, uintptr_t*) { return MMS_OK; };
    sd.resizeView = [](void*, const MmsUiRectV1*, uint32_t) {};
    sd.showView = [](void*, uint32_t) {};
    sd.focusView = [](void*) { return MMS_OK; };
    sd.destroyView = [](void*) {};
    MmsHandle shSurf = 0, ehPanel = 0;
    Check(surfApi.registerSurface(surfApi.context, &sd, &shSurf) == MMS_OK, "register third-party surface");
    MmsUiElementV1 ed{Header<MmsUiElementV1>()};
    ed.id = S(panelId.c_str()); ed.ownerPlugin = S(f.sameNameReader.id.c_str());
    ed.parentId = S("mms.workspace.tabs.extensions");
    ed.label = S("Third-Party Panel"); ed.surfaceId = S(surfId.c_str());
    ed.kind = MMS_UI_PANEL; ed.capabilities = MMS_UI_HIDE | MMS_UI_RESIZE;
    Check(uiApi.registerElement(uiApi.context, &ed, &ehPanel) == MMS_OK, "register third-party panel");

    std::map<std::string, bool> hosted;
    uint32_t unmountAllCalls = 0, focusCalls = 0, lastDpi = 0;
    uintptr_t lastParent = 0;
    WorkspaceShellPanelHost panelHost;
    panelHost.mount = [&](const std::string& id, uintptr_t parent, const MmsUiRectV1&, uint32_t dpi, bool) -> MmsResult {
        hosted[id] = true; lastParent = parent; lastDpi = dpi; return MMS_OK;
    };
    panelHost.unmount = [&](const std::string& id) -> MmsResult {
        return hosted.erase(id) ? MMS_OK : MMS_E_NOT_FOUND;
    };
    panelHost.focus = [&](const std::string& id) -> MmsResult {
        if (!hosted.count(id)) return MMS_E_NOT_FOUND;
        ++focusCalls; return MMS_OK;
    };
    panelHost.unmountAll = [&]() { ++unmountAllCalls; hosted.clear(); };
    panelHost.isHosted = [&](const std::string& id) { return hosted.count(id) != 0; };
    f.router.SetWorkspaceShellPanelHost(std::move(panelHost));

    // Register and activate reader's L3 shell.
    const std::string sId = f.reader.id + ".shell.host";
    MmsUiShellDescV1 desc{Header<MmsUiShellDescV1>(), S(sId.c_str()), nullptr,
                          MMS_UI_SHELL_HIDE_NATIVE_CHROME | MMS_UI_SHELL_CUSTOM_VIEWPORT, 0};
    desc.onActivate = [](void*, uintptr_t) -> MmsResult { return MMS_OK; };
    desc.onDeactivate = [](void*, uint32_t) {};
    MmsHandle s = 0;
    Check(shell.registerShell(shell.context, &desc, &s) == MMS_OK && s != 0, "register hosting shell");

    // Inactive shell cannot list or mount panels.
    uint32_t count = 0;
    Check(shell.listPanels(shell.context, s, nullptr, 0, &count) == MMS_E_NOT_READY,
          "inactive shell cannot listPanels");
    Check(shell.activateShell(shell.context, s) == MMS_OK, "activate hosting shell");

    // Active shell discovers third-party panel via listPanels.
    Check(shell.listPanels(shell.context, s, nullptr, 0, &count) == MMS_OK && count == 1,
          "listPanels discovers third-party panel");
    MmsUiShellPanelInfoV1 pinfo{};
    Check(shell.listPanels(shell.context, s, &pinfo, 1, &count) == MMS_OK && count == 1 &&
          std::string(pinfo.id, pinfo.idBytes) == panelId &&
          std::string(pinfo.ownerPlugin, pinfo.ownerBytes) == f.sameNameReader.id &&
          (pinfo.flags & MMS_UI_SHELL_PANEL_HOSTED) == 0 &&
          (pinfo.flags & MMS_UI_SHELL_PANEL_VISIBLE) != 0,
          "listPanels reports third-party panel id, owner and unhosted state");

    // Non-owner peer cannot mount or list using reader's active shell handle.
    const MmsUiRectV1 bounds{0, 0, 260, 180};
    Check(peer.listPanels(peer.context, s, nullptr, 0, &count) == MMS_E_ARGUMENT &&
          peer.mountPanel(peer.context, s, S(panelId.c_str()), 0x1234, &bounds, 144, 1) == MMS_E_ARGUMENT,
          "non-owner peer rejected for active shell handle");

    // Mount third-party panel into shell container, verify HOSTED flag, focus, and unmount.
    Check(shell.mountPanel(shell.context, s, S(panelId.c_str()), 0x5678, &bounds, 144, 1) == MMS_OK &&
          lastParent == 0x5678 && lastDpi == 144 && hosted.count(panelId) == 1,
          "active shell mounts third-party panel");
    Check(shell.listPanels(shell.context, s, &pinfo, 1, &count) == MMS_OK &&
          (pinfo.flags & MMS_UI_SHELL_PANEL_HOSTED) != 0,
          "listPanels reports HOSTED flag after mountPanel");
    Check(shell.focusPanel(shell.context, s, S(panelId.c_str())) == MMS_OK && focusCalls == 1,
          "focusPanel delegates for hosted panel");
    Check(shell.unmountPanel(shell.context, s, S(panelId.c_str())) == MMS_OK && hosted.empty() &&
          shell.unmountPanel(shell.context, s, S(panelId.c_str())) == MMS_E_NOT_FOUND,
          "unmountPanel detaches panel cleanly");

    // Re-mount, then disable workspace -> automatic unmountAll fallback!
    Check(shell.mountPanel(shell.context, s, S(panelId.c_str()), 0x5678, &bounds, 96, 1) == MMS_OK &&
          hosted.count(panelId) == 1, "re-mount panel before safe-ui fallback");
    f.router.SetWorkspaceEnabled(false);
    Check(hosted.empty() && unmountAllCalls == 1,
          "SetWorkspaceEnabled(false) automatically unmounts all shell-hosted panels");

    // Round 17A: custom WM_NCHITTEST allowlist/exception fallback & viewport input arbitration.
    f.router.SetWorkspaceEnabled(true);
    {
        const std::string ncId = f.reader.id + ".shell.nchit";
        MmsUiShellDescV1 badNc{Header<MmsUiShellDescV1>(), S(ncId.c_str()), nullptr,
                               MMS_UI_SHELL_CUSTOM_NCHITTEST, 0};
        badNc.onActivate = [](void*, uintptr_t) -> MmsResult { return MMS_OK; };
        badNc.onDeactivate = [](void*, uint32_t) {};
        MmsHandle badH = 0;
        Check(shell.registerShell(shell.context, &badNc, &badH) == MMS_E_ARGUMENT && !badH,
              "MMS_UI_SHELL_CUSTOM_NCHITTEST requires non-null onNcHitTest");
        badNc.flags = MMS_UI_SHELL_VIEWPORT_INPUT_POLICY;
        Check(shell.registerShell(shell.context, &badNc, &badH) == MMS_E_ARGUMENT && !badH,
              "MMS_UI_SHELL_VIEWPORT_INPUT_POLICY requires non-null onViewportInput");

        MmsUiShellDescV1 ncDesc{Header<MmsUiShellDescV1>(), S(ncId.c_str()), nullptr,
                                MMS_UI_SHELL_CUSTOM_VIEWPORT | MMS_UI_SHELL_CUSTOM_NCHITTEST |
                                MMS_UI_SHELL_VIEWPORT_INPUT_POLICY, 0};
        ncDesc.onActivate = [](void*, uintptr_t) -> MmsResult { return MMS_OK; };
        ncDesc.onDeactivate = [](void*, uint32_t) {};
        ncDesc.onNcHitTest = [](void*, int32_t sx, int32_t sy) -> int32_t {
            if (sx == 10 && sy == 20) return MMS_UI_NCHIT_CAPTION;
            if (sx == 30 && sy == 40) return MMS_UI_NCHIT_BOTTOMRIGHT;
            if (sx == 50 && sy == 60) return 999; // disallowed value
            if (sx == 70 && sy == 80) throw std::runtime_error("nc hit fault");
            return MMS_UI_NCHIT_DEFAULT;
        };
        ncDesc.onViewportInput = [](void*, uint32_t msg, int32_t cx, int32_t cy, uint32_t) -> uint32_t {
            if (cx == 999 && cy == 999) throw std::runtime_error("vp input fault");
            return (msg == WM_LBUTTONDOWN && cx < 200) ? MMS_UI_SHELL_INPUT_CONSUME
                                                       : MMS_UI_SHELL_INPUT_PASS_THROUGH;
        };
        MmsHandle ncShell = 0;
        Check(shell.registerShell(shell.context, &ncDesc, &ncShell) == MMS_OK && ncShell != 0,
              "register shell with custom WM_NCHITTEST and viewport input policy");
        int32_t hit = 0;
        Check(!f.router.ShellNcHitTest(10, 20, hit), "inactive shell does not intercept WM_NCHITTEST");
        Check(shell.activateShell(shell.context, ncShell) == MMS_OK, "activate nc/input shell");
        Check(f.router.ShellNcHitTest(10, 20, hit) && hit == MMS_UI_NCHIT_CAPTION &&
              f.router.ShellNcHitTest(30, 40, hit) && hit == MMS_UI_NCHIT_BOTTOMRIGHT &&
              !f.router.ShellNcHitTest(50, 60, hit) && !f.router.ShellNcHitTest(70, 80, hit) &&
              !f.router.ShellNcHitTest(0, 0, hit),
              "WM_NCHITTEST honors allowlisted HT* and safely falls back on invalid/throwing/default");
        Check(f.router.ShellViewportInputConsumed(WM_LBUTTONDOWN, 120, 100, 0) &&
              !f.router.ShellViewportInputConsumed(WM_LBUTTONDOWN, 300, 100, 0) &&
              !f.router.ShellViewportInputConsumed(WM_LBUTTONDOWN, 999, 999, 0),
              "onViewportInput arbitrates consume/pass-through and falls back on exception");
        const MmsUiShellViewportV1 blockedVp{Header<MmsUiShellViewportV1>(), 80, 60, 560, 380,
            MMS_UI_SHELL_VIEWPORT_VISIBLE | MMS_UI_SHELL_VIEWPORT_EXACT | MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED, 0};
        Check(shell.setViewport(shell.context, ncShell, &blockedVp) == MMS_OK &&
              f.router.ShellViewportInputConsumed(WM_LBUTTONDOWN, 300, 100, 0),
              "MMS_UI_SHELL_VIEWPORT_INPUT_BLOCKED declaratively blocks viewport input");
        Check(shell.deactivateShell(shell.context, ncShell) == MMS_OK &&
              !f.router.ShellNcHitTest(10, 20, hit) &&
              !f.router.ShellViewportInputConsumed(WM_LBUTTONDOWN, 120, 100, 0) &&
              shell.unregisterShell(shell.context, ncShell) == MMS_OK,
              "deactivated shell stops intercepting WM_NCHITTEST and viewport input");
    }
}
