// These tests use the command dispatcher and the real curve router without
// a rendered plot or a current key. The host model below supplies only values.
struct CurveSettingsFixture : CurveParameterFixture {
    using Settings = MmsUiCurveSettingsV1;
    using Options = MmsUiCurveOptionsV1;
    Settings current{Header<Settings>(), refresh.ProjectEpoch(), 0, 17,
                     MMS_TIMELINE_CAMERA, UINT32_MAX, UINT32_MAX, 1,
                     {MMS_UI_CURVE_RATE, MMS_UI_CURVE_CHANNEL_X, MMS_UI_CURVE_AXIS_AUTO, 0}};
    Settings expected{};
    Options desired{MMS_UI_CURVE_VALUE, MMS_UI_CURVE_CHANNEL_ROTATION, 5, MMS_UI_CURVE_LINKED};
    unsigned settingsReads = 0, settingsAttempts = 0, settingsWrites = 0;
    MmsResult settingsReadResult = MMS_OK, settingsCommitResult = MMS_OK;
    std::function<void(Settings&)> onRead;

    // An independent oracle for the selector indices in ui_curve_edit.h.
    static uint32_t Axes(uint32_t kind, unsigned channel) {
        constexpr uint32_t camera[] = {1, 2, 4, 0x38, 0x40, 0x80, 0xff};
        constexpr uint32_t bone[] = {1, 2, 4, 0x38, 0x1c0, 0x1ff};
        if (kind == MMS_TIMELINE_CAMERA && channel < 7) return camera[channel];
        if (kind == MMS_TIMELINE_BONE && channel < 6) return bone[channel];
        return 0;
    }

    CurveSettingsFixture() {
        owner.curveSettingsAllowed = peer.curveSettingsAllowed = true;
        router.SetCurveSettings(
            [this](Settings& out) -> MmsResult {
                ++settingsReads;
                Check(SameBytes(out.h, Header<Settings>()) && out.projectEpoch == refresh.ProjectEpoch(),
                      "the router initializes the settings header and project epoch");
                current.projectEpoch = out.projectEpoch;
                out = current;
                if (onRead) onRead(out);
                return settingsReadResult;
            },
            [this](const Settings& source, const Options& options) -> MmsResult {
                ++settingsAttempts;
                Check(!registry.InCallback() && router.Completing() && !GetCapture() && !router.Active(),
                      "settings are published only after the direct command releases its scope");
                Check(SameBytes(source, current) && SameBytes(options, desired),
                      "the provider receives the complete copied settings request");
                auto nested = OutputMarker<Settings>();
                const auto before = nested;
                Check(edit.readSettings(edit.context, &nested) == MMS_E_BUSY && SameBytes(nested, before) &&
                      Submit() != MMS_OK && ui.invoke(ui.context, S("example.catalog.parameter"), {}, {}) == MMS_E_BUSY,
                      "publication cannot enter another command or settings read");
                if (settingsCommitResult) return settingsCommitResult;
                if (!SameBytes(current.options, options)) {
                    current.options = options;
                    current.axisMask = Axes(current.kind, options.channel);
                    ++current.settingsRevision;
                    ++settingsWrites;
                }
                return MMS_OK;
            });
        RefreshSettings();
    }
    void RefreshSettings() {
        expected = OutputMarker<Settings>();
        Check(edit.readSettings(edit.context, &expected) == MMS_OK && SameBytes(expected, current),
              "read the editor state independently of selected keys and painted geometry");
    }
    MmsResult Submit() const { return edit.applySettings(edit.context, &expected, &desired); }
};

void CurveSettingsAccess() {
    using F = CurveSettingsFixture;
    F f;
    const auto& api = f.edit;
    const auto marker = OutputMarker<F::Settings>();
    auto out = marker;
    const auto read = [&] { return api.readSettings(api.context, &out); };
    const auto reads = f.settingsReads;
    f.owner.curveSettingsAllowed = false;
    Check(read() == MMS_E_UNSUPPORTED && f.Run([&] { return f.Submit(); }) == MMS_E_UNSUPPORTED,
          "curve and parameter permissions do not grant editor settings");
    f.owner.curveSettingsAllowed = true;
    f.owner.inputActive = false;
    Check(read() == MMS_E_NOT_READY && f.Submit() == MMS_E_NOT_READY, "inactive clients cannot access settings");
    f.owner.inputActive = true;
    f.owner.stopping = true;
    Check(read() == MMS_E_NOT_READY && f.Submit() == MMS_E_NOT_READY, "stopping clients cannot access settings");
    f.owner.stopping = false;
    MmsResult workerRead = MMS_OK, workerWrite = MMS_OK;
    std::thread worker([&] { workerRead = read(); workerWrite = f.Submit(); });
    worker.join();
    Check(workerRead == MMS_E_THREAD && workerWrite == MMS_E_THREAD && SameBytes(out, marker) &&
          f.settingsReads == reads && !f.settingsAttempts, "denied settings calls cannot reach the provider or touch output");
    auto bad = marker;
    bad.h.minor = 1;
    const auto badBefore = bad;
    Check(api.readSettings(api.context, nullptr) == MMS_E_ARGUMENT &&
          api.readSettings(api.context, &bad) == MMS_E_ARGUMENT && SameBytes(bad, badBefore),
          "settings require a complete 1.0 output");
    Check(f.Run([&] {
        Check(api.applySettings(api.context, nullptr, &f.desired) == MMS_E_ARGUMENT &&
              api.applySettings(api.context, &f.expected, nullptr) == MMS_E_ARGUMENT,
              "both settings inputs are required");
        return api.applySettings(api.context, &bad, &f.desired);
    }) == MMS_E_ARGUMENT && !f.settingsAttempts, "an unknown settings header cannot be queued");

    f.settingsReadResult = MMS_E_BUSY;
    Check(read() == MMS_E_BUSY && SameBytes(out, marker), "failed settings reads leave the entire output unchanged");
    f.settingsReadResult = MMS_OK;
    const auto malformed = [&](void (*change)(F::Settings&)) {
        f.onRead = change;
        Check(read() == MMS_E_FAILED && SameBytes(out, marker), "malformed host settings cannot become a snapshot");
    };
    malformed([](auto& s) { s.h.minor = 1; });
    malformed([](auto& s) { s.settingsRevision = 0; });
    malformed([](auto& s) { s.kind = MMS_TIMELINE_LIGHT; });
    malformed([](auto& s) { s.axisMask = 2; });
    malformed([](auto& s) { s.options.axis = 0; });
    malformed([](auto& s) { s.options.flags = MMS_UI_CURVE_EDITABLE; });
    f.onRead = [&](auto&) { f.refresh.AdvanceProjectEpoch(); };
    Check(read() == MMS_E_STALE && SameBytes(out, marker), "replacing the project during a read retires the result");
    f.onRead = {};
    f.owner.curveEditAllowed = f.owner.curveParametersAllowed = false;
    f.readResult = MMS_E_NOT_READY;
    f.RefreshSettings();
    auto parameters = OutputMarker<F::Snapshot>();
    const auto savedParameters = parameters;
    MmsHandle token = 123;
    Check(api.readParameters(api.context, &parameters) == MMS_E_UNSUPPORTED && SameBytes(parameters, savedParameters) &&
          api.beginDraft(api.context, 1, MMS_UI_CURVE_FIRST, &token) == MMS_E_UNSUPPORTED && token == 123 &&
          f.Apply() == MMS_E_UNSUPPORTED, "settings permission neither edits a key nor grants a pointer draft");
    Check(f.Submit() == MMS_E_NOT_READY && f.Run([&] { return f.Submit(); }) == MMS_OK &&
          f.settingsWrites == 1 && !f.attempts, "a settings-only command works without an editable parameter source");
    f.RefreshSettings();
    Check(f.expected.axisMask == 0x38 && SameBytes(f.expected.options, f.desired) && !f.expected.sceneRevision,
          "mode, channel, explicit axis and link change as one UI operation");
}

void CurveSettingsDomains() {
    using F = CurveSettingsFixture;
    F f;
    const auto probe = [&](F::Options options, bool allowed) {
        const auto result = f.Run([&] {
            const auto r = f.edit.applySettings(f.edit.context, &f.expected, &options);
            return r ? r : MMS_E_CANCELLED;
        });
        Check(result == (allowed ? MMS_E_CANCELLED : MMS_E_ARGUMENT) && !f.settingsAttempts,
              "the target channel determines the valid axes and discarded requests never publish");
    };
    for (const auto kind : {MMS_TIMELINE_CAMERA, MMS_TIMELINE_BONE}) {
        const bool camera = kind == MMS_TIMELINE_CAMERA;
        f.current.kind = kind;
        f.current.ownerSlot = camera ? UINT32_MAX : 2u;
        f.current.boneIndex = camera ? UINT32_MAX : 7u;
        for (unsigned channel = 0; channel < 7; ++channel) {
            const auto mask = F::Axes(kind, channel);
            if (mask) {
                f.current.options = {MMS_UI_CURVE_RATE, channel, MMS_UI_CURVE_AXIS_AUTO, 0};
                f.current.axisMask = mask;
                ++f.current.settingsRevision;
                f.RefreshSettings();
            }
            probe({MMS_UI_CURVE_RATE, channel, MMS_UI_CURVE_AXIS_AUTO, MMS_UI_CURVE_LINKED}, mask != 0);
            probe({MMS_UI_CURVE_VALUE, channel, MMS_UI_CURVE_AXIS_AUTO, 0}, mask != 0);
            probe({MMS_UI_CURVE_RATE, channel, 0, 0}, false);
            for (unsigned axis = 0; axis < 10; ++axis)
                probe({MMS_UI_CURVE_VALUE, channel, axis, 0}, (mask & (1u << axis)) != 0);
        }
    }
    probe({0, 0, MMS_UI_CURVE_AXIS_AUTO, 0}, false);
    probe({MMS_UI_CURVE_RATE, UINT32_MAX, MMS_UI_CURVE_AXIS_AUTO, 0}, false);
    probe({MMS_UI_CURVE_VALUE, 0, UINT32_MAX - 1, 0}, false);
    probe({MMS_UI_CURVE_VALUE, 0, 0, MMS_UI_CURVE_LINKED | MMS_UI_CURVE_CONTROLS}, false);
}

void CurveSettingsTransactions() {
    using F = CurveSettingsFixture;
    F f;
    const auto& api = f.edit;
    const auto save = [&] {
        Check(f.other.applySettings(f.other.context, &f.expected, &f.desired) == MMS_E_NOT_READY &&
              f.registry.WithReadOnlyCallback([&] { return f.Submit(); }) == MMS_E_NOT_READY,
              "same-ID peers and nested callbacks cannot borrow the command's settings authority");
        auto source = f.expected;
        auto change = f.desired;
        const auto attempts = f.settingsAttempts;
        Check(api.applySettings(api.context, &source, &change) == MMS_OK, "queue an atomic settings request");
        source.settingsRevision = 0;
        change.channel = 99;
        Check(f.router.CurveEditing() && f.Submit() == MMS_E_CONFLICT && f.Apply() == MMS_E_CONFLICT &&
              f.settingsAttempts == attempts && SameBytes(f.current, f.expected),
              "a queued settings request excludes parameter and settings writes until callback exit");
        return MMS_OK;
    };
    Check(f.Run([&] {
        Check(f.Apply() == MMS_OK && f.Submit() == MMS_E_CONFLICT,
              "a queued parameter edit also excludes settings");
        return MMS_E_CANCELLED;
    }) == MMS_E_CANCELLED && !f.attempts && !f.settingsAttempts, "conflicting requests cannot bypass cancellation");

    bool reentered = false;
    f.onRead = [&](auto&) {
        reentered = true;
        auto nested = OutputMarker<F::Settings>();
        const auto marker = nested;
        Check(api.readSettings(api.context, &nested) == MMS_E_BUSY && SameBytes(nested, marker) &&
              f.Submit() == MMS_E_BUSY && f.Apply() == MMS_E_BUSY,
              "settings acquisition blocks nested reads and both command paths");
    };
    Check(f.Run([&] { save(); return MMS_E_CANCELLED; }) == MMS_E_CANCELLED && reentered && !f.settingsAttempts,
          "an unsuccessful command discards its settings after guarded acquisition");
    f.onRead = {};
    Check(f.Run([&]() -> MmsResult { save(); throw std::bad_alloc(); }) == MMS_E_MEMORY &&
          f.Run([] { return MMS_OK; }) == MMS_OK && !f.settingsAttempts,
          "an exception leaves no request for the next command");

    const auto forged = [&](void (*change)(F::Settings&)) {
        auto s = f.expected;
        change(s);
        Check(f.Run([&] { return api.applySettings(api.context, &s, &f.desired); }) == MMS_E_STALE &&
              !f.settingsAttempts, "caller changes to the snapshot never retarget a settings command");
    };
    forged([](auto& s) { ++s.projectEpoch; });
    forged([](auto& s) { ++s.sceneRevision; });
    forged([](auto& s) { ++s.settingsRevision; });
    forged([](auto& s) { s.kind = MMS_TIMELINE_BONE; });
    forged([](auto& s) { s.ownerSlot = 0; });
    forged([](auto& s) { s.boneIndex = 0; });
    forged([](auto& s) { s.axisMask = 2; });
    forged([](auto& s) { s.options.flags ^= MMS_UI_CURVE_LINKED; });

    const auto afterQueue = [&](auto invalidate, MmsResult result) {
        Check(f.Run([&] { save(); invalidate(); return MMS_OK; }) == result && !f.settingsAttempts &&
              !f.attempts, "validate the owner and the entire editor snapshot after callback exit");
    };
    afterQueue([&] { ++f.current.settingsRevision; }, MMS_E_STALE);
    f.RefreshSettings();
    afterQueue([&] { f.current.options.flags = MMS_UI_CURVE_LINKED; }, MMS_E_STALE);
    f.RefreshSettings();
    afterQueue([&] { ++f.current.sceneRevision; }, MMS_E_STALE);
    f.RefreshSettings();
    afterQueue([&] { f.refresh.AdvanceProjectEpoch(); }, MMS_E_STALE);
    f.RefreshSettings();
    afterQueue([&] {
        f.current.kind = MMS_TIMELINE_BONE;
        f.current.ownerSlot = 3;
        f.current.boneIndex = 4;
    }, MMS_E_STALE);
    f.RefreshSettings();
    afterQueue([&] { ++f.current.ownerSlot; }, MMS_E_STALE);
    f.RefreshSettings();
    afterQueue([&] { ++f.current.boneIndex; }, MMS_E_STALE);
    f.RefreshSettings();
    afterQueue([&] { f.router.Retire(f.owner); }, MMS_E_STALE);
    f.onRead = [&](auto&) { f.router.Retire(f.owner); };
    Check(f.Run([&] { return f.Submit(); }) == MMS_E_STALE && !f.settingsAttempts,
          "retiring the owner in the initial provider read prevents enqueue");
    f.onRead = {};
    afterQueue([&] { f.onRead = [&](auto&) { f.router.Retire(f.owner); }; }, MMS_E_STALE);
    f.onRead = {};
    afterQueue([&] { f.owner.curveSettingsAllowed = false; }, MMS_E_UNSUPPORTED);
    f.owner.curveSettingsAllowed = true;
    afterQueue([&] { f.owner.stopping = true; }, MMS_E_NOT_READY);
    f.owner.stopping = false;
    afterQueue([&] { f.commandAllowed = false; }, MMS_E_BUSY);
    Check(f.Run([&] { return f.Submit(); }) == MMS_E_BUSY && !f.settingsAttempts,
          "the outer command gate also applies before queueing");
    f.commandAllowed = true;
    f.window = CaptureWindow();
    SetCapture(f.window);
    Check(GetCapture() == f.window && f.Run([&] { return f.Submit(); }) == MMS_E_BUSY &&
          GetCapture() == f.window && !f.settingsAttempts, "settings must not steal an active pointer capture");
    ReleaseCapture();

    f.settingsCommitResult = MMS_E_BUSY;
    Check(f.Run(save) == MMS_E_BUSY && f.settingsAttempts == 1 && !f.settingsWrites && SameBytes(f.current, f.expected),
          "return the provider failure without retrying or committing a partial option set");
    f.settingsCommitResult = MMS_OK;
    Check(f.Run(save) == MMS_OK && f.settingsAttempts == 2 && f.settingsWrites == 1 && !f.writes,
          "a successful command publishes the copied options once without invoking the parameter writer");
    Check(f.Run([&] { return f.Submit(); }) == MMS_E_STALE, "a successful settings change retires its source");
    f.RefreshSettings();
    const auto fresh = f.expected;
    Check(SameBytes(fresh.options, f.desired) && f.Run([&] { return f.Submit(); }) == MMS_OK &&
          SameBytes(f.current, fresh) && f.settingsWrites == 1, "an unchanged request preserves the settings revision");
}
