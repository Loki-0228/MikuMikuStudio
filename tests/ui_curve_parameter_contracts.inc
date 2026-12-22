// No native plot, hit region or captured pointer supplies authority here.
// Exercise the actual UI command dispatcher and an isolated semantic source.
struct CurveParameterFixture : Fixture {
    using Snapshot = MmsUiCurveParametersV1;
    using Point = MmsUiGeometryPointV1;
    UiInputRouter& router = registry.Input();
    UiClient peer{&registry, owner.id};
    const MmsUiCurveEditApiV1 edit = router.CurveEditApi(owner), other = router.CurveEditApi(peer);
    Snapshot baseline{Header<Snapshot>()};
    const Point request{26.125, 3.125};
    unsigned attempts = 0, writes = 0;
    unsigned acquisitions = 0, validations = 0;
    uint64_t scene = 11, revision = 17;
    uint32_t flags = MMS_UI_CURVE_EDITABLE | MMS_UI_CURVE_CONTROLS;
    bool commandAllowed = true, rate = false, linked = false, badPreview = false, publishing = false;
    bool reenter = false, replaceDuringRead = false, changePreview = false;
    MmsResult readResult = MMS_OK, previewResult = MMS_OK, commitResult = MMS_OK;
    std::function<MmsResult()> commandBody;

    CurveParameterFixture() : Fixture(false) {
        owner.inputActive = peer.inputActive = true;
        owner.curveEditAllowed = peer.curveEditAllowed = true;
        owner.curveParametersAllowed = peer.curveParametersAllowed = true;
        router.SetCurveCommandGate([this] { return commandAllowed; });
        router.SetCurveParameters(
            [this](Snapshot& out, CurveRead mode) -> MmsResult {
                if (mode == CurveRead::Selection) ++acquisitions;
                else ++validations;
                Check(SameBytes(out.h, Header<Snapshot>()) && out.projectEpoch == refresh.ProjectEpoch(),
                      "router supplies the semantic snapshot header and project epoch");
                if (reenter) {
                    reenter = false;
                    auto nested = OutputMarker<Snapshot>();
                    const auto original = nested;
                    Check(edit.readParameters(edit.context, &nested) == MMS_E_BUSY && SameBytes(nested, original) &&
                          Apply() == MMS_E_BUSY, "source acquisition cannot reenter itself or borrow the active command");
                }
                if (replaceDuringRead) refresh.AdvanceProjectEpoch();
                out.sceneRevision = scene;
                out.curveRevision = revision;
                out.mode = rate ? MMS_UI_CURVE_RATE : MMS_UI_CURVE_VALUE;
                out.flags = flags | (linked ? MMS_UI_CURVE_LINKED : 0);
                out.kind = MMS_TIMELINE_CAMERA;
                out.ownerSlot = out.boneIndex = UINT32_MAX;
                out.channel = 0;
                out.axis = rate ? UINT32_MAX : 0;
                out.selectedCount = 1;
                out.xMin = 0; out.xMax = 32;
                out.yMin = 0; out.yMax = 8;
                out.startValue = 1; out.endValue = 6;
                out.controls[0] = {8, 3}; out.controls[1] = {24, 4};
                out.weights[0] = out.weights[1] = .25;
                if (rate) {
                    out.xMax = out.yMax = out.endValue = 127;
                    out.startValue = 0;
                    out.controls[0] = {20, 20}; out.controls[1] = {107, 107};
                    out.weights[0] = 20. / 127;
                    out.weights[1] = 1. - 107. / 127;
                }
                return readResult;
            },
            [this](const Snapshot& s, unsigned grip, Point p, Point& effective) -> MmsResult {
                // A constrained result exposes accidental publication of the raw input.
                effective = {grip == MMS_UI_CURVE_FIRST ? (std::min)(p.x, s.controls[1].x) : p.x, p.y};
                if (badPreview) effective.x = std::numeric_limits<double>::quiet_NaN();
                if (changePreview) effective.y += .5;
                return previewResult;
            },
            [this](const Snapshot& s, unsigned grip, Point p, Point effective) -> MmsResult {
                ++attempts;
                Check(!registry.InCallback() && router.Completing() && !GetCapture() && !router.Active(),
                      "parameter publication runs at the unclaimed command completion boundary");
                Check(SameBytes(s, baseline) && grip == MMS_UI_CURVE_FIRST && SameBytes(p, request) &&
                      effective.x == 24 && effective.y == request.y, "publish one copied request and its constrained preview");
                Check(!publishing && Apply() != MMS_OK, "a provider cannot recursively enqueue another parameter edit");
                publishing = true;
                const auto nested = ui.invoke(ui.context, S("example.catalog.parameter"), {}, {});
                publishing = false;
                Check(nested != MMS_OK && router.Completing(), "an invoked command cannot reenter a live publication");
                if (!commitResult) ++writes;
                return commitResult;
            });
        auto c = Command("example.catalog.parameter");
        c.context = this;
        c.getState = [](void* user, MmsObjectRef, MmsCommandStateV1* out) -> MmsResult {
            auto& f = *static_cast<CurveParameterFixture*>(user);
            Check(f.Apply() != MMS_OK, "querying command state cannot write a parameter");
            *out = {Header<MmsCommandStateV1>(), 1, 0, 1, 0, {}};
            return MMS_OK;
        };
        c.invoke = [](void* user, MmsObjectRef, MmsSpan, MmsHandle) -> MmsResult {
            auto& f = *static_cast<CurveParameterFixture*>(user);
            Check(f.registry.InvokingClient() == &f.owner, "parameter callback belongs to the registered client");
            return f.publishing ? f.Apply() : f.commandBody();
        };
        Check(ui.registerCommand(ui.context, &c, &command) == MMS_OK && command, "register a semantic parameter command");
        Read();
    }
    void Read() {
        Check(edit.readParameters(edit.context, &baseline) == MMS_OK && baseline.projectEpoch == refresh.ProjectEpoch() &&
              baseline.sceneRevision == scene && baseline.curveRevision == revision, "read current parameters without geometry");
    }
    MmsResult Apply() const {
        return edit.applyParameter(edit.context, &baseline, MMS_UI_CURVE_FIRST, &request);
    }
    MmsResult Run(std::function<MmsResult()> body) {
        commandBody = std::move(body);
        const auto r = ui.invoke(ui.context, S("example.catalog.parameter"), {}, {});
        commandBody = {};
        Check(!router.Completing() && !router.CurveEditing() && !registry.InCallback(),
              "every parameter command relinquishes its edit scope");
        return r;
    }
};

void CurveParameterContracts() {
    using F = CurveParameterFixture;
    F f;
    const auto& api = f.edit;
    const auto marker = OutputMarker<F::Snapshot>();
    auto out = marker;
    const F::Point original{-3.25, -7.125};
    auto point = original;
    const auto preview = [&](const F::Snapshot& s) {
        return api.previewParameter(api.context, &s, MMS_UI_CURVE_FIRST, &f.request, &point);
    };
    const auto callAll = [&]() -> std::array<MmsResult, 3> {
        return {api.readParameters(api.context, &out), preview(f.baseline), f.Apply()};
    };
    for (auto* permission : {&f.owner.curveEditAllowed, &f.owner.curveParametersAllowed}) {
        *permission = false;
        for (const auto r : callAll()) Check(r == MMS_E_UNSUPPORTED, "parameter access requires both capabilities");
        *permission = true;
    }
    std::array<MmsResult, 3> workerResults{};
    std::thread worker([&] { workerResults = callAll(); });
    worker.join();
    for (const auto r : workerResults) Check(r == MMS_E_THREAD, "all semantic operations require the UI thread");
    f.readResult = MMS_E_BUSY;
    Check(api.readParameters(api.context, &out) == MMS_E_BUSY && SameBytes(out, marker),
          "a refused source cannot publish a partially populated snapshot");
    f.readResult = MMS_OK;
    f.replaceDuringRead = true;
    Check(api.readParameters(api.context, &out) == MMS_E_STALE && SameBytes(out, marker),
          "an epoch change inside the provider invalidates the read");
    f.replaceDuringRead = false;
    const auto acquisitions = f.acquisitions, validations = f.validations;
    f.Read();
    for (unsigned i = 0; i < 64; ++i) {
        F::Point p{};
        Check(api.previewParameter(api.context, &f.baseline, MMS_UI_CURVE_SECOND, &f.request, &p) == MMS_OK,
              "local preview validates the current publication");
    }
    Check(f.acquisitions == acquisitions + 1 && f.validations == validations + 64,
          "one selection acquisition covers a burst of numeric previews");
    const auto required = f.flags;
    for (const auto missing : {MMS_UI_CURVE_CONTROLS, MMS_UI_CURVE_EDITABLE}) {
        f.flags = required & ~missing;
        Check(api.readParameters(api.context, &out) == MMS_E_NOT_READY && SameBytes(out, marker),
              "an unavailable control pair never produces an editable snapshot");
    }
    f.flags = required;
    auto invalid = marker;
    invalid.h.minor = 1;
    const auto saved = invalid;
    Check(api.readParameters(api.context, nullptr) == MMS_E_ARGUMENT &&
          api.readParameters(api.context, &invalid) == MMS_E_ARGUMENT && SameBytes(invalid, saved) &&
          preview(invalid) == MMS_E_ARGUMENT, "parameter reads and previews require valid 1.0 headers");
    Check(api.previewParameter(api.context, &f.baseline, MMS_UI_CURVE_NONE, &f.request, &point) == MMS_E_ARGUMENT &&
          api.previewParameter(api.context, &f.baseline, MMS_UI_CURVE_FIRST, nullptr, &point) == MMS_E_ARGUMENT &&
          api.previewParameter(api.context, &f.baseline, MMS_UI_CURVE_FIRST, &f.request, nullptr) == MMS_E_ARGUMENT,
          "parameter preview requires a real control and both points");
    const auto invalidPoint = [&](F::Point p) {
        Check(api.previewParameter(api.context, &f.baseline, MMS_UI_CURVE_SECOND, &p, &point) == MMS_E_ARGUMENT &&
              SameBytes(point, original), "invalid locations never publish an effective control");
        Check(f.Run([&] { return api.applyParameter(api.context, &f.baseline, MMS_UI_CURVE_SECOND, &p); }) ==
              MMS_E_ARGUMENT && !f.attempts, "commands enforce the same control domain as preview");
    };
    invalidPoint({-1., 1.});
    invalidPoint({33., 2.});
    invalidPoint({std::numeric_limits<double>::quiet_NaN(), 1.});
    invalidPoint({3., std::numeric_limits<double>::infinity()});
    f.rate = true;
    f.Read();
    invalidPoint({16., 1.25});
    invalidPoint({27.5, 2.});
    invalidPoint({12., 128.});
    f.linked = true;
    const F::Point rateRequest{24, 77};
    Check(api.previewParameter(api.context, &f.baseline, MMS_UI_CURVE_FIRST, &rateRequest, &point) == MMS_E_STALE &&
          SameBytes(point, original),
          "changing the adjacent handle policy invalidates an otherwise identical rate snapshot");
    f.flags=required|MMS_UI_CURVE_FIRST_BLOCKED;
    f.Read();
    Check(api.previewParameter(api.context,&f.baseline,MMS_UI_CURVE_FIRST,&rateRequest,&point)==MMS_E_UNSUPPORTED&&
          SameBytes(point,original),"a linked handle may be unavailable independently of its peer");
    f.linked=false;
    auto blocked=marker;
    Check(api.readParameters(api.context,&blocked)==MMS_E_FAILED&&SameBytes(blocked,marker),
          "an unlinked provider must not report a linked edit restriction");
    f.flags=required;
    f.rate = f.linked = false;
    f.Read();
    f.previewResult = MMS_E_ARGUMENT;
    Check(preview(f.baseline) == MMS_E_ARGUMENT && SameBytes(point, original),
          "a refused preview preserves both caller coordinates");
    f.previewResult = MMS_OK;
    f.badPreview = true;
    Check(preview(f.baseline) == MMS_E_FAILED && SameBytes(point, original) &&
          f.Run([&] { return f.Apply(); }) == MMS_E_FAILED && !f.attempts,
          "invalid provider output cannot escape in preview or enter an edit");
    f.badPreview = false;
    auto forged = f.baseline;
    forged.controls[1].x += .25;
    Check(preview(forged) == MMS_E_STALE && SameBytes(point, original) &&
          f.Run([&] { return api.applyParameter(api.context, &forged, MMS_UI_CURVE_FIRST, &f.request); }) == MMS_E_STALE &&
          !f.attempts, "never use caller-modified control data");
    forged = f.baseline;
    forged.weights[0] = std::nextafter(forged.weights[0], 1.);
    Check(preview(forged) == MMS_E_STALE && SameBytes(point, original), "exact tangent weights participate in validation");
    Check(preview(f.baseline) == MMS_OK && point.x == 24 && point.y == f.request.y && !f.attempts &&
          f.Apply() == MMS_E_NOT_READY, "preview computes the constrained value without authorizing editing");

    const auto save = [&] {
        const auto attempts = f.attempts;
        Check(f.other.applyParameter(f.other.context, &f.baseline, MMS_UI_CURVE_FIRST, &f.request) == MMS_E_NOT_READY &&
              f.registry.WithReadOnlyCallback([&] { return f.Apply(); }) == MMS_E_NOT_READY,
              "same-ID clients and nested read-only callbacks cannot inherit command authority");
        auto frozen = f.baseline;
        auto requested = f.request;
        Check(api.applyParameter(api.context, &frozen, MMS_UI_CURVE_FIRST, &requested) == MMS_OK,
              "the command queues exactly one semantic edit");
        requested.x = 3;
        frozen.controls[0].x = 4;
        Check(f.router.CurveEditing() && f.Apply() == MMS_E_CONFLICT && f.attempts == attempts,
              "the queued request excludes competing writes until command completion");
        return MMS_OK;
    };
    f.reenter = true;
    Check(f.Run([&] { save(); return MMS_E_FAILED; }) == MMS_E_FAILED && !f.reenter && !f.attempts,
          "failed command discards the request even after a nested source callback");
    Check(f.Run([&]() -> MmsResult { save(); throw std::bad_alloc(); }) == MMS_E_MEMORY &&
          f.Run([] { return MMS_OK; }) == MMS_OK && !f.attempts, "a throwing command leaves no request for the next command");
    Check(f.Run([&] { save(); ++f.revision; return MMS_OK; }) == MMS_E_STALE && !f.attempts,
          "selection revision changes invalidate a pending edit");
    f.Read();
    Check(f.Run([&] { save(); ++f.scene; return MMS_OK; }) == MMS_E_STALE && !f.attempts,
          "scene revision changes invalidate a pending edit");
    f.Read();
    Check(f.Run([&] { save(); f.refresh.AdvanceProjectEpoch(); return MMS_OK; }) == MMS_E_STALE && !f.attempts,
          "project changes invalidate identical parameter values");
    f.Read();
    Check(f.Run([&] { save(); f.changePreview = true; return MMS_OK; }) == MMS_E_STALE && !f.attempts,
          "a changed constraint result invalidates an otherwise identical request");
    f.changePreview = false;
    Check(f.Run([&] { save(); f.router.Retire(f.owner); return MMS_OK; }) == MMS_E_STALE && !f.attempts,
          "retiring a client invalidates a request even before its stopping flag changes");
    Check(f.Run([&] { save(); f.owner.curveParametersAllowed = false; return MMS_OK; }) != MMS_OK && !f.attempts,
          "capability revocation before return prevents the deferred write");
    f.owner.curveParametersAllowed = true;
    Check(f.Run([&] { save(); f.owner.stopping = true; return MMS_OK; }) != MMS_OK && !f.attempts,
          "a stopping client cannot publish a queued request");
    f.owner.stopping = false;
    f.commandAllowed = false;
    Check(f.Run([&] { return f.Apply(); }) != MMS_OK && !f.attempts, "a busy host prevents the initial request");
    f.commandAllowed = true;
    Check(f.Run([&] { save(); f.commandAllowed = false; return MMS_OK; }) != MMS_OK && !f.attempts,
          "a host that became busy during invocation cannot publish the command");
    f.commandAllowed = true;
    f.window = CaptureWindow();
    SetCapture(f.window);
    Check(GetCapture() == f.window && f.Run([&] { return f.Apply(); }) == MMS_E_BUSY && !f.attempts &&
          GetCapture() == f.window, "an active pointer owner retains its capture");
    ReleaseCapture();
    f.commitResult = MMS_E_BUSY;
    Check(f.Run(save) == MMS_E_BUSY && f.attempts == 1 && !f.writes, "provider failure returns through invoke without retry");
    f.commitResult = MMS_OK;
    Check(f.Run(save) == MMS_OK && f.attempts == 2 && f.writes == 1, "a fresh command commits once after success");
}
