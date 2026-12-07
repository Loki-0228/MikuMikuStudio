struct MorphScene : BoneScene {
    mdl::MorphRecord morphs[2][3]{};
    mdl::PmdVertexMorphEntry vertices[2]{};
    MorphScene() {
        unsigned n = 0;
        for (auto* model : {first.record.get(), second.record.get()}) {
            model->morphs = morphs[n++]; model->morphCount = 3; model->morphKeys = mdl::MorphKeyPoolCreate(4);
            for (unsigned i = 0; i < 3; ++i) {
                model->morphs[i].type = 1; model->morphs[i].panel = mdl::MorphPanel::mouth;
                model->morphs[i].name[0] = char('A' + i); model->morphs[i].value = float(i) / 4;
            }
        }
        for (unsigned i = 0; i < 2; ++i) {
            morphs[i][0].offsetCount = 1; morphs[i][0].vertexEntries = &vertices[i];
        }
        view = std::make_shared<LegacySceneMemoryView>();
        Refresh(true);
    }
    ~MorphScene() {
        history.Reset();
        for (auto* model : {first.record.get(), second.record.get()}) {
            mdl::MorphKeyPoolDestroy(model->morphKeys); model->morphs = nullptr; model->morphCount = 0;
        }
    }
    mdl::MorphRecord& Projected(unsigned model, unsigned index) {
        return static_cast<mdl::MorphRecord*>(ModelAt(model).morph_data)[index];
    }
    void EditMorphs() { Projected(1, 0).value = 1.5f; Projected(2, 1).value = -.25f; }
};
void MorphHistory() {
    MorphScene f; f.EditAll(); f.EditMorphs(); auto transaction = f.PrepareAll();
    Check(f.Unchanged() && f.morphs[0][0].value == 0 && f.morphs[1][1].value == .25f, "mixed morph preparation mutated native scene");
    f.view.reset(); f.edits.reset();
    failAfter = 0; const auto committed = f.history.CommitNative(std::move(transaction)); failAfter = -1;
    Check(committed == MMS_OK && f.history.UndoCount() == 1 && f.morphs[0][0].value == 1.5f && f.morphs[1][1].value == -.25f,
        "morph/camera/bone atomic publish allocated or clamped weight");
    f.app->CurrentFrame() = 10; f.morphs[0][2].value = .9f;
    for (bool redo : {false, true, false, true}) {
        Check(f.history.History(redo) == MMS_OK && f.morphs[0][0].value == (redo ? 1.5f : 0) &&
              f.morphs[1][1].value == (redo ? -.25f : .25f) && f.morphs[0][2].value == .9f &&
              f.app->CurrentFrame() == 10 && f.app->CameraPositionX() == (redo ? 19.f : 1.f), "mixed morph replay changed unrelated weight/playhead");
    }
}
void MorphRejection() {
    for (int kind = 0; kind < 7; ++kind) {
        MorphScene f; f.EditAll(); f.EditMorphs();
        if (kind == 0) f.Projected(1, 0).type = 2;
        if (kind == 1) f.Projected(1, 0).value = std::numeric_limits<float>::infinity();
        if (kind == 2) f.Projected(1, 0).vertexEntries = reinterpret_cast<mdl::PmdVertexMorphEntry*>(uintptr_t(1));
        if (kind == 3) f.morphs[0][2].name[0] = 'Z';
        if (kind == 4) f.morphs[0][0].value = .7f;
        auto* originalPool = f.first.record->morphKeys;
        if (kind == 5) f.first.record->morphKeys = mdl::MorphKeyPoolCreate(4);
        if (kind == 6) f.first.record->morphs = f.morphs[1];
        std::shared_ptr<HistoryChange> change;
        Check(f.PlanAll(change) != MMS_OK && !change && f.Unchanged() && f.morphs[1][1].value == .25f,
            "invalid morph allowed partial bone/camera publication");
        if (kind == 5) { mdl::MorphKeyPoolDestroy(f.first.record->morphKeys); f.first.record->morphKeys = originalPool; }
        if (kind == 6) f.first.record->morphs = f.morphs[0];
    }
    {
        MorphScene f; f.EditMorphs(); auto transaction = f.PrepareAll();
        f.morphs[0][1].type = 8;
        Check(f.history.CommitNative(std::move(transaction)) != MMS_OK && f.morphs[0][0].value == 0 &&
              f.morphs[1][1].value == .25f && !f.history.UndoCount(), "morph metadata changed after prepare");
    }
    {
        MorphScene f; f.EditMorphs(); auto transaction = f.PrepareAll();
        Check(f.history.CommitNative(std::move(transaction)) == MMS_OK && !f.history.LastPublicationRequiresPhysicsReset(), "weight-only edit forced physics reset");
        auto* pool = f.first.record->morphKeys; f.first.record->morphKeys = mdl::MorphKeyPoolCreate(4);
        Check(f.history.History(false) != MMS_OK && f.history.UndoCount() == 1 && f.morphs[0][0].value == 1.5f,
            "replay accepted a replaced morph key identity");
        mdl::MorphKeyPoolDestroy(f.first.record->morphKeys); f.first.record->morphKeys = pool;
        Check(f.history.History(false) == MMS_OK, "rejected morph replay damaged history");
    }
    {
        MorphScene f; f.EditMorphs(); std::shared_ptr<HistoryChange> change;
        Check(f.PlanAll(change) == MMS_OK && change, "morph budget plan");
        Check(f.history.Configure(SharedHistory::RecordingMode::AllOperations, 20, 1) == MMS_OK, "morph budget configure");
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        Check(f.history.PrepareNative("morph budget", change, transaction) != MMS_OK && !transaction &&
              !f.history.UndoCount() && f.morphs[0][0].value == 0, "morph budget rejection wrote native values");
    }
    {
        MorphScene f;
        f.binding.reset();
        f.app->CameraMode() = 0;
        f.app->MainWindow() = CreateWindowExA(0, "STATIC", "ordinary morph history test", WS_OVERLAPPED,
            0, 0, 360, 120, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Check(f.app->MainWindow() != nullptr, "ordinary morph test window created");
        struct WindowGuard {
            MMDApp& app;
            ~WindowGuard() { if (app.MainWindow()) { DestroyWindow(app.MainWindow()); app.MainWindow() = nullptr; } }
        } windowGuard{*f.app};
        struct Runtime { ~Runtime() { plugins::Shutdown(); } } runtime;
        Check(NativeHistory(f.app.get()) == nullptr, "ordinary morph starts without leaked runtime");
        plugins::Initialize(f.app.get());
        auto* history = NativeHistory(f.app.get());
        Check(history != nullptr && BoundNativePoseHistory(f.app.get()) == nullptr,
            "ordinary morph edit runs with unbound NativeHistory");
        f.Refresh(true);
        f.EditMorphs(); f.Capture();
        std::shared_ptr<HistoryChange> change;
        Check(PlanLegacyOrdinaryBoneEdit(*f.app, *history, f.view, f.edits, change) == MMS_OK && change,
            "ordinary legacy morph edit plans in common history");
        std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        Check(history->PrepareNative(kLegacyBoneHistoryLabel, change, transaction) == MMS_OK &&
              history->CommitNative(std::move(transaction)) == MMS_OK &&
              f.morphs[0][0].value == 1.5f && f.morphs[1][1].value == -.25f,
            "ordinary legacy morph edit commits weight deltas");
        Check(history->History(false) == MMS_OK && f.morphs[0][0].value == 0.f && f.morphs[1][1].value == .25f,
            "ordinary legacy morph undo restores weights");
        Check(history->History(true) == MMS_OK && f.morphs[0][0].value == 1.5f && f.morphs[1][1].value == -.25f,
            "ordinary legacy morph redo reapplies weights");
    }
    unsigned failures = 0;
    for (int budget = 0; budget < 180; ++budget) {
        MorphScene f; f.EditAll(); f.EditMorphs(); f.Capture();
        std::shared_ptr<HistoryChange> change; std::unique_ptr<SharedHistory::NativeTransaction> transaction;
        failAfter = budget;
        auto result = PlanLegacySceneEdit(*f.app, f.history, f.view, f.edits, change);
        if (result == MMS_OK) result = f.history.PrepareNative("morph", change, transaction);
        failAfter = -1;
        Check(f.Unchanged() && f.morphs[0][0].value == 0 && f.morphs[1][1].value == .25f, "allocation failure partially wrote scene");
        if (result != MMS_OK) { ++failures; continue; }
        Check(failures > 5 && transaction && f.history.CommitNative(std::move(transaction)) == MMS_OK, "allocation sweep did not recover");
        return;
    }
    throw std::runtime_error("morph preparation allocation sweep did not reach success");
}
