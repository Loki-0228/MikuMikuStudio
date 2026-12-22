struct ViewportComboObserver {
    HWND window = nullptr;
    int changes = 0;
    LRESULT row = -1;
    LRESULT count = -1;

    ~ViewportComboObserver() {
        if (window) DestroyWindow(window);
    }

    static LRESULT CALLBACK Observe(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                    UINT_PTR id, DWORD_PTR data) {
        if (msg == WM_COMMAND && HIWORD(wp) == CBN_SELCHANGE &&
            LOWORD(wp) == mikumikustudio::panel::kMainComboModel) {
            auto& self = *reinterpret_cast<ViewportComboObserver*>(data);
            const HWND combo = reinterpret_cast<HWND>(lp);
            ++self.changes;
            self.row = SendMessageW(combo, CB_GETCURSEL, 0, 0);
            self.count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
        }
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, Observe, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
};

void TestViewportModelCombo(bool remap) {
    using namespace mikumikustudio;
    auto app = std::make_unique<MMDApp>();
    app->state = *std::make_unique<MMDAppState>();
    TestModel first, second;
    app->ModelSlot(7) = first.raw.get();
    app->ModelSlot(3) = second.raw.get();
    first.m->comboSelIndex = second.m->comboSelIndex2 = 1;
    second.m->comboSelIndex = first.m->comboSelIndex2 = 2;

    ViewportComboObserver observed;
    app->MainWindow() = observed.window = CreateWindowExW(
        0, L"STATIC", L"", WS_POPUP, 0, 0, 900, 600, nullptr, nullptr, nullptr, nullptr);
    CHECK(observed.window);
    const HWND combo = CreateWindowExW(0, L"COMBOBOX", L"",
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | CBS_DROPDOWNLIST, 0, 0, 160, 175, observed.window,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kMainComboModel)), nullptr, nullptr);
    CHECK(combo);
    CHECK(SetWindowSubclass(observed.window, ViewportComboObserver::Observe, 1,
                            reinterpret_cast<DWORD_PTR>(&observed)));
    model_duplicate::InstallModelComboViewportPickHook(app.get(), combo);
    CHECK(viewport_corner_settings::ModelComboViewportPickEnabled());
    const auto add = [&](const wchar_t* name, LPARAM slot) {
        const auto row = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        CHECK(row >= 0 && SendMessageW(combo, CB_SETITEMDATA, row, slot) != CB_ERR);
    };
    add(L"Camera", -1);
    add(L"First", 7);
    add(L"Second", 3);

    // Use the real list window so Windows chooses the order of SELENDOK,
    // CLOSEUP and SELCHANGE. Keyboard confirmation has a different order.
    const auto open = [&]() -> int {
        observed.changes = 0;
        CHECK(SendMessageW(combo, CB_SETCURSEL, 0, 0) == 0);
        const auto count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
        SendMessageW(combo, CB_SHOWDROPDOWN, TRUE, 0);
        CHECK(SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0));
        CHECK(SendMessageW(combo, CB_GETCOUNT, 0, 0) == count + 1);
        for (int i = 1; i <= count; ++i)
            if (SendMessageW(combo, CB_GETITEMDATA, i, 0) < -1) return i;
        throw std::runtime_error("Missing viewport pick command");
    };
    const auto click = [&](int row) {
        COMBOBOXINFO info{};
        info.cbSize = sizeof(info);
        CHECK(GetComboBoxInfo(combo, &info));
        RECT item{};
        CHECK(SendMessageW(info.hwndList, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&item)) != LB_ERR);
        const auto point = MAKELPARAM(item.left + 5, (item.top + item.bottom) / 2);
        SendMessageW(info.hwndList, WM_LBUTTONDOWN, MK_LBUTTON, point);
        SendMessageW(info.hwndList, WM_LBUTTONUP, 0, point);
    };
    const auto keys = [&](int row, WPARAM finish) {
        for (int i = 0; i < row; ++i) SendMessageW(combo, WM_KEYDOWN, VK_DOWN, 1);
        CHECK(!model_duplicate::IsViewportModelPickPending());
        SendMessageW(combo, WM_KEYDOWN, finish, 1);
    };
    const auto closed = [&](bool pending, int row, int count) {
        CHECK(!SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0));
        CHECK(model_duplicate::IsViewportModelPickPending() == pending);
        CHECK(SendMessageW(combo, CB_GETCURSEL, 0, 0) == row);
        CHECK(SendMessageW(combo, CB_GETCOUNT, 0, 0) == count);
        CHECK(observed.changes == (row ? 1 : 0));
        if (row) CHECK(observed.row == row && observed.count == count);
        model_duplicate::CancelViewportModelPick();
    };

    click(open());
    closed(true, 0, 3);
    keys(open(), VK_ESCAPE);
    closed(false, 0, 3);
    keys(open(), VK_RETURN);
    closed(true, 0, 3);

    int pick = open();
    click(2 + (pick <= 2));
    closed(false, 2, 3);
    CHECK(SendMessageW(combo, CB_GETITEMDATA, 2, 0) == 3);
    pick = open();
    keys(1 + (pick <= 1), VK_RETURN);
    closed(false, 1, 3);
    CHECK(SendMessageW(combo, CB_GETITEMDATA, 1, 0) == 7);

    // Two posed triangles, CPU indices only. The second has a visible back
    // face. The first uses PMD's padded 16-bit index and a vertex morph.
    mdl::PmdVertex pmd[3]{};
    mdl::PmxVertex pmx[3]{};
    mdl::PmdVertexMorphEntry base[3]{}, morph[3]{};
    uint32_t padded[]{0xaaaa0000u, 0xbbbb0002u, 0xcccc0001u}, wide[]{0, 1, 2};
    mdl::ModelMaterialRecord materials[2]{};
    const float points[][2] = {{-.07f, -.07f}, {.07f, -.07f}, {0, .07f}};
    for (int i = 0; i < 3; ++i) {
        pmd[i].weightPercent = 100;
        pmd[i].position[0] = 8.f;
        base[i].vertexIndex = morph[i].vertexIndex = i;
        base[i].offset[0] = pmx[i].position[0] = points[i][0];
        base[i].offset[1] = pmx[i].position[1] = points[i][1];
        base[i].offset[2] = pmx[i].position[2] = 1.f;
        morph[i].offset[0] = .25f;
    }
    for (auto* model : {&first, &second}) {
        model->m->vertexCount = model->m->indexCount = 3;
        model->m->materialCount = 1;
        for (auto& bone : model->bones)
            bone.matInit[0] = bone.matInit[5] = bone.matInit[10] = bone.matInit[15] = 1.f;
    }
    for (auto& material : materials) {
        material.faceVertexCount = 3;
        material.diffuse[3] = 1.f;
    }
    first.m->materials = materials;
    first.m->indices = padded;
    first.m->rawVertices = pmd;
    first.m->morph0Table = base;
    first.m->morph0Count = 3;
    first.morphs[1].vertexEntries = morph;
    first.morphs[1].offsetCount = 3;
    first.morphs[1].value = 1.f;
    first.bones[0].matInit[12] = .25f;
    second.m->materials = materials + 1;
    materials[1].flags = 1;
    second.m->physicsMode = 2;
    second.m->indices = wide;
    second.m->pmxVertices = pmx;
    second.bones[0].matInit[12] = 1.f;

    auto* d3d = Direct3DCreate9(D3D_SDK_VERSION);
    CHECK(d3d);
    D3DPRESENT_PARAMETERS pp{};
    pp.Windowed = TRUE;
    pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    auto renderer = std::make_unique<D3DRenderer>();
    app->Renderer() = renderer.get();
    CHECK(SUCCEEDED(d3d->CreateDevice(0, D3DDEVTYPE_HAL, observed.window,
        D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &renderer->device)));
    auto* device = renderer->device;
    D3DMATRIX world{}, view{}, projection{};
    world._12 = world._33 = world._44 = 1.f;
    world._21 = -1.f;
    world._41 = -.2f;
    world._42 = -.4f;
    view._11 = view._22 = view._33 = view._44 = view._43 = 1.f;
    projection._11 = projection._22 = 2.f;
    projection._33 = projection._34 = 1.f;
    projection._43 = -.1f;
    CHECK(SUCCEEDED(device->SetTransform(D3DTS_WORLD, &world)));
    CHECK(SUCCEEDED(device->SetTransform(D3DTS_VIEW, &view)));
    CHECK(SUCCEEDED(device->SetTransform(D3DTS_PROJECTION, &projection)));
    app->ViewportRect() = {200, 100, 600, 400};
    auto* previous = g_Block;
    g_Block = app.get();
    // Alt+Right-Click is unset by default on first launch.
    if (!remap) {
        CHECK(shortcut_settings::SurfacePickChord() == 0);
    }
    const WORD altRightChord = MAKEWORD(VK_RBUTTON, HOTKEYF_ALT);
    CHECK(system_settings::WriteSection("shortcuts", R"({"viewport.surfacePick":)" + std::to_string(altRightChord) + "}") == system_settings::Result::Ok);
    shortcut_settings::Reload();
    CHECK(shortcut_settings::SurfacePickChord() == altRightChord);
    for (bool floating : {false, true}) {
        app->FloatingWindow() = floating ? observed.window : nullptr;
        const auto dispatch = floating ? MicWndProc : MainWndProc;
        click(open());
        dispatch(observed.window, WM_KEYDOWN, VK_ESCAPE, 0);
        closed(false, 0, 3);
        click(open());
        {
            plugins::StorageStore storage;
            plugins::SharedHistory history(storage);
            plugins::NativePoseTestBinding binding(*app, history);
            dispatch(observed.window, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(360, 160));
            CHECK(GetCapture() != observed.window);
            closed(false, 0, 3);
        }
        click(open());
        const auto press = [&](int x, int y, UINT message = WM_LBUTTONDOWN) {
            dispatch(observed.window, message, MK_LBUTTON, MAKELPARAM(x, y));
        };
        press(400, 250);
        CHECK(model_duplicate::IsViewportModelPickPending() && !observed.changes);
        ++app->pluginViewportLockCount;
        press(360, 160);
        --app->pluginViewportLockCount;
        CHECK(model_duplicate::IsViewportModelPickPending() && !observed.changes);
        second.m->loadComplete = 0;
        press(360, 160);
        CHECK(model_duplicate::IsViewportModelPickPending() && !observed.changes);
        second.m->loadComplete = 1;
        materials[1].diffuse[3] = 0.f;
        press(360, 160);
        CHECK(model_duplicate::IsViewportModelPickPending() && !observed.changes);
        materials[1].diffuse[3] = 1.f;
        press(360, 160, WM_LBUTTONDBLCLK);
        closed(false, 2, 3);
        click(open());
        press(360, 235);
        closed(false, 1, 3);
        CHECK(pmd[0].position[0] == 8.f);
        D3DMATRIX ortho{};
        ortho._11 = ortho._22 = ortho._44 = 1.f;
        ortho._33 = .2f;
        CHECK(SUCCEEDED(device->SetTransform(D3DTS_PROJECTION, &ortho)));
        click(open());
        second.bones[0].matInit[14] = 6.f;
        press(360, 160);
        CHECK(model_duplicate::IsViewportModelPickPending() && !observed.changes);
        second.bones[0].matInit[14] = 0.f;
        press(360, 160);
        closed(false, 2, 3);
        CHECK(SUCCEEDED(device->SetTransform(D3DTS_PROJECTION, &projection)));
    }
    for (bool floating : {false, true}) {
        app->FloatingWindow() = floating ? observed.window : nullptr;
        const auto dispatch = floating ? MicWndProc : MainWndProc;
        // Child's parent is rotated 90 degrees. Attaching to (1,0,1)
        // from the posed origin (.25,0,0) must move along local -Y.
        app->SetSelectedModelSlot(7);
        first.m->selectedBone = 0;
        auto& bone = first.bones[0];
        bone.matWorld[1] = bone.matWorld[10] = bone.matWorld[15] = 1.f;
        bone.matWorld[4] = -1.f;
        plugins::StorageStore storage;
        plugins::SharedHistory history(storage);
        plugins::NativePoseTestBinding binding(*app, history);
        CHECK(history.SetMode(plugins::SharedHistory::RecordingMode::AllOperations) == MMS_OK);
        CHECK(!model_duplicate::HandleViewportSurfacePick(app.get(), observed.window, 400, 250));
        CHECK(!model_duplicate::HandleViewportSurfacePick(app.get(), observed.window, 10, 10));
        CHECK(history.UndoCount() == 0);
        app->CameraKeys() = mdl::KeyPoolCreate<mdl::CameraKey>(16);
        app->CameraParentModel() = -1;
        const auto mouse = [&](UINT message, WPARAM flags, int key, int x) {
            BYTE saved[256]{}, keys[256]{};
            if (key) keys[key] = 0x80;
            if (flags & MK_CONTROL) keys[VK_CONTROL] = 0x80;
            if (flags & MK_SHIFT) keys[VK_SHIFT] = 0x80;
            CHECK(GetKeyboardState(saved) && SetKeyboardState(keys));
            dispatch(observed.window, message, flags, MAKELPARAM(x, 160));
            CHECK(SetKeyboardState(saved));
        };
        const auto pressRight = [&](UINT message, bool alt, WPARAM modifiers = 0) {
            mouse(message, MK_RBUTTON | modifiers, alt ? VK_MENU : 0, 359);
        };
        const auto releaseRight = [&](int x = 360) {
            dispatch(observed.window, WM_RBUTTONUP, 0, MAKELPARAM(x, 160));
            CHECK(GetCapture() != observed.window);
        };
        const auto mode = app->EditMode();
        const auto checkModelSwitchedWithoutSelectMode = [&](int expectedRow, ViewportEditMode expectedMode) {
            CHECK(GetCapture() != observed.window);
            CHECK(app->CameraYaw() == 0.f);
            CHECK(observed.changes == 1 && observed.row == expectedRow);
            CHECK(app->EditMode() == expectedMode);
            CHECK(bone.trans[1] == 0.f && !first.physicsState[0] && history.UndoCount() == 0);
        };
        // Default shortcut pick switches to the clicked model without forcing Select mode.
        CHECK(!viewport_corner_settings::ShortcutViewportPickBoneEnabled());
        app->EditMode() = ViewportEditMode::None;
        for (UINT message : {WM_RBUTTONDOWN, WM_RBUTTONDBLCLK}) {
            observed.changes = 0;
            observed.row = -1;
            app->SetSelectedModelSlot(7);
            app->EditMode() = ViewportEditMode::None;
            pressRight(message, true);
            CHECK(app->EditMode() == ViewportEditMode::None && GetCapture() == observed.window);
            dispatch(observed.window, WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(360, 160));
            releaseRight();
            checkModelSwitchedWithoutSelectMode(2, ViewportEditMode::None);
        }
        // In bone pick mode, shortcut pick selects a bone even without Select mode active.
        CHECK(viewport_corner_settings::SetShortcutViewportPickBoneEnabled(true));
        observed.changes = 0;
        app->SetSelectedModelSlot(7);
        app->EditMode() = ViewportEditMode::None;
        unsigned char boneSel[2]{};
        std::uint32_t boneKeyIdx[2]{};
        std::uint32_t morphKeyIdx[2]{};
        first.m->boneSelection = boneSel;
        first.m->boneKeyIndices = boneKeyIdx;
        first.m->morphKeyIndices = morphKeyIdx;
        first.m->selectedBone = -1;
        first.bones[0].flags |= mdl::kBoneFlagVisible;
        first.bones[0].type = mdl::BoneType::RotateMove;
        first.bones[0].selState = 359;
        first.bones[0].selState2 = 160;
        pressRight(WM_RBUTTONDOWN, true);
        releaseRight(359);
        CHECK(app->EditMode() == ViewportEditMode::None && first.m->selectedBone == 0 && boneSel[0] == 1);
        CHECK(bone.trans[1] == 0.f && history.UndoCount() == 0 && observed.changes == 0);
        first.m->boneSelection = nullptr;
        first.m->boneKeyIndices = nullptr;
        first.m->morphKeyIndices = nullptr;
        CHECK(viewport_corner_settings::SetShortcutViewportPickBoneEnabled(false));
        app->EditMode() = mode;
        app->SetSelectedModelSlot(7);
        first.m->selectedBone = 0;
        const auto checkAttachment = [&] {
            CHECK(GetCapture() != observed.window);
            CHECK(app->CameraYaw() == 0.f);
            CHECK(observed.changes == 1 && observed.row == 2);
            CHECK(app->EditMode() == mode);
        };
        for (WPARAM modifiers : {0, MK_CONTROL, MK_SHIFT}) {
            observed.changes = 0;
            app->SetSelectedModelSlot(7);
            pressRight(WM_RBUTTONDOWN, modifiers != 0, modifiers);
            releaseRight(359);
            CHECK(observed.changes == 0 && bone.trans[1] == 0.f && !first.physicsState[0] && history.UndoCount() == 0);
        }
        observed.changes = 0;
        pressRight(WM_RBUTTONDOWN, true);
        dispatch(observed.window, WM_MOUSEMOVE, MK_RBUTTON, MAKELPARAM(369, 160));
        CHECK(std::fabs(app->CameraYaw() + .1f) < .0001f);
        // Returning to the target after crossing the drag threshold stays a drag.
        releaseRight();
        CHECK(std::fabs(app->CameraYaw() + .01f) < .0001f && history.UndoCount() == 1);
        CHECK(observed.changes == 0 && bone.trans[1] == 0.f && !first.physicsState[0]);
        CHECK(history.History(false) == MMS_OK && app->CameraYaw() == 0.f);
        observed.changes = 0;
        pressRight(WM_RBUTTONDOWN, true);
        dispatch(observed.window, WM_KEYDOWN, VK_ESCAPE, 0);
        releaseRight();
        CHECK(observed.changes == 0 && bone.trans[1] == 0.f && history.UndoCount() == 0);
        pressRight(WM_RBUTTONDBLCLK, false);
        CHECK(app->EditMode() != mode);
        app->EditMode() = mode;
        if (remap) {
            const auto setChord = [](WORD chord) {
                const auto json = R"({"viewport.surfacePick":)" + std::to_string(chord) + "}";
                CHECK(system_settings::WriteSection("shortcuts", json) == system_settings::Result::Ok);
                shortcut_settings::Reload();
                CHECK(shortcut_settings::SurfacePickChord() == chord);
            };
            const auto unchanged = [&] {
                CHECK(GetCapture() != observed.window && app->EditMode() == mode);
                CHECK(!app->BoneBoxSelectionActive() && first.m->selectedBone == 0);
                CHECK(observed.changes == 0 && bone.trans[1] == 0.f && !first.physicsState[0] && history.UndoCount() == 0);
            };
            struct Gesture { WORD chord; WPARAM modifiers; int key; };
            const Gesture gestures[] = {
                {MAKEWORD(VK_RBUTTON, HOTKEYF_CONTROL), MK_CONTROL, VK_CONTROL},
                {MAKEWORD(VK_LBUTTON, HOTKEYF_SHIFT), MK_SHIFT, VK_SHIFT},
                {MAKEWORD(VK_LBUTTON, VK_F8), 0, VK_F8},
            };
            for (const auto& gesture : gestures) {
                setChord(gesture.chord);
                const bool left = LOBYTE(gesture.chord) == VK_LBUTTON;
                const UINT down = left ? WM_LBUTTONDOWN : WM_RBUTTONDOWN;
                const UINT twice = left ? WM_LBUTTONDBLCLK : WM_RBUTTONDBLCLK;
                const UINT up = left ? WM_LBUTTONUP : WM_RBUTTONUP;
                const WPARAM held = (left ? MK_LBUTTON : MK_RBUTTON) | gesture.modifiers;
                // Neither the previous default nor a superset of the assigned keys may attach.
                pressRight(WM_RBUTTONDOWN, true);
                releaseRight(359);
                unchanged();
                mouse(down, held | (left ? MK_CONTROL : MK_SHIFT), gesture.key, 359);
                mouse(up, 0, 0, 359);
                unchanged();
                mouse(down, held, gesture.key, 359);
                dispatch(observed.window, WM_KEYDOWN, VK_ESCAPE, 0);
                mouse(up, 0, 0, 359);
                unchanged();
                mouse(down, held, gesture.key, 359);
                mouse(WM_MOUSEMOVE, held, gesture.key, 369);
                mouse(up, gesture.modifiers, gesture.key, 359);
                unchanged();
                // Sample the chord on press, then release the key before or after the mouse.
                for (bool keyFirst : {false, true}) {
                    observed.changes = 0;
                    observed.row = -1;
                    mouse(keyFirst ? twice : down, held, gesture.key, 359);
                    CHECK(GetCapture() == observed.window && !app->BoneBoxSelectionActive());
                    CHECK(bone.trans[1] == 0.f && history.UndoCount() == 0);
                    if (keyFirst) dispatch(observed.window, WM_KEYUP, gesture.key, 0);
                    mouse(up, keyFirst ? 0 : gesture.modifiers, keyFirst ? 0 : gesture.key, 360);
                    if (!keyFirst) dispatch(observed.window, WM_KEYUP, gesture.key, 0);
                    checkAttachment();
                }
                if (gesture.key == VK_SHIFT) {
                    observed.changes = 0;
                    app->EditMode() = ViewportEditMode::Bone;
                    mouse(down, held, gesture.key, 359);
                    mouse(WM_MOUSEMOVE, held, gesture.key, 369);
                    CHECK(app->BoneBoxSelectionActive() && app->BoneBoxStartX() == 359 && app->BoneBoxStartY() == 160);
                    mouse(up, gesture.modifiers, gesture.key, 369);
                    app->EditMode() = mode;
                    unchanged();
                }
            }
            setChord(MAKEWORD(VK_RBUTTON, HOTKEYF_ALT));
        }
        mdl::KeyPoolDestroy(app->CameraKeys());
        app->CameraKeys() = nullptr;
    }
    app->FloatingWindow() = nullptr;
    CHECK(system_settings::WriteSection("shortcuts", R"({"viewport.surfacePick":0})") == system_settings::Result::Ok);
    shortcut_settings::Reload();
    g_Block = previous;
    app->Renderer() = nullptr;
    device->Release();
    d3d->Release();

    // A legacy combo has zero item data. Its row follows the draw order
    // even when the separate calculation order is stale.
    app->ModelSlot(3) = nullptr;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    add(L"Camera", 0);
    add(L"First", 0);
    click(open());
    closed(false, 1, 2);
    app->ModelSlot(7) = nullptr;
}
