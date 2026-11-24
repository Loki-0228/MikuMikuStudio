namespace delete_prompt_viewport {
struct State {
    MMDApp* app;
    RECT sample;
    unsigned response;
    unsigned prompts = 0;
};
State* active = nullptr;
LRESULT CALLBACK Observe(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_ACTIVATE && active) {
        HWND prompt = reinterpret_cast<HWND>(wp);
        if (GetDlgItem(prompt, IDOK) && GetDlgItem(prompt, IDCANCEL)) {
            ++active->prompts;
            auto* app = active->app;
            const bool mutation = app->SceneMutationInProgress();
            std::printf("DELETE_PROMPT response=%u mutation=%d ownerEnabled=%d\n",
                active->response, mutation, IsWindowEnabled(app->MainWindow()));
            auto* device = app->Renderer()->device;
            Check(SUCCEEDED(device->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF14BC71u, 1, 0)),
                "mark the render target before requesting a modal redraw");
            RedrawWindow(app->MainWindow(), &active->sample, nullptr,
                         RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
            const bool presented = PresentViewportPreview(app);
            auto pixels = ReadGizmoPixels(device, active->sample);
            size_t marked = 0, black = 0;
            for (auto color : pixels) {
                color &= 0x00FFFFFF;
                marked += color == 0x14BC71;
                black += color == 0;
            }
            std::printf("DELETE_PROMPT pixels=%zu marker=%zu black=%zu\n",pixels.size(),marked,black);
            Check(!mutation && presented, "confirmation permits the ordinary modal viewport presentation");
            Check(!pixels.empty() && marked < pixels.size()/4 && black < pixels.size()*3/4,
                "the model viewport renders a nonblack image into the device during confirmation");
            PostMessageW(prompt, WM_COMMAND, active->response, 0);
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
void Run(MMDApp* app, const wchar_t* path) {
    Check(isolated_test_desktop::active, "display the real confirmation only on a private desktop");
    ShowWindow(app->MainWindow(),SW_SHOWNOACTIVATE);
    LoadModelFile(app,path,false);
    Check(app->SelectedModel() && !app->CameraMode(),"load the PMX fixture for model editing");
    auto* original=app->SelectedModel();
    FrameDriver(app);
    const RECT sample=app->ViewportRect();
    Check(!IsRectEmpty(&sample),"obtain live editor viewport");
    State state{app,sample,IDCANCEL};
    active=&state;
    HHOOK hook=SetWindowsHookExW(WH_CBT,Observe,nullptr,GetCurrentThreadId());
    Check(hook!=nullptr,"observe the real deletion dialog");
    SendMessageW(app->MainWindow(),WM_COMMAND,437,0);
    Check(state.prompts==1&&app->SelectedModel()==original,"cancel leaves the original selected model");
    state.response=IDOK;
    SendMessageW(app->MainWindow(),WM_COMMAND,437,0);
    Check(state.prompts==2&&!app->ModelSlot(0),"confirm deletes the model after the prompt closes");
    UnhookWindowsHookEx(hook);
    active=nullptr;
    SendMessageW(app->MainWindow(),WM_COMMAND,400,0);
    Check(app->ModelSlot(0)!=nullptr,"the ordinary undo control restores the deleted model");
    std::puts("PASS model delete prompt viewport and undo");
}
}
