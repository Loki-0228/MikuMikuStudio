struct ForcePasteConfirmation {
    HWND owner;
    const wchar_t* title;
    const wchar_t* text;
    int answer;
    std::function<void()> beforeAnswer;
    HHOOK hook = nullptr;
    unsigned seen = 0, allowed = 0;
    static thread_local ForcePasteConfirmation* active;
    static bool Allow(HWND owner, LPCWSTR text, LPCWSTR title, UINT flags) {
        if (!active || active->allowed || owner != active->owner || !text || !title ||
            flags != MB_OKCANCEL || std::wcscmp(title, active->title) || std::wcscmp(text, active->text)) return false;
        ++active->allowed;
        return true;
    }
    static LRESULT CALLBACK Answer(int code, WPARAM wp, LPARAM lp) {
        if (code == HCBT_ACTIVATE && active && !active->seen) {
            const auto window = reinterpret_cast<HWND>(wp);
            wchar_t title[128]{};
            GetWindowTextW(window, title, 128);
            if (GetWindow(window, GW_OWNER) == active->owner && !std::wcscmp(title, active->title)) {
                ++active->seen;
                ShowWindow(window, SW_HIDE);
                if (active->beforeAnswer) active->beforeAnswer();
                Check(PostMessageW(window, WM_COMMAND, active->answer, 0) != FALSE, "answer the real force paste confirmation");
            }
        }
        return CallNextHookEx(nullptr, code, wp, lp);
    }
    ForcePasteConfirmation(HWND parent, unsigned kind, int response, std::function<void()> action)
        : owner(parent), answer(response), beforeAnswer(std::move(action)) {
        constexpr const wchar_t* titles[] = {L"Paste to another bone", L"Force paste expression", L"Paste to another accessory"};
        constexpr const wchar_t* bodies[] = {L"Paste the copied frames to the currently selected bone?",
            L"Paste the copied expression frames to the selected expression?",
            L"Paste the copied frames to the currently selected accessory?"};
        title = titles[kind]; text = bodies[kind];
        Check(!active && !expectedMessageBoxW, "force paste uses an isolated confirmation");
        active = this;
        expectedMessageBoxW = Allow;
        hook = SetWindowsHookExW(WH_CBT, Answer, nullptr, GetCurrentThreadId());
        Check(hook != nullptr, "install real force paste confirmation hook");
    }
    ~ForcePasteConfirmation() { UnhookWindowsHookEx(hook); expectedMessageBoxW = nullptr; active = nullptr; }
};
thread_local ForcePasteConfirmation* ForcePasteConfirmation::active = nullptr;

void ForcePasteHistory(MMDApp& app, plugins::SharedHistory& history, int (*pluginValue)()) {
    const auto window = app.MainWindow();
    auto& model = *mdl::Mdl(app.ModelSlot(0));
    int face = -1;
    for (unsigned i = 0; i < mdl::FacialFrameCount(model); ++i) {
        const auto index = mdl::FrameTargetIndex(model.displayFrames[i]);
        model.displayFrames[i].selected = 0;
        if (face < 0 && index < model.morphCount && model.morphs[index].panel != mdl::MorphPanel::system) face = int(i);
    }
    Check(face >= 0 && model.boneCount && app.AccessorySlot(1), "real model and accessories supply every force paste destination");
    auto& row = model.displayFrames[face];
    const auto morph = mdl::FrameTargetIndex(row);
    const auto savedCounts = app.ClipboardCounts();
    auto* savedBone = app.BoneClipboard();
    auto* savedMorph = app.MorphClipboard();
    auto* savedAccessory = app.AccessoryClipboard();
    std::array<mdl::BoneClipboardRecord, 2> bones{};
    std::array<mdl::MorphClipboardRecord, 2> morphs{};
    std::array<mdl::AccessoryClipboardKey, 2> accessories{};
    for (unsigned i = 0; i < bones.size(); ++i) {
        std::strcpy(bones[i].name, "foreign bone");
        bones[i].frame = 3 * i;
        bones[i].rotation[2] = .6f; bones[i].rotation[3] = .8f;
        std::strcpy(morphs[i].name, "foreign expression");
        morphs[i].frame = 3 * i; morphs[i].value = .375f + .25f * i;
        accessories[i].slot = 1; accessories[i].frameOffset = 3 * i;
        accessories[i].position[1] = 4.f + i;
        accessories[i].scale = accessories[i].opacity = 1.f;
        accessories[i].parentModel = accessories[i].parentBone = -1;
        accessories[i].visible = 1;
    }
    constexpr unsigned starts[] = {19, 31, 43};
    const auto hasKey = [&](unsigned kind, bool present, unsigned relative = 3) {
        const auto& current = *mdl::Mdl(app.ModelSlot(0));
        const auto targetFrame = starts[kind] + relative;
        const auto nextAt = [targetFrame](const auto* keys, unsigned root) {
            auto next = keys[root].next;
            while (next && keys[next].frame < targetFrame) next = keys[next].next;
            return next && keys[next].frame == targetFrame ? next : 0u;
        };
        if (kind == 0) {
            const auto index = nextAt(current.boneKeys, 0);
            return present ? index && std::abs(current.boneKeys[index].rotation[2] - .6f) < .0001f : !index;
        }
        if (kind == 1) {
            const auto index = nextAt(current.morphKeys, morph);
            return present ? index && current.morphKeys[index].value == .625f : !index;
        }
        const auto* keys = app.AccessoryKeys(0);
        const auto index = nextAt(keys, 0);
        return !nextAt(app.AccessoryKeys(1), 0) && (present ? index && keys[index].position[1] == 5.f : !index);
    };
    const auto command = [&](unsigned id) { SendMessageW(window, WM_COMMAND, id, 0); FlushObjectUi(&app); };
    const auto paste = [&](unsigned kind) {
        if (kind == 0) { command(250); return; }
        if (kind == 1) {
            RefreshForcePasteControls(&app);
            SendMessageW(GetDlgItem(window, panel::kForcePasteButton), BM_CLICK, 0, 0);
        } else {
            const auto ctrl = app.state.ctrlModifierState;
            app.state.ctrlModifierState = 3;
            unsigned char keyboard[256]{};
            app.LetterHotkeys().Update(keyboard, true);
            keyboard['F'] = 0x80;
            app.LetterHotkeys().Update(keyboard, true);
            DispatchLetterHotkeys(&app, window);
            keyboard['F'] = 0;
            app.LetterHotkeys().Update(keyboard, false);
            app.state.ctrlModifierState = ctrl;
        }
        FlushObjectUi(&app);
    };
    const auto ring = model.undoState[0];
    app.EnglishUI() = 1;
    for (unsigned kind = 0; kind < 3; ++kind) {
        app.CameraMode() = kind == 2;
        app.SelectedModelSlot() = 0;
        app.SelectedAccessorySlot() = 0;
        model.selectedBone = 0;
        row.selected = kind == 1;
        app.CurrentFrame() = starts[kind];
        app.ClipboardCounts() = {};
        app.BoneClipboard() = bones.data(); app.MorphClipboard() = morphs.data(); app.AccessoryClipboard() = accessories.data();
        if (kind == 0) app.ClipboardCounts().bones = 2;
        if (kind == 1) app.ClipboardCounts().morphs = 2;
        if (kind == 2) app.ClipboardCounts().accessories = 2;
        model.boneKeys[0].allocated = 1;
        model.displayKeys[0].allocated = 1;
        app.AccessoryKeys(1)[0].selected = 1;
        const auto undo = history.UndoCount();
        const auto value = pluginValue ? pluginValue() : 0;
        const auto confirm = [&](int answer, std::function<void()> beforeAnswer = {}) {
            ForcePasteConfirmation confirmation(window, kind, answer, std::move(beforeAnswer));
            paste(kind);
            Check(confirmation.allowed == 1 && confirmation.seen == 1, "actual command opened exactly one force paste confirmation");
        };
        if (pluginValue) {
            Menu(&app, L"Edit probe prepared");
            paste(kind);
            Check(history.UndoCount() == undo && hasKey(kind, false),
                "pending plugin edit blocks force paste before the dialog and old writer");
            Menu(&app, L"Edit probe cancel");
        }
        bones[1].frame = morphs[1].frame = accessories[1].frameOffset = UINT32_MAX;
        paste(kind);
        Check(history.UndoCount() == undo && hasKey(kind, false, 0), "invalid final item rejects the whole force paste including the valid first key");
        bones[1].frame = morphs[1].frame = accessories[1].frameOffset = 3;
        confirm(IDCANCEL);
        Check(history.UndoCount() == undo && hasKey(kind, false), "cancel leaves the force paste destination unchanged");
        confirm(IDOK, [&] {
            if (kind == 0) model.selectedBone = -1;
            if (kind == 1) row.selected = 0;
            if (kind == 2) app.SelectedAccessorySlot() = 1;
        });
        Check(history.UndoCount() == undo && hasKey(kind, false), "changed selection in the real modal loop rejects a stale paste");
        model.selectedBone = 0; row.selected = kind == 1; app.SelectedAccessorySlot() = 0;
        confirm(IDOK, [&] {
            bones[1].rotation[2] = 0.f; bones[1].rotation[3] = 1.f;
            morphs[1].value = .125f; accessories[1].position[1] = 11.f;
        });
        Check(history.UndoCount() == undo + 1 && hasKey(kind, true) && model.undoState[0] == ring,
            "force paste commits the frozen clipboard to the selected object in one common node");
        bones[1].rotation[2] = .6f; bones[1].rotation[3] = .8f;
        morphs[1].value = .625f; accessories[1].position[1] = 5.f;
        if (kind == 1) Check(model.boneKeys[0].allocated && model.displayKeys[0].allocated &&
            app.LastRegisteredFrame() >= starts[kind] + 3, "forced morph keeps bone and display marks and advances registration extent");
        if (kind == 2) Check(!app.AccessoryKeys(1)[0].selected, "forced accessory clears previous global marks");
        if (pluginValue) {
            Menu(&app, L"Edit probe once");
            Check(history.UndoCount() == undo + 2 && pluginValue() == value + 1,
                "plugin edit follows native force paste in the same journal");
            command(400);
            Check(pluginValue() == value && hasKey(kind, true), "native undo restores the newer plugin edit first");
            Menu(&app, L"Edit probe undo"); FlushObjectUi(&app);
        } else {
            command(400);
        }
        Check(history.UndoCount() == undo && hasKey(kind, false), "undo reverses the native force paste in one step");
        if (kind == 2) Check(app.AccessoryKeys(1)[0].selected, "undo restores the unrelated accessory selection mark");
        app.ClipboardCounts() = {};
        command(401);
        Check(history.UndoCount() == undo + 1 && hasKey(kind, true), "native redo restores the original paste with an empty clipboard");
    }
    app.BoneClipboard() = savedBone; app.MorphClipboard() = savedMorph; app.AccessoryClipboard() = savedAccessory;
    app.ClipboardCounts() = savedCounts;
    const auto project = std::filesystem::absolute(L"force-paste-history.pmm");
    Check(SaveSceneCopy(&app, project.c_str()), "save all three forced key families to PMM");
    ResetAppState(&app);
    wcscpy_s(app.state.envFileName, project.c_str()); LoadSceneFile();
    Check(app.ModelSlot(0) && app.AccessorySlot(0) && app.AccessorySlot(1) && !history.UndoCount(), "reopen force paste project with a fresh history");
    Check(hasKey(0, true) && hasKey(1, true) && hasKey(2, true), "PMM round-trip keeps each force-pasted track");
    std::puts("PASS force paste has one native history record per destination family");
}

void ImportLegacyPose(MMDApp& app, float previousY) {
    auto& model = *mdl::Mdl(app.SelectedModel());
    model.boneSelection[0] = 1;
    model.boneTable[0].trans[1] = previousY;
    PushBoneEditUndo(&app);
    model.boneTable[0].trans[0] = 0.f;
    model.boneTable[0].trans[1] = 0.f;
    model.boneTable[0].trans[2] = 0.f;
    model.boneTable[0].rotQuat[0] = 0.f;
    model.boneTable[0].rotQuat[1] = 0.f;
    model.boneTable[0].rotQuat[2] = 0.f;
    model.boneTable[0].rotQuat[3] = 1.f;
    model.bonePhysicsState[0] = 1;
    FlushObjectUi(&app);
    Check(model.boneTable[0].trans[1] == 0.f, "legacy old-ring pose probe applies the neutral pose");
}

void OrdinaryPluginOrder(MMDApp& app, plugins::SharedHistory& history) {
    const auto previousMode = history.Mode();
    struct ModeGuard {
        plugins::SharedHistory& history;
        plugins::SharedHistory::RecordingMode mode;
        ~ModeGuard() { (void)history.SetMode(mode); }
    } restoreMode{history, previousMode};
    Check(history.SetMode(plugins::SharedHistory::RecordingMode::AllOperations) == MMS_OK,
        "enable AllOperations for legacy 30-slot bone-ring interleaving checks");
    auto& model = *mdl::Mdl(app.ModelSlot(0));
    const auto value = reinterpret_cast<int(*)()>(GetProcAddress(GetModuleHandleW(L"manager_edit_probe.dll"), "GetProbeValue"));
    Check(value && !history.UndoCount() && !history.RedoCount(), "plugin order starts with an empty common journal");
    const int initial = value();
    const auto main = app.MainWindow();
    const auto undo = GetDlgItem(main, panel::kUndoButton);
    const auto redo = GetDlgItem(main, panel::kRedoButton);
    Check(undo && redo, "ordinary undo and redo controls exist");
    const auto state = [&](int v, size_t undoDepth, size_t redoDepth, bool canUndo, bool canRedo, const char* step) {
        Check(value() == v && history.UndoCount() == undoDepth && history.RedoCount() == redoDepth &&
            !!IsWindowEnabled(undo) == canUndo && !!IsWindowEnabled(redo) == canRedo, step);
    };
    const auto command = [&](unsigned id) {
        SendMessageW(main, WM_COMMAND, id, 0);
        FlushObjectUi(&app);
    };
    const auto reset = [&](float y) { ImportLegacyPose(app, y); };
    const auto publish = [&] {
        Menu(&app, L"Edit probe once");
        FlushObjectUi(&app);
    };
    app.CurrentFrame() = 63;
    reset(4.f);
    const auto anchor = legacy_undo::Capture(model);
    publish();
    state(initial + 1, 1, 0, true, false, "plugin follows first VPD");
    Check(history.NextKind(false) == plugins::HistoryKind::PluginState, "ordinary order guard preserves pure plugin provenance");
    reset(6.f);
    state(initial + 1, 1, 0, true, false, "second VPD follows plugin");
    command(400);
    state(initial + 1, 1, 0, true, true, "undo newer VPD first");
    Check(legacy_undo::Matches(model, anchor) && model.boneTable[0].trans[1] == 6.f, "undo reaches exact plugin anchor");
    command(400);
    state(initial, 0, 1, true, true, "undo plugin before older VPD");
    Check(history.NextKind(true) == plugins::HistoryKind::PluginState, "redo retains the original pure plugin kind");
    Check(legacy_undo::Matches(model, anchor), "plugin undo leaves anchor untouched");
    command(400);
    state(initial, 0, 1, model.undoDirty != 0, true, "undo older VPD");
    Check(!legacy_undo::Matches(model, anchor) && model.boneTable[0].trans[1] == 4.f, "older VPD restores original pose");
    command(401);
    state(initial, 0, 1, true, true, "redo older VPD first");
    Check(legacy_undo::Matches(model, anchor), "redo restores exact plugin anchor");
    command(401);
    state(initial + 1, 1, 0, true, true, "redo plugin before newer VPD");
    command(401);
    state(initial + 1, 1, 0, true, false, "redo newer VPD last");
    Check(model.boneTable[0].trans[1] == 0.f, "redo restores reset pose");

    publish();
    const auto beforeWrap = legacy_undo::Capture(model);
    const auto slot = model.undoState[0];
    const unsigned count = static_cast<unsigned>(std::size(model.undoRings[0].slots));
    for (unsigned i = 1; i <= count; ++i) reset(float(i));
    Check(model.undoState[0] == slot && !legacy_undo::Matches(model, beforeWrap), "30 VPD imports reuse the slot with a new generation");
    command(400);
    state(initial + 2, 2, 0, true, true, "wrap cannot dispatch an older plugin node");
    Check(model.undoState[0] == (slot + count - 1) % count && model.boneTable[0].trans[1] == float(count),
        "wrap undoes the newest VPD pose");
    command(401);
    state(initial + 2, 2, 0, true, false, "redo after wrap restores latest VPD");
    std::puts("PASS ordinary plugin/VPD interleaving, buttons and ring generation");

    wchar_t modelPath[32768]{};
    Check(GetEnvironmentVariableW(L"MMS_SCENE_TEST_MODEL", modelPath, 32768) > 0, "second model fixture supplied");
    LoadModelFile(&app, modelPath, false);
    auto* second = mdl::Mdl(app.ModelSlot(1));
    Check(second && second->boneCount && second->boneTable && second->boneSelection,
        "load second real model for independent legacy ring");
    Check(history.Reset() == MMS_OK, "start two-model plugin order with an independent journal");
    const int baseline = value();
    const auto combo = GetDlgItem(main, panel::kMainComboModel);
    const auto select = [&](unsigned slot) {
        auto* selected = mdl::Mdl(app.ModelSlot(slot));
        const auto row = selected->comboSelIndex;
        Check(SendMessageW(combo, CB_SETCURSEL, row, 0) == row, "choose model in the product combo");
        SendMessageW(main, WM_COMMAND, MAKEWPARAM(panel::kMainComboModel, CBN_SELCHANGE),
            reinterpret_cast<LPARAM>(combo));
        FlushObjectUi(&app);
        Check(!app.CameraMode() && app.SelectedModel() == app.ModelSlot(slot), "ordinary model switch selects intended slot");
    };
    const auto selectBone = [](mdl::ModelRecord& owner) {
        owner.selectedBone = 0;
        std::fill_n(owner.boneSelection, owner.boneCount, 0);
        owner.boneSelection[0] = 1;
    };
    select(0);
    selectBone(model);
    reset(11.f);
    const auto anchorA = legacy_undo::Capture(model);
    const auto anchorB = legacy_undo::Capture(*second);
    Check(anchorA && anchorB, "capture distinct old-ring anchors for A and B");
    publish();
    select(1);
    selectBone(*second);
    ImportLegacyPose(app, 22.f);
    const auto newerB = legacy_undo::Capture(*second);
    Check(newerB && !legacy_undo::Matches(*second, anchorB) && second->boneTable[0].trans[1] == 0.f,
        "B publishes a younger VPD after the plugin transaction");
    select(0);
    state(baseline + 1, 1, 0, false, false, "A at the plugin boundary disables undo while B owns a younger VPD");
    command(400);
    Check(legacy_undo::Matches(model, anchorA) && legacy_undo::Matches(*second, newerB) && value() == baseline + 1,
        "sending 400 on A cannot consume its older VPD or the plugin");
    select(1);
    state(baseline + 1, 1, 0, true, false, "B offers its younger VPD");
    command(400);
    Check(legacy_undo::Matches(*second, anchorB) && second->boneTable[0].trans[1] == 22.f,
        "undo of B restores its earlier pose and exact generation");
    select(0);
    state(baseline + 1, 1, 0, true, false, "A offers shared undo once both rings reach the plugin boundary");
    command(400);
    state(baseline, 0, 1, true, true, "shared undo precedes the older VPD on A");
    Check(legacy_undo::Matches(model, anchorA) && legacy_undo::Matches(*second, anchorB), "shared undo preserves both cursors");
    command(400);
    Check(!legacy_undo::Matches(model, anchorA) && model.boneTable[0].trans[1] == 11.f, "A undoes its older VPD last");
    select(1);
    Check(!IsWindowEnabled(redo), "B at the boundary cannot redo its younger VPD before A replays");
    command(401);
    Check(legacy_undo::Matches(*second, anchorB) && value() == baseline && history.RedoCount() == 1,
        "sending 401 on B preserves both later redo entries");
    select(0);
    Check(IsWindowEnabled(redo), "A offers its older VPD for redo");
    command(401);
    Check(legacy_undo::Matches(model, anchorA) && value() == baseline && IsWindowEnabled(redo),
        "redo on A reaches the plugin boundary first");
    command(401);
    state(baseline + 1, 1, 0, true, false, "shared redo precedes the younger VPD on B");
    select(1);
    Check(IsWindowEnabled(redo), "B offers its younger VPD after the shared redo");
    command(401);
    Check(legacy_undo::Matches(*second, newerB) && second->boneTable[0].trans[1] == 0.f &&
        !IsWindowEnabled(redo), "B replays the exact younger VPD last");
    std::puts("PASS A/VPD, plugin, B/VPD cross-model undo/redo barrier");
    Check(history.Reset() == MMS_OK, "start ordinary pose commands with fresh history");
    select(0);
    selectBone(model);
    model.boneTable[0].trans[0] = 8.f;
    command(496);
    Check(app.state.copiedBoneCount == 1, "copy one real pose for ordinary paste and mirror");
    const auto ringA = legacy_undo::Capture(model);
    const auto ringB = legacy_undo::Capture(*second);
    const auto poseDepth = [&](unsigned u, unsigned r) {
        return history.UndoCount() == u && history.RedoCount() == r &&
            legacy_undo::Matches(model, ringA) && legacy_undo::Matches(*second, ringB);
    };
    command(495);
    Check(poseDepth(1, 0) && history.NextKind(false) == plugins::HistoryKind::Model &&
        model.boneTable[0].trans[0] == 0.f, "ordinary reset has one common model step");
    select(1);
    // Paste resolves the copied name, independently of the destination selection.
    std::fill_n(second->boneSelection, second->boneCount, 0);
    command(497);
    Check(poseDepth(2, 0) && history.NextKind(false) == plugins::HistoryKind::Model &&
        second->boneTable[0].trans[0] == 8.f && second->boneSelection[0],
        "ordinary cross-model paste selects the match and has the second common step");
    std::fill_n(second->boneSelection, second->boneCount, 0);
    command(498);
    Check(poseDepth(3, 0) && history.NextKind(false) == plugins::HistoryKind::Model &&
        second->boneTable[0].trans[0] == -8.f && second->boneSelection[0],
        "ordinary mirror selects the match and has the third common step");
    const int plugin = value();
    publish();
    Check(poseDepth(4, 0) && value() == plugin + 1, "plugin transaction follows the mirror");
    command(400);
    command(400);
    Check(poseDepth(2, 2) && value() == plugin && second->boneTable[0].trans[0] == 8.f,
        "undo plugin and mirror in order");
    command(497);
    Check(poseDepth(2, 2), "identical ordinary paste preserves both redo nodes");
    std::fill_n(second->boneSelection, second->boneCount, 0);
    command(495);
    Check(poseDepth(2, 2) && second->boneTable[0].trans[0] == 8.f && !second->boneSelection[0],
        "reset with an empty selection preserves pose and redo");
    const auto copied = app.state.copiedBoneCount;
    app.state.copiedBoneCount = 0;
    for (unsigned id : {497u, 498u}) {
        command(id);
        Check(poseDepth(2, 2) && second->boneTable[0].trans[0] == 8.f && !second->boneSelection[0],
            "empty clipboard preserves pose, selection and redo");
    }
    app.state.copiedBoneCount = copied;
    selectBone(*second);
    command(400);
    select(0);
    command(400);
    Check(poseDepth(0, 4) && model.boneTable[0].trans[0] == 8.f && second->boneTable[0].trans[0] == 0.f,
        "undo on both models restores each original pose");
    command(401);
    select(1);
    command(401);
    command(401);
    command(401);
    Check(poseDepth(4, 0) && value() == plugin + 1 && model.boneTable[0].trans[0] == 0.f &&
        second->boneTable[0].trans[0] == -8.f, "redo restores both poses and plugin state");
    std::puts("PASS ordinary reset/paste/mirror depths 1/2/3, plugin order and both legacy generations");
    select(0);
    selectBone(model);
    command(500);
    select(1);
    selectBone(*second);
    command(500);
    Check(SaveSceneCopy(&app, std::filesystem::absolute(L"ordinary-model-poses.pmm").c_str()),
        "save both registered command poses for independent reopen");
    Check(history.Reset() == MMS_OK && history.Configure(plugins::SharedHistory::RecordingMode::AllOperations,
        10, 256) == MMS_OK, "apply a 256 byte ordinary history budget");
    const auto budgetRingA = legacy_undo::Capture(model);
    const auto budgetRingB = legacy_undo::Capture(*second);
    app.EnglishUI() = 1;
    command(495);
    const auto* status = background_save::StatusText(&app);
    Check(!history.UndoCount() && !history.RedoCount() &&
        legacy_undo::Matches(model, budgetRingA) && legacy_undo::Matches(*second, budgetRingB) &&
        second->boneTable[0].trans[0] == 0.f && status &&
        std::wstring_view(status).find(L"undo budget exceeded") != std::wstring_view::npos,
        "over-budget reset applies with a visible history warning and unchanged legacy generations");


}

void OrdinaryLegacyUndoOrder(MMDApp& app, plugins::SharedHistory& history) {
    auto& model = *mdl::Mdl(app.ModelSlot(0));
    const auto window = app.MainWindow();
    Check(model.boneCount && model.boneSelection && !history.UndoCount() && !history.RedoCount(),
        "timeline ordering starts with a loaded model and fresh shared history");

    app.CameraMode() = 0;
    app.SelectedModelSlot() = 0;
    app.CurrentFrame() = 63;
    app.EnglishUI() = 1;
    model.selectedBone = 0;
    std::fill_n(model.boneSelection, model.boneCount, 0);
    model.boneSelection[0] = 1;

    unsigned morph = model.morphCount;
    for (unsigned i = 0; i < mdl::FacialFrameCount(model); ++i) {
        auto& display = model.displayFrames[i];
        const auto index = mdl::FrameTargetIndex(display);
        const bool select = morph == model.morphCount && index < model.morphCount &&
            model.morphs[index].panel != mdl::MorphPanel::system;
        display.selected = select;
        if (select) morph = index;
    }
    Check(morph < model.morphCount, "ordinary timeline ordering has an editable expression");

    const auto savedCounts = app.ClipboardCounts();
    auto* savedMorph = app.MorphClipboard();
    mdl::MorphClipboardRecord copied{};
    copied.value = .375f;
    app.ClipboardCounts() = {};
    app.ClipboardCounts().morphs = 1;
    app.MorphClipboard() = &copied;

    const auto command = [&](unsigned id) {
        SendMessageW(window, WM_COMMAND, id, 0);
        FlushObjectUi(&app);
    };
    const auto hasPaste = [&] {
        for (auto slot = model.morphKeys[morph].next; slot; slot = model.morphKeys[slot].next)
            if (model.morphKeys[slot].frame == 63 && model.morphKeys[slot].value == copied.value)
                return true;
        return false;
    };
    const auto paste = [&] {
        ForcePasteConfirmation confirmation(window, 1, IDOK, {});
        command(250);
        Check(confirmation.allowed == 1 && confirmation.seen == 1 && hasPaste() && history.UndoCount() == 1,
            "forced expression paste commits one ordinary shared history item");
    };
    const auto resetBone = [&](float y) { ImportLegacyPose(app, y); };

    paste();
    const auto first = legacy_undo::Capture(model);
    const auto firstSlot = model.undoState[0];
    Check(bool(first) && legacy_undo::Matches(model, first), "shared pose order captures the current legacy cursor");
    resetBone(6.f);
    Check(model.undoState[0] != firstSlot && !legacy_undo::Matches(model, first) && history.UndoCount() == 1,
        "younger VPD import advances only the legacy history");
    command(400);
    Check(model.undoState[0] == firstSlot && legacy_undo::Matches(model, first) &&
        model.boneTable[0].trans[1] == 6.f && history.UndoCount() == 1 && hasPaste(),
        "first Undo restores the younger legacy pose and leaves the shared expression key");
    const auto undoButton = GetDlgItem(window, panel::kUndoButton);
    Check(undoButton && IsWindowEnabled(undoButton), "Undo button remains available for the earlier shared edit");
    SendMessageW(undoButton, BM_CLICK, 0, 0);
    FlushObjectUi(&app);
    Check(model.undoState[0] == firstSlot && model.boneTable[0].trans[1] == 6.f &&
        history.UndoCount() == 0 && history.RedoCount() == 1 && !hasPaste(),
        "next Undo reaches the shared expression after restoring its legacy receipt");
    command(401);
    Check(model.undoState[0] == firstSlot && model.boneTable[0].trans[1] == 6.f &&
        history.UndoCount() == 1 && hasPaste(),
        "Redo restores the shared expression before the younger legacy pose");
    command(400);

    resetBone(7.f);
    Check(history.UndoCount() == 0 && history.RedoCount() == 0,
        "a new ordinary legacy edit discards the abandoned shared redo");
    command(401);
    Check(model.boneTable[0].trans[1] == 0.f && !hasPaste(),
        "Redo cannot republish the expression from the abandoned branch");

    paste();
    const auto beforeWrap = legacy_undo::Capture(model);
    const auto wrapSlot = model.undoState[0];
    Check(bool(beforeWrap) && legacy_undo::Matches(model, beforeWrap), "capture the anchor before filling the legacy ring");
    const unsigned slots = static_cast<unsigned>(std::size(model.undoRings[0].slots));
    for (unsigned i = 1; i <= slots; ++i)
        resetBone(float(i));
    Check(model.undoState[0] == wrapSlot && !legacy_undo::Matches(model, beforeWrap) && history.UndoCount() == 1 && hasPaste(),
        "the entire legacy ring reused the numerical cursor while replacing its original receipt");
    command(400);
    Check(model.undoState[0] == (wrapSlot + slots - 1) % slots && model.boneTable[0].trans[1] == float(slots) &&
        history.UndoCount() == 1 && history.RedoCount() == 0 && hasPaste(),
        "Undo after ring wrap follows the new local entry and leaves the old shared node untouched");

    app.MorphClipboard() = savedMorph;
    app.ClipboardCounts() = savedCounts;
    std::puts("PASS ordinary legacy ring wrap and shared redo branching");
}
