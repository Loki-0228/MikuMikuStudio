// Included in camera_interpolation_checks::signed_camera after SignedFixture.
void AuthoredCameraValues() {
    namespace ac = animation_curve;
    using Controls = std::array<double, 4>;
    const auto cache = [](au::Lane& lane, Controls incoming) {
        lane.nativeCameraTiming = true;
        const auto& keys = lane.track.keys;
        lane.nativeControls.resize(keys.size(), Controls{17, 52, 108, 104});
        lane.nativeControls.back() = incoming;
        lane.controlGeometry.push_back({-1, 0, -1, 0});
        for (std::size_t i = 1; i < keys.size(); ++i) {
            const auto& a = keys[i-1];
            const auto& b = keys[i];
            lane.controlGeometry.push_back({a.outWeight, a.outSlope, b.inWeight, b.inSlope});
        }
    };
    const auto preserve = [](au::Lane& lane, unsigned end, Controls controls, int span) {
        const auto& a = lane.track.keys[end-1];
        const auto& b = lane.track.keys[end];
        curve_editor::NativeCameraInterval interval;
        interval.first = a.frame;
        interval.last = b.frame;
        interval.sampleFirst = interval.sourceFirst = -81;
        interval.sampleLast = interval.sourceLast = -81 + span;
        interval.sourceValueFirst = a.value;
        interval.sourceValueLast = b.value;
        interval.controls = controls;
        interval.geometry = {a.value, a.outWeight, a.outSlope, b.value, b.inWeight, b.inSlope};
        lane.preservedCameraIntervals.push_back(interval);
    };
    for (bool retained : {false, true}) {
        SignedFixture f;
        auto& app = *f.app;
        app.CameraKeys()[0].selected = app.CameraKeys()[2].selected = 0;
        f.MakeAuthored();
        const auto row = f.Read()[2];
        auto track = row.curves->Data();
        auto& lane = track.lanes[0];
        // The display proxy, cached native row and retained timing all differ.
        // Selecting the right registration must skip the first hidden interval.
        auto hidden = lane.track.keys.front();
        hidden.frame = -26;
        hidden.value = -26.5;
        hidden.inWeight = .253712345678967;
        hidden.inSlope = .713265432198765;
        hidden.outWeight = .36;
        hidden.outSlope = -.125;
        lane.track.keys.insert(lane.track.keys.begin() + 1, hidden);
        lane.track.keys.back().outWeight = .174321567899;
        lane.track.keys.back().outSlope = .914713456789;
        lane.interpolationGroup = "camera/position";
        const Controls raw{32, 11, 95, 43};
        const Controls saved{23, 70, 102, 113};
        cache(lane, raw);
        preserve(lane, 1, {27, 80, 100, 71}, 4);
        if (retained) {
            auto& part = lane.preservedCameraIntervals.front();
            part.sourceLast = part.sourceFirst + 8;
            part.sourceValueLast = -23;
            part.controls = {32, 32, 95, 95};
            preserve(lane, 2, saved, 12);
        }

        auto& hold = track.lanes[1];
        auto cut = hold.track.keys.front();
        cut.frame = -21;
        cut.value = 4;
        hold.track.keys.insert(hold.track.keys.begin() + 1, cut);
        cache(hold, raw);
        auto& stretched = track.lanes[2];
        stretched.track.keys.front().value = 9;
        cache(stretched, raw);
        preserve(stretched, 1, saved, 1);
        cache(track.lanes[3], {107, 14, 20, 75});
        track.lanes[3].track.keys.front().value = -10;
        track.lanes[4].track.keys.back().interpolation = ac::Interpolation::Step;

        std::shared_ptr<nf::SelectedDeletion> seed;
        Check(nf::PlanCameraAuthorEdit(app, {{row.frame, row.values, au::Freeze(track)}},
              f.history.MaxBytes(), seed) == MMS_OK && seed, "install independently timed signed camera lanes");
        Commit(f, seed);
        Check(f.history.Reset() == MMS_OK, "retire signed authoring setup");
        nf::SelectRange(&app, -20, -20);
        app.CurrentFrame() = -28;
        const auto before = f.Read();
        std::shared_ptr<plugins::HistoryChange> change;
        for (unsigned axis : {1u, 2u, 3u, 4u}) {
            nf::ValueSource source;
            ac::Track segment;
            const auto rc = nf::ReadValue(app, -1, axis, false, source, segment);
            Check(rc == MMS_E_UNSUPPORTED || (!rc && segment.keys.size() == 2 &&
                  segment.keys.back().interpolation == ac::Interpolation::Step),
                  "raw and retained cuts, crossed native timing and stepped intervals have no editable grip");
            if (!rc) {
                segment.keys.back().interpolation = ac::Interpolation::Bezier;
                segment.keys.front().outSlope = 7;
                Check(nf::PlanValue(app, source, segment, change) != MMS_OK && !change,
                      "a synthetic Bezier cannot overwrite a held interval");
            }
        }
        nf::ValueSource source;
        ac::Track original;
        Check(!nf::ReadValue(app, -1, 0, false, source, original) && original.keys.size() == 2 &&
              original.keys.front().frame == -26 && original.keys.back().frame == -20,
              "a selected signed author chooses its last hidden segment even with the playhead elsewhere");
        const auto& timing = retained ? saved : raw;
        const auto a = original.keys.front();
        const auto b = original.keys.back();
        const auto close = [](double x, double y) { return std::abs(x-y) < 1e-12; };
        Check(a.value == hidden.value && b.value == row.values[0] &&
              close(a.outWeight, timing[0]/127.) && close(b.inWeight, (127.-timing[2])/127.) &&
              close(a.outSlope*a.outWeight*6., 6.5*timing[1]/127.) &&
              close(b.inSlope*b.inWeight*6., 6.5*(127.-timing[3])/127.),
              "incoming native controls, including retained priority, determine the two visible grips");
        Check(!nf::PlanValue(app, source, original, change) && !change && f.Matches(before) && !f.history.UndoCount(),
              "submitting the unchanged projection preserves native timing and hidden author identity");

        auto edited = original;
        Check(ac::MoveHandle(edited, 0, true, -24.625, -17.8125), "move one exact signed outgoing handle");
        Check(!nf::PlanValue(app, source, edited, change) && change, "prepare a signed author edit before reselection");
        std::unique_ptr<plugins::SharedHistory::NativeTransaction> transaction;
        Check(!f.history.PrepareNative("signed author", change, transaction), "prepare signed Value publication");
        nf::SelectRange(&app, -30, -30);
        const auto reselected = f.Read();
        Check(f.history.CommitNative(std::move(transaction)) == MMS_E_STALE && !f.history.UndoCount() &&
              f.Matches(reselected), "changing the selected registration before publication invalidates a signed grip");
        nf::SelectRange(&app, -20, -20);
        Check(!nf::ReadValue(app, -1, 0, false, source, original) &&
              !nf::PlanValue(app, source, edited, change) && change, "re-read the current signed author");
        Commit(f, change);
        const auto after = f.Read();
        auto expected = track;
        auto& changed = expected.lanes[0];
        changed.track.keys[1].outWeight = edited.keys[0].outWeight;
        changed.track.keys[1].outSlope = edited.keys[0].outSlope;
        changed.track.keys[2].inWeight = edited.keys[1].inWeight;
        changed.track.keys[2].inSlope = edited.keys[1].inSlope;
        changed.controlGeometry[2] = {-1, 0, -1, 0};
        changed.preservedCameraIntervals.resize(1);
        Check(f.history.UndoCount() == 1 && after.size() == before.size() &&
              after[2].values == row.values && after[2].interpolation == row.interpolation && after[2].curves &&
              au::detail::SameTrack(after[2].curves->Data(), expected),
              "detach only the edited interval, preserving hidden siblings, outside tangents and all other metadata");
        Check(nf::PlanValue(app, source, original, change) == MMS_E_STALE && !change && f.Matches(after),
              "a pre-commit author token cannot restore the old signed handles");
        nf::ValueSource current;
        ac::Track live;
        Check(!nf::ReadValue(app, -1, 0, false, current, live) && live.keys.size() == 2 &&
              live.keys[1].inWeight == b.inWeight && live.keys[1].inSlope == b.inSlope &&
              live.keys[0].outWeight == edited.keys[0].outWeight && live.keys[0].outSlope == edited.keys[0].outSlope,
              "read back the unedited side without a timing-byte conversion");
        nf::EvaluateGlobals(&app, -28.5);
        Check(app.CameraPositionX() == float(native_camera_sampling::SamplePreserved(
                  lane.preservedCameraIntervals[0], -28.5).value), "the preceding hidden interval retains its timing");
        nf::EvaluateGlobals(&app, -23.5);
        Check(app.CameraPositionX() == float(ac::Evaluate(edited, -23.5).value),
              "the edited interval evaluates as a signed scalar and no longer uses the native cache");
        Check(!f.history.History(false) && f.Matches(before) && !f.history.UndoCount() &&
              !f.history.History(true) && f.Matches(after) && f.history.UndoCount() == 1,
              "one undo and redo restore the exact author owners on both sides");
        nf::SelectRange(&app, 0, 0);
        app.CurrentFrame() = -26;
        Check(!nf::ReadValue(app, -1, 0, false, current, live) && live.keys.size() == 2 &&
              live.keys[0].frame == -30 && live.keys[1].frame == -26,
              "an unmarked playhead exactly on a hidden point selects its incoming interval");
        if (retained) {
            Check(close(live.keys[0].outWeight, 32./127) && close(live.keys[1].inWeight, 47.5/127) &&
                  close(live.keys[0].outSlope, .875) && close(live.keys[1].inSlope, .875),
                  "a retained half-interval uses subdivided handles and the exact player endpoints");
            const auto unmarked = f.Read();
            auto partial = live;
            Check(ac::MoveHandle(partial, 1, false, -27.125, -23.75) &&
                  !nf::PlanValue(app, current, partial, change) && change, "edit the subdivided incoming handle");
            Commit(f, change);
            const auto now = f.Read();
            const auto& updated = now[2].curves->Data().lanes[0];
            Check(updated.preservedCameraIntervals.empty() && updated.track.keys[0].outWeight == live.keys[0].outWeight &&
                  updated.track.keys[1].outSlope == edited.keys[0].outSlope &&
                  !f.history.History(false) && f.Matches(unmarked),
                  "only the edited slice detaches and undo restores its frozen sampling domain");
        }
        app.CurrentFrame() = -25;
        Check(!nf::ReadValue(app, -1, 0, false, current, live) && live.keys.size() == 2 &&
              live.keys[0].frame == -26 && live.keys[1].frame == -20,
              "one frame later the next hidden segment supplies both grips");
    }
}
