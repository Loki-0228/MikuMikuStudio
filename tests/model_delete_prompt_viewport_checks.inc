namespace delete_prompt_viewport {
constexpr UINT_PTR kProbeTimer = 0x4D53;
constexpr D3DCOLOR kMarker = 0xFF14BC71u;
enum class Phase { FirstVisibleFrame, ExposedFrame, RestoredFrame };
struct State {
    MMDApp* app;
    RECT sample;
    unsigned response;
    unsigned prompts = 0;
    bool clearAccessorySelection = false;
    bool nativeDx12 = false;
    HWND dialog = nullptr;
    Phase phase = Phase::FirstVisibleFrame;
    std::uint64_t previousPresents = 0;
    ULONGLONG deadline = 0;
};
State* active = nullptr;

void CheckDx9Image(const State& state) {
    const auto pixels = ReadGizmoPixels(state.app->Renderer()->device, state.sample);
    size_t marked = 0, black = 0;
    for (auto color : pixels) {
        color &= 0x00FFFFFF;
        marked += color == (kMarker & 0x00FFFFFF);
        black += color == 0;
    }
    std::printf("DELETE_PROMPT pixels=%zu marker=%zu black=%zu\n", pixels.size(), marked, black);
    Check(!pixels.empty() && marked < pixels.size()/4 && black < pixels.size()*3/4,
          "the GPU viewport contains the scene");
}

void Expose(State& state, Phase next) {
    state.phase = next;
    state.previousPresents = state.app->frameRate.presentedFrames;
    state.deadline = GetTickCount64() + 10000;
    if (state.nativeDx12) {
        const HWND scene = dx12_delete_prompt::sceneWindow;
        Check(scene && IsWindowVisible(scene) && GetParent(scene) == state.app->MainWindow(),
              "locate the visible swap-chain child for ordinary viewport exposure");
        Check(InvalidateRect(scene, nullptr, TRUE), "expose the DX12 presentation child");
    } else {
        Check(InvalidateRect(state.app->MainWindow(), &state.sample, TRUE), "expose the D3D9 owner viewport");
    }
}

void CALLBACK ObserveVisibleDialog(HWND prompt, UINT, UINT_PTR, DWORD) {
    if (!active || active->dialog != prompt) return;
    auto& state = *active;
    auto* app = state.app;
    Check(IsWindowVisible(prompt) && !IsWindowEnabled(app->MainWindow()) && !app->SceneMutationInProgress(),
          "observe an open deletion confirmation while its owner is disabled");
    const auto filename = L"prompt-" + std::to_wstring(state.prompts);
    const auto presented = app->frameRate.presentedFrames;
    if (presented <= state.previousPresents) {
        if (GetTickCount64() < state.deadline) return;
        std::fprintf(stderr, "prompt=%u phase=%d presented=%llu before=%llu\n", state.prompts,
                     static_cast<int>(state.phase), presented, state.previousPresents);
        Check(false, state.phase == Phase::FirstVisibleFrame
              ? "opening the confirmation must naturally present before any test exposure"
              : "the production modal message loop must present following viewport exposure");
    }
    std::printf("DELETE_PROMPT response=%u phase=%d natural presents=%llu -> %llu\n",
                state.response, static_cast<int>(state.phase), state.previousPresents, presented);
    if (state.phase == Phase::FirstVisibleFrame) {
        // This timer runs after normal activation inside MessageBox's own loop.
        // Observe the retained frame before introducing any artificial damage.
        if (state.nativeDx12) {
            dx12_delete_prompt::CheckCapture(app, filename + L"-retained.bmp", false);
            app->state.blackBackgroundEnabled = 1;
        } else {
            CheckDx9Image(state);
            Check(SUCCEEDED(app->Renderer()->device->Clear(0, nullptr, D3DCLEAR_TARGET, kMarker, 1, 0)),
                  "mark the GPU backbuffer before exposing the owner");
        }
        Expose(state, Phase::ExposedFrame);
        return;
    }
    if (state.nativeDx12 && state.phase == Phase::ExposedFrame) {
        dx12_delete_prompt::CheckCapture(app, filename + L"-changed.bmp", true);
        app->state.blackBackgroundEnabled = 0;
        Expose(state, Phase::RestoredFrame);
        return;
    }
    if (state.nativeDx12) dx12_delete_prompt::CheckCapture(app, filename + L"-restored.bmp", false);
    else CheckDx9Image(state);
    if (state.clearAccessorySelection)
        SendDlgItemMessageW(app->MainWindow(), panel::kAccessoryCombo, CB_SETCURSEL, -1, 0);
    KillTimer(prompt, kProbeTimer);
    Check(PostMessageW(prompt, WM_COMMAND, state.response, 0), "answer the visible model or accessory confirmation");
}

LRESULT CALLBACK Observe(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_ACTIVATE && active) {
        HWND prompt = reinterpret_cast<HWND>(wp);
        if (prompt != active->dialog && GetWindow(prompt, GW_OWNER) == active->app->MainWindow() &&
            GetDlgItem(prompt, IDOK) && GetDlgItem(prompt, IDCANCEL)) {
            ++active->prompts;
            active->dialog = prompt;
            active->phase = Phase::FirstVisibleFrame;
            active->previousPresents = active->app->frameRate.presentedFrames;
            active->deadline = GetTickCount64() + 10000;
            Check(SetTimer(prompt, kProbeTimer, 50, ObserveVisibleDialog) != 0,
                  "observe the deletion confirmation from inside its message loop");
        }
    } else if (code == HCBT_DESTROYWND && active && reinterpret_cast<HWND>(wp) == active->dialog) {
        active->dialog = nullptr;
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void WaitForEditorFrame(MMDApp* app) {
    const auto before = app->frameRate.presentedFrames;
    const auto deadline = GetTickCount64() + 10000;
    Check(InvalidateRect(app->MainWindow(), &app->ViewportRect(), FALSE), "expose the enabled editor");
    while (app->frameRate.presentedFrames <= before && GetTickCount64() < deadline) {
        MSG message{};
        for (int count = 0; count < 16 && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++count) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        updates::SafePoint(app);
        if (app->frameRate.presentedFrames <= before)
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 16, QS_ALLINPUT);
    }
    Check(app->frameRate.presentedFrames > before, "enabled editor presents through its ordinary message pump");
}
void Run(MMDApp* app, const wchar_t* path, bool nativeDx12 = false) {
    Check(isolated_test_desktop::active, "display the real confirmation only on a private desktop");
    ShowWindow(app->MainWindow(),SW_SHOWNOACTIVATE);
    if (!nativeDx12) EnableD3D12Native(false);
    const bool accessory = std::filesystem::path(path).extension() == L".x";
    if (accessory) {
        accessory_import::LoadFromEditor(path);
        Check(app->SelectedAccessorySlot() == 0 && app->AccessorySlot(0), "load and select the X fixture");
    } else {
        LoadModelFile(app, path, false);
        Check(app->SelectedModel() && !app->CameraMode(), "load the PMX fixture for model editing");
    }
    const auto object = [&]() -> const void* {
        if (accessory) return app->AccessorySlot(0);
        return app->ModelSlot(0);
    };
    const void* original = object();
    const unsigned command = accessory ? 473 : 437;
    if (nativeDx12) dx12_delete_prompt::Enable(app);
    Check(updates::Initialize(app), "initialize the same viewport coordinator used by WinMain");
    WaitForEditorFrame(app);
    if (nativeDx12) dx12_delete_prompt::CaptureBaseline(app, path);
    const RECT sample=app->ViewportRect();
    Check(!IsRectEmpty(&sample),"obtain live editor viewport");
    const auto modelMask = [&] {
        RECT center = sample;
        InflateRect(&center, -(sample.right - sample.left) / 4, -(sample.bottom - sample.top) / 4);
        const auto pixels = ReadGizmoPixels(app->Renderer()->device, center);
        std::vector<bool> mask;
        mask.reserve(pixels.size());
        for (DWORD pixel : pixels) {
            const auto blue = pixel & 255;
            mask.push_back(blue > (std::max)((pixel >> 8) & 255, (pixel >> 16) & 255) + 30);
        }
        return mask;
    };
    std::vector<bool> before;
    if (!nativeDx12 && !accessory) {
        before = modelMask();
        const auto blue = std::count(before.begin(), before.end(), true);
        std::printf("D3D9 baseline blue PMX pixels=%zu of %zu\n", size_t(blue), before.size());
        Check(size_t(blue) > before.size() / 200, "identify the blue PMX in the D3D9 backbuffer");
    }
    const auto checkRestoredModel = [&](const wchar_t* file) {
        if (accessory) return;
        if (nativeDx12) {
            // Scene mutation presents one D3D9 frame while replacing the native swap chain.
            const auto deadline = GetTickCount64() + 10000;
            do {
                WaitForEditorFrame(app);
                dx12_delete_prompt::sceneWindow = FindWindowExW(app->MainWindow(), nullptr,
                    viewport_presentation_windows::kNativeScene, nullptr);
            } while (!IsWindowVisible(dx12_delete_prompt::sceneWindow) && GetTickCount64() < deadline);
            dx12_delete_prompt::CheckCapture(app, file, false);
        } else {
            WaitForEditorFrame(app);
            Check(modelMask() == before, "undo restores the D3D9 PMX silhouette to its original pixels");
        }
    };
    State state{app,sample,IDCANCEL};
    state.nativeDx12 = nativeDx12;
    active=&state;
    HHOOK hook=SetWindowsHookExW(WH_CBT,Observe,nullptr,GetCurrentThreadId());
    Check(hook!=nullptr,"observe the real deletion dialog");
    SendMessageW(app->MainWindow(),WM_COMMAND,command,0);
    Check(state.prompts == 1 && object() == original, "cancel retains the original object");
    Check(accessory ? app->SelectedAccessorySlot() == 0 : app->SelectedModel() == original,
          "cancel retains the original selection");
    Check(IsWindowEnabled(app->MainWindow()), "cancel re-enables the editor");
    WaitForEditorFrame(app);
    if (nativeDx12) dx12_delete_prompt::CheckCapture(app, L"after-cancel.bmp", false);
    else CheckDx9Image(state);
    state.response=IDOK;
    if (accessory) {
        const auto row = SendDlgItemMessageW(app->MainWindow(), panel::kAccessoryCombo, CB_GETCURSEL, 0, 0);
        state.clearAccessorySelection = true;
        SendMessageW(app->MainWindow(), WM_COMMAND, command, 0);
        Check(state.prompts == 2 && object() == original, "selection cleared during confirmation cancels deletion");
        SendDlgItemMessageW(app->MainWindow(), panel::kAccessoryCombo, CB_SETCURSEL, row, 0);
        state.clearAccessorySelection = false;
    }
    SendMessageW(app->MainWindow(),WM_COMMAND,command,0);
    Check(state.prompts == (accessory ? 3u : 2u) && !object(),"confirm deletes the object after the prompt closes");
    UnhookWindowsHookEx(hook);
    active=nullptr;
    SendMessageW(app->MainWindow(),WM_COMMAND,400,0);
    Check(object() == original, "the ordinary undo control restores the retained object");
    checkRestoredModel(L"after-undo.bmp");
    SendMessageW(app->MainWindow(), WM_COMMAND, 401, 0);
    Check(!object(), "the ordinary redo control removes the restored object");
    SendMessageW(app->MainWindow(), WM_COMMAND, 400, 0);
    Check(object() == original, "undo after redo restores the same object");
    checkRestoredModel(L"after-second-undo.bmp");
    std::printf("PASS %s delete prompt viewport and undo\n", accessory ? "accessory" : "model");
}
}
