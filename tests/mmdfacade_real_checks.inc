#include "../src/plugins/history_runtime.hpp"
#include <shellapi.h>
#include <shlobj.h>
namespace mmdfacade_real_checks {
using namespace mikumikustudio;
unsigned dialogs = 0;
HWND modelInfoOwner = nullptr;
unsigned modelConfirmations = 0;
unsigned expectedModels = 1;
bool locatingAnchor = false;
bool anchorSelected = false;
HWND deleteOwner = nullptr;
bool deleteConfirmed = false;
const wchar_t* pickerPath = nullptr;
bool pickerSubmitted = false;

void CALLBACK SubmitModelPicker(HWND dialog, UINT, UINT_PTR timer, DWORD) {
    KillTimer(dialog, timer);
    if (!pickerPath || GetWindow(dialog, GW_OWNER) != modelInfoOwner || pickerSubmitted) return;
    struct Fields { HWND edit{}; unsigned count{}; } fields;
    EnumChildWindows(dialog, [](HWND child, LPARAM param) -> BOOL {
        auto& result = *reinterpret_cast<Fields*>(param);
        wchar_t cls[32]{};
        GetClassNameW(child, cls, _countof(cls));
        const int id = GetDlgCtrlID(child);
        if ((id == 1148 || id == 1001) && !_wcsicmp(cls, L"Edit")) {
            result.edit = child;
            ++result.count;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&fields));
    const auto button = GetDlgItem(dialog, IDOK);
    if (fields.count == 1 && button && SetWindowTextW(fields.edit, pickerPath) &&
        PostMessageW(button, BM_CLICK, 0, 0)) {
        pickerSubmitted = true;
        return;
    }
    ++dialogs;
    PostMessageW(dialog, WM_CLOSE, 0, 0);
}
struct Failure { const char* reason; };
void Check(bool ok, const char* reason) {
    if (!ok) throw Failure{reason};
}

// Keep the hidden-host guard, but let an import error unwind through normal
// plugin shutdown. Only the editor model confirmation is expected during a drop.
LRESULT CALLBACK GuardEffekseerProbe(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_ACTIVATE) {
        const HWND dialog = reinterpret_cast<HWND>(wp);
        wchar_t cls[32]{};
        GetClassNameW(dialog,cls,32);
        if (std::wcscmp(cls,L"#32770")==0) {
            wchar_t title[64]{};
            GetWindowTextW(dialog, title, _countof(title));
            if (locatingAnchor && !anchorSelected && GetWindow(dialog, GW_OWNER) == modelInfoOwner &&
                !std::wcscmp(title, L"Load project") && GetDlgItem(dialog, 687)) {
                wchar_t action[96]{};
                GetDlgItemTextW(dialog, 687, action, _countof(action));
                if (!std::wcscmp(action, L"Locate and load the model file")) {
                    anchorSelected = true;
                    PostMessageW(GetDlgItem(dialog, 687), BM_CLICK, 0, 0);
                    return 1;
                }
            }
            if (deleteOwner && !deleteConfirmed && GetWindow(dialog, GW_OWNER) == deleteOwner &&
                !std::wcscmp(title, L"Delete model") && GetDlgItem(dialog, IDOK) && GetDlgItem(dialog, IDCANCEL)) {
                deleteConfirmed = true;
                PostMessageW(GetDlgItem(dialog, IDOK), BM_CLICK, 0, 0);
                return 1;
            }
            if (pickerPath && !pickerSubmitted && GetWindow(dialog, GW_OWNER) == modelInfoOwner &&
                !_wcsicmp(title, L"load model") && SetTimer(dialog, 0x45b1, 100, SubmitModelPicker))
                return CallNextHookEx(nullptr, code, wp, lp);
            if (modelInfoOwner && GetWindow(dialog, GW_OWNER) == modelInfoOwner &&
                !std::wcscmp(title, L"model infomation") && modelConfirmations < expectedModels &&
                GetDlgItem(dialog, IDOK) && GetDlgItem(dialog, IDCANCEL)) {
                ++modelConfirmations;
                PostMessageW(GetDlgItem(dialog, IDOK), BM_CLICK, 0, 0);
                return 1;
            }
            ++dialogs;
            std::fputs("FAIL: unexpected dialog during Effekseer probe\n",stderr);
            PrintDialogText(dialog,0);
            EnumChildWindows(dialog,PrintDialogText,0);
            const int cancel = GetDlgItem(dialog,IDCANCEL) ? IDCANCEL : IDNO;
            if (HWND button = GetDlgItem(dialog,cancel))
                PostMessageW(button,BM_CLICK,0,0);
            else
                PostMessageW(dialog,WM_CLOSE,0,0);
            return 1;
        }
    }
    return GuardCameraLoadProbe(code,wp,lp);
}

LRESULT CALLBACK RejectDialog(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_ACTIVATE && GetDlgItem(reinterpret_cast<HWND>(wp),IDOK)) {
        ++dialogs;
        wchar_t message[1024]{}; GetDlgItemTextW(reinterpret_cast<HWND>(wp),0xffff,message,1024);
        std::printf("Unexpected plugin dialog: %ls\n",message);
    }
    return CallNextHookEx(nullptr,code,wp,lp);
}
std::vector<uint32_t> Pixels(MMDApp* app, const wchar_t* output) {
    auto* device = app->Renderer()->device;
    Microsoft::WRL::ComPtr<IDirect3DSurface9> source, resolved, cpu;
    Check(SUCCEEDED(device->GetBackBuffer(0,0,D3DBACKBUFFER_TYPE_MONO,&source)), "Effekseer backbuffer");
    D3DSURFACE_DESC desc{}; source->GetDesc(&desc);
    Check(SUCCEEDED(device->CreateRenderTarget(desc.Width,desc.Height,D3DFMT_A8R8G8B8,D3DMULTISAMPLE_NONE,0,FALSE,&resolved,nullptr)), "Effekseer resolve target");
    Check(SUCCEEDED(device->StretchRect(source.Get(),nullptr,resolved.Get(),nullptr,D3DTEXF_NONE)), "Effekseer resolve image");
    Check(SUCCEEDED(device->CreateOffscreenPlainSurface(desc.Width,desc.Height,D3DFMT_A8R8G8B8,D3DPOOL_SYSTEMMEM,&cpu,nullptr)), "Effekseer CPU surface");
    Check(SUCCEEDED(device->GetRenderTargetData(resolved.Get(),cpu.Get())), "Effekseer read pixels");
    D3DLOCKED_RECT lock{}; Check(SUCCEEDED(cpu->LockRect(&lock,nullptr,D3DLOCK_READONLY)), "Effekseer lock pixels");
    std::vector<uint32_t> result(size_t(desc.Width)*desc.Height);
    for (UINT y=0;y<desc.Height;++y)
        std::memcpy(result.data()+size_t(y)*desc.Width,static_cast<const char*>(lock.pBits)+y*lock.Pitch,desc.Width*4);
    cpu->UnlockRect();
    std::ofstream image(std::filesystem::path(output),std::ios::binary);
    image << "P6\n" << desc.Width << ' ' << desc.Height << "\n255\n";
    for (auto pixel:result) { const char rgb[]{char(pixel>>16),char(pixel>>8),char(pixel)}; image.write(rgb,3); }
    return result;
}
size_t Difference(const std::vector<uint32_t>& a,const std::vector<uint32_t>& b) {
    Check(a.size()==b.size(),"consistent render dimensions"); size_t count=0;
    for(size_t i=0;i<a.size();++i) if((a[i]&0xffffff)!=(b[i]&0xffffff)) ++count;
    return count;
}
// Sending window messages directly skips the input hooks. Exercise the callbacks registered
// by this test host on its UI thread without sending input to the interactive desktop.
class InputRegistration {
    using Install = decltype(&SetWindowsHookExW);
    static inline Install install = nullptr;
    static inline HOOKPROC keyboard = nullptr;
    static inline HOOKPROC mouse = nullptr;
    static inline unsigned keyboardCount = 0, mouseCount = 0;
    bool installed = false;
    static HHOOK WINAPI Observe(int kind, HOOKPROC proc, HINSTANCE module, DWORD thread) {
        const auto result = install(kind, proc, module, thread);
        if (result && !module && thread == GetCurrentThreadId()) {
            if (kind == WH_KEYBOARD) { keyboard = proc; ++keyboardCount; }
            if (kind == WH_MOUSE) { mouse = proc; ++mouseCount; }
        }
        return result;
    }
public:
    bool Begin() {
        const auto init = MH_Initialize();
        if (init != MH_OK && init != MH_ERROR_ALREADY_INITIALIZED) return false;
        auto target = reinterpret_cast<void*>(&SetWindowsHookExW);
        installed = MH_CreateHook(target, reinterpret_cast<void*>(&Observe),
                                  reinterpret_cast<void**>(&install)) == MH_OK;
        return installed && MH_EnableHook(target) == MH_OK;
    }
    void End() {
        if (installed) MH_RemoveHook(reinterpret_cast<void*>(&SetWindowsHookExW));
        installed = false;
    }
    ~InputRegistration() { End(); }
    HOOKPROC Keyboard() const { return keyboardCount == 1 ? keyboard : nullptr; }
    HOOKPROC Mouse() const { return mouseCount == 1 ? mouse : nullptr; }
};

// GetCursorPos requires the input desktop. Give the UI thread a deterministic
// starting point for the button press without moving the user's cursor.
struct TestCursor {
    static inline decltype(&GetCursorPos) native = nullptr;
    static inline thread_local const POINT* origin = nullptr;
    static BOOL WINAPI Read(POINT* out) {
        if (!origin || !out) return native(out);
        *out = *origin;
        return TRUE;
    }
    static int DisplayCount() {
        ShowCursor(TRUE);
        return ShowCursor(FALSE);
    }
};

void CheckOriginalMouse(MMDApp* app, HOOKPROC mouse, plugins::SharedHistory& history, bool record,
                        const std::vector<mdl::CameraKey>& keys) {
    FrameSceneOutputScope viewport(app);
    Check(mouse && viewport.Ready(), "registered mouse hook and active viewport");
    const auto rect = app->ViewportRect();
    const HWND window = app->MainWindow();
    const POINT client{(rect.left+rect.right)/2, (rect.top+rect.bottom)/2};
    POINT screen = client;
    Check(ClientToScreen(window, &screen), "mouse origin in screen coordinates");
    const auto width = app->RenderWidth();
    const auto pool = mdl::KeyPoolIdentity(app->CameraKeys());
    Check(width > 0 && pool && GetFocus()==window && !GetCapture(), "idle camera viewport");
    const auto unchanged = [&] {
        return app->RenderWidth()==width && mdl::KeyPoolIdentity(app->CameraKeys())==pool &&
            keys.size()==mdl::KeyPoolCapacity(app->CameraKeys()) &&
            !std::memcmp(keys.data(),app->CameraKeys(),keys.size()*sizeof(mdl::CameraKey));
    };
    const auto reset = [&] {
        app->CameraPitch()=app->CameraYaw()=app->CameraRoll()=0;
        app->CameraPositionX()=app->CameraPositionY()=app->CameraPositionZ()=0;
        app->CameraDistance()=-30;
    };
    const auto pose = [&](float yaw, float pitch, float z, float distance) {
        return std::abs(app->CameraYaw()-yaw)<.0001f && std::abs(app->CameraPitch()-pitch)<.0001f &&
            app->CameraRoll()==0 && app->CameraPositionX()==0 && app->CameraPositionY()==0 &&
            app->CameraPositionZ()==z && app->CameraDistance()==distance;
    };
    const auto target = reinterpret_cast<void*>(&GetCursorPos);
    Check(MH_CreateHook(target, reinterpret_cast<void*>(&TestCursor::Read),
                        reinterpret_cast<void**>(&TestCursor::native)) == MH_OK, "isolate cursor position");
    struct Guard {
        void* target;
        ~Guard() { TestCursor::origin=nullptr; MH_RemoveHook(target); }
    } guard{target};
    Check(MH_EnableHook(target)==MH_OK, "enable test cursor position");
    const auto previous = TestCursor::DisplayCount();
    // WH_MOUSE observes screen coordinates before the real window handles
    // the client message. A peek never dispatches a window message.
    const auto send = [&](UINT message, int x, int y, int code=HC_ACTION) {
        MOUSEHOOKSTRUCT event{};
        event.hwnd = window;
        event.wHitTestCode = HTCLIENT;
        event.pt = {screen.x+x,screen.y+y};
        TestCursor::origin = &event.pt;
        mouse(code, message, reinterpret_cast<LPARAM>(&event));
        TestCursor::origin = nullptr;
        if (code==HC_ACTION)
            SendMessageW(window, message, message==WM_LBUTTONUP ? 0 : MK_LBUTTON,
                         MAKELPARAM(client.x+x,client.y+y));
    };
    const auto trace = [&](const char* stage) {
        std::printf("Camera WH_MOUSE %s cursor=%d captured=%d yaw=%g pitch=%g Z=%g distance=%g width=%d undo=%zu\n",
            stage, TestCursor::DisplayCount(), GetCapture()==window, app->CameraYaw(), app->CameraPitch(),
            app->CameraPositionZ(), app->CameraDistance(), app->RenderWidth(), history.UndoCount());
    };
    const auto drag = [&] {
        const auto before = history.UndoCount();
        send(WM_LBUTTONDOWN,0,0);
        trace("press");
        const bool pressed = GetCapture()==window && TestCursor::DisplayCount()==previous-1 &&
            pose(0,0,0,-30) && app->RenderWidth()==width;
        send(WM_MOUSEMOVE,20,10);
        trace("move1");
        const bool first = pose(-.04f,-.02f,-30,0) && GetCapture()==window && app->RenderWidth()==width &&
            history.UndoCount()==before;
        send(WM_MOUSEMOVE,50,25);
        trace("move2");
        const bool second = pose(-.1f,-.05f,-30,0) && GetCapture()==window && app->RenderWidth()==width &&
            history.UndoCount()==before;
        // Always deliver the release, including for the unconfigured layout.
        send(WM_LBUTTONUP,50,25);
        trace("release");
        Check(pressed && !GetCapture() && TestCursor::DisplayCount()==previous,
              "original mouse drag captures, hides and restores the cursor");
        Check(first && second && pose(-.1f,-.05f,-30,0), "original mouse rotation and distance writeback");
        Check(unchanged() && history.UndoCount()==before+(record ? 1u : 0u),
              "one mouse adjustment when enabled, unchanged output width and camera keys");
        if (record) {
            SendMessageW(window,WM_COMMAND,400,0);
            Check(pose(0,0,0,-30) && unchanged() && history.UndoCount()==before,
                  "ordinary undo restores the entire drag and camera distance");
            SendMessageW(window,WM_COMMAND,401,0);
            Check(pose(-.1f,-.05f,-30,0) && unchanged() && history.UndoCount()==before+1,
                  "ordinary redo restores the final mouse preview");
        }
    };
    reset();
    drag();
    reset();
    const auto before = history.UndoCount(), redo = history.RedoCount();
    app->CameraMode()=0;
    send(WM_LBUTTONDOWN,0,0);
    const bool rejected = TestCursor::DisplayCount()==previous;
    send(WM_LBUTTONUP,0,0);
    app->CameraMode()=1;
    Check(rejected && TestCursor::DisplayCount()==previous && !GetCapture() && unchanged(),
          "model-mode click cannot lock the camera or hide the cursor");
    reset();
    send(WM_LBUTTONDOWN,0,0,HC_NOREMOVE);
    const bool peeked = TestCursor::DisplayCount()==previous && !GetCapture() && pose(0,0,0,-30);
    send(WM_LBUTTONDOWN,0,0);
    send(WM_MOUSEMOVE,20,10);
    send(WM_MOUSEMOVE,50,25,HC_NOREMOVE);
    send(WM_LBUTTONUP,50,25,HC_NOREMOVE);
    const bool preview = GetCapture()==window && TestCursor::DisplayCount()==previous-1 && pose(-.04f,-.02f,-30,0);
    const auto edit = GetDlgItem(window,417);
    SetFocus(edit);
    trace("lost-focus");
    const bool cancelled = edit && GetFocus()==edit && TestCursor::DisplayCount()==previous && pose(0,0,0,-30);
    send(WM_MOUSEMOVE,50,25);
    send(WM_LBUTTONUP,50,25);
    Check(peeked && preview, "mouse peeks cannot start, update or finish a drag");
    Check(cancelled && !GetCapture() && TestCursor::DisplayCount()==previous && pose(0,0,0,-30) &&
          history.UndoCount()==before && history.RedoCount()==redo && unchanged(),
          "focus loss restores the preview and cursor, stale move and release remain inert");
    SetFocus(window);
    Check(GetFocus()==window, "refocus viewport for another drag");
    reset();
    drag();
    std::puts("PASS original mouse previews, history, output width, focus cancellation and next drag");
}

void CheckCameraInput(MMDApp* app, bool original, HOOKPROC keyboard = nullptr, bool keyboardOnly = false,
                      HOOKPROC mouse = nullptr) {
    BYTE savedKeys[256]{}, keys[256]{};
    Check(GetKeyboardState(savedKeys) && SetKeyboardState(keys),"prepare camera keyboard state");
    struct Restore { BYTE* keys; ~Restore() { SetKeyboardState(keys); } } restore{savedKeys};
    app->CameraMode()=1; app->CameraPitch()=app->CameraYaw()=app->CameraRoll()=0;
    app->CameraPositionX()=app->CameraPositionY()=app->CameraPositionZ()=0;
    SetFocus(app->MainWindow());
    if (keyboard) Check(GetFocus()==app->MainWindow(),"keyboard input targets the main viewport");
    const auto count = mdl::KeyPoolCapacity(app->CameraKeys());
    std::vector<mdl::CameraKey> initial;
    if (keyboard) {
        Check(count && app->CameraKeys(),"initial camera key pool");
        initial.assign(app->CameraKeys(),app->CameraKeys()+count);
        keyboard(HC_NOREMOVE,'W',0x00110001);
        Check(app->CameraPositionZ()==0,"a keyboard peek cannot move the camera");
        keys[VK_CONTROL]=0x80;
        Check(SetKeyboardState(keys),"simulate a control shortcut");
        keyboard(HC_ACTION,'W',0x00110001);
        keys[VK_CONTROL]=0;
        Check(SetKeyboardState(keys) && app->CameraPositionZ()==0,"a shortcut cannot move the camera");
        keyboard(HC_ACTION,'W',0x40110001);
        keyboard(HC_ACTION,'W',LPARAM(0xc0110001u));
        Check(app->CameraPositionZ()==0,"releasing Ctrl first cannot turn a shortcut into motion");
        app->CameraMode()=0;
        keyboard(HC_ACTION,'W',0x00110001);
        app->CameraMode()=1;
        keyboard(HC_ACTION,'W',LPARAM(0xc0110001u));
        Check(app->CameraPositionZ()==0,"model mode cannot move the camera");
        const auto edit = GetDlgItem(app->MainWindow(), 417);
        SetFocus(edit);
        Check(edit && GetFocus()==edit,"focus real current frame edit");
        keyboard(HC_ACTION,'W',0x00110001);
        SetFocus(app->MainWindow());
        keyboard(HC_ACTION,'W',LPARAM(0xc0110001u));
        Check(GetFocus()==app->MainWindow() && app->CameraPositionZ()==0,"typing cannot move the camera");
    }
    if (keyboard) keyboard(HC_ACTION,'W',0x00110001);
    else SendMessageW(app->MainWindow(),WM_KEYDOWN,'W',1);
    std::printf("Camera position Z after %s W = %g\n",keyboard ? "WH_KEYBOARD" : "WM_KEYDOWN",app->CameraPositionZ());
    Check(std::abs(app->CameraPositionZ()-(original ? 4.f : 1.f))<.0001f,"real window routes camera W");
    if (keyboard) keyboard(HC_ACTION,'W',LPARAM(0xc0110001u));
    else SendMessageW(app->MainWindow(),WM_KEYUP,'W',LPARAM(1)<<31);
    Check(std::abs(app->CameraPositionZ()-(original ? 8.f : 1.f))<.0001f,"real window preserves actual plugin key release behavior");
    if (keyboard) {
        auto* history = plugins::NativeHistory(app);
        const bool record = !GetEnvironmentVariableW(L"MMDFACADE_TEST_DEFAULT_HISTORY", nullptr, 0);
        Check(history && (history->Mode()==plugins::SharedHistory::RecordingMode::AllOperations)==record,
              "actual adjustment history preference");
        std::printf("Camera Z after key release = %g, undo nodes = %zu\n",app->CameraPositionZ(),history->UndoCount());
        Check(history->UndoCount()==(record ? 2 : 0),"one adjustment per keyboard action when enabled");
        if (record) {
            SendMessageW(app->MainWindow(), WM_COMMAND, 400, 0);
            std::printf("Camera Z after Undo = %g\n",app->CameraPositionZ());
            Check(app->CameraPositionZ()==4,"ordinary undo of camera key release");
            SendMessageW(app->MainWindow(), WM_COMMAND, 401, 0);
            Check(app->CameraPositionZ()==8,"ordinary redo of camera key release");
        }
        app->CameraPositionX()=10; app->CameraPositionY()=20; app->CameraPositionZ()=30;
        keyboard(HC_ACTION,'D',0x00200001);
        Check(app->CameraPositionX()==12 && app->CameraPositionY()==20 && app->CameraPositionZ()==30,
              "cached root uses the newest host camera coordinates");
        keyboard(HC_ACTION,'D',0x40200001);
        Check(app->CameraPositionX()==14,"held key repeats follow a valid press");
        const auto frameEdit = GetDlgItem(app->MainWindow(),417);
        SetFocus(frameEdit);
        Check(frameEdit && GetFocus()==frameEdit,"held key leaves the viewport");
        SetFocus(app->MainWindow());
        Check(GetFocus()==app->MainWindow(),"return focus to the viewport");
        // Leaving the current-frame edit can re-evaluate the scene.
        const float afterFocus = app->CameraPositionX();
        const auto afterFocusCount = history->UndoCount();
        keyboard(HC_ACTION,'D',LPARAM(0xc0200001u));
        std::printf("Camera X before focus change=14, after focus=%g, after release=%g\n",
                    afterFocus, app->CameraPositionX());
        Check(app->CameraPositionX()==afterFocus && history->UndoCount()==afterFocusCount,
              "losing focus cancels the held key");
        Check(count==mdl::KeyPoolCapacity(app->CameraKeys()) &&
              !std::memcmp(initial.data(),app->CameraKeys(),count*sizeof(mdl::CameraKey)),
              "keyboard input and history leave camera keys unchanged");
        std::puts(record ? "PASS original keyboard move, undo, redo and unchanged camera keys" :
                           "PASS original keyboard move with adjustments unrecorded");
        if (keyboardOnly) return;
        CheckOriginalMouse(app,mouse,*history,record,initial);
        std::puts("PASS original keyboard and mouse hooks");
        return;
    }
    { FrameSceneOutputScope viewport(app); Check(viewport.Ready(),"hidden camera viewport scope");
    const auto rect=app->ViewportRect(); const POINT p{(rect.left+rect.right)/2,(rect.top+rect.bottom)/2};
    POINT originalCursor{}; GetCursorPos(&originalCursor);
    SendMessageW(app->MainWindow(),WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(p.x,p.y));
    std::printf("camera viewport=%ld,%ld,%ld,%ld capture=%d\n",rect.left,rect.top,rect.right,rect.bottom,GetCapture()==app->MainWindow());
    SendMessageW(app->MainWindow(),WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(p.x+50,p.y+25));
    std::printf("camera mouse yaw=%g pitch=%g capture=%d\n",app->CameraYaw(),app->CameraPitch(),GetCapture()==app->MainWindow());
    POINT end{p.x+50,p.y+25}; ClientToScreen(app->MainWindow(), &end);
    const float yaw = original ? -(end.x-originalCursor.x)/500.f : -.1f;
    const float pitch = original ? -(end.y-originalCursor.y)/500.f : -.05f;
    Check(std::abs(app->CameraYaw()-yaw)<.0001f && std::abs(app->CameraPitch()-pitch)<.0001f,"real window routes camera mouse look");
    SendMessageW(app->MainWindow(),WM_CANCELMODE,0,0);
    Check(!GetCapture(),"real window releases camera capture");
    }
    std::puts("PASS real window camera keyboard and mouse routing");
}

void Run(MMDApp* app,const wchar_t* effect,bool effekseerOnly) {
    struct DialogHook {
        HHOOK handle;
        ~DialogHook() { if (handle) UnhookWindowsHookEx(handle); }
    } guard{effekseerOnly ? nullptr : SetWindowsHookExW(WH_CBT,RejectDialog,nullptr,GetCurrentThreadId())};
    Check(effekseerOnly || guard.handle,"install plugin dialog guard");
    const bool original = GetEnvironmentVariableW(L"MMDFACADE_TEST_ORIGINAL_CAMERA", nullptr, 0) != 0;
    const auto cameraName = original ? L"MMDFirstPersonCamera.dll" : L"MMSFirstPersonCamera.dll";
    Check(dialogs==0,"unexpected Effekseer startup dialog");
    Check(GetModuleHandleW(L"EffekseerForMMD.dll")!=nullptr,"real Effekseer module loaded");
    if (effekseerOnly)
        Check(!GetModuleHandleW(L"MMDFirstPersonCamera.dll") && !GetModuleHandleW(L"MMSFirstPersonCamera.dll"),
              "standalone Effekseer probe requires no camera plugin");
    else
        Check(GetModuleHandleW(cameraName)!=nullptr,"real camera module loaded");
    Check(plugins::LegacyMmeStatus().loaded || GetEnvironmentVariableW(L"MMDFACADE_TEST_NO_MME",nullptr,0),"MME coexistence control");
    if(GetEnvironmentVariableW(L"MMDFACADE_TEST_MME_OFF",nullptr,0))
        SendMessageW(app->MainWindow(),WM_COMMAND,40006,0);
    if (!effekseerOnly) CheckCameraInput(app,original);

    Check(!app->ModelSlot(0),"empty model slot before Effekseer import");
    const bool drop = GetEnvironmentVariableW(L"MMDFACADE_TEST_FILE_DROP", nullptr, 0) != 0;
    const bool picker = GetEnvironmentVariableW(L"MMDFACADE_TEST_MODEL_PICKER", nullptr, 0) != 0;
    wchar_t phase[16]{};
    const auto phaseLength = GetEnvironmentVariableW(L"MMDFACADE_TEST_PROJECT_PHASE", phase, _countof(phase));
    Check(phaseLength < _countof(phase), "valid project probe phase");
    const bool save = !std::wcscmp(phase, L"save");
    const bool relative = !std::wcscmp(phase, L"relative");
    const bool reference = !std::wcscmp(phase, L"reference");
    const bool verify = !std::wcscmp(phase, L"verify");
    const bool reopen = relative || reference || verify || !std::wcscmp(phase, L"reopen");
    const bool assigned = GetEnvironmentVariableW(L"MMDFACADE_TEST_PROJECT_FX", nullptr, 0) != 0;
    const auto filename = verify ? L"relocated.pmm" : assigned ? L"assigned.pmm" :
                          relative ? L"relative.pmm" : L"roundtrip.pmm";
    const auto project = std::filesystem::path(effect).parent_path() / filename;
    Check(!phaseLength || ((save || reopen) && drop && effekseerOnly && isolated_test_desktop::active &&
        std::filesystem::is_regular_file(project.parent_path() / L"roundtrip.fixture")),
        "project check requires a runner-owned directory on a private desktop");
    const bool moved = GetEnvironmentVariableW(L"MMDFACADE_TEST_MOVE", nullptr, 0) != 0;
    Check((!assigned || (moved && reopen && plugins::LegacyMmeStatus().loaded)) &&
          (!(reference || verify) || assigned), "assigned project phases require MME and the relocation fixture");
    const bool relocate = moved && reopen && !reference && !verify;
    const auto anchor = project.parent_path() / L"anchor.pmd";
    const auto peerPath = project.parent_path() / L"block_peer.efk";
    const int primarySlot = moved ? 1 : 0;
    if (moved) {
        Check(phaseLength && std::filesystem::is_regular_file(anchor) && std::filesystem::is_regular_file(peerPath),
              "relocation fixture requires physical anchor and two samples");
        expectedModels = 2;
        app->EnglishUI() = 1;
        if (save) {
            LoadModelFile(app, anchor.c_str(), false);
            Check(app->ModelSlot(0) && !app->ModelSlot(1), "import relocation anchor");
        } else if (relocate) {
            locatingAnchor = true;
            modelInfoOwner = app->MainWindow();
            pickerPath = anchor.c_str();
        }
    }
    if (reopen) {
        app->EnglishUI() = 1;
        std::puts("Effekseer: reopen saved PMM in a fresh process");
        Check(LoadSceneFile(project.c_str()), "reopen saved PMM");
        Check(std::wstring(app->EnvFileName()) == project.native() && !app->SceneModified(),
              "open restores the saved project identity without edits");
        if (reference || verify) {
            Check(!anchorSelected && !pickerSubmitted && app->ModelSlot(0) &&
                  anchor.native() == mdl::Mdl(app->ModelSlot(0))->path, "open assigned project without relocation");
            std::puts("PASS project opened without a locator");
        }
        if (relocate) {
            locatingAnchor = false;
            modelInfoOwner = nullptr;
            pickerPath = nullptr;
            Check(anchorSelected && pickerSubmitted && app->ModelSlot(0) &&
                  anchor.native() == mdl::Mdl(app->ModelSlot(0))->path, "exactly one physical model confirmed");
            std::puts("PASS relocation anchor selected through the project picker");
        }
        Check(app->CurrentFrame() == 20 && !app->ModelSlot(moved ? 3 : 1), "reopen restores the playhead and model count");
    } else if (picker) {
        Check(!drop && effekseerOnly && isolated_test_desktop::active && std::filesystem::is_regular_file(effect),
              "model picker requires the test sample on a private desktop");
        app->EnglishUI() = 1;
        modelInfoOwner = app->MainWindow();
        pickerPath = effect;
        SendMessageW(modelInfoOwner, WM_COMMAND, 435, 0);
        pickerPath = nullptr;
        modelInfoOwner = nullptr;
        Check(pickerSubmitted, "submit unmodified sample via the editor model picker");
        std::puts("Effekseer: submitted raw sample via editor model picker");
    } else if (drop) {
        Check(effekseerOnly && isolated_test_desktop::active, "file drop requires private test desktop");
        std::puts("Effekseer: import unmodified sample through WM_DROPFILES");
        const auto chars = std::wcslen(effect) + 1;
        const auto peerChars = moved ? peerPath.native().size() + 1 : 0;
        auto memory = GlobalAlloc(GHND, sizeof(DROPFILES) + (chars + peerChars + 1) * sizeof(wchar_t));
        Check(memory != nullptr, "allocate drop");
        auto* files = static_cast<DROPFILES*>(GlobalLock(memory));
        Check(files != nullptr, "lock drop");
        files->pFiles = sizeof(DROPFILES);
        files->fWide = TRUE;
        auto* names = reinterpret_cast<wchar_t*>(files + 1);
        std::memcpy(names, effect, chars * sizeof(wchar_t));
        if (moved) std::memcpy(names + chars, peerPath.c_str(), peerChars * sizeof(wchar_t));
        GlobalUnlock(memory);
        if (GetEnvironmentVariableW(L"MMDFACADE_TEST_WIN32_STREAM", nullptr, 0)) {
            const auto handle = reinterpret_cast<HDROP>(memory);
            wchar_t path[257]{};
            const auto length = DragQueryFileW(handle, 0, path, _countof(path));
            DragFinish(handle);
            Check(length > 0 && length < _countof(path) && path == std::wstring(effect) + L".pmd.efk",
                  "original shell query supplies a logical model path");
            const auto stream = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            std::printf("Effekseer: shell path chars=%u Win32 stream=%d\n", length, stream != INVALID_HANDLE_VALUE);
            Check(stream != INVALID_HANDLE_VALUE, "Win32 logical file open");
            char signature[3]{}, name[21]{};
            DWORD count = 0;
            float version = 0;
            const bool complete = ReadFile(stream, signature, sizeof(signature), &count, nullptr) && count == 3 &&
                ReadFile(stream, &version, sizeof(version), &count, nullptr) && count == 4 &&
                ReadFile(stream, name, 20, &count, nullptr) && count == 20;
            Check(CloseHandle(stream) && complete && !std::memcmp(signature, "Pmd", 3) &&
                  version == 1.f && std::strlen(name) > 0, "Win32 original model stream");
            std::printf("PASS Win32 model stream signature, version and name bytes=%zu\n", std::strlen(name));
            return;
        }
        app->EnglishUI() = 1;
        modelInfoOwner = app->MainWindow();
        SendMessageW(modelInfoOwner, WM_DROPFILES, reinterpret_cast<WPARAM>(memory), 0);
        modelInfoOwner = nullptr;
        std::printf("Effekseer: editor confirmations=%u\n", modelConfirmations);
    } else {
        std::puts("Effekseer: import .efk through LoadModelFile");
        LoadModelFile(app,effect,false);
    }
    auto* raw=static_cast<unsigned char*>(app->ModelSlot(primarySlot));
    auto* peer = moved ? app->ModelSlot(2) : nullptr;
    if (moved) {
        Check(peer && raw && peer != raw && !app->ModelSlot(3) &&
              peerPath.native() + L".pmd.efk" == mdl::Mdl(peer)->path,
              "second logical model preserves its exact project directory and identity");
        Check(mdl::Mdl(peer)->morphCount == mdl::Mdl(raw)->morphCount && mdl::Morphs(peer) != mdl::Morphs(raw),
              "logical models have distinct morph storage");
        std::puts("PASS two separate logical model slots");
    }
    std::printf("Effekseer: model imported=%d dialogs=%u\n",raw!=nullptr,dialogs);
    Check(raw!=nullptr,"explicit .efk model import");
    Check(dialogs==0,"unexpected .efk import dialog");
    const std::wstring savedPath = mdl::Mdl(raw)->path;
    Check(drop ? savedPath == std::wstring(effect) + L".pmd.efk" : savedPath == effect,
          "saved model path matches the original file callback result");
#if !MMD_ORIGINAL_PROFILE
    if (GetEnvironmentVariableW(L"MMDFACADE_TEST_PREPARE", nullptr, 0)) {
        Check(drop && !phaseLength && !plugins::LegacyMmeStatus().loaded, "detached import setup");
        const auto cwd = std::filesystem::current_path();
        const auto revision = app->SceneRevision();
        {
            history_physics::ImportScene staging(*app->Physics());
            import_texture_cache::Preparation textures(*app->Renderer());
            model_import::Prepared prepared;
            const auto result = model_import::Prepare(*app, savedPath.c_str(), false, staging.Scene(), textures, prepared);
            std::printf("Effekseer: detached prepare result=%d\n", int(result));
            Check(result == model_import::Result::Ready && prepared.Object(), "prepare callback-backed model");
            const auto& model = *mdl::Mdl(prepared.Object());
            Check(savedPath == model.path && model.morphCount == mdl::Mdl(raw)->morphCount &&
                  model.boneCount == mdl::Mdl(raw)->boneCount && model.vertexCount == mdl::Mdl(raw)->vertexCount,
                  "detached model path and geometry match editor import");
        }
        Check(app->ModelSlot(0) == raw && !app->ModelSlot(1) && app->SceneRevision() == revision &&
              std::filesystem::current_path() == cwd, "detached import leaves active scene alone");
        std::puts("PASS detached preparation of callback-backed model");
    }
#endif
    int autoplay=-1, loop=-1;
    for(unsigned i=0;i<mdl::Mdl(raw)->morphCount;++i)
        if(text_encoding::MorphName(mdl::Morphs(raw)[i],false)==L"オート再生") autoplay=int(i);
        else if(text_encoding::MorphName(mdl::Morphs(raw)[i],false)==L"ループ") loop=int(i);
    Check(autoplay>=0 && loop>=0,"real template auto-play and loop morphs");
    app->CameraMode()=1; app->CameraPitch()=app->CameraYaw()=app->CameraRoll()=0;
    app->CameraPositionX()=app->CameraPositionY()=app->CameraPositionZ()=0;
    app->CameraDistance()=-400; app->GroundGridEnabled()=0; app->GroundShadowEnabled()=0;
    app->state.blackBackgroundEnabled=1;
    if (phaseLength) {
        // LoadSceneFile may rebuild the UI atlas. Use the same language and
        // coordinate selector on both sides of the backbuffer comparison.
        app->state.coordinateSystem = 0;
        app->EnglishUI() = 1;
        Check(InitSceneFontTexture(app), "initialize the same editor captions");
    }
    const auto drive = [&] {
        mdl::Morphs(raw)[autoplay].value = mdl::Morphs(raw)[loop].value = 1;
        if (peer) mdl::Morphs(peer)[autoplay].value = mdl::Morphs(peer)[loop].value = 1;
    };
    const auto render=[&](int frame) {
        app->CurrentFrame()=frame;
        drive();
        FrameSceneOutputScope output(app); Check(output.Ready(),"Effekseer output scope");
        app->DeltaTime()=1.f/30.f; app->state.messageSeen=10; FrameDriver(app);
        drive();
        if (peer) {
            // Identical samples at the same depth mask one another. Offset the
            // peer's pose in both processes before the plugin reads bone transforms.
            Check(mdl::Mdl(peer)->boneCount == mdl::Mdl(raw)->boneCount, "matching sample rigs");
            for (unsigned i = 0; i < mdl::Mdl(peer)->boneCount; ++i)
                mdl::Bones(peer)[i].matInit[12] = mdl::Bones(raw)[i].matInit[12] + 55.f;
        }
        RenderFrameScene(app);

    };
    for(int frame=0;frame<=20;++frame) render(frame);
    Check(dialogs==0,"unexpected plugin error dialog");
    D3DDEVICE_CREATION_PARAMETERS creation{};
    D3DADAPTER_IDENTIFIER9 adapter{};
    Check(SUCCEEDED(app->Renderer()->device->GetCreationParameters(&creation)) &&
        SUCCEEDED(app->Renderer()->d3d9->GetAdapterIdentifier(creation.AdapterOrdinal, 0, &adapter)), "query active render adapter");
    std::printf("ADAPTER ordinal=%u vendor=%04x device=%04x name=%s\n", creation.AdapterOrdinal, adapter.VendorId, adapter.DeviceId, adapter.Description);
    std::printf("BACKEND native=%s\n", D3D12NativeStatus());
    const bool dx12Requested = std::strcmp(D3D12NativeStatus(), "disabled") != 0;
    const auto capture = [&](const wchar_t* name) {
        const auto prefix = reference ? L"reference-" : verify ? L"verify-" : reopen ? L"reopen-" : L"";
        const auto path = project.parent_path() / (std::wstring(prefix) + name);
        auto pixels = Pixels(app, path.c_str());
        if (assigned) {
            size_t green = 0, red = 0;
            for (auto pixel : pixels) {
                const auto rgb = pixel & 0xffffff;
                green += rgb == 0x20f753;
                red += rgb == 0xfb2533;
            }
            std::printf("Effekseer: FX %ls green=%zu red=%zu\n", name, green, red);
            Check(green > 100 && (peer ? red > 100 : red == 0), "distinct object effects follow their owners");
        }
        return pixels;
    };
    const auto enabled=capture(L"effekseer-enabled.ppm");
    if (save) {
        Check(!std::filesystem::exists(project), "fresh project destination");
        wcscpy_s(app->EnvFileName(), 256, project.c_str());
        const bool saved = SaveSceneFile(app);
        std::printf("Effekseer: save=%d modified=%d exists=%d\n", saved, int(app->SceneModified()),
                    std::filesystem::is_regular_file(project));
        Check(saved && !app->SceneModified() && std::filesystem::is_regular_file(project),
              "manual PMM save with callback-backed model");
        Check(savedPath == mdl::Mdl(raw)->path && app->CurrentFrame() == 20, "save preserves model identity and playhead");
        std::puts("PASS saved PMM with original model reference");
    }
    if (relocate) {
        const auto target = project.parent_path() / L"relocated.pmm";
        Check(!std::filesystem::exists(target), "fresh save after relocation");
        wcscpy_s(app->EnvFileName(), 256, target.c_str());
        Check(SaveSceneFile(app) && !app->SceneModified() && std::filesystem::is_regular_file(target),
              "persist confirmed model paths under a new name");
        std::puts("PASS manual save after relocation");
    }
    if (!plugins::LegacyMmeStatus().loaded) {
        D3DPRESENT_PARAMETERS invalid{}; invalid.Windowed=TRUE;
        Check(FAILED(legacy_mmd_plugin::ResetDevice(app->Renderer()->device,&invalid)),"real invalid D3D9 reset rejected");
        std::puts("PASS failed native Reset before recovery");
    }
    Check(PostDeviceReset(app),"real D3D9 reset with Effekseer resources");
    render(20);
    const auto reset=capture(L"effekseer-reset.ppm");
    legacy_mmd_plugin::Stop();
    Check(!GetModuleHandleW(L"EffekseerForMMD.dll") && !GetModuleHandleW(cameraName),"real plugins unloaded");
    // Compare pixels on the same D3D9 output surface, including the disabled control.
    EnableD3D12Native(false);
    render(20);
    const auto disabled=capture(L"effekseer-disabled.ppm");
    std::printf("Effekseer rendered difference enabled=%zu reset=%zu\n",Difference(enabled,disabled),Difference(reset,disabled));
    Check(Difference(enabled,disabled)>100 && Difference(reset,disabled)>100,"real effect draws before and after D3D9 reset");
    EnableD3D12Native(dx12Requested);
    legacy_mmd_plugin::Start(app);
    Check(GetModuleHandleW(L"EffekseerForMMD.dll")!=nullptr,"Effekseer reloaded");
    for(int frame=0;frame<=20;++frame) render(frame);
    const auto restarted=capture(L"effekseer-restarted.ppm");
    Check(Difference(restarted,disabled)>100,"real effect draws after restart");
    std::printf("Effekseer restarted difference=%zu\n",Difference(restarted,disabled));
    if (moved) {
        // Delete only the second model through the editor, then verify the
        // surviving object still draws through the same legacy session.
        const auto combo = GetDlgItem(app->MainWindow(), 436);
        const auto row = mdl::Mdl(peer)->comboSelIndex;
        Check(SendMessageW(combo, CB_SETCURSEL, row, 0) == row, "select peer for deletion");
        deleteOwner = app->MainWindow();
        SendMessageW(deleteOwner, WM_COMMAND, 437, 0);
        deleteOwner = nullptr;
        Check(deleteConfirmed && !app->ModelSlot(2) && app->ModelSlot(primarySlot) == raw &&
              savedPath == mdl::Mdl(raw)->path, "deleting one model preserves the other");
        peer = nullptr;
        app->CameraMode() = 1;
        for (int frame=0; frame<=20; ++frame) render(frame);
        const auto survivor = capture(L"effekseer-survivor.ppm");
        const auto remaining = Difference(survivor, disabled);
        const auto removed = Difference(survivor, restarted);
        std::printf("Effekseer: remaining=%zu removed=%zu\n", remaining, removed);
        Check(remaining > 100 && removed > 100, "selected model disappears while its sibling draws");
        if (assigned) {
            // Removing a marker alone also changes pixels. Limit this check to
            // the particle footprint measured with identical MME assignments.
            size_t kept = 0, gone = 0;
            for (size_t i = 0; i < restarted.size(); ++i) {
                const auto off = disabled[i] & 0xffffff;
                const auto on = restarted[i] & 0xffffff;
                if (on == off) continue;
                const auto after = survivor[i] & 0xffffff;
                kept += after == on;
                gone += after == off;
            }
            std::printf("Effekseer: particle pixels kept=%zu gone=%zu\n", kept, gone);
            Check(kept > 100 && gone > 100, "both particle draws are independent of the effect markers");
            std::puts("PASS distinct effect bindings through reset, restart and deletion");
        }
        std::puts("PASS selected model deletion with a live sibling");
    }
    ResetAppState(app);
    Check(app->ModelSlot(0)==nullptr,"effect model deletion");
    { FrameSceneOutputScope output(app); Check(output.Ready(),"deleted effect output"); RenderFrameScene(app); }
    Check(dialogs==0,"unexpected Effekseer reset, restart or deletion dialog");
    if (reopen) std::puts("PASS reopened PMM in a fresh process with original model reference");
    std::puts("PASS real Effekseer import render reset stop restart and model deletion");
}
}
