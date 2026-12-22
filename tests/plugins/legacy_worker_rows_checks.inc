// Inside the effect-rows branch. Both arrangements contain seven rows.
// The same model, frame, selection, width and scroll remain in effect.
auto& app = *f.app;
auto& model = *f.model;
namespace rows = mikumikustudio::timeline_rows;
mdl::DisplayGroup groups[5]{};
mdl::FrameGroup bones[2]{}, face{};
std::uint32_t boneLines[2]{}, morphLines[3]{};
std::uint32_t boneCursors[]{0, UINT32_MAX}, morphCursors[]{0, 1, 2};
unsigned char boneActive[]{0x81, 0}, morphActive[]{1, 0, 0x82};
legacy_dispatch_audit::Sample sample{};
struct RowCleanup {
    MMDApp& app;
    mdl::ModelRecord& model;
    MMDApp* previous = g_Block;
    legacy_dispatch_audit::Sample* audit = legacy_dispatch_audit::current;
    ~RowCleanup() {
        legacy_dispatch_audit::current = audit;
        g_Block = previous;
        app.CameraMode() = 1;
        model.groupNames = nullptr;
        model.rbGroups = nullptr;
        model.displayFrames = nullptr;
        model.boneKeyIndices = model.morphKeyIndices = nullptr;
        model.boneKeyCursors = model.morphKeyCursors = nullptr;
        model.boneTrackActive = model.morphTrackActive = nullptr;
        model.groupCount = model.rigidBodyCount = model.facialFrameCount = 0;
    }
} cleanup{app, model};
g_Block = &app;
model.displayKeys = mdl::KeyPoolCreate<mdl::DisplayKey>(2);
model.displayKeys[0].next = 1;
model.displayKeys[1].frame = 36;
model.displayKeys[0].visible = model.displayKeys[1].visible = 1;
model.boneKeyIndices = boneLines;
model.morphKeyIndices = morphLines;
// A stored leaf with a raw selection byte must survive publication even
// when the expression is absent from the current display group.
model.morphKeys[2].next = 3;
model.morphKeys[3] = {12, 2, 0, .625f, 0x81};
model.groupNames = groups;
model.groupCount = 5;
bones[0].groupIndex = 2;
bones[1].groupIndex = 4;
bones[0].targetIndex = bones[1].targetIndex = 1;
model.rbGroups = bones;
model.rigidBodyCount = 2;
face.groupIndex = 2; // Facial group numbers omit the fixed root.
face.targetIndex = 1;
model.displayFrames = &face;
model.facialFrameCount = 1;
app.CameraMode() = 0;
app.SelectedModelSlot() = 1;
app.SidebarWidth() = 240;
f.renderer->screenWidth = 320;
f.renderer->screenHeight = 240;
const auto sweep = [&] {
    PostLanguageSweep(&app);
    SendMessageW(f.window, WM_NULL, 0, 0);
    const auto* view = rows::Current(&app);
    Check(view && view->revision && view->modelSlot == 1 && !view->listScroll && model.boneListRows == 7,
          "model did not publish seven stationary rows");
    return view->revision;
};
groups[2].flags = 1;
groups[4].flags = 1;
const auto initial = sweep();
Check(app.state.rowHitBone[3] == 1 && app.state.rowHitBone[6] == 1 && app.state.rowHitMorph[4] == -2,
      "initial panel must show both occurrences of the bone and a collapsed morph");
const auto generation = app.SceneGeneration(), revision = app.SceneRevision();
const auto frame = app.CurrentFrame();
legacy_dispatch_audit::current = &sample;
Check(sweep() == initial && !sample.workerSnapshots,
      "repainting unchanged model rows recopied the worker scene");
// The fixture intentionally writes to its private view after observing it.
// This retires the callback. Exercise each publication in its own process.
const bool folded = mode == L"effect-members";
groups[3].nameEn[0] = 'Z';
Check(sweep() == initial && sample.workerSnapshots == 1 && sweep() == initial && sample.workerSnapshots == 1,
      "changing just a hidden label must refresh the worker once without changing geometry");
face.selected = 1;
Check(sweep() == initial && sample.workerSnapshots == 2 && sweep() == initial && sample.workerSnapshots == 2,
      "a member mark must refresh the worker once without changing geometry");
const auto labelsBeforeBone = rows::detail::published.display;
model.boneSelection[1] = 0x41;
Check(sweep() == initial && sample.workerSnapshots == 3 && sweep() == initial && sample.workerSnapshots == 3,
      "changing only a bone mark refreshes the worker once without changing geometry");
const auto marksBeforeDisplay = rows::detail::published.boneMarks;
model.displayKeyframesPresent = 0x81;
Check(sweep() == initial && sample.workerSnapshots == 4 && sweep() == initial && sample.workerSnapshots == 4,
      "changing only the display track refreshes the worker once without changing geometry");
model.selectedMorphs[2] = 1;
Check(sweep() == initial && sample.workerSnapshots == 5 && sweep() == initial && sample.workerSnapshots == 5,
      "changing only a panel target refreshes the worker once without changing geometry");
CmdControl500(&app,f.window,518,BN_CLICKED);
SendMessageW(f.window, WM_NULL, 0, 0);
Check(model.selectedMorphs[2] == 2 && sample.workerSnapshots == 6 &&
      sweep() == initial && sample.workerSnapshots == 6,
      "stepping to the next expression must publish before the next sweep and only once");
f.dirty[1] = 0x81;
Check(sweep() == initial && sample.workerSnapshots == 7 && sweep() == initial && sample.workerSnapshots == 7,
      "an unregistered pose flag alone must refresh the worker exactly once");
const auto editsBeforeSwap = rows::detail::published.boneEdits;
Check(labelsBeforeBone && labelsBeforeBone == rows::detail::published.display &&
      marksBeforeDisplay && marksBeforeDisplay == rows::detail::published.boneMarks,
      "bone and display marks reuse unchanged tables");
if (folded) face.targetIndex = 2;
else {
    groups[2].flags = 0;
    groups[3].flags = 1;
}
const auto swapped = sweep();
Check(swapped != initial && sample.workerSnapshots == 8 && sweep() == swapped && sample.workerSnapshots == 8 &&
      editsBeforeSwap && editsBeforeSwap == rows::detail::published.boneEdits,
      "a same-size row change must publish once even with identical folded headers");
// Change the playback mode while the playhead, selection and journal stay put.
model.boneKeyCursors = boneCursors;
model.boneTrackActive = boneActive;
model.morphKeyCursors = morphCursors;
model.morphTrackActive = morphActive;
model.displayKeyCursor = 0;
model.displayTrackActive = 0x83;
model.searchCursor = -7;
for (unsigned i = 0; i < model.boneCount; ++i) {
    model.boneTable[i].slotIndex = -1;
    model.boneKeys[i].rotation[3] = 1;
}
const int priorMode = app.PlaybackPhysicsMode();
const int targetMode = priorMode == 3 ? 2 : 3;
const float priorX = model.boneTable[1].ikBackup[0], priorW = model.boneTable[1].ikBackup[6];
model.boneTable[1].ikBackup[0] = 7.75f;
model.boneTable[1].ikBackup[6] = -.5f;
app.PlaybackPhysicsMode() = targetMode;
Check(sweep() == swapped && sample.workerSnapshots == 9 && sweep() == swapped && sample.workerSnapshots == 9,
      "a playback mode change needs one worker image and no geometry invalidation");
MmsLocalPoseViewV1 context{{sizeof(context),1,0}};
context.modelSlot = UINT32_MAX;
const auto startContext = std::chrono::steady_clock::now();
for (unsigned i = 0; i < 4096; ++i)
    Check(plugins::ReadFacadeLocalBones(nullptr,&context,nullptr,0)==MMS_OK && context.physicsMode==targetMode,
          "the context-only call must return the current mode");
const double contextNs = std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now() - startContext).count();
std::cout << "PASS facade physics context, 4096 calls, " << contextNs/4096 << " ns/call\n";
const auto startIdle = std::chrono::steady_clock::now();
for (unsigned i = 0; i < 1024; ++i) SendMessageW(f.window, WM_NULL, 0, 0);
const double idleNs = std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now() - startIdle).count();
Check(sample.workerSnapshots == 9, "unchanged playback mode recopied a worker snapshot");
std::cout << "PASS worker physics context, 1024 idle messages, zero captures, " << idleNs/1024 << " ns/message\n";
legacy_dispatch_audit::current = cleanup.audit;
Check(SendMessageW(f.window, WM_APP + 0x522, 0, 0) == 0x732,
      "UI callback lost raw playback cursor bits, inactive slot or active byte");
WorkerTrackGate gate;
WorkerTimeline observed;
observed.tracks = &gate;
std::thread worker([&] {
    recordingTimeline = &observed;
    result = effect.Get()->GetDesc(&description);
    recordingTimeline = nullptr;
    if (result == S_OK) result = effect.Get()->GetDesc(&description);
});
const bool entered = gate.entered.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready;
// Neither operation moves the editor playhead or writes the journal. Hold
// the first callback open across both publications on the owner thread.
legacy_dispatch_audit::current = &sample;
InitModelTrackCursors(app.ModelSlot(1), 0., targetMode);
app.PlaybackCursorSeconds() = .4;
PlaybackPoseAdvance(&app, 1);
SendMessageW(f.window, WM_NULL, 0, 0);
const auto moving = sample.workerSnapshots;
const bool activeLeaf = morphCursors[2] == 3 && morphActive[2] == 1;
// The last two physics ticks straddle the morph tail, without a cursor
// change. A cached endpoint can restore just its activity byte.
playback_timing::PhysicsSamples bracket;
bracket.Initialize(app, .4, 60.);
constexpr double endTime = .4 + 1./60.;
app.PlaybackCursorSeconds() = endTime;
PlaybackPoseAdvance(&app, 1);
SendMessageW(f.window, WM_NULL, 0, 0);
const auto parked = sample.workerSnapshots;
PlaybackPoseAdvance(&app, 1);
SendMessageW(f.window, WM_NULL, 0, 0);
const auto repeated = sample.workerSnapshots;
bracket.Complete(app, endTime);
const auto published = [&](bool restored, bool active, unsigned expected) {
    SendMessageW(f.window, WM_NULL, 0, 0);
    return restored && morphCursors[2] == 3 && morphActive[2] == static_cast<unsigned char>(active) &&
           sample.workerSnapshots == parked + expected;
};
const bool cachedPlayback =
    published(bracket.Apply(app, .41), true, 1) &&
    published(bracket.HoldPreviousDisplay(app), true, 1) &&
    published(bracket.Apply(app, endTime), false, 2) &&
    published(bracket.Apply(app, endTime), false, 2) &&
    published(bracket.Apply(app, .41), true, 3) &&
    published(bracket.RestoreSimulation(app), false, 4) &&
    published(bracket.RestoreSimulation(app), false, 4) &&
    published(bracket.HoldPreviousDisplay(app), true, 5) &&
    published(bracket.Apply(app, endTime), false, 6);
const auto display = [&](double time, unsigned char active, unsigned expected) {
    app.PlaybackCursorSeconds() = time;
    PlaybackPoseAdvance(&app, 1);
    SendMessageW(f.window, WM_NULL, 0, 0);
    return sample.workerSnapshots == parked + expected && model.displayKeyCursor == 1 &&
           model.displayTrackActive == active && morphCursors[2] == 3 && !morphActive[2];
};
const bool displayOnly = display(1.2, 1, 6) && display(1.3, 0, 7) && display(1.3, 0, 7);
const auto publishedCursor = [&](int cursor, unsigned extra) {
    PostLanguageSweep(&app);
    SendMessageW(f.window, WM_NULL, 0, 0);
    const auto* view = rows::Current(&app);
    return view && view->revision == swapped && model.searchCursor == cursor &&
           sample.workerSnapshots == parked + extra;
};
ResetDisplayKeyCursor(app.ModelSlot(1));
const bool displayHint = publishedCursor(2,8) && publishedCursor(2,8);
ResetMorphKeyCursor(app.ModelSlot(1));
const bool morphHint = publishedCursor(4,9) && publishedCursor(4,9);
legacy_dispatch_audit::current = cleanup.audit;
gate.resume.set_value();
worker.join();
Check(entered && gate.resumed && result == S_OK && originalDescriptions == 2 &&
      activeLeaf && moving == 10 && parked == 11 && repeated == parked,
      "advancing and parking publish once each and keep the in-flight callback pinned");
Check(cachedPlayback, "restoring a cached physics endpoint must publish each activity change exactly once");
Check(displayHint && morphHint && model.searchCursor == 4 && model.displayKeys[1].frame == 36,
      "registration cursor must refresh once per change and stay read-only");
std::cout << "PASS worker shared registration cursor, two changes and two idle sweeps\n";
Check(displayOnly && model.displayKeyCursor == 1 && !model.displayTrackActive,
      "a display-only tail transition must refresh once and reject private changes");
std::cout << "PASS worker display playback, one publication only beyond the tail\n";
std::cout << "PASS worker physics bracket, six transitions and three unchanged restores\n";
Check(boneCursors[1] == 1 && !boneActive[1] && morphCursors[2] == 3 && !morphActive[2],
      "private worker track edits reached the synthetic model");
std::cout << "PASS worker playback tracks, raw UI bits, pinned callback, refreshed cache and isolated writes\n";
Check(observed.physicsMode == targetMode && observed.backupX == 7.75f && observed.backupW == -.5f,
      "worker missed playback mode or the paired position and rotation backup");
model.boneTable[1].ikBackup[0] = priorX;
model.boneTable[1].ikBackup[6] = priorW;
app.PlaybackPhysicsMode() = priorMode;
Check(observed.displayLabel && observed.memberMarked, "worker missed updated labels or member marks");
Check(observed.registeredMorph && model.morphKeys[3].allocated == 0x81 && model.morphKeys[3].value == .625f,
      "worker lost the stored expression chain, selection byte or weight");
std::cout << "PASS worker registered morph leaf and raw selection byte\n";
Check(observed.edit0 == f.dirty[0] && observed.edit1 == 0x81 && f.dirty[1] == 0x81,
      "worker lost the exact pose flags or modified a host byte");
Check(observed.focusedBone == model.selectedBone && observed.mark0 == model.boneSelection[0] &&
      observed.mark1 == 0x41 && observed.displayMark == 0x81 && observed.panelTarget == 2,
      "worker lost model focus, raw marks or panel target");
if (folded) {
    Check(!observed.morphOneLink && observed.morphTwoLink == -4 && observed.expandedMorph == -2 &&
          observed.repeatedBone == 1, "the worker retained the wrong folded member");
} else {
    Check(app.state.rowHitBone[2] == -2 && !app.state.rowHitBone[3] &&
          app.state.rowHitBone[6] == 1 && app.state.rowHitMorph[4] == 1,
          "the native panel did not exchange the two group expansions");
    Check(!observed.foldedBone && !observed.formerBone && observed.expandedMorph == 1 &&
          observed.repeatedBone == 1 && observed.morphOneLink == 4 && !observed.morphTwoLink,
          "worker projection did not follow the stationary group exchange");
}
Check(app.SceneGeneration() == generation && app.SceneRevision() == revision && app.CurrentFrame() == frame &&
      !app.TimelineStartFrame() && !app.SelectionBoxDragging() && !model.boneKeys[1].allocated &&
      !model.morphKeys[1].allocated && !model.morphKeys[2].allocated,
      "refreshing model rows mutated the scene");
std::cout << "PASS worker model rows: one publication per label, mark or topology change, none for identical sweeps\n";
