// MAINTENANCE: regression-keep; purpose and cleanup conditions in tests/README.md.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>
#include <MinHook.h>
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "mikumikustudio/ui_message.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/ui_scale.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/undo_storage.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/bottom_panel_resize.hpp"
#include "../src/io/mesh_diagnostic_text.hpp"
#include "../src/media/media_diagnostic_text.hpp"
#include "../src/plugins/startup_diagnostic_text.hpp"
#include "../src/plugins/manifest.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "slider_readout_spy.hpp"
#include "../src/plugins/native_pose_scope.hpp"
#include "../src/window/curve_publication.hpp"
#include "../src/plugins/storage_store.hpp"
#endif
#include <vector>
#include <type_traits>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <cmath>
#include <array>
#include <cstring>
#include <string>

using namespace mikumikustudio;
namespace mikumikustudio {
void DragInterpolationControlPoint(MMDApp*);
void CurvePanelRepaint(MMDApp*);
void SnapshotSelectedKeysForUndo(unsigned char*,int);
void UndoModelEdit(unsigned char*,std::int32_t*);
void RedoModelEdit(unsigned char*,std::int32_t*);
void CmdControl400(MMDApp*, HWND, std::uint16_t, std::uint16_t);
void CmdControl450(MMDApp*, HWND, std::uint16_t, std::uint16_t);
void CmdFileMenu(MMDApp*, HWND, std::uint16_t, std::uint16_t);
void CmdViewMenu(MMDApp*, HWND, std::uint16_t, std::uint16_t);
void LoadSceneFile();
}
namespace {
void Check(bool condition, const char* what) {
    if (!condition) { std::fprintf(stderr, "FAIL %s\n", what); std::exit(1); }
}
void NativeCurveLinkRegression(MMDApp* app, HWND owner) {
    SetWindowPos(owner,nullptr,0,0,1600,600,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    auto model=std::make_unique<mdl::ModelRecord>();
    std::vector<mdl::BoneKey> bones(mdl::kBoneKeyCapacity);
    using CameraKey=std::remove_pointer_t<std::remove_reference_t<decltype(app->CameraKeys())>>;
    std::vector<CameraKey> cameras(mdl::kTimelineKeyCapacity);
    auto* raw=reinterpret_cast<unsigned char*>(model.get());
    *reinterpret_cast<HWND*>(raw)=owner;
    model->boneKeys=bones.data();app->ModelSlot(0)=raw;app->SetSelectedModelSlot(0);
    auto* oldCamera=app->CameraKeys();app->CameraKeys()=cameras.data();
    HWND combo=CreateWindowExW(0,L"COMBOBOX",L"",WS_CHILD|CBS_DROPDOWNLIST,0,0,100,100,owner,reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kInterpCurveCombo)),nullptr,nullptr);
    HWND automatic=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|BS_AUTOCHECKBOX,0,0,20,20,owner,reinterpret_cast<HMENU>(static_cast<INT_PTR>(panel::kPhysicsFrameCheckbox)),nullptr,nullptr);
    for(int i=0;i<7;++i)SendMessageW(combo,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"curve"));
    HDC dc=CreateCompatibleDC(nullptr);HBITMAP bitmap=CreateBitmap(128,128,1,32,nullptr);
    auto oldBitmap=SelectObject(dc,bitmap);auto oldDC=app->CurveDC();app->CurveDC()=dc;
    RECT client{};GetClientRect(owner,&client);
    for(bool camera : {false,true})for(bool enabled : {false,true})for(int mode : {1,2})for(int lane=0;lane<(camera?7:6);++lane){
        std::fill(bones.begin(),bones.end(),mdl::BoneKey{});std::fill(cameras.begin(),cameras.end(),CameraKey{});
        for(int i=0;i<4;++i){
            bones[i].frame=cameras[i].frame=i*10;bones[i].previous=cameras[i].previous=i?i-1:0;bones[i].next=cameras[i].next=i<3?i+1:0;
            for(int k=0;k<4;++k){for(int c=0;c<4;++c)bones[i].interpolation[k*4+c]=k<2?20:107;for(int c=0;c<6;++c)cameras[i].interpolation[k][c]=k<2?20:107;}
            bone_scale::SetKeyCurve(raw,i,{20,20,107,107});
        }
        bones[2].allocated=1;cameras[2].selected=1;
        app->CameraMode()=camera?1:0;app->state.pendingTimelineSelectionRow=mode;
        SendMessageW(combo,CB_SETCURSEL,lane,0);SendMessageW(automatic,BM_SETCHECK,enabled?BST_CHECKED:BST_UNCHECKED,0);
        int x=mode==1?40:80,y=mode==1?60:110;app->MouseX()=x+8;app->MouseY()=client.bottom-y-8;
        if(!camera&&enabled)SnapshotSelectedKeysForUndo(raw,20);
        DragInterpolationControlPoint(app);
        const int neighbor=mode==1?1:3,target=mode==1?2:0;
        for(int c=0;c<(camera?6:5);++c){
            const bool changed=lane==c||lane==(camera?6:5);
            std::array<int,4> actual{};
            for(int k=0;k<4;++k)actual[k]=camera?cameras[neighbor].interpolation[k][c]:c==4?bone_scale::KeyCurve(raw,neighbor)[k]:bones[neighbor].interpolation[k*4+c];
            Check(actual[target]==(enabled&&changed?127-x:target==0?20:107)&&actual[target+1]==(enabled&&changed?127-y:target==0?20:107),"native auto links only the requested channel and adjacent handle");
            Check(actual[2-target]==(target==0?107:20)&&actual[3-target]==(target==0?107:20),"native linkage preserves the neighbor's other handle");
        }
        Check(bones[0].frame==0&&bones[3].frame==30&&cameras[3].frame==30,"native linkage preserves keyframe positions");
        if(!camera&&enabled){
            const auto linked=bones[neighbor];const auto linkedScale=bone_scale::KeyCurve(raw,neighbor);
            std::int32_t frame=20;UndoModelEdit(raw,&frame);
            Check(bones[neighbor].interpolation[target*4]==(target==0?20:107)&&bone_scale::KeyCurve(raw,neighbor)==bone_scale::Curve{20,20,107,107},"native undo restores the adjacent bone and scale controls");
            RedoModelEdit(raw,&frame);
            Check(std::memcmp(bones[neighbor].interpolation,linked.interpolation,16)==0&&bone_scale::KeyCurve(raw,neighbor)==linkedScale,"native redo restores the complete linked edit");
        }
    }
    // The first incoming segment has no predecessor; the last has no successor.
    app->CameraMode()=1;SendMessageW(combo,CB_SETCURSEL,3,0);SendMessageW(automatic,BM_SETCHECK,BST_CHECKED,0);
    for(int mode : {1,2}){
        for(auto& key:cameras)key.selected=0;
        cameras[mode==1?1:3].selected=1;app->state.pendingTimelineSelectionRow=mode;
        const auto root=cameras[0],other=cameras[mode==1?2:1];
        DragInterpolationControlPoint(app);
        Check(std::memcmp(cameras[0].interpolation,root.interpolation,sizeof root.interpolation)==0&&std::memcmp(cameras[mode==1?2:1].interpolation,other.interpolation,sizeof other.interpolation)==0,"native boundary edit cannot link outside the track");
    }
#if !MMD_ORIGINAL_PROFILE
    // Authoring a value curve must leave the visible Rate handles editable.
    mdl::BoneRecord bone{};
    unsigned char physicsState=0;
    model->boneCount=1;
    model->boneTable=&bone;
    model->bonePhysicsState=&physicsState;
    model->selectedBone=0;
    bones[0].rotation[3]=bones[1].rotation[3]=1;
    bones[1].next=0;
    bone_curve::Tracks tracks;
    for (int lane=0; lane<9; ++lane)
        tracks[lane].keys={{0,lane>=6 ? 1.0 : 0.0},{10,lane==0 || lane>=6 ? 1.0 : 0.0}};
    std::string error;
    Check(bone_curve::Write(raw,0,tracks,error)&&bone_curve::Has(raw,0),"author a value curve alongside native timing");
    bones[0].allocated=bones[2].allocated=bones[3].allocated=0;
    bones[1].allocated=1;
    app->CameraMode()=0;
    app->PendingTimelineSelectionRow()=TimelineSelectionRow::None;
    SendMessageW(automatic,BM_SETCHECK,BST_UNCHECKED,0);
    SendMessageW(combo,CB_SETCURSEL,0,0);
    auto* previousApp=g_Block;
    g_Block=app;
    app->WindowLayoutReady()=1;
    CurvePanelRepaint(app);
    const auto published=[&] {
        const auto* p=interpolation_ui::Current(app);
        Check(p&&!p->camera&&!p->valueMode&&p->ownerSlot==0&&p->boneIndex==UINT32_MAX,
              "bone Rate publication represents a selection, independent of the active bone");
        return *p;
    };
    const auto first=published();
    CurvePanelRepaint(app);
    Check(first.revision==published().revision,"pure Rate repaint preserves revision");
    const auto root=bones[0];
    std::memcpy(bones[0].interpolation,bones[1].interpolation,sizeof(bones[0].interpolation));
    bones[0].allocated=1; bones[1].allocated=0;
    CurvePanelRepaint(app);
    const auto other=published();
    Check(other.revision!=first.revision&&other.SamePlot(first),"equal grips on a different selected key retire the old view");
    bones[0]=root; bones[1].allocated=1;
    CurvePanelRepaint(app);
    Check(published().revision!=first.revision,"restored bone selection still has a new mapping revision");
    const RECT plot=BottomCurveRect(app,client.bottom);
    const auto& cache=app->state.interpCurveControlCache;
    const auto point=[&](int x,int y){
        return MAKELPARAM(plot.left+MulDiv(x,plot.right-plot.left-1,127),
                          plot.top+MulDiv(y,plot.bottom-plot.top-1,127));
    };
    Check(app->state.interpCurveUniformFound&&GetPixel(dc,cache[0],cache[1])==RGB(255,0,0),
          "Rate pane draws the first red handle at the hit-test position");
    app->SceneModified()=0;
    MainWndProc(owner,WM_LBUTTONDOWN,MK_LBUTTON,point(cache[0],cache[1]));
    Check(app->PendingTimelineSelectionRow()==TimelineSelectionRow::Bone,"first Rate handle starts dragging");
    app->state.a06B4=1;
    app->state.hideBottom=0;
    MainWndProc(owner,WM_MOUSEMOVE,MK_LBUTTON,point(43,73));
    Check(bones[1].interpolation[0]==43&&bones[1].interpolation[4]==54,
          "Rate drag edits the authored bone through the auto-hide gate");
    MainWndProc(owner,WM_LBUTTONUP,0,point(48,81));
    Check(bones[1].interpolation[0]==48&&bones[1].interpolation[4]==46&&app->SceneModified()&&
          app->PendingTimelineSelectionRow()==TimelineSelectionRow::None,"release uses the final Rate pointer position");
    Check(published().controls[0].x==48&&published().controls[0].y==46,"published bone handle follows final release");
    Check(bone_curve::Read(raw,0,tracks)&&std::abs(tracks[0].keys.front().outWeight-48.0/127.0)<1e-8,
          "the authored value track reflects the edited Rate handle");
    MainWndProc(owner,WM_LBUTTONDBLCLK,MK_LBUTTON,point(cache[2],cache[3]));
    Check(app->PendingTimelineSelectionRow()==TimelineSelectionRow::Morph,"second Rate handle also starts on a double click");
    MainWndProc(owner,WM_LBUTTONUP,0,MAKELPARAM(plot.right+10,plot.top-10));
    Check(bones[1].interpolation[8]==127&&bones[1].interpolation[12]==127,
          "captured Rate drag clamps to the plot boundary");
    app->state.a06B4=0;
    g_Block=previousApp;
    bone_curve::Forget(raw);
    std::puts("PASS native Rate handle hit testing, drag, release and clamping on an authored bone");
#endif
    for(auto& ring:model->undoRings)for(auto& slot:ring.slots){
        mikumikustudio::undo_storage::Free(slot.bonePose);
        mikumikustudio::undo_storage::Free(slot.auxiliaryPose);
    }
    bone_scale::Forget(raw);
    app->ModelSlot(0)=nullptr;app->CameraKeys()=oldCamera;app->CurveDC()=oldDC;
    SelectObject(dc,oldBitmap);DeleteObject(bitmap);DeleteDC(dc);DestroyWindow(combo);DestroyWindow(automatic);
    std::puts("PASS hidden native interpolation linkage: bone/camera channels, scale, all, checkbox off, both handles, boundaries and undo/redo");
}
LRESULT CALLBACK HideEdgeWindow(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR){
    if(message==WM_WINDOWPOSCHANGING){auto* position=reinterpret_cast<WINDOWPOS*>(lp);position->flags&=~SWP_SHOWWINDOW;position->flags|=SWP_NOACTIVATE;}
    if(message==WM_NCDESTROY)RemoveWindowSubclass(window,HideEdgeWindow,id);
    return DefSubclassProc(window,message,wp,lp);
}
LRESULT CALLBACK HideEdgeDialog(int code,WPARAM wp,LPARAM lp){
    if(code==HCBT_CREATEWND){auto* created=reinterpret_cast<CBT_CREATEWNDW*>(lp)->lpcs;if(!(created->style&WS_CHILD)){created->style&=~WS_VISIBLE;SetWindowSubclass(reinterpret_cast<HWND>(wp),HideEdgeWindow,1,0);}}
    if(code==HCBT_ACTIVATE)return 1;
    return CallNextHookEx(nullptr,code,wp,lp);
}
LONG CALLBACK EdgeCrash(EXCEPTION_POINTERS* exception){
    if(exception->ExceptionRecord->ExceptionCode==EXCEPTION_ACCESS_VIOLATION){
        std::fprintf(stderr,"FAIL edge dialog access violation at %p\n",exception->ExceptionRecord->ExceptionAddress);ExitProcess(1);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
void EdgeThicknessRegression(MMDApp* app,HWND owner){
    auto* previous=g_Block;g_Block=app;app->HInstance()=GetModuleHandleW(nullptr);app->CameraMode()=0;
    auto model=std::make_unique<mdl::ModelRecord>();app->ModelSlot(0)=reinterpret_cast<unsigned char*>(model.get());app->SetSelectedModelSlot(0);
    INITCOMMONCONTROLSEX controls{sizeof controls,ICC_BAR_CLASSES};InitCommonControlsEx(&controls);
    const auto exceptionHandler=AddVectoredExceptionHandler(1,EdgeCrash);
    HHOOK hide=SetWindowsHookExW(WH_CBT,HideEdgeDialog,nullptr,GetCurrentThreadId());Check(hide!=nullptr,"hide actual edge dialog");
    unsigned closeCycle=0;
    for(unsigned char language : {0,1,2,0,1,2}){
        app->EnglishUI()=language;model->edgeScale=0.75f;
        CmdViewMenu(app,owner,253,0);
        HWND dialog=app->state.edgeThicknessDialog;Check(dialog!=nullptr&&!IsWindowVisible(dialog),"edge dialog opens and stays hidden");
        HWND edit=GetDlgItem(dialog,panel::kEdgeThicknessEdit),slider=GetDlgItem(dialog,panel::kEdgeThicknessSlider);
        Check(SendMessageW(slider,TBM_GETPOS,0,0)==75,"edge dialog loads model thickness");
#if !MMD_ORIGINAL_PROFILE
        SendMessageW(slider,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),0);
        Check(SendMessageW(slider,TBM_GETPOS,0,0)==75 && model->edgeScale==.75f,"wheel leaves edge thickness unchanged");
#endif
        SetWindowTextA(edit,"1.25");SendMessageW(edit,WM_KEYDOWN,VK_RETURN,0);
        Check(std::fabs(model->edgeScale-1.25f)<0.001f&&SendMessageW(slider,TBM_GETPOS,0,0)==125,"typing edge thickness updates model and slider");
        SendMessageW(slider,TBM_SETPOS,TRUE,50);SendMessageW(dialog,WM_HSCROLL,TB_THUMBPOSITION,reinterpret_cast<LPARAM>(slider));
        char value[32]{};GetWindowTextA(edit,value,32);
        Check(std::fabs(model->edgeScale-0.5f)<0.001f&&std::fabs(std::atof(value)-0.5)<0.001,"edge slider updates model and edit");
        const bool viaClose=closeCycle++>=3;
        SendMessageW(dialog,viaClose?WM_CLOSE:WM_COMMAND,viaClose?0:IDCANCEL,0);
        Check(app->state.edgeThicknessDialog==nullptr&&!IsWindow(dialog),"edge dialog closes by Cancel or titlebar without stale callback");
    }
    UnhookWindowsHookEx(hide);RemoveVectoredExceptionHandler(exceptionHandler);app->ModelSlot(0)=nullptr;g_Block=previous;
    std::puts("PASS hidden edge thickness dialog: typing, slider, close and reopen in three languages");
}
std::wstring Text(HWND window) {
    std::wstring text(GetWindowTextLengthW(window) + 1, L'\0');
    text.resize(GetWindowTextW(window, text.data(), static_cast<int>(text.size())));
    return text;
}
#include "accessory_message_regression.inc"

#if !MMD_ORIGINAL_PROFILE
void GravitySliderRegression(HWND owner) {
    auto app = std::make_unique<MMDApp>();
    auto* previous = g_Block;
    g_Block = app.get();
    // Keep both large state images off the 1 MiB UI thread stack.
    std::memset(&app->state, 0, sizeof(app->state));
    app->MainWindow() = owner;
    app->HInstance() = GetModuleHandleW(nullptr);
    app->SelectGlobalTimelineTrack(GlobalTimelineTrack::Gravity);
    app->GravityMagnitude() = 9.8f;
    app->GravityX() = .53f;
    app->GravityY() = -.53f;
    app->GravityZ() = .53f;
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
    InitCommonControlsEx(&controls);
    CmdViewMenu(app.get(), owner, 266, 0);
    const auto dialog = app->GravitySettingDialog();
    Check(dialog != nullptr, "open the modeless gravity dialog");
    for (int axis = 0; axis < 3; ++axis) {
        const auto slider = GetDlgItem(dialog, panel::kGravityDirXSlider + axis);
        const auto edit = GetDlgItem(dialog, panel::kGravityDirXEdit + axis);
        const auto matches = [&](int tick) {
            return SendMessageW(slider, TBM_GETPOS, 0, 0) == tick &&
                app->GravityDirection()[axis] == float(double(tick) / 100.) &&
                std::abs(std::wcstod(Text(edit).c_str(), nullptr) * 100. - tick) < .001;
        };
        Check(matches(axis == 1 ? -53 : 53), "gravity dialog opens at the exact signed hundredth");
        SendMessageW(slider, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
        Check(matches(axis == 1 ? -53 : 53), "wheel leaves the gravity direction and both readouts unchanged");
        for (int sign : {1, -1}) {
            SendMessageW(edit, EM_SETSEL, 0, -1);
            SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(sign > 0 ? L"0.53" : L"-0.53"));
            Check(matches(sign * 53), "gravity input updates the slider at the typed hundredth");
            SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
            Check(matches(sign * 53), "gravity Enter preserves the same thumb position");
        }
        slider_readout_probe::Spy thumb, number;
        Check(thumb.Watch(slider) && number.Watch(edit), "observe the gravity controls");
        for (int tick : {53, 52, -53, -52}) {
            SendMessageW(slider, TBM_SETPOS, TRUE, tick);
            thumb.Clear();
            number.Clear();
            InvalidateRect(edit, nullptr, FALSE);
            SendMessageW(dialog, WM_HSCROLL, TB_THUMBTRACK, reinterpret_cast<LPARAM>(slider));
            Check(matches(tick) && thumb.counts.positions == 0 && number.counts.TextWrites() == 1,
                  "gravity movement writes once and never repositions its source thumb");
            Check(!IsWindowVisible(edit) || !GetUpdateRect(edit, nullptr, FALSE),
                  "gravity numeric text is painted before the next notification");
        }
        number.Clear();
        SendMessageW(dialog, WM_HSCROLL, TB_THUMBPOSITION, reinterpret_cast<LPARAM>(slider));
        SendMessageW(dialog, WM_HSCROLL, TB_ENDTRACK, reinterpret_cast<LPARAM>(slider));
        Check(matches(-52) && thumb.counts.NoEcho() && number.counts.NoEcho(),
              "gravity release retains both controls without more writes");
    }
    mdl::GravityKey zero{};
    zero.acceleration = 9.81234f;
    zero.direction[0] = .53f;
    zero.direction[1] = -.53f;
    zero.direction[2] = .531234f;
    app->GravityKeys() = &zero;
    Check(negative_frames::RegisterGlobal(app.get(), negative_frames::Global::Gravity, -6),
          "register distinct negative gravity pose");
    app->CurrentFrame() = 0;
    ApplyGravityTrack(app.get());
    Check(app->GravityMagnitude() == zero.acceleration && app->GravityZ() == zero.direction[2] &&
          SendDlgItemMessageW(dialog, panel::kGravityDirXSlider, TBM_GETPOS, 0, 0) == 53 &&
          SendDlgItemMessageW(dialog, panel::kGravityDirYSlider, TBM_GETPOS, 0, 0) == -53,
          "gravity seek keeps full author precision and exact slider ticks");
    app->CurrentFrame() = -6;
    ApplyGravityTrack(app.get());
    Check(app->GravityX() == -.52f && Text(GetDlgItem(dialog, panel::kGravityDirXEdit)) == L"-0.52" &&
          SendDlgItemMessageW(dialog, panel::kGravityDirXSlider, TBM_GETPOS, 0, 0) == -52,
          "negative gravity seek shows the evaluated pose");
    SetDlgItemTextW(dialog, panel::kGravityDirXEdit, L"0");
    SetDlgItemTextW(dialog, panel::kGravityDirZEdit, L"0");
    const auto y = GetDlgItem(dialog, panel::kGravityDirYEdit);
    for (bool enter : {true, false}) {
        SetFocus(y);
        SendMessageW(y, EM_SETSEL, 0, -1);
        SendMessageW(y, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"0."));
        Check(Text(y) == L"0.", "a partial Y input survives the zero-vector correction");
        if (enter) SendMessageW(y, WM_KEYDOWN, VK_RETURN, 0);
        else SetFocus(GetDlgItem(dialog, panel::kGravityDirXEdit));
        Check(app->GravityY() == .1f && Text(y) == L"0.10" &&
              SendDlgItemMessageW(dialog, panel::kGravityDirYSlider, TBM_GETPOS, 0, 0) == 10,
              "gravity Y shows the corrected direction after Enter or focus loss");
    }
    DestroyWindow(dialog);
    app->GravitySettingDialog() = nullptr;
    app->GravityKeys() = nullptr;
    negative_frames::Reset(app.get());
    g_Block = previous;
    std::puts("PASS gravity dialog input, live drag, release and signed seek");
}
#endif

int physicsDialogsSeen = 0;
LRESULT CALLBACK InspectPhysicsDialog(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_ACTIVATE) {
        HWND physics = reinterpret_cast<HWND>(wp);
        if (GetDlgItem(physics, 669)) {
            const bool chinese = g_Block->EnglishUI() == 2;
            Check(Text(physics) == (chinese ? L"切换物理开关帧" : L"change physics ON/OFF frame") &&
                  Text(GetDlgItem(physics, 1)) == (chinese ? L"确定" : L"OK") &&
                  Text(GetDlgItem(physics, 2)) == (chinese ? L"取消" : L"Cancel"),
                  "physics switch title and buttons follow current language");
            wchar_t text[128]{};
            SendDlgItemMessageW(physics, 669, CB_GETLBTEXT, 0, reinterpret_cast<LPARAM>(text));
            Check(std::wstring(text) == (chinese ? L"开启（X标记）" : L"ON (X mark)"),
                  "physics mode combo follows current language");
            Check(SendDlgItemMessageW(physics, 669, CB_GETCURSEL, 0, 0) == 0,
                  "localization preserves default ON selection");
            ++physicsDialogsSeen;
            ShowWindow(physics, SW_HIDE);
            PostMessageW(physics, WM_COMMAND, IDCANCEL, 0);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

void PhysicsDialogTranslation(MMDApp* app, HWND owner) {
    auto* previous = g_Block;
    g_Block = app;
    app->HInstance() = GetModuleHandleW(nullptr);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
    InitCommonControlsEx(&controls);
    for (unsigned char language : {1, 2, 1, 2}) {
        app->EnglishUI() = language;
        const bool chinese = language == 2;
        app->GravityNoise() = 10;
        app->GravityNoiseEnabled() = 1;
        CmdViewMenu(app, owner, 266, 0);
        HWND gravity = app->GravitySettingDialog();
        ShowWindow(gravity, SW_HIDE);
        Check(gravity != nullptr, "create actual gravity dialog resource");
        HWND windToggle = GetDlgItem(gravity, 731), windAmount = GetDlgItem(gravity, 713);
        RECT toggleRect{}, amountRect{}, overlap{};
        GetWindowRect(windToggle, &toggleRect);
        GetWindowRect(windAmount, &amountRect);
        Check(!IntersectRect(&overlap, &toggleRect, &amountRect),
              "gravity wind checkbox never paints over its numeric input");
        Check(Text(gravity) == (chinese ? L"重力设置" : L"gravity setting") &&
              Text(GetDlgItem(gravity, 1)) == (chinese ? L"登记" : L"Register") &&
              Text(GetDlgItem(gravity, 2)) == (chinese ? L"关闭" : L"Close") &&
              Text(windToggle) == (chinese ? L"风力" : L"Noize"),
              "gravity title, buttons and wind follow current language");
        bool sawAcceleration = false;
        for (HWND child = GetWindow(gravity, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            if (Text(child) == (chinese ? L"加速度" : L"acceleration")) sawAcceleration = true;
        Check(sawAcceleration, "gravity static text is translated too");
        const auto amount = Text(windAmount);
        for (int toggle = 0; toggle < 4; ++toggle) {
            SendMessageW(windToggle, BM_CLICK, 0, 0);
            RedrawWindow(gravity, nullptr, nullptr,
                         RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN | RDW_UPDATENOW);
            Check((IsWindowEnabled(windAmount) != FALSE) == (app->GravityNoiseEnabled() != 0) &&
                  Text(windAmount) == amount,
                  "wind input keeps its number and follows the checkbox through repeated redraws");
        }
        DestroyWindow(gravity);
        app->GravitySettingDialog() = nullptr;
        HHOOK hook = SetWindowsHookExW(WH_CBT, InspectPhysicsDialog, nullptr, GetCurrentThreadId());
        Check(hook != nullptr, "install physics dialog inspection");
        const int before = physicsDialogsSeen;
        CmdViewMenu(app, owner, 275, 0);
        UnhookWindowsHookEx(hook);
        Check(physicsDialogsSeen == before + 1, "physics menu opens and cancels its actual dialog");
    }
    g_Block = previous;
    std::puts("PASS actual gravity and physics-frame dialog localization");
}


void ShadowBrightnessDialog(MMDApp* app, HWND owner) {
    auto* previous = g_Block; g_Block = app;
    app->InitDefaults();
    app->HInstance() = GetModuleHandleW(nullptr);
    app->state.hwnd = owner;
    Check(app->ProjectedShadowAmbientIntensity() == 1.f, "ground-shadow brightness defaults to one");
    std::array<unsigned char, 172> scratch;
    scratch.fill(0x5a);
    std::memcpy(app->CameraFrameScratch(), scratch.data(), scratch.size());
    for (unsigned char language : {1, 2}) {
        app->EnglishUI() = language;
        CmdFileMenu(app, owner, 248, 0);
        HWND dialog = app->GroundShadowColorDialog();
        Check(dialog != nullptr, "open actual ground-shadow dialog");
        Check(Text(dialog) == (language == 2 ? L"地面阴影亮度" : L"ground shadow color"),
              "ground-shadow title follows language");
        HWND edit = GetDlgItem(dialog, 626), slider = GetDlgItem(dialog, 625);
        Check(Text(edit) == L"1.00" && SendMessageW(slider, TBM_GETPOS, 0, 0) == 100,
              "ground-shadow dialog reads rendering material, not camera scratch");
        SetWindowTextW(edit, L"0.75");
        SendMessageW(edit, WM_KEYDOWN, VK_RETURN, 0);
        Check(std::fabs(app->ProjectedShadowMaterial().Ambient.r - .75f) < 1e-5f &&
              SendMessageW(slider, TBM_GETPOS, 0, 0) == 75,
              "typing brightness updates actual shadow material and slider");
        SendMessageW(slider, TBM_SETPOS, TRUE, 100);
        SendMessageW(dialog, WM_HSCROLL, TB_THUMBPOSITION, reinterpret_cast<LPARAM>(slider));
        Check(Text(edit) == L"1.00" && app->ProjectedShadowAmbientIntensity() == 1.f,
              "slider updates brightness and visible numeric edit");
        Check(std::memcmp(app->CameraFrameScratch(), scratch.data(), scratch.size()) == 0,
              "ground-shadow edits never corrupt the camera clipboard");
        SendMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
        Check(app->GroundShadowColorDialog() == nullptr, "close modeless shadow dialog");
    }
    g_Block = previous;
    std::puts("PASS shadow brightness default, translation, typing and slider");
}

const wchar_t* expectedTitle;
const wchar_t* expectedBody;
const wchar_t* expectedDetail;
unsigned char language;
int response = IDCANCEL;
int seen = 0;
bool projectDialog = false;
bool mismatchDialog = false;
bool v1Dialog = false;
const wchar_t* expectedButtons[4]{};
std::string DiagnosticUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (!size) return "<UTF-8 conversion failed>";
    std::string result(size, '\0');
    if (!WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), size, nullptr, nullptr))
        return "<UTF-8 conversion failed>";
    return result;
}
LRESULT CALLBACK Inspect(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_ACTIVATE) {
        HWND dialog = reinterpret_cast<HWND>(wp);
        wchar_t cls[32]{}; GetClassNameW(dialog, cls, 32);
        if (std::wstring(cls) == L"#32770") {

            ++seen;
            const auto title = Text(dialog);
            const auto body = Text(GetDlgItem(dialog, projectDialog ? 686 : 0xFFFF));
            if (title != expectedTitle || body.find(expectedBody) == std::wstring::npos) {
                std::fprintf(stderr,
                    "dialog mismatch language=%u project=%d\nexpected title: %s\nactual title: %s\nexpected body: %s\nactual body: %s\n",
                    unsigned(language), int(projectDialog), DiagnosticUtf8(expectedTitle).c_str(),
                    DiagnosticUtf8(title).c_str(), DiagnosticUtf8(expectedBody).c_str(), DiagnosticUtf8(body).c_str());
            }
            Check(title == expectedTitle, "localized title on actual dialog");
            Check(body.find(expectedBody) != std::wstring::npos, "localized body on actual dialog");
            if (expectedDetail) Check(body.find(expectedDetail) != std::wstring::npos, "Unicode name preserved");
            if (HWND cancel = GetDlgItem(dialog, IDCANCEL))
                Check(Text(cancel) == (language == 0 ? L"キャンセル" : language == 1 ? L"Cancel" : L"取消"),
                      "cancel button follows app language, not OS language");
            if (projectDialog) {
                for (int i = 0; i < (mismatchDialog ? 4 : 3); ++i)
                    Check(Text(GetDlgItem(dialog, 687 + i)) == expectedButtons[i],
                          "project model action follows current UI language");
                Check((GetDlgItem(dialog, 690) != nullptr) == mismatchDialog,
                      "missing and mismatched models use the correct resources");
                if (v1Dialog) {
                    const HWND skip = GetDlgItem(dialog, 688);
                    Check(skip && !(GetWindowLongW(skip, GWL_STYLE) & WS_VISIBLE) && !IsWindowEnabled(skip),
                          "the V1 dialog offers no skip action for a model required by the PMM stream");
                }
                RECT bodyRect{}, firstButton{};
                GetWindowRect(GetDlgItem(dialog, 686), &bodyRect);
                GetWindowRect(GetDlgItem(dialog, 687), &firstButton);
                HDC dc = GetDC(dialog);
                HGDIOBJ oldFont = SelectObject(dc, reinterpret_cast<HFONT>(SendDlgItemMessageW(dialog, 686, WM_GETFONT, 0, 0)));
                TEXTMETRICW metrics{}; GetTextMetricsW(dc, &metrics);
                SelectObject(dc, oldFont); ReleaseDC(dialog, dc);
                Check(bodyRect.bottom <= firstButton.top && bodyRect.bottom - bodyRect.top >= 2 * metrics.tmHeight,
                      "prompt and Unicode model name fit above the action buttons");
            }
            ShowWindow(dialog, SW_HIDE);
            if (response == IDOK)
                PostMessageW(dialog, WM_CLOSE, 0, 0);
            else
                PostMessageW(dialog, WM_COMMAND, response, 0);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

struct RecoveryLayoutCase {
    HWND owner;
    RECT work;
    RECT templateClient;
    int templateFontHeight;
    int expectedPercent;
    int cancelButton;
    bool effect;
    bool closeByCaption;
    bool seen = false;
    bool matches = false;
    const wchar_t* longName = nullptr;
};

RecoveryLayoutCase* recoveryCase = nullptr;
decltype(&GetMonitorInfoW) realRecoveryMonitorInfo = nullptr;
HMONITOR recoveryMonitor = nullptr;
DWORD recoveryThread = 0;

BOOL WINAPI RecoveryMonitorInfo(HMONITOR monitor, LPMONITORINFO info) {
    const BOOL result = realRecoveryMonitorInfo(monitor, info);
    if (result && monitor == recoveryMonitor && GetCurrentThreadId() == recoveryThread)
        info->rcWork = recoveryCase->work;
    return result;
}

bool Contains(const RECT& outer, const RECT& inner) {
    return inner.left >= outer.left && inner.right <= outer.right &&
           inner.top >= outer.top && inner.bottom <= outer.bottom && !IsRectEmpty(&inner);
}

int FontHeight(HWND control) {
    LOGFONTW font{};
    const auto assigned = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
    Check(assigned && GetObjectW(assigned, sizeof font, &font) == sizeof font,
          "read actual recovery control font");
    return font.lfHeight;
}

bool RecoveryTextFits(HWND child, int width, int height, bool button) {
    auto text = Text(child);
    const HDC dc = GetDC(child);
    Check(dc && !text.empty(), "measure nonempty localized recovery control");
    const auto old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(child, WM_GETFONT, 0, 0)));
    RECT needed{0, 0, width, 0};
    const UINT flags = DT_CALCRECT | DT_NOPREFIX | (button ? DT_SINGLELINE : DT_WORDBREAK);
    const bool measured = DrawTextW(dc, text.data(), static_cast<int>(text.size()), &needed, flags) > 0;
    SelectObject(dc, old);
    ReleaseDC(child, dc);
    const int margin = button ? 4 : 0;
    return measured && needed.right + margin <= width && needed.bottom + margin <= height;
}

LRESULT CALLBACK InspectRecoveryLayout(int code, WPARAM wp, LPARAM lp) {
    const HWND dialog = reinterpret_cast<HWND>(wp);
    if (code != HCBT_ACTIVATE || !recoveryCase || GetWindow(dialog, GW_OWNER) != recoveryCase->owner)
        return CallNextHookEx(nullptr, code, wp, lp);
    auto& test = *recoveryCase;
    const HWND caption = GetDlgItem(dialog, test.effect ? 1001 : 686);
    const HWND cancel = GetDlgItem(dialog, test.cancelButton);
    Check(caption && cancel && !test.seen, "observe the actual owned recovery dialog");
    test.seen = true;
    RECT outer{}, client{}, content{};
    Check(GetWindowRect(dialog, &outer) && GetClientRect(dialog, &client) &&
          GetWindowRect(caption, &content), "read actual recovery geometry");
    RECT clientScreen = client;
    MapWindowPoints(dialog, HWND_DESKTOP, reinterpret_cast<POINT*>(&clientScreen), 2);
    bool textFits = false;
    if (test.longName) {
        wchar_t type[16]{};
        GetClassNameW(caption, type, std::size(type));
        const auto style = GetWindowLongW(caption, GWL_STYLE);
        const auto body = Text(caption);
        const std::wstring_view name(test.longName);
        if (!lstrcmpiW(type, L"Edit") && (style & ES_READONLY) && (style & WS_VSCROLL) &&
            (style & WS_TABSTOP) && body.size() >= name.size() &&
            std::wstring_view(body).substr(body.size() - name.size()) == name) {
            const auto start = SendMessageW(caption, EM_GETFIRSTVISIBLELINE, 0, 0);
            const auto lines = SendMessageW(caption, EM_GETLINECOUNT, 0, 0);
            SendMessageW(caption, WM_VSCROLL, SB_BOTTOM, 0);
            const auto end = SendMessageW(caption, EM_GETFIRSTVISIBLELINE, 0, 0);
            const auto position = SendMessageW(caption, EM_POSFROMCHAR, body.size() - 1, 0);
            RECT format{};
            SendMessageW(caption, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&format));
            SendMessageW(caption, WM_VSCROLL, SB_TOP, 0);
            textFits = start == 0 && end > start && end < lines && position != -1 &&
                PtInRect(&format, POINT{short(LOWORD(position)), short(HIWORD(position))}) &&
                SendMessageW(caption, EM_GETFIRSTVISIBLELINE, 0, 0) == start;
            std::printf("RECOVERY_SCROLL start=%lld end=%lld lines=%lld last=(%d,%d) rect=(%ld,%ld,%ld,%ld)\n",
                static_cast<long long>(start), static_cast<long long>(end), static_cast<long long>(lines),
                short(LOWORD(position)), short(HIWORD(position)), format.left, format.top, format.right, format.bottom);
        } else {
            std::printf("RECOVERY_SCROLL unavailable style=%08lx body=%zu name=%zu\n",
                static_cast<unsigned long>(style), body.size(), name.size());
        }
    } else {
        textFits = RecoveryTextFits(caption, content.right - content.left, content.bottom - content.top, false);
    }
    bool childrenFit = true;
    for (HWND child = GetWindow(dialog, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
        if (!(GetWindowLongW(child, GWL_STYLE) & WS_VISIBLE)) continue;
        RECT bounds{};
        Check(GetWindowRect(child, &bounds), "read visible recovery control bounds");
        childrenFit &= Contains(clientScreen, bounds);
        wchar_t type[16]{};
        GetClassNameW(child, type, 16);
        if (!lstrcmpiW(type, L"Button"))
            textFits &= RecoveryTextFits(child, bounds.right - bounds.left, bounds.bottom - bounds.top, true);
    }
    if (test.effect) {
        const HWND list = GetDlgItem(dialog, 1002);
        Check(list && SendMessageW(list, LB_GETCOUNT, 0, 0) == 2 &&
              !IsWindowEnabled(GetDlgItem(dialog, IDOK)), "effect list needs a selection before replacement");
        wchar_t path[512]{};
        const auto length = SendMessageW(list, LB_GETTEXT, 0, reinterpret_cast<LPARAM>(path));
        const HDC dc = GetDC(list);
        const auto old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0)));
        SIZE needed{};
        const bool measured = length > 0 && GetTextExtentPoint32W(dc, path, static_cast<int>(length), &needed);
        SelectObject(dc, old);
        ReleaseDC(list, dc);
        textFits &= measured && SendMessageW(list, LB_GETHORIZONTALEXTENT, 0, 0) >= needed.cx &&
                    SendMessageW(list, LB_GETITEMHEIGHT, 0, 0) >= needed.cy;
    }
    const int font = FontHeight(caption);
    test.matches = Contains(test.work, outer) && childrenFit && textFits &&
        client.right == MulDiv(test.templateClient.right, test.expectedPercent, 100) &&
        client.bottom == MulDiv(test.templateClient.bottom, test.expectedPercent, 100) &&
        font == MulDiv(test.templateFontHeight, test.expectedPercent, 100);
    std::printf("RECOVERY_LAYOUT effect=%d cancel=%d percent=%d client=%ldx%ld font=%d inWork=%d children=%d text=%d matches=%d\n",
        test.effect, test.cancelButton, test.expectedPercent, client.right, client.bottom, font,
        Contains(test.work, outer), childrenFit, textFits, test.matches);
    Check(PostMessageW(test.closeByCaption ? dialog : cancel, test.closeByCaption ? WM_CLOSE : BM_CLICK, 0, 0),
          "queue the real recovery cancellation");
    return CallNextHookEx(nullptr, code, wp, lp);
}

void RecoveryLayoutRegression(MMDApp& app, HWND owner, bool longNames = false) {
    constexpr int requested = 200;
    const bool original = build_profile::original;
    if (!original) {
        Check(system_settings::WriteSection("uiScaling", "{\"percent\":200}") == system_settings::Result::Ok,
              "save scale in the isolated test settings");
        ui_scale::ApplyAtStartup();
        Check(ui_scale::Percent() == requested, "read requested interface scale through the production settings");
    }
    recoveryMonitor = MonitorFromWindow(owner, MONITOR_DEFAULTTONEAREST);
    MONITORINFO physical{sizeof physical};
    Check(GetMonitorInfoW(recoveryMonitor, &physical), "read real monitor work area");
    const auto hook = SetWindowsHookExW(WH_CBT, InspectRecoveryLayout, nullptr, GetCurrentThreadId());
    Check(hook != nullptr, "observe actual recovery modal initialization");
    const auto target = reinterpret_cast<void*>(&GetMonitorInfoW);
    if (!original) {
        Check(MH_Initialize() == MH_OK &&
              MH_CreateHook(target, reinterpret_cast<void*>(&RecoveryMonitorInfo),
                            reinterpret_cast<void**>(&realRecoveryMonitorInfo)) == MH_OK,
              "prepare test-thread work area override");
    }
    const std::vector<std::wstring> paths{
        L"Old\\制作素材\\背景ステージ\\Effects\\materials\\"
        L"Long reference name used to test the horizontal scroll extent in the list.fx", L"other.fx"};
    std::wstring longName;
    for (int part = 0; part < 18; ++part) longName += L"長い素材&模型・附件_";
    longName += L"末尾確認🐈";
    bool all = true;
    for (unsigned char language : {0, 1, 2}) {
        app.EnglishUI() = language;
        for (int kind = 0; kind <= 4; ++kind) {
            const bool effect = kind == 4;
            if (longNames && effect) continue;
            const auto issue = static_cast<ProjectModelIssue>(kind);
            const bool mismatch = issue == ProjectModelIssue::StructureMismatch;
            const int resource = effect ? 9171 : (mismatch ? 816 : 814) + (language != 0);
            const HWND baseline = CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(resource), owner,
                [](HWND, UINT, WPARAM, LPARAM) -> INT_PTR { return FALSE; }, 0);
            RECT client{}, frame{};
            Check(baseline && GetClientRect(baseline, &client) && GetWindowRect(baseline, &frame),
                  "measure the unscaled recovery resource");
            const int baseFont = FontHeight(baseline);
            DestroyWindow(baseline);
            for (int percent : {100, 135, requested}) {
                if (original && percent != 100) continue;
                const auto& actual = physical.rcWork;
                RECT work = actual;
                const bool constrained = !original && percent < requested;
                if (constrained) {
                    work.right -= 8;
                    work.bottom -= 8;
                    work.left = work.right - (frame.right - frame.left - client.right) -
                        (client.right * percent + 99) / 100;
                    work.top = work.bottom - (frame.bottom - frame.top - client.bottom) -
                        (client.bottom * percent + 99) / 100;
                    Check(Contains(actual, work), "constrained work area is inside the real monitor");
                } else if (!original) {
                    Check(actual.right - actual.left >= frame.right - frame.left + client.right &&
                          actual.bottom - actual.top >= frame.bottom - frame.top + client.bottom,
                          "private desktop can fit the requested 200 percent");
                }
                for (bool close : {false, true}) {
                    RecoveryLayoutCase test{owner, work, client, baseFont, percent,
                        effect ? IDCANCEL : mismatch ? 690 : 689, effect, close};
                    const auto name = longNames ? longName + (issue == ProjectModelIssue::MissingAccessory ? L".x" : L".pmx") : L"背景モデル Stage_2026.pmx";
                    if (longNames) test.longName = name.c_str();
                    recoveryCase = &test;
                    if (constrained) {
                        recoveryThread = GetCurrentThreadId();
                        Check(MH_EnableHook(target) == MH_OK, "install test-thread work area override");
                    }
                    if (effect) {
                        std::wstring originalPath = L"original", replacement = L"replacement";
                        Check(SelectProjectEffectReplacement(app, owner, paths, true, originalPath, replacement) ==
                            ProjectEffectAction::Cancel && originalPath == L"original" && replacement == L"replacement",
                            "cancel effect recovery without publishing a pair");
                    } else {
                        Check(ShowProjectModelDialog(&app, GetModuleHandleW(nullptr), owner, issue,
                            name.c_str()) == (close ? 2 : mismatch ? 5 : 4),
                            "preserve model and accessory recovery cancellation results");
                    }
                    if (constrained) {
                        Check(MH_DisableHook(target) == MH_OK, "restore real monitor work area");
                        recoveryThread = 0;
                    }
                    all &= test.seen && test.matches;
                    recoveryCase = nullptr;
                }
            }
        }
    }
    Check(UnhookWindowsHookEx(hook), "release recovery layout observer");
    if (!original)
        Check(MH_RemoveHook(target) == MH_OK && MH_Uninitialize() == MH_OK, "release monitor override");
    Check(all, "recovery dialogs fit work area, font, and complete controls at their effective scales");
    std::puts("PASS project recovery dialog scale, text, buttons, and cancellation");
}
}
#include "error_message_translation_checks.inc"

static void CheckDiagnosticDetails() {
    using plugins::StartupDiagnosticText;
    Check(StartupDiagnosticText(kUiChinese, "legacy MME missing direct export OnResetDevice") ==
          L"MME 未直接导出以下回调函数：OnResetDevice", "identify the missing MME callback");
    Check(StartupDiagnosticText(kUiChinese, "legacy MME entry SHA-256 mismatch") ==
          L"扫描后 MME 文件已变化，请重启以重新检测。", "distinguish a changed file from an incompatible build");
    Check(StartupDiagnosticText(kUiChinese, "DLL inspection failed: expected valid x64 DLL") ==
          L"DLL 检查失败：需要有效的 x64 DLL 文件。", "nested DLL inspection reason");
    Check(StartupDiagnosticText(kUiJapanese, "MMEffect: NotAmd64 NotAmd64: expected AMD64") ==
          L"MMEffect の読み込みに失敗しました：x64 版の DLL が必要です。 (NotAmd64)", "one MME image error code");
    Check(StartupDiagnosticText(kUiChinese, "LoadLibraryEx failed 126: D:/插件😀/missing field: a.dll") ==
          L"加载 DLL 失败，Win32 错误码为 126: D:/插件😀/missing field: a.dll", "keep code and UTF-8 path verbatim");
    Check(StartupDiagnosticText(kUiChinese, "cannot open Windows directory: 5") ==
          L"无法打开 Windows 目录，错误码为 5", "specific errors take precedence over open-file paths");
    Check(StartupDiagnosticText(kUiChinese, "Vendor: missing field: 商品名") == L"Vendor: missing field: 商品名",
          "third-party details are not searched for substrings");
    Check(StartupDiagnosticText(255, "invalid JSON at byte 17") == L"invalid JSON at byte 17",
          "unknown UI language falls back to English");
    plugins::Manifest loose, declared;
    loose.id = declared.id = "example.same-id";
    loose.implicitManifest = true;
    plugins::Discovery discovery;
    std::vector<std::string> duplicates;
    discovery.packages = {declared, declared};
    Check(plugins::Resolve(discovery, {}, &duplicates).empty() && duplicates == std::vector<std::string>{declared.id},
          "one diagnostic per conflicting explicit plugin ID");
    discovery.packages = {loose, declared};
    Check(plugins::Resolve(discovery, {}, &duplicates) == std::vector<size_t>{1} && duplicates.empty(),
          "a superseded loose copy does not report a conflict");
    discovery.packages = {loose, loose};
    discovery.config.disabled.insert(loose.id);
    Check(plugins::Resolve(discovery, {}, &duplicates).empty() && duplicates.empty(),
          "disabled duplicates do not produce startup messages");
    Check(mesh_diagnostic::Text(2, "Cannot open the mesh cache archive 'D:/场景/镜头😀.abc'") ==
          L"无法打开网格缓存文件。\nD:/场景/镜头😀.abc", "preserve a non-ASCII archive path");
    Check(mesh_diagnostic::Text(2, "frame 123 maps past the accepted maximum 100") ==
          L"第 123 帧换算后超出帧号上限 100。", "preserve frame and limit in a retiming error");
    Check(mesh_diagnostic::Text(0, "Cannot create the temporary ABC file (Win32 5)").find(L"\n(Win32 5)") != std::wstring::npos,
          "ABC export preserves Win32 error codes");
    Check(media_diagnostic::Text(2, L"Open video (0x80004005)") == L"打开视频文件 (0x80004005)",
          "preserve a video HRESULT");
    Check(media_diagnostic::Text(1, L"Open audio (0x80004005)\nWindows 无法解码该文件。请检查文件及系统媒体组件。") ==
          L"Open audio (0x80004005)\nWindows cannot decode this file. Check the file and the system media components.",
          "localize the decoder's second line");
    Check(media_diagnostic::Text(0, L"无效或不支持的 WAVE 音频格式。") == L"WAVE 音声の形式が無効か、サポートされていません。",
          "Japanese audio diagnostics");
    std::puts("PASS plugin resolution, nested errors, mesh paths, frame limits and media details");
}

int main(int argc,char** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    if (argc > 1 && std::strcmp(argv[1], "diagnostic-details") == 0) {
        CheckDiagnosticDetails();
        return 0;
    }
    if (argc > 1 && std::strcmp(argv[1], "error-translation") == 0)
        return error_message_translation::Run();
    auto app = std::make_unique<MMDApp>();
    std::memset(&app->state, 0, sizeof(app->state));
    HWND owner = CreateWindowExW(0, L"STATIC", L"dialog regression", WS_OVERLAPPED,
                                0, 0, 100, 100, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    Check(owner != nullptr, "create test-owned window");
    app->state.hwnd = owner;
#if !MMD_ORIGINAL_PROFILE
    if (argc > 1 && std::strcmp(argv[1], "gravity-sliders") == 0) {
        GravitySliderRegression(owner);
        DestroyWindow(owner);
        return 0;
    }
#endif
    if(argc>1&&std::strcmp(argv[1],"accessory-load")==0){const bool ok=AccessoryLoadMessageRegression(app.get(),owner);DestroyWindow(owner);return ok?0:1;}
    if(argc>1&&std::strcmp(argv[1],"auto-curve")==0){NativeCurveLinkRegression(app.get(),owner);DestroyWindow(owner);return 0;}
    if(argc>1&&std::strcmp(argv[1],"edge")==0){EdgeThicknessRegression(app.get(),owner);DestroyWindow(owner);return 0;}
    if (argc > 1 && (!std::strcmp(argv[1], "recovery-layout") || !std::strcmp(argv[1], "recovery-long-name"))) {
        RecoveryLayoutRegression(*app, owner, !std::strcmp(argv[1], "recovery-long-name"));
        DestroyWindow(owner);
        return 0;
    }
    // Production model order reserves row 0 for the camera/non-model row with
    // item data -1 and starts model slots at row 1. The accessory combo keeps
    // its native row 0 / rank 0 mapping, so only the model combo adds that row.
    auto combo = [&](int id, bool leadingCameraRow) {
        HWND window = CreateWindowExW(0, L"COMBOBOX", L"", WS_CHILD | CBS_DROPDOWNLIST,
            0, 0, 100, 100, owner, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
        if (leadingCameraRow) {
            SendMessageW(window, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"camera/light/accessory"));
            SendMessageW(window, CB_SETITEMDATA, 0, static_cast<LPARAM>(-1));
            SendMessageW(window, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"fixture"));
            SendMessageW(window, CB_SETITEMDATA, 1, static_cast<LPARAM>(0));
            SendMessageW(window, CB_SETCURSEL, 1, 0);
        } else {
            SendMessageW(window, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"fixture"));
            SendMessageW(window, CB_SETCURSEL, 0, 0);
        }
        return window;
    };
    const HWND modelCombo = combo(panel::kMainComboModel, true);
    const HWND accessoryCombo = combo(panel::kAccessoryCombo, false);
    Check(modelCombo && accessoryCombo, "create selection fixtures");
#if !MMD_ORIGINAL_PROFILE
    // The modern accessory command checks its dependent controls and
    // journal before showing the confirmation.
    for (int id : {panel::kRegisterScopeCombo, panel::kMainComboNormal, panel::kBoneRegisterCombo,
                   panel::kMainComboGround, panel::kAttachBoneCombo})
        Check(combo(id, false) != nullptr, "create dependent object selector");
    const wchar_t* undoable[] = {L"元に戻せます", L"You can undo this operation", L"可以撤销"};
#endif
    Check(SendMessageW(modelCombo, CB_GETCOUNT, 0, 0) == 2 &&
          SendMessageW(modelCombo, CB_GETCURSEL, 0, 0) == 1 &&
          SendMessageW(modelCombo, CB_GETITEMDATA, 0, 0) == static_cast<LPARAM>(-1) &&
          SendMessageW(modelCombo, CB_GETITEMDATA, 1, 0) == 0,
          "model combo fixture: camera row, model slot row and selected model row");
    Check(SendMessageW(accessoryCombo, CB_GETCOUNT, 0, 0) == 1 &&
          SendMessageW(accessoryCombo, CB_GETCURSEL, 0, 0) == 0 &&
          SendMessageW(accessoryCombo, CB_GETITEMDATA, 0, 0) == 0,
          "accessory combo fixture keeps its native row and rank");
    auto model = std::make_unique<mdl::ModelRecord>();
    wchar_t nativeName[] = L"中文モデル😀";
    wchar_t englishName[] = L"English model😀";
    model->pmxTextBuffers[0] = nativeName;
    model->pmxTextBuffers[1] = englishName;
    model->comboSelIndex = 1;
    Check(static_cast<int>(model->comboSelIndex) ==
              static_cast<int>(SendMessageW(modelCombo, CB_GETCURSEL, 0, 0)),
          "model fixture rank matches the selected combo row");
    app->ModelSlot(0) = reinterpret_cast<unsigned char*>(model.get());
    auto accessory = std::make_unique<mdl::AccessoryRecord>();
    Check(text_encoding::EncodeDisplay(accessory->name, sizeof(accessory->name), nativeName), "accessory Unicode fixture");
    app->AccessorySlot(0) = accessory.get();
    HHOOK hook = SetWindowsHookExW(WH_CBT, Inspect, nullptr, GetCurrentThreadId());
    Check(hook != nullptr, "install modal inspection");
    const wchar_t* modelTitles[] = {L"モデル削除", L"Delete model", L"删除模型"};
    const wchar_t* accessoryTitles[] = {L"アクセサリ削除", L"Delete accessory", L"删除配件"};
    const wchar_t* deleteBodies[] = {L"元に戻せません", L"cannot be undone", L"无法撤销"};
    const wchar_t* newTitles[] = {L"新規作成", L"New scene", L"新建场景"};
    const wchar_t* newBodies[] = {L"破棄", L"Discard", L"放弃"};
    const wchar_t* eyeTitles[] = {L"目フレーム削除", L"Delete eye frames", L"删除眼部帧"};
    const wchar_t* projectTitles[] = {L"プロジェクト読み込み", L"Load project", L"加载项目"};
    const wchar_t* missingBodies[] = {L"モデルファイルを開けません", L"Cannot open the model file", L"找不到或无法打开模型文件"};
    const wchar_t* mismatchBodies[] = {L"モデルの構造が PMM と異なります", L"Model structure differs from the PMM", L"模型结构与 PMM 工程不一致"};
    const wchar_t* locate[] = {L"モデルファイルを指定して読み込む", L"Locate and load the model file", L"指定模型文件位置并加载"};
    const wchar_t* locateOriginal[] = {L"元のモデルファイルを指定する", L"Locate the original model file", L"指定原模型文件"};
    const wchar_t* locateAnother[] = {L"別のモデルファイルを指定して読み込む", L"Locate another model file", L"指定其他模型文件"};
    const wchar_t* fit[] = {L"PMM のモデル情報を合わせて続行", L"Adapt PMM model data and continue", L"将 PMM 数据适配到此模型并继续"};
    const wchar_t* skip[] = {L"このモデルを飛ばして続行", L"Skip this model and continue", L"跳过此模型并继续加载"};
    const wchar_t* cancel[] = {L"プロジェクトの読み込みを中止", L"Cancel loading this project", L"取消加载整个项目"};
    const wchar_t* missingAccessoryBodies[] = {
        L"アクセサリファイルが見つからないか、開けません：",
        L"Cannot find or open the accessory file:",
        L"找不到或无法打开附件文件："};
    const wchar_t* locateAccessory[] = {L"アクセサリファイルを選択して読み込む", L"Select and load the accessory file", L"选择附件文件并加载"};
    const wchar_t* skipAccessory[] = {L"このアクセサリを飛ばして続行", L"Skip this accessory and continue", L"跳过此附件并继续加载"};
    const wchar_t* missingAccessoryName = L"中文アクセサリ😀";
    // Reuse the same app and return to Japanese to catch cached language state.
    for (unsigned char selected : {0, 2, 1, 0}) {
        language = selected; app->EnglishUI() = selected;
        projectDialog = false; response = IDCANCEL;
        expectedTitle = modelTitles[selected]; expectedBody = deleteBodies[selected];
        expectedDetail = selected == 1 ? englishName : nativeName;
        int before = seen;
        CmdControl400(app.get(), owner, 437, 0);
        Check(seen == before + 1 && app->ModelSlot(0) == reinterpret_cast<unsigned char*>(model.get()),
              "model delete cancel preserves selected model");
        expectedTitle = accessoryTitles[selected]; expectedDetail = nativeName;
        before = seen;
#if !MMD_ORIGINAL_PROFILE
        {
            plugins::StorageStore storage;
            plugins::SharedHistory history(storage);
            plugins::NativePoseTestBinding binding(*app, history);
            expectedBody = undoable[selected];
            CmdControl450(app.get(), owner, 473, 0);
            Check(!history.UndoCount() && !history.RedoCount(), "cancelled deletion leaves the journal empty");
        }
        expectedBody = deleteBodies[selected];
#else
        CmdControl450(app.get(), owner, 473, 0);
#endif
        Check(seen == before + 1 && app->AccessorySlot(0) == accessory.get(),
              "accessory delete cancel preserves selected accessory");
        expectedTitle = eyeTitles[selected]; expectedDetail = nullptr;
        before = seen;
        CmdFileMenu(app.get(), owner, 228, 0);
        Check(seen == before + 1, "eye frame deletion has its own localized title");
        expectedTitle = newTitles[selected]; expectedBody = newBodies[selected]; expectedDetail = nullptr;
        before = seen;
        CmdResetState(app.get());
        Check(seen == before + 1 && app->ModelSlot(0) == reinterpret_cast<unsigned char*>(model.get()),
              "new scene cancel preserves scene");

        projectDialog = true; expectedTitle = projectTitles[selected];
        for (ProjectModelIssue issue : {ProjectModelIssue::MissingFile,
                                        ProjectModelIssue::StructureMismatch,
                                        ProjectModelIssue::MissingAccessory,
                                        ProjectModelIssue::MissingV1Model}) {
            const bool mismatch = issue == ProjectModelIssue::StructureMismatch;
            const bool accessory = issue == ProjectModelIssue::MissingAccessory;
            const wchar_t* name = accessory ? missingAccessoryName : nativeName;
            mismatchDialog = mismatch;
            v1Dialog = issue == ProjectModelIssue::MissingV1Model;
            expectedDetail = name;
            expectedBody = mismatch ? mismatchBodies[selected]
                           : accessory ? missingAccessoryBodies[selected]
                                       : missingBodies[selected];
            expectedButtons[0] = v1Dialog ? locateOriginal[selected] : mismatch ? fit[selected]
                               : accessory ? locateAccessory[selected] : locate[selected];
            expectedButtons[1] = mismatch ? locateAnother[selected]
                               : accessory ? skipAccessory[selected] : skip[selected];
            expectedButtons[2] = mismatch ? skip[selected] : cancel[selected];
            expectedButtons[3] = cancel[selected];
            for (int action = 0; action < (mismatch ? 4 : 3); ++action) {
                if (v1Dialog && action == 1) continue;
                response = 687 + action; before = seen;
                const auto result = ShowProjectModelDialog(app.get(), GetModuleHandleW(nullptr), owner, issue, name);
                Check(result == (action == 0 ? 1 : action + 2) && seen == before + 1,
                      "PMM model dialog preserves locate/fit, skip, and cancel results");
            }
            response = IDCANCEL; before = seen;
            Check(ShowProjectModelDialog(app.get(), GetModuleHandleW(nullptr), owner, issue, name) == 2
                && seen == before + 1, "PMM model dialog Escape cancels loading");
            if (v1Dialog) {
                response = IDOK; before = seen;
                Check(ShowProjectModelDialog(app.get(), GetModuleHandleW(nullptr), owner, issue, name) == 2 &&
                      seen == before + 1, "closing the V1 prompt cancels loading");
            }
        }
    }
    // A missing project used to display Shift-JIS bytes through the system
    // ANSI code page, producing the reported garbled error box.
    auto* previousApp = g_Block; g_Block = app.get();
    Check(GetFullPathNameW(L"__mds_missing_project_regression__\\中文.pmm", 256, app->EnvFileName(), nullptr) > 0,
          "resolve missing fixture on local test volume");
    projectDialog = false; expectedDetail = L"中文.pmm"; response = IDOK;
    const wchar_t* openBodies[] = {L"プロジェクトファイルを開けません", L"Cannot open the project file", L"无法打开工程文件"};
    for (unsigned char selected : {0, 1, 2}) {
        language = selected; app->EnglishUI() = selected;
        expectedTitle = projectTitles[selected]; expectedBody = openBodies[selected];
        const int before = seen;
        std::printf("missing project dialog language=%u\n", selected);
        LoadSceneFile();
        Check(seen == before + 1, "missing project reports Unicode error in current language");
    }
    g_Block = previousApp;
    UnhookWindowsHookEx(hook);
    PhysicsDialogTranslation(app.get(), owner);
#if !MMD_ORIGINAL_PROFILE
    GravitySliderRegression(owner);
#endif
    ShadowBrightnessDialog(app.get(), owner);
    app->ModelSlot(0) = nullptr; app->AccessorySlot(0) = nullptr;
    DestroyWindow(owner);
    std::puts("PASS actual model/accessory/new/PMM dialogs, language switching, Unicode names and action results");
}
