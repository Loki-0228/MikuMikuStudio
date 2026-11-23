namespace vsq_history_probe {
std::wstring picked;
unsigned pickerCalls = 0;
BOOL Pick(LPOPENFILENAMEW dialog) {
    ++pickerCalls;
    Check(dialog->lpstrDefExt && !wcscmp(dialog->lpstrDefExt, L"vsq"), "VSQ menu requests the correct file type");
    if (picked.empty()) return FALSE;
    Check(picked.size() < dialog->nMaxFile, "VSQ fixture path fits the picker buffer");
    wcscpy_s(dialog->lpstrFile, dialog->nMaxFile, picked.c_str());
    return TRUE;
}
void Drop(HWND window, const std::filesystem::path& file) {
    const auto& path = file.native();
    auto block = GlobalAlloc(GHND, sizeof(DROPFILES) + (path.size() + 2) * sizeof(wchar_t));
    Check(block != nullptr, "allocate a real VSQ drop payload");
    auto* drop = static_cast<DROPFILES*>(GlobalLock(block));
    Check(drop != nullptr, "lock VSQ drop payload");
    drop->pFiles = sizeof(*drop);
    drop->fWide = TRUE;
    std::copy(path.begin(), path.end(), reinterpret_cast<wchar_t*>(drop + 1));
    GlobalUnlock(block);
    SendMessageW(window, WM_DROPFILES, reinterpret_cast<WPARAM>(block), 0);
}
void Run(MMDApp& app, plugins::SharedHistory& history, int (*pluginValue)()) {
    const auto root = std::filesystem::current_path();
    const auto source = root / L"lip-menu.vsq";
    const auto drop = root / L"lip-drop.VSQ";
    const auto window = app.MainWindow();
    auto* raw = app.ModelSlot(0);
    auto& model = *mdl::Mdl(raw);
    unsigned a = model.morphCount, i = model.morphCount;
    for (unsigned index = 0; index < model.morphCount; ++index) {
        if (!std::strcmp(model.morphs[index].name, "\x82\xa0")) a = index;
        if (!std::strcmp(model.morphs[index].name, "\x82\xa2")) i = index;
    }
    Check(a < model.morphCount && i < model.morphCount, "VSQ has real vowel tracks in the loaded model");
    constexpr float oldA = .125f, oldI = .2f;
    model.morphKeys[a].value = oldA; model.morphKeys[i].value = oldI;
    model.boneKeys[0].allocated = model.displayKeys[0].allocated = 1;
    const auto ring = model.undoState[0];
    const auto command = [&](unsigned id) { SendMessageW(window, WM_COMMAND, id, 0); FlushObjectUi(&app); };
    const auto seek = [&](int frame) {
        app.CurrentFrame() = frame;
        SeekModelFrame(app.ModelSlot(0), frame, app.PlaybackPhysicsMode());
    };
    const auto inserted = [&] {
        const auto& current = *mdl::Mdl(app.ModelSlot(0));
        const auto track = [&](unsigned index, float peak) {
            const auto& zero = current.morphKeys[index];
            if (zero.value != peak || !zero.next) return false;
            const auto& sustain = current.morphKeys[zero.next];
            if (sustain.frame != 13 || sustain.value != peak || !sustain.next) return false;
            const auto& end = current.morphKeys[sustain.next];
            return end.frame == 15 && end.value == 0 && !end.next;
        };
        return track(a, .5f) && track(i, .3f) && negative_frames::Count(&app) == 2;
    };
    const auto original = [&] {
        return model.morphKeys[a].value == oldA && model.morphKeys[i].value == oldI &&
            !model.morphKeys[a].next && !model.morphKeys[i].next && !negative_frames::Count(&app) &&
            model.boneKeys[0].allocated && model.displayKeys[0].allocated && model.undoState[0] == ring;
    };
    seek(5);
    app.SceneModified() = 0;
    Hook(&GetUiOpenFileNameW, &Pick);
    command(224);
    Check(pickerCalls == 1 && original() && !app.SceneModified() && !history.UndoCount(),
        "cancelled VSQ picker preserves pose, marks and history");
    picked = (root / L"no-notes.vsq").native();
    command(224);
    Check(pickerCalls == 2 && original() && !app.SceneModified() && !history.UndoCount(),
        "empty VSQ import preserves pose, marks and history");
    picked = source.native();
    Menu(&app, L"Edit probe prepared");
    command(224);
    Check(original() && !history.UndoCount() && !std::filesystem::exists(root / L"lip-menu.txt"),
        "prepared plugin transaction blocks VSQ before parsing and writing keys");
    Menu(&app, L"Edit probe cancel");
    const auto historyBytes = history.MaxBytes();
    Check(history.Configure(history.Mode(), history.MaxEntries(), 1) == MMS_OK, "set the test history's budget below the VSQ candidate");
    command(224);
    Check(original() && !app.SceneModified() && !history.UndoCount() && app.CurrentFrame() == 5,
        "VSQ budget refusal leaves both key stores and all marks unchanged");
    Check(history.Configure(history.Mode(), history.MaxEntries(), historyBytes) == MMS_OK, "restore the test history budget");
    command(224);
    Check(pickerCalls == 5 && inserted() && history.UndoCount() == 1 && app.CurrentFrame() == 15 &&
        app.LastRegisteredFrame() == 15 && app.SceneModified() && model.undoState[0] == ring,
        "menu VSQ applies both signed sides in one record and lands on the last note");
    Check(std::filesystem::exists(source) && std::filesystem::exists(root / L"lip-menu.txt"),
        "valid VSQ menu keeps the input and writes the usual analysis output");
    MH_DisableHook(reinterpret_cast<void*>(&GetUiOpenFileNameW));
    MH_RemoveHook(reinterpret_cast<void*>(&GetUiOpenFileNameW));
    Menu(&app, L"Edit probe once");
    command(400);
    Check(pluginValue() == 0 && inserted() && history.UndoCount() == 1, "VSQ and plugin edits share their chronological undo");
    seek(-1);
    Check(std::abs(model.morphs[a].value - .25f) < .00001f && std::abs(model.morphs[i].value - .15f) < .00001f,
        "native negative seek uses the imported pre-roll and zero baselines");
    model.morphs[i].value = .875f;
    Menu(&app, L"Edit probe undo"); FlushObjectUi(&app);
    Check(original() && !history.UndoCount() && app.CurrentFrame() == -1 && model.morphs[a].value == oldA &&
        model.morphs[i].value == .875f, "cross-sign VSQ undo restores both key stores and keeps a morph draft");
    std::filesystem::rename(source, root / L"released-source.vsq");
    command(401);
    Check(inserted() && history.UndoCount() == 1 && app.CurrentFrame() == -1 && model.morphs[i].value == .875f,
        "redo uses retained VSQ keys after the source file moves");
    command(400);
    Check(original() && !history.UndoCount(), "undo restores the same scene before testing drop");
    Drop(window, drop);
    FlushObjectUi(&app);
    Check(inserted() && history.UndoCount() == 1 && !history.RedoCount() && app.CurrentFrame() == 15 &&
        std::filesystem::exists(root / L"lip-drop.txt"), "uppercase VSQ dropped on the real window uses the same transaction");
    seek(6);
    Drop(window, drop);
    Check(inserted() && history.UndoCount() == 1 && app.CurrentFrame() == 6, "identical VSQ import preserves history and playhead");
    const auto project = root / L"vsq-history.pmm";
    Check(SaveSceneCopy(&app, project.c_str()), "save the imported signed VSQ keys to PMM");
    ResetAppState(&app);
    wcscpy_s(app.state.envFileName, project.c_str()); LoadSceneFile();
    Check(app.ModelSlot(0) && inserted() && !history.UndoCount(), "PMM restores VSQ data on both sides of frame zero");
    std::puts("PASS VSQ menu and drop use one signed history transaction");
}
}
