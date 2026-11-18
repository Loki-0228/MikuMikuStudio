namespace negative_drag_checks {
using namespace negative_frames;
struct Fixture : LightScene {
    Fixture(bool model = false) {
        auto* previous = g_Block; g_Block = app.get();
        app->CameraMode() = model ? 0 : 1; app->SelectedModelSlot() = 1;
        // This fixture also participates in native zero-frame validation.
        app->CameraKeys()[0].parentModel = -1; app->CameraKeys()[0].fov = 45;
        {
            auto other = std::make_unique<MMDApp>(); NativePoseTestBinding unbound(*other, history);
            if (model) {
                Check(RegisterBone(app->SelectedModel(), 0, -10), "seed negative bone drag");
                Check(RegisterMorph(app->SelectedModel(), 1, -10, .75f), "seed negative morph drag");
            } else {
                Check(RegisterGlobal(app.get(), Global::Camera, -10), "seed camera drag");
                Check(RegisterGlobal(app.get(), Global::Light, -10), "seed light drag");
            }
            SelectRange(app.get(), -10, -10);
        }
        g_Block = previous; app->SceneModified() = 0;
    }
    ~Fixture() { CancelDrag(app.get()); history.Reset(); Reset(app.get()); }
    std::vector<int> Frames() {
        std::shared_ptr<const CopySource> source;
        Check(CaptureCopySource(*app, source) == MMS_OK && source, "capture actual negative authored keys");
        std::vector<int> result; for (const auto& row : source->keys) result.push_back(row.frame);
        return result;
    }
    void Move(int offset) { BeginDrag(app.get()); Drag(app.get(), offset); EndDrag(app.get()); }
};
void Lifecycle() {
    for (bool model : {false, true}) for (const auto mode : {SharedHistory::RecordingMode::AllOperations, SharedHistory::RecordingMode::ExplicitOnly}) {
        Fixture f(model); Check(f.history.SetMode(mode) == MMS_OK, "drag history mode");
        const auto original = f.Frames(); Check(original == std::vector<int>({-10, -10}), "two tracks selected");
        BeginDrag(f.app.get()); Check(BoundDragActive(f.app.get()), "common negative gesture admitted");
        Drag(f.app.get(), 2); Drag(f.app.get(), 3);
        Check(f.Frames() == original && !f.app->SceneModified() && !f.history.UndoCount(), "preview wrote authored keys or dirty/history state");
        EndDrag(f.app.get());
        Check(f.Frames() == std::vector<int>({-7, -7}) && f.history.UndoCount() == 1 && f.app->SceneModified(), "multi-track drag commit");
        Check(f.history.History(false) == MMS_OK && f.Frames() == original, "drag undo");
        BeginDrag(f.app.get()); Drag(f.app.get(), 2); Drag(f.app.get(), 0); EndDrag(f.app.get());
        Check(f.history.RedoCount() == 1 && f.Frames() == original && f.history.UndoCount() == 0, "return to anchor lost redo or wrote empty node");
        Check(f.history.History(true) == MMS_OK && f.Frames() == std::vector<int>({-7, -7}), "drag redo after empty gesture");
        BeginDrag(f.app.get()); Drag(f.app.get(), 2); CancelDrag(f.app.get()); EndDrag(f.app.get());
        Check(f.Frames() == std::vector<int>({-7, -7}) && f.history.UndoCount() == 1, "cancel committed private preview");
        f.app->CurrentFrame() = 1;
        Check(f.history.History(false) == MMS_OK && f.app->CurrentFrame() == 1 && f.Frames() == original, "drag replay restored old playhead");
        f.Move(1000);
        Check(f.Frames() == std::vector<int>({-1, -1}) && f.history.UndoCount() == 1, "negative boundary changed spacing or crossed zero");
    }
    for (unsigned reason = 0; reason < 5; ++reason) {
        Fixture f; BeginDrag(f.app.get()); Drag(f.app.get(), 3);
        if (reason == 0) f.app->CurrentFrame() = 1;
        if (reason == 1) f.app->AdvanceSceneGeneration();
        if (reason == 2) { NativePoseTestBinding replace(*f.app, f.history); }
        if (reason == 3) f.app->sceneRecoveryPending = true;
        if (reason == 4) SelectRange(f.app.get(), -20, -11);
        EndDrag(f.app.get());
        Check(!f.history.UndoCount() && !f.app->SceneModified(), "stale drag committed");
        f.app->sceneRecoveryPending = false; SelectRange(f.app.get(), -10, -10);
        Check(f.Frames() == std::vector<int>({-10, -10}), "stale drag touched stored keys");
    }
    Fixture budget; Check(budget.history.Configure(SharedHistory::RecordingMode::AllOperations, 10, 1) == MMS_OK, "tiny drag budget");
    budget.Move(3); Check(!budget.history.UndoCount() && !budget.app->SceneModified() && budget.Frames() == std::vector<int>({-10, -10}), "budget refusal fell into private history");
    bool succeeded = false;
    for (int allocation = 0; allocation < 250 && !succeeded; ++allocation) {
        Fixture f; BeginDrag(f.app.get());
        failAfter = allocation; Drag(f.app.get(), 3); failAfter = -1;
        Check(f.Frames() == std::vector<int>({-10, -10}), "allocation failure wrote preview into live keys");
        EndDrag(f.app.get());
        succeeded = f.history.UndoCount() == 1;
        Check(f.Frames() == (succeeded ? std::vector<int>({-7, -7}) : std::vector<int>({-10, -10})), "failed sample partly moved tracks");
    }
    Check(succeeded, "drag allocation sweep never reached commit");
    succeeded = false;
    for (int allocation = 0; allocation < 4096 && !succeeded; ++allocation) {
        Fixture f;
        failAfter = allocation;
        try { BeginDrag(f.app.get()); }
        catch (...) { failAfter = -1; throw; }
        failAfter = -1;
        Check(BoundDragActive(f.app.get()), "failed press relinquished controlled ownership");
        Drag(f.app.get(), 3); EndDrag(f.app.get());
        succeeded = f.history.UndoCount() == 1;
        Check(f.Frames() == (succeeded ? std::vector<int>({-7, -7}) : std::vector<int>({-10, -10})),
            "failed press left partial indices or used private history");
        Check(bool(f.app->SceneModified()) == succeeded, "failed press dirtied scene");
    }
    Check(succeeded, "press allocation sweep never reached commit");
    Fixture finalStore; BeginDrag(finalStore.app.get()); Drag(finalStore.app.get(), 3);
    failAfter = 0; EndDrag(finalStore.app.get()); failAfter = -1;
    Check(finalStore.history.UndoCount() == 1 && finalStore.Frames() == std::vector<int>({-7, -7}), "final drag publication allocated");
}
void PressSource() {
    for(bool model:{false,true})for(bool sample:{false,true})for(unsigned kind=0;kind<3;++kind) {
        Fixture f(model);const auto frames=f.Frames();
        BeginDrag(f.app.get());Check(BoundDragActive(f.app.get()),"source-guarded press owns gesture");
        if(sample)Drag(f.app.get(),2);
        if(model) {
            auto& m=*mdl::Mdl(f.app->SelectedModel());
            if(kind==0)m.boneKeys[0].position[0]+=1;
            if(kind==1)m.morphKeys[0].value+=.125f;
            if(kind==2)m.boneKeys[0].allocated^=1;
        } else {
            if(kind==0)f.app->CameraKeys()[0].eye[0]+=1;
            if(kind==1)f.app->LightKeys()[0].color[0]+=.125f;
            if(kind==2)f.app->LightKeys()[0].selected=1;
        }
        Drag(f.app.get(),3);EndDrag(f.app.get());
        Check(f.Frames()==frames&&!f.history.UndoCount()&&!f.app->SceneModified(),
            "native source changed after press but negative drag still committed");
    }
}
void Authors() {
    namespace au = negative_frames::authoring;
    au::Track track; track.family = au::Family::Morph;
    au::Lane lane; lane.index = 0;
    animation_curve::Key a, b, c; a.frame = -20; b.frame = -10; c.frame = 0;
    a.value = 0; b.value = .8; c.value = .2;
    a.tangent = b.tangent = c.tangent = animation_curve::Tangent::Free;
    a.outSlope = .07; b.inSlope = .03; b.outSlope = -.04; c.inSlope = -.08;
    lane.track.keys = {a, b, c}; track.lanes = {lane};
    const auto source = au::Make(track.family, au::Mode::Authored, {}, au::Freeze(track));
    const auto moved = au::Retime(source, {{-10, -7}});
    for (unsigned step = 0; step <= 20; ++step) {
        const double t = double(step) / 20;
        const auto& x = source->Author()->Data().lanes[0].track;
        const auto& y = moved->Author()->Data().lanes[0].track;
        Check(std::abs(animation_curve::Evaluate(x, -20 + 10 * t).value - animation_curve::Evaluate(y, -20 + 13 * t).value) < 1e-10 &&
              std::abs(animation_curve::Evaluate(x, -10 + 10 * t).value - animation_curve::Evaluate(y, -7 + 7 * t).value) < 1e-10,
              "retimed authored Bezier changed normalized shape");
    }
    Check(source->Author()->Data().lanes[0].track.keys[1].frame == -10 && au::Retime(source, {}) == source,
        "retime modified source or allocated empty change");
    bool rejected = false;
    try { (void)au::Retime(source, {{-10, 0}}); } catch (const std::invalid_argument&) { rejected = true; }
    Check(rejected, "author collision was silently merged");
    // Exercise every authored family, including discrete lanes and metadata
    // that must survive a drag without reinterpreting it as native controls.
    for (const auto family : {au::Family::Bone, au::Family::Morph, au::Family::Camera, au::Family::Light,
                              au::Family::Shadow, au::Family::Gravity, au::Family::Accessory}) {
        au::Track all; all.family = family;
        for (unsigned index = 0; index < au::detail::LaneCount(family); ++index) {
            auto row = lane; row.index = index;
            row.interpolationGroup = "retained group";
            row.nativeControls = {{255, 254, 253, 252}, {20, 60, 80, 110}, {10, 40, 90, 120}};
            row.controlGeometry = {{11, 12, 13, 14}, {a.outWeight, a.outSlope, b.inWeight, b.inSlope},
                                   {b.outWeight, b.outSlope, c.inWeight, c.inSlope}};
            row.track.discrete = au::detail::Discrete(family, index);
            if (row.track.discrete) for (unsigned k = 0; k < row.track.keys.size(); ++k) {
                row.track.keys[k].value = k;
                row.track.keys[k].interpolation = animation_curve::Interpolation::Step;
            }
            if (family == au::Family::Camera && index == 0) {
                row.nativeCameraTiming = true;
                for (unsigned k = 1; k < row.track.keys.size(); ++k) {
                    const auto& first = row.track.keys[k - 1]; const auto& last = row.track.keys[k];
                    curve_editor::NativeCameraInterval interval;
                    interval.first = first.frame; interval.last = last.frame;
                    interval.sourceFirst = -100; interval.sourceLast = 100;
                    interval.sampleFirst = -80; interval.sampleLast = -20;
                    interval.sourceValueFirst = -2; interval.sourceValueLast = 9;
                    interval.controls = row.nativeControls[k]; interval.transportTiming = true;
                    interval.geometry = {first.value, first.outWeight, first.outSlope, last.value, last.inWeight, last.inSlope};
                    row.preservedCameraIntervals.push_back(interval);
                }
            }
            all.lanes.push_back(std::move(row));
        }
        au::NativeData native;
        if (family == au::Family::Bone) {
            native.physicsPresent = native.physicsDisabled = native.boneControlsPresent = native.scaleControlsPresent = true;
            native.boneControls.fill(31); native.scaleControls.fill(63);
        }
        if (family == au::Family::Camera) { native.cameraControlsPresent = true; native.cameraControls.fill(41); }
        const auto fullSource = au::Make(family, au::Mode::Authored, native, au::Freeze(all));
        const auto fullMoved = au::Retime(fullSource, {{-10, -7}});
        Check(au::detail::SameNative(fullSource->Native(), fullMoved->Native()), "retime discarded native controls or physics flags");
        Check(au::Retime(au::Make(family, au::Mode::Native, native), {{-10, -7}})->Semantics() == au::Mode::Native,
              "native source converted to authored on drag");
        for (unsigned index = 0; index < all.lanes.size(); ++index) {
            const auto& original = fullSource->Author()->Data().lanes[index];
            const auto& next = fullMoved->Author()->Data().lanes[index];
            Check(next.interpolationGroup == original.interpolationGroup && next.nativeControls == original.nativeControls &&
                  next.nativeCameraTiming == original.nativeCameraTiming && next.controlGeometry[0] == original.controlGeometry[0],
                  "retime lost inactive interpolation metadata");
            for (unsigned segment = 1; segment < original.track.keys.size(); ++segment) {
                const double start = original.track.keys[segment - 1].frame, end = original.track.keys[segment].frame;
                const double movedStart = next.track.keys[segment - 1].frame, movedEnd = next.track.keys[segment].frame;
                for (unsigned step = 0; step <= 20; ++step) {
                    const double t = double(step) / 20;
                    Check(std::abs(animation_curve::Evaluate(original.track, start + (end - start) * t).value -
                                   animation_curve::Evaluate(next.track, movedStart + (movedEnd - movedStart) * t).value) < 1e-10,
                          "family retime changed normalized curve or discrete value");
                }
            }
            for (unsigned k = 0; k < original.preservedCameraIntervals.size(); ++k) {
                const auto& x = original.preservedCameraIntervals[k]; const auto& y = next.preservedCameraIntervals[k];
                Check(x.sourceFirst == y.sourceFirst && x.sourceLast == y.sourceLast && x.sampleFirst == y.sampleFirst &&
                      x.sampleLast == y.sampleLast && x.controls == y.controls && x.transportTiming == y.transportTiming,
                      "camera retime changed frozen source domain");
                for (unsigned step = 0; step <= 20; ++step) {
                    const double t = double(step) / 20;
                    const auto left = native_camera_sampling::SamplePreserved(x, x.first + (x.last - x.first) * t);
                    const auto right = native_camera_sampling::SamplePreserved(y, y.first + (y.last - y.first) * t);
                    Check(std::abs(left.value - right.value) < 1e-6 &&
                          std::abs(left.derivative * (x.last - x.first) - right.derivative * (y.last - y.first)) < 1e-6,
                          "retime changed preserved native camera sample or time-scaled derivative");
                }
            }
        }
    }
}
}
void NegativeBoundDragChecks() { negative_drag_checks::Lifecycle(); negative_drag_checks::PressSource(); negative_drag_checks::Authors(); }
