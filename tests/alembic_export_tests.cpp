// MAINTENANCE: integration regression; hidden real renderer and Ogawa roundtrip.
#define NOMINMAX
#include "mikumikustudio/alembic_export.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/processor_settings.hpp"
#include "mikumikustudio/mmv4mms.hpp"
#include "mikumikustudio/accessory_import.hpp"
#include "mikumikustudio/d3dx_mesh.hpp"
#include "mikumikustudio/import_texture_cache.hpp"
#include "mikumikustudio/texture_lookup.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/effect_api.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "../src/io/mesh_bake_replay.hpp"
#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/recording_output_path.hpp"
#include "mikumikustudio/physics_bake.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/pmx21.hpp"
#include "mikumikustudio/scene_sampling.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/subrecord_layout.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/physics_scene.hpp"
#include "btBulletDynamicsCommon.h"
#include "BulletSoftBody/btSoftBodyHelpers.h"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "../src/app/playback_physics_samples.hpp"
#include <stdexcept>
#endif
#include "../src/plugins/physics_solver_registry.hpp"
#include "../src/plugins/native_object_commands.hpp"
#include "../src/window/baking_menu_commands.hpp"
#include <Alembic/AbcGeom/All.h>
#include <Alembic/AbcCoreOgawa/All.h>
#include <filesystem>
#include <fstream>
#include <tuple>
#include <vector>
#include <cstdio>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <chrono>
#include <iterator>
#include <memory>
#include <cstdlib>
#include <MinHook.h>
#include <CommCtrl.h>
#include <shlobj.h>
using namespace mikumikustudio;
extern "C" {
__declspec(dllexport) DWORD NvOptimusEnablement = 1;
__declspec(dllexport) DWORD AmdPowerXpressRequestHighPerformance = 1;
}
namespace mikumikustudio { LRESULT CALLBACK EditSubclassProc(HWND,UINT,WPARAM,LPARAM); }
namespace Abc=Alembic::Abc;
namespace Geom=Alembic::AbcGeom;
namespace {
void Check(bool ok,const char* why){if(!ok){std::printf("FAIL: %s\n",why);std::exit(1);}}
std::filesystem::path uiOutput;
void Capture(HWND window,const std::filesystem::path& path){
    RECT r{};GetWindowRect(window,&r);const int w=r.right-r.left,h=r.bottom-r.top;
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=w;info.bmiHeader.biHeight=-h;
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
    void* pixels=nullptr;HBITMAP bitmap=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    HDC dc=CreateCompatibleDC(nullptr);auto old=SelectObject(dc,bitmap);
    SendMessageW(window,WM_PRINT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT|PRF_NONCLIENT|PRF_CHILDREN|PRF_ERASEBKGND);
    GdiFlush();BITMAPFILEHEADER file{};file.bfType=0x4d42;file.bfOffBits=sizeof(file)+sizeof(info.bmiHeader);file.bfSize=file.bfOffBits+w*h*4;
    std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<char*>(&file),sizeof(file));out.write(reinterpret_cast<char*>(&info.bmiHeader),sizeof(info.bmiHeader));out.write(static_cast<char*>(pixels),w*h*4);
    Check(bool(out),"capture actual window memory target");SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
}
bool inspectExport=false;int warningAnswer=IDNO,warningCount=0,unexpectedDialogs=0,clearScope=-1;
decltype(&ShowWindow) realShowWindow=nullptr;
int restoredRecordingWindows=0;
BOOL WINAPI RecordingWindowRestore(HWND window,int show){
    if(window==g_Block->MainWindow()&&show==SW_SHOW){
        ++restoredRecordingWindows;
        Check(g_Block->FrameStepPlayback()!=0,"recording guard covers window focus restoration");
        const auto edit=GetDlgItem(window,panel::kCurrentFrameEdit);
        SetWindowTextA(edit,"0");
        EditSubclassProc(edit,WM_KILLFOCUS,reinterpret_cast<WPARAM>(window),0);
        return FALSE;  // Keep the production host hidden during the test.
    }
    return realShowWindow(window,show);
}
bool inspectLayout=false;int workWidth=0,workHeight=0,layoutFailures=0;
decltype(&GetMonitorInfoW) realMonitorInfo=nullptr;
BOOL WINAPI SmallWorkArea(HMONITOR monitor,LPMONITORINFO info){
    const BOOL result=realMonitorInfo(monitor,info);
    if(result&&workWidth){info->rcWork.right=info->rcWork.left+workWidth;info->rcWork.bottom=info->rcWork.top+workHeight;}
    return result;
}
LRESULT CALLBACK PrintClippedChild(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR){
    if(message!=WM_PRINT)return DefSubclassProc(window,message,wp,lp);
    // WM_PRINT's child traversal bypasses the normal window DC clipping region.
    const auto dc=reinterpret_cast<HDC>(wp);const int saved=SaveDC(dc);const auto region=CreateRectRgn(0,0,0,0);
    if(GetWindowRgn(window,region)!=ERROR){POINT origin{};LPtoDP(dc,&origin,1);OffsetRgn(region,origin.x,origin.y);ExtSelectClipRgn(dc,region,RGN_AND);}
    const auto result=DefSubclassProc(window,message,wp,lp);RestoreDC(dc,saved);DeleteObject(region);return result;
}
void CheckLayout(HWND window){
    RECT outer{},client{};GetWindowRect(window,&outer);GetClientRect(window,&client);
    MONITORINFO monitor{sizeof monitor};Check(GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor)!=FALSE,"layout monitor query");
    const auto contains=[](const RECT& a,const RECT& b){return b.left>=a.left&&b.top>=a.top&&b.right<=a.right&&b.bottom<=a.bottom;};
    if(!contains(monitor.rcWork,outer)){++layoutFailures;std::printf("FAIL: dialog outside %dx%d work area\n",workWidth,workHeight);}
    RECT buttons[3]{};int index=0;
    for(int id:{IDOK,IDCANCEL,128}){
        auto& bounds=buttons[index++];Check(GetWindowRect(GetDlgItem(window,id),&bounds)!=FALSE,"layout button exists");
        MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&bounds),2);
        if(!contains(client,bounds)){++layoutFailures;std::printf("FAIL: button %d outside client\n",id);}
    }
    for(int i=0;i<3;++i)for(int j=i+1;j<3;++j){RECT overlap{};if(IntersectRect(&overlap,&buttons[i],&buttons[j])){++layoutFailures;std::puts("FAIL: footer buttons overlap");}}
    SCROLLINFO scroll{sizeof scroll,SIF_ALL};GetScrollInfo(window,SB_VERT,&scroll);
    const bool clipped = outer.bottom-outer.top >= workHeight-16;
    if(!clipped)
        Check(scroll.nMax<int(scroll.nPage),"compact dialog fits without vertical scrolling");
    SendMessageW(window,WM_VSCROLL,SB_BOTTOM,0);
    RECT status{};GetWindowRect(GetDlgItem(window,125),&status);MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&status),2);
    Check(status.top>=0&&status.bottom<buttons[0].top,"scroll reaches status without covering footer");
    for(int i=0;i<3;++i){RECT bounds{};GetWindowRect(GetDlgItem(window,i==0?IDOK:i==1?IDCANCEL:128),&bounds);MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&bounds),2);Check(EqualRect(&bounds,&buttons[i]),"footer stays fixed while scrolling");}
    SendMessageW(GetDlgItem(window,120),WM_SETFOCUS,0,0);
    RECT first{};GetWindowRect(GetDlgItem(window,120),&first);MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&first),2);
    Check(contains(client,first)&&first.bottom<buttons[0].top,"keyboard focus reveals the first frame edit");
    SendMessageW(GetDlgItem(window,131),WM_SETFOCUS,0,0);
    RECT edit{};GetWindowRect(GetDlgItem(window,131),&edit);MapWindowPoints(nullptr,window,reinterpret_cast<POINT*>(&edit),2);
    Check(contains(client,edit)&&edit.bottom<buttons[0].top,"keyboard focus reveals lower and right-hand fields");
    for(HWND child=GetWindow(window,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT))SetWindowSubclass(child,PrintClippedChild,2,0);
    Capture(window,uiOutput/(L"layout-"+std::to_wstring(workWidth)+L"-"+std::to_wstring(g_Block->EnglishUI())+L".bmp"));
    for(HWND child=GetWindow(window,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT))RemoveWindowSubclass(child,PrintClippedChild,2);
    std::printf("layout work=%dx%d language=%d window=%ldx%ld failures=%d\n",workWidth,workHeight,g_Block->EnglishUI(),outer.right-outer.left,outer.bottom-outer.top,layoutFailures);
}
bool inspectWheel=false;
int wheelDialogs=0;
void CheckDialogWheel(HWND window){
    const HWND list=GetDlgItem(window,129);
    Check(list&&ListView_GetItemCount(list)==24,"the object list can scroll independently");
    Check(SetWindowPos(window,nullptr,0,0,400,200,SWP_NOMOVE|SWP_NOACTIVATE|SWP_NOZORDER)!=FALSE,
          "shrink the export dialog to require both scrollbars");
    RECT bounds{};
    SCROLLINFO info{sizeof info,SIF_ALL};
    Check(GetWindowRect(window,&bounds)&&GetScrollInfo(window,SB_VERT,&info)&&
          info.nPos==0&&int(info.nPage)+48<=info.nMax+1,"export dialog has a full wheel step available");
    const auto bar=MAKELPARAM(bounds.right-5,(bounds.top+bounds.bottom)/2);
    const auto outside=MAKELPARAM(bounds.right+50,bounds.top+12);
    const auto down=MAKEWPARAM(0,WORD(-WHEEL_DELTA));
    const auto unchanged=[&]{return GetScrollPos(window,SB_VERT)==0&&GetScrollPos(window,SB_HORZ)==0&&
                                    ListView_GetTopIndex(list)==0;};
    for(HWND owner:{window,list}){
        SetCapture(owner);
        for(HWND target:{window,list}){
            SendMessageW(target,WM_MOUSEWHEEL,down,bar);
            SendMessageW(target,WM_MOUSEHWHEEL,down,bar);
            Check(GetCapture()==owner&&unchanged(),"scrollbar capture suppresses wheels on both the page and list");
        }
        ReleaseCapture();
    }
    for(HWND target:{window,list}){
        SendMessageW(target,WM_MOUSEWHEEL,down,outside);
        Check(unchanged(),"off-window wheel does not move either export scrollbar");
    }
    SendMessageW(list,WM_MOUSEWHEEL,down,bar);
    Check(GetScrollPos(window,SB_VERT)==48&&ListView_GetTopIndex(list)==0,
          "wheel at the page scrollbar delivered to the list moves only the page once");
    SendMessageW(window,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),bar);
    Check(unchanged(),"reverse wheel restores export page after capture");
    SendMessageW(window,WM_VSCROLL,SB_LINEDOWN,0);
    Check(GetScrollPos(window,SB_VERT)==24,"the native scrollbar can still advance one line");
    ++wheelDialogs;
}
bool rejectKeyframeDialog=false;int rejectedKeyframeDialogs=0,keyframeGuardFailures=0;
bool acceptAccessoryDeletion=false;
unsigned acceptedAccessoryDeletions=0;
int inspectBakeRun=0,lockedProgress=0;HWND enabledEditor=nullptr,disabledEditor=nullptr;
LRESULT CALLBACK Dialogs(int code,WPARAM wp,LPARAM lp){
    if(code>=0){const auto& event=*reinterpret_cast<CWPRETSTRUCT*>(lp);
        if(inspectBakeRun&&event.message==WM_SETTEXT&&GetDlgCtrlID(event.hwnd)==125){
            const HWND d=GetParent(event.hwnd);
            if(!IsWindowEnabled(GetDlgItem(d,IDOK))){
                ++lockedProgress;
                Check(!IsWindowEnabled(enabledEditor)&&!IsWindowEnabled(disabledEditor),"baking disables other editing windows");
                Check(IsWindowEnabled(d)&&IsWindowEnabled(GetDlgItem(d,IDCANCEL)),"progress and cancellation remain enabled");
                for(int id:{120,121,122,123,126,127,128,IDOK})Check(!IsWindowEnabled(GetDlgItem(d,id)),"baking disables dialog inputs");
                const int frame=g_Block->CurrentFrame(),dialogsBefore=unexpectedDialogs;
                SendMessageW(g_Block->MainWindow(),WM_KEYDOWN,VK_RIGHT,0);
                SendMessageW(g_Block->MainWindow(),WM_COMMAND,bake::kBakeMenuCommand,0);
                SendMessageW(g_Block->MainWindow(),WM_CLOSE,0,0);
                Check(g_Block->CurrentFrame()==frame&&unexpectedDialogs==dialogsBefore&&IsWindow(g_Block->MainWindow()),"queued main-window commands and navigation cannot edit or close the scene");
                const int warnings=warningCount;
                SendMessageW(d,WM_COMMAND,MAKEWPARAM(127,BN_CLICKED),0);
                SendMessageW(d,WM_COMMAND,IDOK,0);
                Check(warningCount==warnings,"queued editing commands are ignored while baking");
                if(inspectBakeRun==1)SendMessageW(d,WM_COMMAND,IDCANCEL,0);
            }
        }
        if(event.message==WM_INITDIALOG){
            const auto window=event.hwnd;
            if(inspectWheel&&GetDlgItem(window,126)){
                CheckDialogWheel(window);EndDialog(window,IDCANCEL);
            }else if(inspectBakeRun&&GetDlgItem(window,126)){
                CheckDlgButton(window,126,BST_UNCHECKED);CheckDlgButton(window,127,BST_CHECKED);
                if(inspectBakeRun==3)SetDlgItemTextW(window,121,L"30");
                SendMessageW(window,WM_COMMAND,IDOK,0);
                Check(IsWindowEnabled(enabledEditor)&&!IsWindowEnabled(disabledEditor),"baking restores only previously enabled windows");
                Check(IsWindowEnabled(GetDlgItem(window,IDOK))&&IsWindowEnabled(GetDlgItem(window,120)),"baking restores its controls after completion or cancellation");
                if(inspectBakeRun==3)SendDlgItemMessageW(window,127,BM_CLICK,0,0);
                SendMessageW(window,WM_COMMAND,IDCANCEL,0);
            }else if(acceptAccessoryDeletion&&GetWindow(window,GW_OWNER)==g_Block->MainWindow()&&
                      GetDlgItem(window,IDOK)&&GetDlgItem(window,IDCANCEL)){
                wchar_t title[64]{}, body[256]{};
                GetWindowTextW(window,title,64);
                GetDlgItemTextW(window,65535,body,256);
                Check(std::wstring_view(title)==L"Delete accessory"&&
                      std::wstring_view(body).find(L"You can undo this operation.")!=std::wstring_view::npos,
                      "accessory deletion shows the expected undo confirmation");
                ++acceptedAccessoryDeletions;
                EndDialog(window,IDOK);
            }else if(rejectKeyframeDialog&&GetDlgItem(window,100)){
                ++rejectedKeyframeDialogs;EndDialog(window,IDCANCEL);
            }else if(inspectExport&&GetDlgItem(window,126)){
                if(inspectLayout){CheckLayout(window);EndDialog(window,IDCANCEL);return CallNextHookEx(nullptr,code,wp,lp);}
                const int before=warningCount;
                Check(IsDlgButtonChecked(window,126)==BST_CHECKED&&IsDlgButtonChecked(window,127)==BST_UNCHECKED,"export defaults to ABC only");
                SendDlgItemMessageW(window,126,BM_CLICK,0,0);SendDlgItemMessageW(window,126,BM_CLICK,0,0);
                Check(warningCount==before,"ABC selection never shows project-bake warnings");
                SendDlgItemMessageW(window,127,BM_CLICK,0,0);
                Check(IsDlgButtonChecked(window,127)==BST_CHECKED&&warningCount==before,"native range bake is selected without changing MME assignments");
                Check(GetDlgItem(window,129)&&GetDlgItem(window,130)&&GetDlgItem(window,131),"mesh source list and material/vertex controls are present");
                Capture(window,uiOutput/(L"mesh-selector-"+std::to_wstring(g_Block->EnglishUI())+L".bmp"));
                SendDlgItemMessageW(window,127,BM_CLICK,0,0);
                Check(IsDlgButtonChecked(window,127)==BST_UNCHECKED,"project baking can be deselected");
                EndDialog(window,IDCANCEL);
            }else if(inspectExport&&GetDlgItem(window,IDYES)&&GetDlgItem(window,IDNO)){
                ++warningCount;std::wstring text;
                for(auto child=GetWindow(window,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)){wchar_t value[4096]{};GetWindowTextW(child,value,4096);text+=value;}
                Check(text.find(L".mdsmesh.abc")!=text.npos&&text.find(L"IK")!=text.npos&&text.find(L"FX")!=text.npos,"warning covers cache files, animation and effects");
                EndDialog(window,warningAnswer);
            }else if(clearScope>=0&&GetDlgItem(window,132)){
                const int id=clearScope?131:130;Check(IsWindowEnabled(GetDlgItem(window,id)),"requested clear scope is enabled");
                SendDlgItemMessageW(window,id,BM_CLICK,0,0);SendMessageW(window,WM_COMMAND,IDOK,0);
            }else{++unexpectedDialogs;wchar_t title[256]{},body[2048]{};GetWindowTextW(window,title,256);GetDlgItemTextW(window,65535,body,2048);std::printf("unexpected dialog: %ls: %ls\n",title,body);EndDialog(window,IDCANCEL);}
        }
    }return CallNextHookEx(nullptr,code,wp,lp);
}
LRESULT CALLBACK Hidden(int code,WPARAM wp,LPARAM lp){
    if(code==HCBT_CREATEWND)reinterpret_cast<CBT_CREATEWND*>(lp)->lpcs->style&=~WS_VISIBLE;
    if(code==HCBT_ACTIVATE){ShowWindow(reinterpret_cast<HWND>(wp),SW_HIDE);return 1;}
    return CallNextHookEx(nullptr,code,wp,lp);
}
template<class T>void Put(std::ofstream& f,T value){f.write(reinterpret_cast<char*>(&value),sizeof value);}
void Text(std::ofstream& f,const wchar_t* s){Put(f,uint32_t(wcslen(s)*2));f.write(reinterpret_cast<const char*>(s),wcslen(s)*2);}
enum class FixtureRigid { None, Platform, FallingSphere };
struct ContactFixture {
    FixtureRigid rigid = FixtureRigid::None;
    uint32_t pins = 1;
    bool animateMorph = false;
};
void Fixture(const std::filesystem::path& path,bool soft=false,ContactFixture physics={}){
    std::ofstream f(path,std::ios::binary);f.write("PMX ",4);Put(f,soft?2.1f:2.f);
    for(uint8_t v:{8,0,0,1,1,1,1,1,1})Put(f,v);
    Text(f,L"ABC triangle");Text(f,L"ABC triangle");Text(f,L"");Text(f,L"");
    Put(f,3u);
    for(int i=0;i<3;++i){
        Put(f,i==1?1.f:0.f);Put(f,i==2?11.f:10.f);Put(f,0.f);
        Put(f,0.f);Put(f,0.f);Put(f,-1.f);Put(f,i==1?1.f:0.f);Put(f,i==2?1.f:0.f);
        Put(f,uint8_t(0));Put(f,int8_t(0));Put(f,1.f);
    }
    Put(f,3u);Put(f,uint8_t(0));Put(f,uint8_t(1));Put(f,uint8_t(2));Put(f,0u);
    Put(f,1u);Text(f,L"surface");Text(f,L"surface");
    for(float v:{.8f,.8f,.8f,1.f,0.f,0.f,0.f,1.f,.4f,.4f,.4f})Put(f,v);
    Put(f,uint8_t(1));for(int i=0;i<4;++i)Put(f,0.f);Put(f,0.f);
    Put(f,int8_t(-1));Put(f,int8_t(-1));Put(f,uint8_t(0));Put(f,uint8_t(1));Put(f,uint8_t(0));Text(f,L"");Put(f,3u);
    Put(f,1u);Text(f,L"root");Text(f,L"root");for(int i=0;i<3;++i)Put(f,0.f);
    Put(f,int8_t(-1));Put(f,0u);Put(f,uint16_t(0x1a));for(int i=0;i<3;++i)Put(f,0.f);
    Put(f,uint32_t(physics.animateMorph));
    if (physics.animateMorph) {
        Text(f,L"lift");Text(f,L"lift");Put(f,uint8_t(1));Put(f,uint8_t(1));Put(f,1u);
        Put(f,uint8_t(2));Put(f,0.f);Put(f,2.f);Put(f,0.f);
    }
    Put(f,1u);Text(f,L"Root");Text(f,L"Root");Put(f,uint8_t(1));Put(f,1u);Put(f,uint8_t(0));Put(f,int8_t(0));
    Put(f,uint32_t(physics.rigid!=FixtureRigid::None));
    if(physics.rigid!=FixtureRigid::None){
        const bool dynamic=physics.rigid==FixtureRigid::FallingSphere;
        Text(f,L"Collider");Text(f,L"Collider");Put(f,int8_t(0));Put(f,uint8_t(2));Put(f,uint16_t(0));Put(f,uint8_t(dynamic?0:1));
        for(float value : {dynamic?.7f:2.f,.5f,2.f,.03f,dynamic?13.f:9.24f,0.f,0.f,0.f,0.f,
                           1.f,.01f,.01f,.1f,.5f})Put(f,value);
        Put(f,uint8_t(dynamic?1:0));
    }
    Put(f,0u);
    if(soft){
        Put(f,1u);Text(f,L"Cloth");Text(f,L"Cloth");
        Put(f,uint8_t(0));Put(f,uint8_t(0));Put(f,uint8_t(1));Put(f,uint16_t(0));Put(f,uint8_t(0));
        Put(f,0);Put(f,0);Put(f,1.f);Put(f,.01f);Put(f,0);
        for(float v:{1.f,.01f,0.f,0.f,0.f,0.f,.2f,0.f,1.f,.1f,1.f,.7f,.1f,1.f,.5f,.5f,.5f,.5f})Put(f,v);
        for(int iterations:{0,4,0,4})Put(f,iterations);
        for(int i=0;i<3;++i)Put(f,1.f);
        Put(f,0u);Put(f,physics.pins);for(uint8_t i=0;i<physics.pins;++i)Put(f,i);
    }
    Check(bool(f),"write fixture PMX");
}
void AttributeFixture(const std::filesystem::path& path,bool boneVertices=false){
    std::ofstream f(path,std::ios::binary);f.write("PMX ",4);Put(f,2.f);
    for(uint8_t v:{8,0,4,1,1,1,1,1,1})Put(f,v); // Four additional UV sets.
    Text(f,L"Mapped attributes");Text(f,L"Mapped attributes");Text(f,L"");Text(f,L"");
    Put(f,4u);
    for(int i=0;i<4;++i){
        Put(f,float(i%2));Put(f,10.f+float(i/2));Put(f,0.f);
        Put(f,0.f);Put(f,0.f);Put(f,-1.f);Put(f,float(i%2));Put(f,float(i/2));
        for(int c=0;c<16;++c)Put(f,float(i*16+c+1)*.125f);
        if(!boneVertices||i==0){
            Put(f,uint8_t(0));Put(f,int8_t(0)); // BDEF1 on the selected root.
        }else if(i<3){
            Put(f,uint8_t(i==1?1:3)); // BDEF2 or SDEF; root is the implicit second lane.
            Put(f,int8_t(1));Put(f,int8_t(0));Put(f,i==1?.25f:.75f);
            if(i==2)for(int component=0;component<9;++component)Put(f,0.f);
        }else{
            Put(f,uint8_t(2)); // BDEF4; selected root has no weight.
            for(int8_t bone:{1,0,1,1})Put(f,bone);
            for(float weight:{1.f,0.f,0.f,0.f})Put(f,weight);
        }
        Put(f,.25f*float(i+1));
    }
    Put(f,6u);for(uint8_t i:{2,0,1,2,3,0})Put(f,i);Put(f,0u);
    Put(f,2u);
    for(int material=0;material<2;++material){
        Text(f,L"surface");Text(f,L"surface");
        for(float v:{.8f,.8f,.8f,1.f,0.f,0.f,0.f,1.f,.4f,.4f,.4f})Put(f,v);
        Put(f,uint8_t(material==0?0x10:0x01));for(float v:{0.f,0.f,0.f,1.f})Put(f,v);Put(f,1.f);
        Put(f,int8_t(-1));Put(f,int8_t(-1));Put(f,uint8_t(0));Put(f,uint8_t(1));Put(f,uint8_t(0));Text(f,L"");Put(f,3u);
    }
    Put(f,boneVertices?2u:1u);
    for(int bone=0;bone<(boneVertices?2:1);++bone){
        const auto* name=bone==0?L"root":L"other";Text(f,name);Text(f,name);
        for(int i=0;i<3;++i)Put(f,0.f);
        Put(f,int8_t(bone==0?-1:0));Put(f,0u);Put(f,uint16_t(0x1a));for(int i=0;i<3;++i)Put(f,0.f);
    }
    Put(f,0u);Put(f,1u);Text(f,L"Root");Text(f,L"Root");Put(f,uint8_t(1));Put(f,1u);Put(f,uint8_t(0));Put(f,int8_t(0));
    Put(f,0u);Put(f,0u);Check(bool(f),"write mapped attribute PMX");
}
struct Sample{std::vector<Abc::V3f> positions;size_t faces=0;};
std::vector<Sample> Read(const std::filesystem::path& path,int samples,double start,double step){
    std::ifstream stream(path,std::ios::binary);std::vector<std::istream*> streams{&stream};
    Abc::IArchive archive(Alembic::AbcCoreOgawa::ReadArchive(streams),"stream");
    std::vector<Sample> output(samples);auto root=archive.getTop();Check(root.getNumChildren()>0,"ABC contains meshes");
    for(size_t child=0;child<root.getNumChildren();++child){
        Geom::IPolyMesh mesh(root,root.getChildHeader(child).getName());auto& schema=mesh.getSchema();
        Check(schema.getNumSamples()==samples,"mesh sample count");
        for(int i=0;i<samples;++i){
            Check(std::abs(schema.getTimeSampling()->getSampleTime(i)-(start+i*step))<1e-9,"sample time");
            auto sample=schema.getValue(Abc::ISampleSelector(Abc::index_t(i)));
            const auto p=sample.getPositions();
            const auto n=schema.getNormalsParam().getExpandedValue(Abc::ISampleSelector(Abc::index_t(i))).getVals();
            Check(n&&n->size()==p->size(),"normals cover exported vertices");
            auto uv=schema.getUVsParam().getExpandedValue(Abc::ISampleSelector(Abc::index_t(i))).getVals();
            Check(uv&&uv->size()==p->size(),"UVs cover exported vertices");
            const auto indices=sample.getFaceIndices(),counts=sample.getFaceCounts();
            for(size_t j=0;j<indices->size();++j)Check((*indices)[j]>=0&&size_t((*indices)[j])<p->size(),"face index bounds");
            for(size_t j=0;j<counts->size();++j)Check((*counts)[j]==3,"triangle topology");
            output[i].faces+=sample.getFaceCounts()->size();
            for(size_t j=0;j<p->size();++j)output[i].positions.push_back((*p)[j]);
        }
    }
    for(auto& sample:output)std::sort(sample.positions.begin(),sample.positions.end(),[](const auto& a,const auto& b){
        if(std::abs(a.y-b.y)>.001f)return a.y<b.y;if(std::abs(a.z-b.z)>.001f)return a.z<b.z;return a.x<b.x;});
    return output;
}
void Same(const std::vector<Sample>& actual,const std::vector<Sample>& expected,const char* why){
    Check(actual.size()==expected.size(),why);
    for(size_t frame=0;frame<actual.size();++frame){Check(actual[frame].faces==expected[frame].faces&&actual[frame].positions.size()==expected[frame].positions.size(),why);
        for(size_t i=0;i<actual[frame].positions.size();++i){
            const auto& a=actual[frame].positions[i];const auto& e=expected[frame].positions[i];
            if((a-e).length()>=.02f)std::printf("mismatch frame=%zu vertex=%zu actual=(%g,%g,%g) expected=(%g,%g,%g)\n",frame,i,a.x,a.y,a.z,e.x,e.y,e.z);
            Check((a-e).length()<.02f,why);
        }}
}
void Frame(MMDApp& app){app.DeltaTime()=1.f/30;app.state.messageSeen=1;FrameDriver(&app);}
mdl::AccessoryRecord* LoadTriangleAccessory(MMDApp& app,const std::filesystem::path& out) {
    const auto path=out/L"triangle.x";
    std::ofstream(path)<<R"X(xof 0303txt 0032
Mesh {3; 0;20;0;, 1;20;0;, 0;21;0;; 1; 3;0,1,2;;
MeshNormals {3; 0;0;-1;,0;0;-1;,0;0;-1;; 1;3;0,1,2;;}
MeshTextureCoords {3;0;0;,1;0;,0;1;;}
MeshMaterialList {1;1;0;; Material {1;1;1;1;; 1; 0;0;0;; 0;0;0;;}}})X";
    LoadAccessoryFile(path.c_str());
    Check(app.AccessorySlot(0) && app.AccessoryKeys(0),"load generated accessory fixture");
    return app.AccessorySlot(0);
}
void CheckPlaybackStopFrames(MMDApp& app) {
    const auto previous=app.state.playbackReturnsToStartFrame;
    app.state.playbackReturnsToStartFrame=1;
    app.SavedPlaybackPhysicsMode()=app.PlaybackPhysicsMode();
    const auto stop=[&](double frame,int expected) {
        app.PlaybackCursorSeconds()=frame/30.0;
        StopPlayback(&app);
        BOOL valid=FALSE;
        const auto shown=GetDlgItemInt(app.MainWindow(),panel::kCurrentFrameEdit,&valid,FALSE);
        Check(app.CurrentFrame()==expected && valid && shown==static_cast<UINT>(expected),
              "stop places the timeline and frame edit on the sampled frame");
    };
    stop(60,60);
    // Both integer timestamps round-trip just below their key. Seek back
    // from 245 to 123, then verify that genuine subframes still truncate.
    stop(245,245);
    stop(123,123);
    stop(122.5,122);
    stop(122.999999,122);
    app.state.playbackReturnsToStartFrame=previous;
}
#if !MMD_ORIGINAL_PROFILE
void OfflineLinkSampling(MMDApp& app,const std::filesystem::path& out) {
    const auto path=out/L"sampling-linked.pmx";
    Fixture(path,false,{FixtureRigid::None,0,true});
    LoadModelFile(&app,path.c_str(),false);
    auto* sourceRaw=app.ModelSlot(0);
    auto* copyRaw=app.ModelSlot(1);
    Check(sourceRaw && copyRaw && app.modelLinks.empty(),"load a separate linked sampling target");
    auto& source=*mdl::Mdl(sourceRaw);
    auto& copy=*mdl::Mdl(copyRaw);
    const auto srcId=plugins::SceneObjectIdentity(sourceRaw).id;
    const auto dstId=plugins::SceneObjectIdentity(copyRaw).id;
    const auto revision=app.SceneRevision()^1ull;
    app.modelLinks.push_back({dstId.lo,dstId.hi,srcId.lo,srcId.hi,0,true,revision});
    copy.boneKeys[0].position[0]=9.f;
    copy.morphKeys[0].value=.25f;
    const auto saved=copy.boneTable[0];
    const auto* bones=copy.boneKeys;
    const auto* morphs=copy.morphKeys;
    const auto* display=copy.displayKeys;
    const auto verifyEditor=[&](int offset,bool enabled=true) {
        Check(app.modelLinks.size()==1,"private records never prune editor links");
        const auto& link=app.modelLinks.front();
        Check(link.copyIdLo==dstId.lo && link.copyIdHi==dstId.hi && link.sourceIdLo==srcId.lo &&
              link.sourceIdHi==srcId.hi && link.syncedSceneRevision==revision &&
              link.frameOffset==offset && link.enabled==enabled,"preserve editor link identity and revision");
        Check(app.ModelSlot(0)==sourceRaw && app.ModelSlot(1)==copyRaw &&
              !std::memcmp(&saved,copy.boneTable,sizeof(saved)) && copy.boneKeys==bones &&
              copy.morphKeys==morphs && copy.displayKeys==display &&
              bones[0].position[0]==9.f && bones[0].next==0 && morphs[0].value==.25f && morphs[0].next==0 &&
              source.boneKeys[1].position[0]==2.f && source.morphKeys[1].value==1.f,
              "sampling keeps original key pools and restores linked editor poses");
    };
    std::string error;
    int visits=0;
    Check(scene_sampling::Visit(app,0,2,60,[&](double seconds,bool) {
        const double x=seconds*30;
        Check(std::abs(copy.boneTable[0].trans[0]-x)<.001 && std::abs(copy.morphs[0].value-.5*x)<.001,
              "zero-offset link follows the private pose at exact and fractional samples");
        ++visits;
        return true;
    },error) && visits==5,"sample a linked private playback world");
    verifyEditor(0);

    app.modelLinks.front().frameOffset=1;
    visits=0;
    Check(!scene_sampling::VisitPlaybackModels(app,0,1,30,[&](const scene_sampling::ModelSlots& slots) {
        const auto& sampled=*mdl::Mdl(slots[1]);
        const int x=++visits;
        Check(slots[1]!=copyRaw && sampled.boneKeys==bones && sampled.morphKeys==morphs &&
              sampled.displayKeys==display && std::abs(sampled.boneTable[0].trans[0]-x)<.001 &&
              std::abs(sampled.morphs[0].value-.5*x)<.001,
              "offset samples use source keys and restore the private model's own pool identity");
        return visits<2;
    },error) && visits==2,"cancel after two linked CPU samples");
    verifyEditor(1);
    Check(!scene_sampling::Visit(app,0,1,30,[&](double,bool)->bool {
        Check(std::abs(copy.boneTable[0].trans[0]-1.f)<.001,"render the linked offset before failure");
        throw std::runtime_error("linked sample failure");
    },error) && error=="linked sample failure","propagate a failed linked render");
    verifyEditor(1);

    app.modelLinks.front().enabled=false;
    Check(scene_sampling::Visit(app,0,0,30,[&](double,bool) {
        return std::abs(copy.boneTable[0].trans[0]-9.f)<.001 && std::abs(copy.morphs[0].value-.25f)<.001;
    },error),"disabled links retain the copy's own motion");
    verifyEditor(1,false);
    app.modelLinks.front().enabled=true;
    app.modelLinks.front().frameOffset=0;
    source.boneTable[0].trans[0]=7.f;
    model_duplicate::SyncLinkedModels(&app,0);
    Check(copy.boneTable[0].trans[0]==7.f,"return to live link resolution after private sampling");
    app.modelLinks.clear();
    std::puts("PASS private links, fractional poses, offset keys, cancellation and failure restoration");
}

void OfflineAccessorySampling(MMDApp& app,const std::filesystem::path& out) {
    const auto* accessory=LoadTriangleAccessory(app,out);
    std::vector<curve_editor::Channel> channels;
    std::wstring error;
    constexpr auto kind=curve_host::Kind::Accessory;
    Check(curve_host::Read(app,kind,0,channels,error) && channels.size()==12 &&
          channels[0].track.keys.size()==1 && channels[8].track.keys.size()==1,
          "read accessory animation channels");
    auto& x=channels[0].track.keys;
    x.front().value=0;
    auto end=x.front();
    end.frame=123;end.value=123;end.interpolation=animation_curve::Interpolation::Linear;
    x.push_back(end);
    auto& visible=channels[8].track.keys;
    visible.front().value=1;
    auto cut=visible.front();
    cut.frame=123;cut.value=0;
    visible.push_back(cut);
    Check(curve_host::Write(app,kind,0,channels,error) && curve_host::Has(&app,kind,0),
          "write continuous position and a discrete visibility cut at frame 123");

    const auto savedX=accessory->position[0];
    const auto savedVisible=accessory->visible;
    int samples=0;
    std::string detail;
    Check(scene_sampling::Visit(app,122,123,60,[&](double,bool output) {
        if(!output)return true;
        Check(std::abs(accessory->position[0]-(122.+.5*samples))<1.e-5,
              "offline accessory curves preserve fractional positions");
        Check(accessory->visible==(samples<2),"offline visibility switches exactly at frame 123");
        ++samples;
        return true;
    },detail) && samples==3,"sample accessory at 122, 122.5 and 123");
    Check(accessory->position[0]==savedX && accessory->visible==savedVisible,
          "geometry sampling restores the editor accessory");
}

void OfflineSampling(MMDApp& app, const std::filesystem::path& out) {
    const auto file=out/L"sampling.pmx";
    Fixture(file,false,{FixtureRigid::Platform,0,true});
    LoadModelFile(&app,file.c_str(),false);
    auto* raw=app.ModelSlot(0);
    Check(raw && mdl::Mdl(raw)->morphCount==1,"load animated sampling fixture");
    auto& m=*mdl::Mdl(raw);
    auto& key=m.boneKeys[1];
    key=m.boneKeys[0];key.frame=2;key.position[0]=2;key.previous=key.next=0;key.allocated=1;
    m.boneKeys[0].next=1;m.maxFrame=2;
    m.morphKeys[0].next=1;
    m.morphKeys[1]={2,0,0,1.f,1};
    auto* camera=app.CameraKeys();
    camera[0].eye[0]=0;
    camera[2]=camera[0];camera[2].frame=2;camera[2].eye[0]=2;camera[0].next=2;
    std::memset(camera[2].interpolation,0,sizeof(camera[2].interpolation));
    app.PlaybackTiming()={};
    app.PlaybackTiming().interpolate=true;
    app.FrameStepPlayback()=0;
    app.PlaybackPhysicsMode()=2;
    struct Probe { unsigned steps=0; bool slow=false; } probe;
    const MmsPhysicsSolverV1 solver{{sizeof(solver),1,0},
        MMS_PHYSICS_CAP_PLANE|MMS_PHYSICS_CAP_BOX|MMS_PHYSICS_CAP_KINEMATIC|MMS_PHYSICS_CAP_STEP_TIMING,&probe,
        [](void* user,const MmsPhysicsSceneV1*,MmsPhysicsWorld* world)->MmsResult {
            *world=reinterpret_cast<MmsPhysicsWorld>(user);return MMS_OK;
        },[](void* user,MmsPhysicsWorld,const MmsPhysicsStepV1* step)->MmsResult {
            auto& state=*static_cast<Probe*>(user);
            Check(step->frameBudgetSeconds==0,"offline solver receives no wall-clock budget");
            if(state.slow) Sleep(10);
            ++state.steps;
            std::copy_n(step->input,step->stateCount,step->output);
            return MMS_OK;
        },[](void*,MmsPhysicsWorld){}};
    MmsHandle handle=0;
    Check(physics_solver::Register(&probe,&solver,&handle,L"Output sampling probe")==MMS_OK &&
          physics_solver::SelectFromHost(handle)==MMS_OK,"select output sampling solver");
    const auto saved=m.boneTable[0];
    for (int hz:{30,60}) for (int fps:{24,60,120}) {
        app.PlaybackTiming().physics.baseRateHz=hz;
        const int expectedCount=1+2*fps/30;
        std::string error;
        int count=0;
        probe.steps=0;
        const bool sampled=scene_sampling::Visit(app,0,2,fps,[&](double seconds,bool output) {
            const double x=30.*count++/fps;
            Check(output && std::abs(seconds*30-x)<1e-9,"independent output clock");
            Check(std::abs(m.boneTable[0].trans[0]-x)<.001 && std::abs(m.boneTable[0].matInit[12]-x)<.001,
                  "authored bone and skinning matrix follow the output timestamp");
            Check(std::abs(m.morphs[0].value-.5*x)<.001 && std::abs(app.CameraPositionAxis(0)-x)<.001,
                  "morph and camera share the bone timestamp");
            return true;
        },error);
        if(!sampled)std::printf("sampling error: %s\n",error.c_str());
        Check(sampled && count==expectedCount && probe.steps>0,"sample private playback with external solver");
        const auto steps=probe.steps;
        probe.steps=0;
        probe.slow=true;
        alembic_export::Options options;
        options.lastFrame=2;options.framesPerSecond=fps;
        const auto path=out/("sampling-"+std::to_string(hz)+"-"+std::to_string(fps)+".abc");
        const auto result=alembic_export::Export(app,path,options);
        probe.slow=false;
        Check(result.success && result.samples==expectedCount && probe.steps==steps,
              "delayed solver executes the same number of steps in ABC export");
        const auto data=Read(path,expectedCount,0,1./fps);
        for(int i=0;i<expectedCount;++i) {
            const double x=30.*i/fps;
            Check(data[i].positions.size()==3 && std::abs(data[i].positions.front().x-x)<.001 &&
                  std::abs(data[i].positions.back().y-11-x)<.001,"ABC contains posed and morphed vertices at output time");
        }
        Check(!std::memcmp(&saved,m.boneTable,sizeof(saved)) && !app.PlaybackActive() &&
              !app.FrameStepPlayback(),"output sampling restores the editing pose and clock mode");
        std::printf("PASS sampling %d Hz / %d FPS: %d samples, %u steps\n",hz,fps,count,steps);
    }
    // The preroll starts at zero. Output restarts at the exact authored
    // boundary even when it is not on the 24 FPS grid.
    int visits=0;
    std::string error;
    app.PlaybackTiming().playbackFps=60;
    app.PlaybackTiming().physics.baseRateHz=30;
    probe.steps=0;
    Check(scene_sampling::Visit(app,1,2,24,[&](double seconds,bool output) {
        Check(output==(visits==1) && seconds==double(visits)/30 && app.CurrentFrame()==visits,
              "preroll and output use separate origins");
        ++visits;
        return true;
    },error) && visits==2 && probe.steps==1,"nonzero output origin at double playback speed");
    visits=0;
    Check(!scene_sampling::Visit(app,0,1,60,[&](double,bool) {
        ++visits;
        app.PlaybackTiming().playbackFps=0;
        return true;
    },error) && visits==1 && error.find("rate changed")!=std::string::npos,
        "reject a rate change before computing another output timestamp");
    app.PlaybackTiming().playbackFps=30;
    Check(physics_solver::RevokeOwner(&probe),"release output sampling solver");
    OfflineLinkSampling(app,out);
    OfflineAccessorySampling(app,out);
    CheckPlaybackStopFrames(app);
}
void OfflineSoftSampling(MMDApp& app,const std::filesystem::path& out) {
    const auto path=out/L"soft-display.pmx";
    Fixture(path,true,{FixtureRigid::None,0});
    LoadModelFile(&app,path.c_str(),false);
    auto* model=app.ModelSlot(0);
    Check(model && pmx21::HasSoftBodies(model),"load falling cloth");
    app.PlaybackPhysicsMode()=2;
    app.PlaybackTiming()={};
    app.PlaybackTiming().interpolate=true;
    app.PlaybackTiming().physics.baseRateHz=30;
    std::vector<pmx21::GpuSoftVertex> original;
    pmx21::CaptureGpuSoftVertices(model,original);
    std::string error;
    const auto sample=[&](int fps) {
        std::vector<float> heights;
        const bool done=scene_sampling::Visit(app,0,3,fps,[&](double,bool) {
            std::vector<pmx21::GpuSoftVertex> vertices;
            pmx21::CaptureGpuSoftVertices(model,vertices);
            std::vector<mdl::SkinnedVertexBase> cpu;
            Check(vertices.size()==3 && scene_sampling::SkinPlaybackModel(model,cpu) && cpu.size()==3,
                  "sample CPU and GPU cloth vertices");
            for (const auto& node:vertices)
                Check(node.index<cpu.size() && std::abs(cpu[node.index].position[1]-node.position[1])<1.e-6f,
                      "CPU and GPU consume the same display pose");
            heights.push_back(vertices.front().position[1]);
            return true;
        },error);
        if (!done) std::printf("cloth sampling error: %s\n",error.c_str());
        Check(done && pmx21::MatchesGpuSoftVertices(model,original),"preserve editor soft nodes");
        return heights;
    };
    const auto ticks=sample(30);
    app.NativePhysicsOverridden()=true;
    DynamicsWorld::beforeStep=[](btDiscreteDynamicsWorld& world) { static_cast<DynamicsWorld&>(world).BumpTopology(); };
    const auto display=sample(120);
    DynamicsWorld::beforeStep=nullptr;
    Check(app.NativePhysicsOverridden(),"restore editor physics override across unrelated rigid topology changes");
    app.NativePhysicsOverridden()=false;
    Check(ticks.size()==4 && display.size()==13 && ticks[3]<ticks[0]-.001f,"advance falling cloth");
    for (unsigned i=0;i<display.size();++i) {
        const auto lo=i/4, hi=(i+3)/4;
        const float expected=ticks[lo]+(ticks[hi]-ticks[lo])*(i%4)*.25f;
        Check(std::abs(display[i]-expected)<.00001f,"interpolate cloth independently of solver steps");
    }
    DynamicsWorld::beforeStep=[](btDiscreteDynamicsWorld&) {
        auto* copy=g_Block->ModelSlot(0);
        pmx21::SuspendSoftBodies(copy);
        pmx21::SyncSoftBodies(copy,true);
    };
    const auto done=scene_sampling::Visit(app,0,1,60,[](double,bool){return true;},error);
    DynamicsWorld::beforeStep=nullptr;
    Check(!done && error.find("topology changed")!=std::string::npos && pmx21::MatchesGpuSoftVertices(model,original),
          "reject topology changes without leaking a display pose");
    std::puts("PASS offline cloth endpoints, quarter frames, topology rejection and editor isolation");
}
void LiveSoftSampling(MMDApp& app) {
    auto* model=app.ModelSlot(0);
    auto& world=dynamic_cast<DynamicsWorld&>(*app.Physics()->world);
    pmx21::SyncSoftBodies(model,true);
    auto& bodies=world.getSoftBodyArray();
    Check(bodies.size()==1 && bodies[0]->m_nodes.size()==3,"attach the live three-node PMX cloth");
    // Distinguish current, previous and velocity fields so a display that
    // temporarily rewrites the Bullet endpoint cannot pass by coincidence.
    const auto solve=[&](float x) {
        for (int i=0;i<3;++i) {
            auto& node=bodies[0]->m_nodes[i];
            node.m_x.setX(x+i);
            node.m_q.setX(x+i-1);
            node.m_v.setX(x+i+10);
            node.m_n=x==0 ? btVector3(0,1,0) : btVector3(0,0,1);
        }
    };
    const auto verify=[&](float display,float endpoint) {
        std::vector<pmx21::GpuSoftVertex> gpu;
        std::vector<mdl::SkinnedVertexBase> cpu;
        pmx21::CaptureGpuSoftVertices(model,gpu);
        Check(gpu.size()==3 && scene_sampling::SkinViewportModel(model,cpu) && cpu.size()==3,
              "read live cloth from both render paths");
        for (int i=0;i<3;++i) {
            const auto& v=gpu[i];
            Check(v.index<cpu.size() && std::abs(v.position[0]-(display+i))<1.e-5f &&
                  std::abs(cpu[v.index].position[0]-v.position[0])<1.e-6f,
                  "live CPU and GPU cloth share the selected pose");
            if (display==2) {
                const float n=std::sqrt(.5f);
                Check(v.replaceNormal && std::abs(v.normal[1]-n)<1.e-5f && std::abs(v.normal[2]-n)<1.e-5f &&
                      std::abs(cpu[v.index].normal[1]-n)<1.e-5f && std::abs(cpu[v.index].normal[2]-n)<1.e-5f,
                      "half-step cloth normals are normalized and shared");
            }
            const auto& node=bodies[0]->m_nodes[i];
            Check(node.m_x.x()==endpoint+i && node.m_q.x()==endpoint+i-1 && node.m_v.x()==endpoint+i+10 &&
                  node.m_n.z()==1,"display sampling never writes Bullet position, history, velocity or normal");
        }
    };
    constexpr double dt=1./30;
    auto& clock=app.PlaybackPhysicsClock();
    clock.Reset(0);
    clock.samples=std::make_shared<playback_timing::PhysicsSamples>();
    auto& samples=*clock.samples;
    solve(0);
    samples.Initialize(app,0,30);
    world.BumpTopology();
    solve(4);
    samples.Complete(app,dt);
    Check(samples.HoldPreviousDisplay(app),"hold the lower endpoint until the first display");
    verify(0,4);
    Check(samples.Apply(app,dt*.25),"select quarter frame after unrelated rigid topology change");
    verify(1,4);
    for (int retry=0;retry<2;++retry) {
        Check(samples.Apply(app,dt*.5),"retry the same cloth timestamp");
        verify(2,4);
    }
    Check(samples.RestoreSimulation(app),"release blended display before the next step");
    verify(4,4);
    solve(8);
    samples.Complete(app,2*dt);
    solve(12);
    samples.CaptureCheckpoint(app,3*dt);
    samples.SkipTo(5*dt);
    Check(!samples.Apply(app,4*dt) && samples.HoldPreviousDisplay(app),
          "a skipped bracket holds the last published cloth after both endpoints were recycled");
    verify(2,12);
    Check(samples.RestoreSimulation(app),"return to the checkpoint after a skipped bracket");
    verify(12,12);
    solve(16);
    samples.Complete(app,6*dt);
    Check(samples.Apply(app,5.5*dt),"resume interpolation from the skipped clock");
    verify(14,16);
    app.SavedPlaybackPhysicsMode()=2;
    app.PlaybackActive()=0;
    StopPlayback(&app);
    Check(!clock.samples,"stop releases the displayed bracket even when physics stays live");
    solve(16);
    verify(16,16);
    clock.Reset(0);
    verify(16,16);

    playback_timing::PhysicsSamples stale;
    stale.Initialize(app,0,30);
    solve(20);
    stale.Complete(app,dt);
    Check(stale.Apply(app,.5*dt),"publish a pose before rebuilding the same number of nodes");
    pmx21::SyncSoftBodies(model,true);
    solve(20);
    verify(20,20);
    Check(stale.Apply(app,.5*dt),"same-topology reset releases the display without rebuilding nodes");
    pmx21::SuspendSoftBodies(model);
    pmx21::SyncSoftBodies(model,true);
    Check(bodies.size()==1 && bodies[0]->m_nodes.size()==3,"recreate the same cloth topology");
    solve(24);
    Check(!stale.Matches(app,30) && !stale.Apply(app,.5*dt) &&
          !stale.HoldPreviousDisplay(app) && !stale.RestoreSimulation(app),
          "a rebuilt cloth invalidates every old display and simulation endpoint");
    verify(24,24);
    pmx21::SyncSoftBodies(model,true);
    std::puts("PASS live cloth interpolation, retries, held checkpoints, reset and topology invalidation");

    // Run the recorder's real fixed-step path without starting an encoder.
    // Keep every output inside the recording range, including the retry.
    const auto save=[](auto&... fields) {
        return std::make_pair(std::tie(fields...),std::make_tuple(fields...));
    };
    auto settings=save(clock,app.PlaybackCursorSeconds(),app.PlaybackActive(),app.FrameStepPlayback(),
        app.PhysicsResetPending(),app.state.gravityNoiseTimer,app.state.messageSeen,
        app.state.recordPlaybackStartPending,app.state.recordedFrameCount,app.AviRecordStartFrame(),
        app.AviRecordEndFrame(),app.AviRecordFps(),DynamicsWorld::beforeStep);
    Check(!app.RecordingWindow() && app.NativePhysicsMode()==2 &&
          playback_timing::SimulationRate(app.PlaybackTiming())==30,"record the live 30 Hz fixture");
    clock.Reset(0);
    app.PlaybackCursorSeconds()=0;
    app.PlaybackActive()=app.FrameStepPlayback()=1;
    app.state.messageSeen=1;
    app.state.recordPlaybackStartPending=0;
    app.AviRecordStartFrame()=0;
    app.AviRecordEndFrame()=4;
    app.AviRecordFps()=60.f;
    static unsigned ticks;
    static DynamicsWorld::StepHook previous;
    ticks=0;
    previous=DynamicsWorld::beforeStep;
    DynamicsWorld::beforeStep=[](btDiscreteDynamicsWorld& stepping) {
        ++ticks;
        if (previous) previous(stepping);
    };
    const auto record=[&](int output,unsigned steps) {
        app.state.recordedFrameCount=output-1;
        PlaybackCatchup(&app,0);
        Check(clock.visualSampleReady && clock.step==steps && ticks==steps &&
              std::abs(app.PlaybackCursorSeconds()-output/60.)<1.e-9,
              "record each cloth endpoint once, including repeated output timestamps");
    };
    const auto endpoint=[&] {
        Check(bodies.size()==1 && bodies[0]->m_nodes.size()==3,"recording retains the PMX cloth");
        struct Node { btVector3 position,history,velocity,normal; };
        std::array<Node,3> result;
        for (int i=0;i<3;++i) {
            const auto& node=bodies[0]->m_nodes[i];
            result[i]={node.m_x,node.m_q,node.m_v,node.m_n};
        }
        return result;
    };
    record(2,1);
    const auto lower=endpoint();
    record(3,2);
    const auto upper=endpoint();
    bool moved=false;
    for (int i=0;i<3;++i)
        moved|=(upper[i].position-lower[i].position).length2()>1.e-8f;
    Check(moved,"real cloth endpoints differ across the recorded half frame");
    const auto verifyRecording=[&](int output) {
        std::vector<pmx21::GpuSoftVertex> gpu;
        std::vector<mdl::SkinnedVertexBase> cpu;
        pmx21::CaptureGpuSoftVertices(model,gpu);
        Check(gpu.size()==3 && scene_sampling::SkinViewportModel(model,cpu) && cpu.size()==3,
              "read recorded cloth from CPU and GPU upload paths");
        const auto live=endpoint();
        for (int i=0;i<3;++i) {
            Check(live[i].position==upper[i].position && live[i].history==upper[i].history &&
                  live[i].velocity==upper[i].velocity && live[i].normal==upper[i].normal,
                  "recording and retries preserve the solved Bullet nodes");
            const auto& v=gpu[i];
            const auto target=output==3 ? (lower[i].position+upper[i].position)*.5f : upper[i].position;
            for (int c=0;c<3;++c)
                Check(v.index<cpu.size() && std::abs(v.position[c]-target[c])<1.e-5f &&
                      std::abs(cpu[v.index].position[c]-v.position[c])<1.e-6f &&
                      (!v.replaceNormal || std::abs(cpu[v.index].normal[c]-v.normal[c])<1.e-5f),
                      "recorded CPU and GPU cloth use the same interpolated pose");
        }
    };
    verifyRecording(3);
    record(3,2);
    verifyRecording(3);
    record(4,2);
    verifyRecording(4);
    settings.first=settings.second;
    pmx21::SyncSoftBodies(model,true);
    std::puts("PASS recorded cloth half frames, repeated output and Bullet endpoint isolation");
}
#endif
float CompareLiveSoftBake(MMDApp& app,const wchar_t* path,int rate){
    if(path)LoadModelFile(&app,path,false);
    Check(app.ModelSlot(0)&&pmx21::HasSoftBodies(app.ModelSlot(0)),"comparison model has PMX soft bodies");
    app.PlaybackPhysicsMode()=2;
    app.PlaybackTiming().physics.baseRateHz=rate;
    using Meshes=std::vector<deformed_mesh_capture::Mesh>;
    const auto capture=[&](Meshes& meshes){
        native_mesh::SetBakeCapture(true);
        app.state.messageSeen=1;
        RenderFrameScene(&app);
        std::string error;
        Check(native_mesh::ReadBakeCapture(meshes,error)&&!meshes.empty(),"capture soft-body geometry");
        native_mesh::SetBakeCapture(false);
    };
    constexpr std::array frames{0,1,5,10,20,30};
    std::array<Meshes,frames.size()> baked;
    std::string error;
    double previousSample=0;
    const bool sampled=scene_sampling::Visit(app,0,30,30,[&](double time,bool output){
        Check(std::abs(app.DeltaTime()-(time-previousSample))<1e-6,"mesh sampling publishes its own elapsed time");
        previousSample=time;
        const auto found=std::find(frames.begin(),frames.end(),int(std::lround(time*30)));
        if(output&&found!=frames.end())capture(baked[found-frames.begin()]);
        return true;
    },error);
    if(!sampled)std::printf("sampling error: %s\n",error.c_str());
    Check(sampled,"sample soft-body project bake");

    app.PlaybackStartSeconds()=app.PlaybackCursorSeconds()=0;
    app.PlaybackActive()=1;
    app.state.optflag[0]=1;
    UpdateBoneFrames(&app);
    PreparePlaybackPhysics(&app,0);
    auto& clock=app.PlaybackPhysicsClock();
    double worst=0;
    for(size_t i=0;i<frames.size();++i){
        const double target=frames[i]/30.;
        while(clock.Due(target,rate)){
            app.PlaybackCursorSeconds()=clock.Next(rate);
            ++clock.step;
            AdvancePlaybackPhysicsTracks(&app);
            StepPlaybackPhysics(&app,0,1.f/rate);
        }
        app.PlaybackCursorSeconds()=target;
        app.CurrentFrame()=frames[i];
        Meshes realtime;
        capture(realtime);
        const auto& cached=baked[i];
        Check(cached.size()==realtime.size(),"live and baked material groups match");
        double maximum=0, sum=0;
        size_t vertices=0;
        const char* maxMesh="";
        for(size_t mesh=0;mesh<cached.size();++mesh){
            Check(cached[mesh].name==realtime[mesh].name&&cached[mesh].positions.size()==realtime[mesh].positions.size(),"live and baked vertex mappings match");
            for(size_t v=0;v<cached[mesh].positions.size();++v){
                double delta=0;
                for(int axis=0;axis<3;++axis){
                    const double d=cached[mesh].positions[v][axis]-realtime[mesh].positions[v][axis];
                    delta+=d*d;
                }
                if(delta>maximum){maximum=delta;maxMesh=cached[mesh].name.c_str();}
                sum+=delta;
                ++vertices;
            }
        }
        worst=std::max(worst,std::sqrt(maximum));
        std::printf("physics=%d Hz frame=%d vertices=%zu rmse=%.6f max=%.6f mesh=%s\n",rate,frames[i],vertices,std::sqrt(sum/vertices),std::sqrt(maximum),maxMesh);
    }
    app.PlaybackActive()=0;
    Check(worst<.01,"baked and live soft-body motion match");
    const auto& result=baked.back().front().positions;
    return std::min_element(result.begin(),result.end(),[](const auto& a,const auto& b){return a[1]<b[1];})->at(1);
}

void CrossObjectPhysics(MMDApp& app,const std::filesystem::path& out,bool pinned){
    const auto clothPath=out/L"contact-cloth.pmx", obstacle=out/L"contact-rigid.pmx";
    ContactFixture cloth;
    cloth.pins=pinned?3:1;
    Fixture(clothPath,true,cloth);
    Fixture(obstacle,false,{pinned?FixtureRigid::FallingSphere:FixtureRigid::Platform});
    LoadModelFile(&app,clothPath.c_str(),false);
    LoadModelFile(&app,obstacle.c_str(),false);
    auto* other=app.ModelSlot(1);
    Check(other&&mdl::Mdl(other)->rigidCount==1,"load a separate model with a different collision group");
    auto* rigid=static_cast<btRigidBody*>(mdl::Mdl(other)->rigidTable[0].body);
    auto& world=*app.Physics()->world;
    const auto group=rigid->getBroadphaseHandle()->m_collisionFilterGroup;
    const auto mask=rigid->getBroadphaseHandle()->m_collisionFilterMask;
    Check((mask&(1<<1))!=0,"an empty PMX exclusion mask allows the other model's soft-body group");
    const auto excludeCloth=static_cast<short>(mask&~(1<<1));
    const auto changeMask=[&](short value){world.removeRigidBody(rigid);world.addRigidBody(rigid,group,value);};
    if(pinned){
        app.SelectedModelSlot()=1;
        bake::Request request;request.lastFrame=30;request.preview=false;
        const auto compute=[&]{
            const auto result=bake::Compute(app,request);
            Check(result.error==bake::Error::None&&result.boneCount==1,"bake the dynamic bone from the separate model");
            for(const auto& value:result.changes)if(value.key.frame==12)return value.key.position[1];
            Check(false,"find the baked dynamic bone before it reaches the ground");return 0.f;
        };
        const float contact=compute();
        changeMask(excludeCloth);
        const float filtered=compute();
        changeMask(mask);
        std::printf("rigid bone height with pinned cloth=%g filtered=%g\n",contact,filtered);
        Check(contact>filtered+.2f,"pinned soft vertices push back on the other model's baked rigid body");
    }else{
        const float contact=CompareLiveSoftBake(app,nullptr,60);
        changeMask(excludeCloth);
        const float filtered=CompareLiveSoftBake(app,nullptr,60);
        changeMask(mask);
        std::printf("cloth height with rigid=%g filtered=%g\n",contact,filtered);
        Check(contact>filtered+.2f,"another model's rigid collider affects the live and baked cloth while honoring masks");
    }
}

void MixedSoftContact(MMDApp& app){
    auto& world=dynamic_cast<DynamicsWorld&>(*app.Physics()->world);
    auto& info=world.getWorldInfo();
    info.m_sparsesdf.Initialize();
    const auto patch=[&](float y){
        auto result=std::unique_ptr<btSoftBody>(btSoftBodyHelpers::CreatePatch(info,btVector3(-1,y,-1),
            btVector3(1,y,-1),btVector3(-1,y,1),btVector3(1,y,1),3,3,0,true));
        result->getCollisionShape()->setMargin(.08f);
        result->m_cfg.piterations=8;
        return result;
    };
    auto clustered=patch(5.f),cloth=patch(5.f);
    using Mode=btSoftBody::fCollision;
    clustered->generateClusters(1);
    clustered->m_cfg.collisions=Mode::CL_RS|Mode::CL_SS;
    for(int i=0;i<clustered->m_nodes.size();++i)clustered->setMass(i,0);
    cloth->m_cfg.collisions=Mode::SDF_RS|Mode::VF_SS;
    world.addSoftBody(clustered.get(),1,2);
    world.addSoftBody(cloth.get(),2,1);
    world.setGravity(btVector3(0,0,0));
    world.ResetLocalTime();
    world.stepSimulation(1.f/60,1,1.f/60);
    Check(cloth->m_scontacts.size()>0,"different soft collision modes generate contacts across objects");
    for(int i=0;i<cloth->m_scontacts.size();++i)
        Check(std::abs(cloth->m_scontacts[i].m_normal.length2()-1.f)<.01f,"coincident cloth surfaces have finite unit normals");
    Check(clustered->m_cfg.collisions==(Mode::CL_RS|Mode::CL_SS),"dispatch preserves each object's configured collision mode");
    for(int i=0;i<cloth->m_nodes.size();++i)Check(std::isfinite(cloth->m_nodes[i].m_x.length2()),"contact leaves finite cloth vertices");
    world.removeSoftBody(cloth.get());world.removeSoftBody(clustered.get());
}

void PreviewBoneLines(MMDApp& app,const std::filesystem::path& out){
    const auto path=out/L"preview.pmx";
    Fixture(path);
    LoadModelFile(&app,path.c_str(),false);
    Frame(app);
    app.SelectedModelSlot()=0;app.CameraMode()=0;app.state.optflag[0]=0;
    app.PlaybackPhysicsMode()=0;app.EditMode()=ViewportEditMode::Bone;
    Check(app.SelectedModel()!=nullptr,"load the preview bone model");
    auto& bone=mdl::Bones(app.SelectedModel())[0];
    bone.tailOffset[1]=bone.position[1]+1.f;
    app.CameraDistance()=-45.f;
    app.state.messageSeen=1;
    FrameSceneOutputScope scope(&app);
    Check(scope.Ready(),"prepare the preview device viewport");
    BakePreview preview(&app);
    preview.RenderNative();
    const auto lines=app.LineOverlayPrimitiveCount();
    std::printf("preview bone lines=%u\n",lines);
    Check(lines>0,"preview has visible bone line primitives");
    for(int i=0;i<8;++i){
        preview.RenderNative();
        Check(app.LineOverlayPrimitiveCount()==lines,"each bake preview rebuilds bone lines without retaining earlier poses");
    }
    RenderFrameScene(&app);
    Check(app.LineOverlayPrimitiveCount()==lines,"viewport refresh after preview has only the current bone lines");
}
void SoftBakeRoundtrip(MMDApp& app,const std::filesystem::path& out){
    const auto modelPath=out/L"cloth.pmx";
    Fixture(modelPath,true);
    LoadModelFile(&app,modelPath.c_str(),false);
    auto* raw=app.ModelSlot(0);
    Check(raw&&mdl::Mdl(raw)->maxFrame==0,"load cloth with no animation keys");
    // With live simulation disabled, only the baked cache can produce movement.
    app.PlaybackPhysicsMode()=0;
    enabledEditor=CreateWindowExW(0,L"STATIC",L"modeless editor",WS_OVERLAPPED,0,0,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    Check(enabledEditor!=nullptr,"create mesh bake UI lock witness");
    inspectBakeRun=3;
    alembic_export::ShowBakeDialog(&app);
    inspectBakeRun=0;
    DestroyWindow(enabledEditor);
    Check(lockedProgress>0&&mesh_bake_cache::Has(raw),"closing the mesh bake dialog retains the installed cache");

    const auto checkSamples=[&](const void* object){
        std::vector<deformed_mesh_capture::Mesh> first,last;
        std::string error;
        Check(mesh_bake_cache::Sample(object,0,first,error)&&mesh_bake_cache::Sample(object,1,last,error),"read both ends of the baked cloth cache");
        Check(first.size()==1&&last.size()==1&&first[0].positions.size()==3&&last[0].positions.size()==3,"cloth cache contains its triangle");
        const auto lowest=[](const auto& positions){return std::min({positions[0][1],positions[1][1],positions[2][1]});};
        std::printf("baked cloth minimum Y begin=%g end=%g\n",lowest(first[0].positions),lowest(last[0].positions));
        Check(lowest(last[0].positions)<lowest(first[0].positions)-.1f,"cloth falls in the baked samples");
    };
    checkSamples(raw);
    app.CurrentFrame()=30;
    app.state.messageSeen=1;
    RenderFrameScene(&app);
    Check(native_mesh::RenderModel(raw)!=raw,"main viewport uses the cloth cache after closing the dialog");

    const auto project=out/L"cloth.pmm";
    wcscpy_s(app.EnvFileName(),256,project.c_str());
    SaveSceneFile(&app);
    Check(app.SceneModified()==0,"save the project and its cloth cache");
    LoadSceneFile();
    raw=app.ModelSlot(0);
    Check(raw&&mesh_bake_cache::Has(raw),"reload the project and its cloth cache");
    checkSamples(raw);
    app.CurrentFrame()=30;
    app.state.messageSeen=1;
    RenderFrameScene(&app);
    Check(native_mesh::RenderModel(raw)!=raw,"main viewport uses the cloth cache after reopening the project");

    const auto window=app.MainWindow();
    SetDlgItemTextA(window,panel::kPlayStartFrameEdit,"");
    SetDlgItemTextA(window,panel::kPlayStopFrameEdit,"");
    app.PlaybackStartsAtCurrentFrame()=0;
    SendMessageW(window,WM_COMMAND,panel::kPlayButton,0);
    Check(app.PlaybackActive()&&std::abs(app.PlaybackEndSeconds()-1)<1e-9,"automatic playback covers baked cloth without animation keys");
    SendMessageW(window,WM_COMMAND,panel::kPlayButton,0);
    SetDlgItemTextA(window,panel::kPlayStopFrameEdit,"10");
    SendMessageW(window,WM_COMMAND,panel::kPlayButton,0);
    Check(app.PlaybackActive()&&std::abs(app.PlaybackEndSeconds()-10./30.)<1e-9,"explicit playback end still takes precedence");
    SendMessageW(window,WM_COMMAND,panel::kPlayButton,0);
}
std::vector<float> VertexFloats(void* pointer,unsigned count,unsigned floats){
    auto* buffer=static_cast<IDirect3DVertexBuffer9*>(pointer);Check(buffer!=nullptr,"vertex buffer exists");
    D3DVERTEXBUFFER_DESC description{};Check(SUCCEEDED(buffer->GetDesc(&description)),"vertex buffer size");
    Check(size_t(count)*floats*sizeof(float)<=description.Size,"vertex readback bounds");
    void* bytes=nullptr;Check(SUCCEEDED(buffer->Lock(0,0,&bytes,D3DLOCK_READONLY)),"lock vertex buffer for attribute check");
    std::vector<float> result(size_t(count)*floats);std::memcpy(result.data(),bytes,result.size()*sizeof(float));buffer->Unlock();return result;
}
void CheckVertexValue(float actual,float expected,size_t row,size_t component,const char* why){
    const bool equal=std::isfinite(actual)&&std::abs(actual-expected)<.0001f;
    if(!equal)std::printf("vertex mismatch row=%zu component=%zu actual=%.9g expected=%.9g: %s\n",row,component,actual,expected,why);
    Check(equal,why);
}
void AttributeRoundtrip(MMDApp& app,const std::filesystem::path& out,bool benchmark){
    const auto modelPath=out/L"attributes.pmx";AttributeFixture(modelPath);LoadModelFile(&app,modelPath.c_str(),false);
    auto* raw=app.ModelSlot(0);Check(raw!=nullptr,"load mapped attributes fixture");auto& model=*mdl::Mdl(raw);
    Check(model.vertexCount==4&&model.materialCount==2&&model.pmxAdditionalUvCount==4,"attribute fixture structure");
    for(unsigned i=0;i<4;++i)model.pmxVertices[i].hasPmxEdgeData=i%2?1:0;
    // FrameDriver evaluates the loaded pose after rendering. The following
    // capture frame skins that pose and uploads both buffers before readback.
    Frame(app);
    native_mesh::SetBakeCapture(true);Frame(app);
    std::vector<deformed_mesh_capture::Mesh> captured;std::string error;
    Check(native_mesh::ReadBakeCapture(captured,error),"read production capture");native_mesh::SetBakeCapture(false);
    const auto original=VertexFloats(model.vertexBuffer,4,24),originalEdges=VertexFloats(model.vertexBuffer2,4,4);
    for(unsigned i=0;i<4;++i){
        const float position[]{float(i%2),10.f+float(i/2),0.f},normal[]{0.f,0.f,-1.f};
        for(unsigned c=0;c<3;++c){
            CheckVertexValue(original[i*24+c],position[c],i,c,"fixture main buffer contains the evaluated pose");
            CheckVertexValue(original[i*24+3+c],normal[c],i,c,"fixture main buffer contains skinned normals");
        }
        for(unsigned c=0;c<2;++c)
            CheckVertexValue(originalEdges[i*4+c],position[c],i,c,"fixture outline contains the evaluated pose");
        if(i%2)Check(std::isfinite(originalEdges[i*4+2])&&originalEdges[i*4+2]<0,"fixture enabled outline is expanded");
        else CheckVertexValue(originalEdges[i*4+2],.005f,i,2,"fixture disabled outline is inset");
    }
    CheckVertexValue(originalEdges[3*4+2],2*originalEdges[1*4+2],3,2,"fixture outline uses the non-unit edge scales");
    const std::vector<std::vector<uint32_t>> expected{{2,1,0},{2,0,3}};
    Check(captured.size()==expected.size(),"capture preserves two material partitions");
    for(size_t i=0;i<expected.size();++i)Check(captured[i].sourceVertices==expected[i],"capture records reordered and repeated original rows");

    using Clock=std::chrono::steady_clock;
    alembic_export::Options options;options.lastFrame=benchmark?29:2;options.bakeIntoProject=true;
    const unsigned warmup=benchmark?1:0,iterations=benchmark?3:1;
    double exportMs=0;std::filesystem::path archive;
    for(unsigned iteration=0;iteration<warmup+iterations;++iteration){
        native_mesh::ClearMeshBake(&app,false);
        archive=out/(L"attributes-"+std::to_wstring(iteration)+L".abc");
        const auto begin=Clock::now();const auto result=alembic_export::Export(app,archive,options);
        const auto elapsed=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
        Check(result.success&&result.baked&&result.abcWritten,"real export captures, writes and installs complete bake");
        if(iteration>=warmup)exportMs+=elapsed;
    }
    unsigned explicitMaps=0;
    {
        std::ifstream stream(archive,std::ios::binary);std::vector<std::istream*> streams{&stream};
        Abc::IArchive abc(Alembic::AbcCoreOgawa::ReadArchive(streams),"stream");
        for(size_t i=0;i<abc.getTop().getNumChildren();++i){
            Geom::IPolyMesh mesh(abc.getTop(),abc.getTop().getChildHeader(i).getName());
            const auto properties=mesh.getSchema().getUserProperties();
            if(properties.valid()&&properties.getPropertyHeader("mdsSourceVertices")){
                ++explicitMaps;
                const auto ids=Abc::IUInt32ArrayProperty(properties,"mdsSourceVertices").getValue();
                if(!benchmark)Check(ids&&ids->size()==expected[i].size()&&std::equal(expected[i].begin(),expected[i].end(),ids->get()),"ABC retains explicit material source rows");
            }
        }
    }
    std::vector<deformed_mesh_capture::Mesh> samples;
    Check(mesh_bake_cache::Sample(raw,0,samples,error),"read the installed production archive");
    if(!benchmark){
        Check(explicitMaps==2,"complete project bake writes source properties for both materials");
        Check(samples.size()==expected.size(),"cache restores two material partitions");
        for(size_t i=0;i<expected.size();++i)Check(samples[i].sourceVertices==expected[i],"cache retains explicit source rows");
    }
    const unsigned replayWarmup=10,replayIterations=benchmark?100:1;
    for(unsigned i=0;i<replayWarmup;++i)Frame(app);
    const auto begin=Clock::now();
    for(unsigned i=0;i<replayIterations;++i)Frame(app);
    const auto replayMs=std::chrono::duration<double,std::milli>(Clock::now()-begin).count();
    auto* render=native_mesh::RenderModel(raw);Check(render!=raw,"complete cache publishes real render proxy");
    const auto& proxy=*mdl::Mdl(render);Check(proxy.vertexCount==6,"material partition duplicates shared original vertices");
    const auto* proxyMaterials=static_cast<const mdl::ModelMaterialRecord*>(proxy.materials);
    Check(proxyMaterials[0].doubleSided!=0 && proxyMaterials[0].flags==0x10,
          "single-sided PMX material retains its enabled outline after mesh baking");
    Check(proxyMaterials[1].doubleSided==0 && proxyMaterials[1].flags==0x01,
          "double-sided PMX material does not acquire an unwanted outline after baking");
    const auto actual=VertexFloats(proxy.vertexBuffer,6,24),actualEdges=VertexFloats(proxy.vertexBuffer2,6,4);
    double attributeChecksum=0,expectedChecksum=0;size_t output=0;
    for(const auto& material:expected)for(auto source:material){
        for(size_t c=8;c<24;++c){
            attributeChecksum+=actual[output*24+c];expectedChecksum+=original[source*24+c];
            if(!benchmark)Check(actual[output*24+c]==original[source*24+c],"replayed additional UV follows original vertex across materials");
        }
        if(!benchmark)for(size_t c=0;c<3;++c)
            CheckVertexValue(actualEdges[output*4+c],originalEdges[source*4+c],output,c,"real outline buffer preserves mapped edge scale and disabled flag");
        ++output;
    }
    Check(VertexFloats(model.vertexBuffer,4,24)==original,"capture and replay never overwrite host vertices");
    std::printf("BAKE_EXPORT_BENCHMARK warmup=%u iterations=%u samples=%d meshes=2 vertices=6 export_ms=%.6f mean_export_ms=%.6f replay_frames=%u replay_cpu_ms=%.6f abc_bytes=%llu explicit_maps=%u attribute_checksum=%.6f expected_checksum=%.6f\n",
        warmup,iterations,options.lastFrame+1,exportMs,exportMs/iterations,replayIterations,replayMs,
        static_cast<unsigned long long>(std::filesystem::file_size(archive)),explicitMaps,attributeChecksum,expectedChecksum);
    native_mesh::ClearMeshBake(&app,false);
}
void BoneSelectionRoundtrip(MMDApp& app,const std::filesystem::path& out){
    const auto modelPath=out/L"bone-vertices.pmx";AttributeFixture(modelPath,true);
    LoadModelFile(&app,modelPath.c_str(),false);
    auto* raw=app.ModelSlot(0);Check(raw!=nullptr,"load selected-bone vertex fixture");
    auto& model=*mdl::Mdl(raw);
    Check(model.boneCount==2&&model.boneSelection&&model.vertexCount==4,
          "selected-bone fixture has two bones and four source vertices");
    model.boneSelection[0]=1;model.boneSelection[1]=0;
    Frame(app);
    alembic_export::Options options;options.bakeIntoProject=true;options.explicitSelection=true;
    alembic_export::Selection selection;selection.slot=0;selection.selectedBoneVertices=true;
    options.selection={selection};

    const auto checkBake=[&](const std::filesystem::path& path,
                            const std::vector<std::vector<std::uint32_t>>& expected){
        const auto result=alembic_export::Export(app,path,options);
        if(!result.success)std::printf("selected-bone bake error=%s\n",result.error.c_str());
        Check(result.success&&result.baked&&result.abcWritten&&result.samples==1,
              "export and install one selected-bone project sample");
        {
            std::ifstream stream(path,std::ios::binary);std::vector<std::istream*> streams{&stream};
            Abc::IArchive archive(Alembic::AbcCoreOgawa::ReadArchive(streams),"stream");
            auto top=archive.getTop();
            Check(top.getNumChildren()==expected.size(),"expected material partitions in filtered ABC");
            for(size_t i=0;i<expected.size();++i){
                Geom::IPolyMesh mesh(top,top.getChildHeader(i).getName());
                const auto properties=mesh.getSchema().getUserProperties();
                Check(Abc::IBoolProperty(properties,"mdsVertexPatch").getValue(),
                      "selected-bone export marks a vertex patch");
                const auto ids=Abc::IUInt32ArrayProperty(properties,"mdsSourceVertices").getValue();
                Check(ids&&ids->size()==expected[i].size()
                      &&std::equal(expected[i].begin(),expected[i].end(),ids->get()),
                      "filtered ABC preserves selected source rows and masks the others");
            }
        }
        std::string error;
        std::vector<deformed_mesh_capture::Mesh> cached;
        Check(mesh_bake_cache::Sample(raw,0,cached,error)&&cached.size()==expected.size(),
              "read installed selected-bone cache");
        for(size_t i=0;i<expected.size();++i)
            Check(cached[i].vertexPatch&&cached[i].sourceVertices==expected[i],
                  "installed cache preserves the filtered source mapping");
        native_mesh::ClearMeshBake(&app,false);
    };

    checkBake(out/L"bone-vertices.abc",{{2,1,0},{2,0,UINT32_MAX}});
    options.selection[0].materials={0};
    options.selection[0].vertices={0,1,3};
    checkBake(out/L"bone-vertices-intersection.abc",{{UINT32_MAX,1,0}});
    Check(alembic_export::IndexFilter::Parse(L" 0-0 , 0 ",options.selection[0].materials) &&
          alembic_export::IndexFilter::Parse(L"3,0 - 1,1",options.selection[0].vertices),
          "parse the equivalent material and vertex ranges used by the dialog");
    checkBake(out/L"bone-vertices-range-intersection.abc",{{UINT32_MAX,1,0}});

    options.bakeIntoProject=false;
    options.selection[0].selectedBoneVertices=false;
    const auto refusedPath=out/L"abc-vertex-filter.abc";
    std::ofstream(refusedPath)<<"keep";
    const auto refused=alembic_export::Export(app,refusedPath,options);
    Check(!refused.success&&!refused.abcWritten&&!refused.baked&&
          refused.error.find("Vertex-range filters require native project baking")!=std::string::npos,
          "ABC-only preflight refuses a compact explicit vertex range");
    std::ifstream old(refusedPath);std::string contents;old>>contents;
    Check(contents=="keep"&&mesh_bake_cache::Empty(),"preflight leaves the target and project cache unchanged");

    options.selection[0].vertices={};
    const auto materialOnly=alembic_export::Export(app,out/L"abc-material-filter.abc",options);
    Check(materialOnly.success&&materialOnly.abcWritten&&!materialOnly.baked&&materialOnly.meshes==1,
          "ABC-only output still supports compact material filters");
}
void KeyframeMenuState(MMDApp& app,bool enabled,const char* context){
    bake::RefreshMenu(&app);
    MENUITEMINFOW popup{sizeof popup};popup.fMask=MIIM_SUBMENU;
    Check(GetMenuItemInfoW(GetMenu(app.MainWindow()),bake::kBakingMenuId,FALSE,&popup)!=FALSE,"baking menu exists");
    Check(GetMenuItemID(popup.hSubMenu,0)==bake::kBakePhysicsMenuCommand&&
          GetMenuItemID(popup.hSubMenu,1)==bake::kBakeMenuCommand,"physics bake precedes keyframe bake");
    const auto state=GetMenuState(popup.hSubMenu,bake::kBakeMenuCommand,MF_BYCOMMAND);
    const bool actual=state!=UINT(-1)&&!(state&(MF_DISABLED|MF_GRAYED));
    if(actual!=enabled){++keyframeGuardFailures;std::printf("FAIL: keyframe menu state: %s\n",context);}
    if(!enabled){
        const int before=rejectedKeyframeDialogs;rejectKeyframeDialog=true;
        Check(bake::HandleCommand(&app,bake::kBakeMenuCommand),"keyframe command remains routed");
        rejectKeyframeDialog=false;
        if(rejectedKeyframeDialogs!=before){++keyframeGuardFailures;std::printf("FAIL: keyframe command opened: %s\n",context);}
    }
}
#include "alembic_export_storage_checks.inc"
#include "native_mesh_snapshot_storage_checks.inc"
}
#include "mesh_import_checks.inc"

int wmain(int argc,wchar_t** argv){
    if(argc==2&&std::wstring_view(argv[1])==L"--wheel"){
        const auto app=std::make_unique<MMDApp>();
        ::new (&app->state) MMDAppState{};
        const auto objects=std::make_unique<mdl::AccessoryRecord[]>(24);
        for(int i=0;i<24;++i)app->AccessorySlot(i)=&objects[i];
        const auto hide=SetWindowsHookExW(WH_CBT,Hidden,nullptr,GetCurrentThreadId());
        const auto dialogs=SetWindowsHookExW(WH_CALLWNDPROCRET,Dialogs,nullptr,GetCurrentThreadId());
        Check(hide&&dialogs,"install the hidden dialog observers");
        inspectWheel=true;
        alembic_export::ShowDialog(app.get());
        alembic_export::ShowBakeDialog(app.get());
        UnhookWindowsHookEx(dialogs);UnhookWindowsHookEx(hide);
        Check(wheelDialogs==2&&!unexpectedDialogs,"inspect both export and bake dialogs");
        std::puts("PASS: Alembic export and bake scrollbar capture, bounds and wheel routing");
        return 0;
    }
    if(argc<3)return 2;std::setvbuf(stdout,nullptr,_IONBF,0);
    const auto hasSoftSolver = [] {
        return physics_solver::HasWorldSoftSolver() || physics_solver::HasStatelessSoftSolver();
    };
    const std::wstring mode=argv[2];
    const bool packagedSampling = mode == L"package-sampling" || mode == L"package-soft-sampling";
    const bool isolatedStorage=mode==L"storage"||mode==L"mme-storage";
    const auto out=mode==L"mme-storage"?mme_storage::FreshOutput(argv[1]):
        mode==L"storage"?bake_storage::FreshOutput(argv[1]):std::filesystem::absolute(argv[1]);
    if(mode==L"bone-vertices")
        Check(std::filesystem::create_directory(out),"selected-bone output directory must be fresh");
    else if(!isolatedStorage)std::filesystem::create_directories(out);
    std::unique_ptr<bake_storage::Environment> storage;
    if(isolatedStorage)storage=std::make_unique<bake_storage::Environment>(out);
    uiOutput=out;
    const bool mme=mode==L"mme"||mode==L"combined",mmv=mode==L"combined",varying=mode==L"varying",extra=mode==L"extra"||varying;
    const bool dx12BakeMode=mode==L"dx12-bake"||mode==L"dx12-dxfx";
    if(dx12BakeMode){
        std::wstring procError;
        Check(processor::Initialize(procError),"initialize processor policy for DX12 bake test");
        plugins::SelectMmeRenderBackend(true);
        if(GetEnvironmentVariableW(L"MMS_TEST_DX12_WARP",nullptr,0))EnableD3D12Cpu(true);
        EnableD3D12Native(true,true);
    }
    auto hide=SetWindowsHookExW(WH_CBT,Hidden,nullptr,GetCurrentThreadId());auto dialogs=SetWindowsHookExW(WH_CALLWNDPROCRET,Dialogs,nullptr,GetCurrentThreadId());_putenv_s("MMV_TEST_MODE",varying?"varying":extra?"extra":"identity");
    auto* app=new MMDApp;g_Block=app;app->state=MMDAppState{};app->InitDefaults();
    Check(InitMainWindowAndD3D(app,GetModuleHandleW(nullptr),SW_HIDE),"hidden renderer initialization");
    Check(!IsWindowVisible(app->MainWindow()),"test remains hidden");app->EnglishUI()=1;
    Check(bool(GetModuleHandleW(L"MMEffect.dll"))==mme,"expected MME runtime");
    Check((GetModuleHandleW(L"MMV.dll")!=nullptr)==(mmv||extra||packagedSampling),"expected MMV runtime");
    if (packagedSampling) {
        Check(!GetModuleHandleW(L"MmsAlembicIO.dll"), "plugin discovery leaves Alembic unloaded");
    }
    Frame(*app);
#if !MMD_ORIGINAL_PROFILE
    if(mode==L"sampling" || mode==L"soft-sampling" || packagedSampling){
        if(mode==L"soft-sampling" || mode==L"package-soft-sampling") {
            OfflineSoftSampling(*app,out);
            LiveSoftSampling(*app);
        }
        else OfflineSampling(*app,out);
        if (mode == L"package-soft-sampling") {
            Check(!GetModuleHandleW(L"MmsAlembicIO.dll"), "cloth preview alone does not load Alembic");
        } else if (packagedSampling) {
            std::vector<wchar_t> helper(32768);
            const auto module = GetModuleHandleW(L"MmsAlembicIO.dll");
            Check(module && GetModuleFileNameW(module, helper.data(), static_cast<DWORD>(helper.size())) &&
                  std::filesystem::equivalent(helper.data(), local_data::ExecutableDirectory() / L"plugins/MmsAlembicIO.dll"),
                  "sample export loads the packaged Alembic DLL from plugins");
            std::puts("PASS: packaged Alembic loaded on demand with MMV active");
        }
        Check(!unexpectedDialogs,"output sampling needs no dialogs");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        return 0;
    }
#endif
    if(mode==L"cross-contact"||mode==L"cross-pinned"||mode==L"mixed-soft"||mode==L"preview-bones"){
        const std::wstring backend=argc>3?argv[3]:L"bullet275";
        if(backend==L"ppf")Check(hasSoftSolver(),"enable PPF-Bone through the host");
        else physics_backend::Select(physics_backend::Engine::Bullet275);
        if(mode==L"preview-bones")PreviewBoneLines(*app,out);
        else if(mode==L"mixed-soft")MixedSoftContact(*app);
        else CrossObjectPhysics(*app,out,mode==L"cross-pinned");
        Check(unexpectedDialogs==0,"collision and preview tests require no dialogs");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::puts("PASS: scene contact or bake preview regression");return 0;
    }
    if (mode == L"legacy-fbx") {
        Check(argc == 4 && LoadSceneFile(argv[3]), "open legacy FBX sidecar project");
        mesh_bake_cache::EntryInfo info;
        Check(mesh_bake_cache::Info(app->AccessorySlot(1), info) && !info.liveSource,
              "saved FBX sidecar is used even when the original file is absent");
        std::vector<deformed_mesh_capture::Mesh> sample;
        std::string error;
        Check(mesh_bake_cache::Sample(app->AccessorySlot(1), 0.5, sample, error) &&
              sample.size() == 1 && sample.front().indices.size() == 3,
              "legacy FBX geometry still samples from its sidecar");
        Check(unexpectedDialogs == 0, "legacy FBX project opens without warnings");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::puts("PASS: legacy FBX playback from PMM sidecar");
        return 0;
    }
    if (mode == L"mesh-import" || mode == L"obj-import") {
        if (mode == L"obj-import") ObjImportRoundtrip(*app, out);
        else MeshImportRoundtrip(*app, out);
        Check(unexpectedDialogs == 0, "mesh imports require no unexpected modal dialogs");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::puts(mode == L"obj-import" ? "PASS: OBJ accessory import and PMM roundtrip" :
            "PASS: FBX and changing Alembic import, rendering and PMM roundtrip");
        return 0;
    }
    if(mode==L"soft-bake"||mode==L"soft-compare"||mode==L"soft-ppf"||mode==L"soft-ppf-compare"){
        const bool ppf=mode==L"soft-ppf"||mode==L"soft-ppf-compare";
        if(ppf){
            const auto engine=physics_solver::Active();
            const auto choices=physics_solver::Choices();
            Check(engine&&hasSoftSolver()&&std::any_of(choices.begin(),choices.end(),[&](const auto& choice){
                return choice.handle==engine&&choice.name==L"PPF-Bone";
            }),"load the real PPF-Bone soft solver through MMS");
            Check(physics_solver::SelectFromHost(0)==MMS_OK&&!hasSoftSolver(),"select built-in soft solve");
            Check(physics_solver::SelectFromHost(engine)==MMS_OK&&hasSoftSolver(),"restore PPF-Bone soft solve");
        }
        if(mode==L"soft-bake"||mode==L"soft-ppf")SoftBakeRoundtrip(*app,out);
        else{
            Check(argc==5,"supply a soft-body PMX path and physics rate");
            const int rate=_wtoi(argv[4]);
            Check(rate>0&&rate<=1000&&rate%30==0,"choose a whole multiple of the sample rate");
            CompareLiveSoftBake(*app,argv[3],rate);
        }
        Check(unexpectedDialogs==0,"cloth bake requires no unexpected modal dialogs");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::puts("PASS: cloth bake through the dialog, project reload and playback");return 0;
    }
    if(mode==L"dx12-bake"||mode==L"dx12-dxfx"){
        const auto modelPath=out/L"triangle.pmx";Fixture(modelPath);
        LoadModelFile(app,modelPath.c_str(),false);
        auto* raw=app->ModelSlot(0);Check(raw!=nullptr,"load DX12 triangle fixture");auto& m=*mdl::Mdl(raw);
        auto& key=m.boneKeys[1];key=m.boneKeys[0];key.frame=2;key.position[0]=2;key.previous=0;key.next=0;key.allocated=1;
        m.boneKeys[0].next=1;m.maxFrame=2;
        Frame(*app);
        if(!D3D12NativeEligible(app))std::printf("D3D12NativeStatus=%s\n",D3D12NativeStatus());
        Check(D3D12NativeEligible(app),"DX12 native viewport is eligible for bake test");
        Check(plugins::HasDx12MaterialSelectors(),"DX12 material selector plugin is loaded");

        if(mode==L"dx12-bake"){
            auto* probeModule=GetModuleHandleW(L"dx12_bake_probe.dll");
            Check(probeModule!=nullptr,"dx12_bake_probe.dll is loaded");
            using SelectCountFn=uint32_t(__cdecl*)(int);
            auto selectCount=reinterpret_cast<SelectCountFn>(GetProcAddress(probeModule,"MmsDx12BakeProbeSelectCount"));
            Check(selectCount!=nullptr,"resolve MmsDx12BakeProbeSelectCount");

            // 1. Native baseline (plugin returns NOT_FOUND).
            _putenv_s("MMS_DX12_BAKE_PROBE_MODE","none");
            alembic_export::Options opts;opts.firstFrame=0;opts.lastFrame=2;opts.writeAbc=true;opts.bakeIntoProject=false;
            const auto baselinePath=out/L"dx12-baseline.abc";
            auto baseRes=alembic_export::Export(*app,baselinePath,opts);
            Check(baseRes.success,("DX12 baseline export succeeds with material plugin loaded: "+baseRes.error).c_str());
            const auto baseline=Read(baselinePath,3,0,1.0/30.0);

            // 2. PS-only shader: geometry unchanged -> native mesh kept, DX12 replay stays active, plugin still shades.
            _putenv_s("MMS_DX12_BAKE_PROBE_MODE","ps_only");
            opts.writeAbc=true;opts.bakeIntoProject=true;
            const auto psPath=out/L"dx12-ps-only.abc";
            auto psRes=alembic_export::Export(*app,psPath,opts);
            Check(psRes.success&&psRes.baked,"DX12 PS-only project bake succeeds");
            Same(Read(psPath,3,0,1.0/30.0),baseline,"DX12 PS-only bake preserves exact native geometry");
            mesh_bake_cache::EntryInfo psInfo;
            Check(mesh_bake_cache::Info(raw,psInfo)&&!psInfo.includesLegacyGeometry,"PS-only bake does not mark legacy geometry");
            Check(mesh_bake_cache::SupportsNativeMeshReplay()&&D3D12NativeEligible(app),"PS-only bake stays on DX12 native replay");
            selectCount(1);
            Frame(*app);
            Check(selectCount(0)>0,"PS-only bake keeps calling DX12 material plugin for shading");
            native_mesh::ClearMeshBake(app,false);

            // 3. Custom VS vertex deformation (+3.0, +1.5, 0.0): ABC & project bake capture deformation; replay stays DX12 & skips double deform.
            _putenv_s("MMS_DX12_BAKE_PROBE_MODE","vs_deform");
            opts.writeAbc=true;opts.bakeIntoProject=false;
            const auto vsAbc=out/L"dx12-vs-deform.abc";
            auto vsAbcRes=alembic_export::Export(*app,vsAbc,opts);
            Check(vsAbcRes.success,"DX12 VS-deform ABC export succeeds");
            const auto deformed=Read(vsAbc,3,0,1.0/30.0);
            for(int s=0;s<3;++s){
                Check(deformed[s].positions.size()==baseline[s].positions.size(),"DX12 deformed vertex count");
                for(size_t i=0;i<baseline[s].positions.size();++i){
                    const auto d=deformed[s].positions[i]-baseline[s].positions[i];
                    Check(std::abs(d.x-3.f)<1e-2f&&std::abs(d.y-1.5f)<1e-2f&&std::abs(d.z)<1e-2f,
                          "DX12 stream-output readback matches exact VS deformation");
                }
            }

            // 3b. Partial filter on VS-deforming object must be refused cleanly.
            {
                alembic_export::Options partialOpts=opts;
                partialOpts.writeAbc=false;partialOpts.bakeIntoProject=true;partialOpts.explicitSelection=true;
                alembic_export::Selection sel;sel.slot=0;sel.vertices={0};partialOpts.selection={sel};
                auto partialRes=alembic_export::Export(*app,{},partialOpts);
                Check(!partialRes.success&&partialRes.error.find("Select complete objects")!=std::string::npos,
                      "partial project bake of VS-deforming DX12 object is refused");
                Check(mesh_bake_cache::Empty(),"refused partial bake leaves cache empty");
            }

            // 3c. Complete project bake of VS-deforming object: stays DX12, skips double deform in range, resumes outside range.
            opts.writeAbc=false;opts.bakeIntoProject=true;
            auto vsBakeRes=alembic_export::Export(*app,{},opts);
            Check(vsBakeRes.success&&vsBakeRes.baked,"DX12 VS-deform project bake succeeds");
            mesh_bake_cache::EntryInfo vsInfo;
            Check(mesh_bake_cache::Info(raw,vsInfo)&&vsInfo.includesLegacyGeometry,"VS-deform bake marks captured effect geometry");
            Check(mesh_bake_cache::SupportsNativeMeshReplay()&&D3D12NativeEligible(app),"VS-deform 1:1 bake stays on DX12 native replay");
            selectCount(1);
            app->CurrentFrame()=1;Frame(*app);
            Check(selectCount(0)==0,"DX12 replay skips material plugin inside baked effect range to avoid double deformation");

            m.boneKeys[1].position[0]=12;
            opts.writeAbc=true;opts.bakeIntoProject=false;
            const auto replayAbc=out/L"dx12-vs-replay.abc";
            auto replayRes=alembic_export::Export(*app,replayAbc,opts);
            Check(replayRes.success,"re-exporting baked DX12 VS-deform range succeeds");
            Same(Read(replayAbc,3,0,1.0/30.0),deformed,"baked DX12 range matches exact deformation without double deform");

            alembic_export::Options afterOpts=opts;afterOpts.firstFrame=3;afterOpts.lastFrame=3;
            const auto afterAbc=out/L"dx12-vs-after.abc";
            auto afterRes=alembic_export::Export(*app,afterAbc,afterOpts);
            Check(afterRes.success,"exporting outside DX12 bake range succeeds");
            const auto after=Read(afterAbc,1,3.0/30.0,1.0/30.0);
            Check(std::abs(after[0].positions[0].x-15.f)<.05f&&std::abs(after[0].positions[0].y-(baseline[2].positions[0].y+1.5f))<.05f,
                  "live bone animation and live DX12 VS deformation resume outside baked range");
            native_mesh::ClearMeshBake(app,false);m.boneKeys[1].position[0]=2;

            // 4. Hidden material (0 submitted passes): no false stream-output error.
            _putenv_s("MMS_DX12_BAKE_PROBE_MODE","hide");
            const auto hideAbc=out/L"dx12-hide.abc";
            auto hideRes=alembic_export::Export(*app,hideAbc,opts);
            Check(!hideRes.success&&hideRes.error.find("No visible mesh draws were captured")!=std::string::npos,
                  "hidden DX12 material reports no visible draws instead of stream-output error");

            // 5. Plugin rejecting StreamOutput: explicit error, DX12 stays alive.
            _putenv_s("MMS_DX12_BAKE_PROBE_MODE","reject_so");
            auto rejectRes=alembic_export::Export(*app,out/L"dx12-reject.abc",opts);
            Check(!rejectRes.success&&rejectRes.error.find("rejected stream-output mesh readback")!=std::string::npos,
                  "rejecting StreamOutput produces explicit error");
            Check(D3D12NativeEligible(app),"rejecting StreamOutput does not disable DX12 viewport");

            // 6. Plugin stripping StreamOutput: explicit error, DX12 stays alive.
            _putenv_s("MMS_DX12_BAKE_PROBE_MODE","strip_so");
            auto stripRes=alembic_export::Export(*app,out/L"dx12-strip.abc",opts);
            Check(!stripRes.success&&stripRes.error.find("stripped stream output")!=std::string::npos,
                  "stripping StreamOutput produces explicit error");
            Check(D3D12NativeEligible(app),"stripping StreamOutput does not disable DX12 viewport");
        } else {
            // Real DXFX12.dll end-to-end test with custom VS deformation .fx
            const auto pmm=out/L"dxfx-bake.pmm",emm=out/L"dxfx-bake.emm",fx=out/L"dxfx-offset.fx";
            alembic_export::Options opts;opts.firstFrame=0;opts.lastFrame=2;opts.writeAbc=true;opts.bakeIntoProject=false;
            const auto baselinePath=out/L"dxfx-baseline.abc";
            auto baseRes=alembic_export::Export(*app,baselinePath,opts);
            Check(baseRes.success,"DX12 + DXFX12 baseline export (no FX assigned) succeeds");
            const auto baseline=Read(baselinePath,3,0,1.0/30.0);

            wcscpy_s(app->EnvFileName(),256,pmm.c_str());
            std::ofstream(fx)<<R"FX(float4x4 WVP:WORLDVIEWPROJECTION;
float4 VS(float4 p:POSITION):POSITION{p.x+=3;p.y+=1.5;return mul(p,WVP);}
float4 PS():COLOR{return float4(.8,.2,.1,1);}
technique Main<string MMDPass="object";>{pass P{CullMode=NONE;VertexShader=compile vs_3_0 VS();PixelShader=compile ps_3_0 PS();}}
technique MainSS<string MMDPass="object_ss";>{pass P{CullMode=NONE;VertexShader=compile vs_3_0 VS();PixelShader=compile ps_3_0 PS();}})FX";
            std::ofstream(emm)<<"[Info]\nVersion = 3\n[Object]\nPmd1 = "<<modelPath.string()<<"\n[Effect]\nDefault = none\nPmd1 = "<<fx.string()<<"\n";
            for(int i=0;i<3;++i)Frame(*app);

            const auto fxAbc=out/L"dxfx-deform.abc";
            auto fxRes=alembic_export::Export(*app,fxAbc,opts);
            if(!fxRes.success)std::printf("dxfx deform error=%s\n",fxRes.error.c_str());
            Check(fxRes.success,"DX12 + DXFX12 VS-deform ABC export succeeds");
            const auto deformed=Read(fxAbc,3,0,1.0/30.0);
            for(int s=0;s<3;++s){
                Check(deformed[s].positions.size()==baseline[s].positions.size(),"DXFX12 deformed vertex count");
                for(size_t i=0;i<baseline[s].positions.size();++i){
                    const auto d=deformed[s].positions[i]-baseline[s].positions[i];
                    Check(std::abs(d.x-3.f)<1e-2f&&std::abs(d.y-1.5f)<1e-2f&&std::abs(d.z)<1e-2f,
                          "DXFX12 DX12 bake captures exact VS deformation");
                }
            }
            opts.writeAbc=false;opts.bakeIntoProject=true;
            auto bakeRes=alembic_export::Export(*app,{},opts);
            Check(bakeRes.success&&bakeRes.baked,"DX12 + DXFX12 project bake succeeds");
            Check(mesh_bake_cache::SupportsNativeMeshReplay()&&D3D12NativeEligible(app),"DXFX12 VS-deform bake stays in DX12 mode");
            mdl::Mdl(raw)->boneKeys[1].position[0]=12;
            opts.writeAbc=true;opts.bakeIntoProject=false;
            const auto replayAbc=out/L"dxfx-replay.abc";
            auto replayRes=alembic_export::Export(*app,replayAbc,opts);
            Check(replayRes.success,"DXFX12 re-export baked range succeeds");
            Same(Read(replayAbc,3,0,1.0/30.0),deformed,"DXFX12 baked replay has no double deformation");
            native_mesh::ClearMeshBake(app,false);
        }
        Check(unexpectedDialogs==0,"DX12 bake requires no unexpected modal dialogs");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::puts(mode==L"dx12-bake"?"PASS: DX12 generic material plugin mesh readback and replay":"PASS: DX12 DXFX12 mesh readback and replay");
        return 0;
    }
    if(mode==L"bone-vertices"){
        BoneSelectionRoundtrip(*app,out);
        Check(unexpectedDialogs==0,"selected-bone export requires no modal interaction");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::puts("PASS: selected-bone native bake, ABC and cache");return 0;
    }
    if(mode==L"attributes"||mode==L"attributes-benchmark"){
        AttributeRoundtrip(*app,out,mode==L"attributes-benchmark");
        Check(unexpectedDialogs==0,"attribute export requires no modal interaction");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::puts("PASS: native bake attribute capture, ABC, cache and replay");return 0;
    }
    const auto modelPath=out/L"triangle.pmx";Fixture(modelPath);
    const bool meshEffect=mode==L"mmv-mesh";
    if(meshEffect)std::ofstream(out/L"triangle.fx")<<R"FX(#include "mmv.fxh"
float MMVConfig<string MMVBackend="DX12";>;
[numthreads(64,1,1)]void CS(uint id:SV_DispatchThreadID){if(id>=MMVVertexCount())return;MMVVertex v=MMVVertices[id];v.position.x+=3;MMVStoreVertex(id,v);}
technique Main<string MMVType="Mesh";>{pass P{ComputeShader=compile cs_5_1 CS();}})FX";
    LoadModelFile(app,modelPath.c_str(),false);
    auto* raw=app->ModelSlot(0);Check(raw!=nullptr,"load triangle fixture");auto& m=*mdl::Mdl(raw);
    auto& key=m.boneKeys[1];key=m.boneKeys[0];key.frame=2;key.position[0]=2;key.previous=0;key.next=0;key.allocated=1;
    m.boneKeys[0].next=1;m.maxFrame=2;
    if(meshEffect){
        Check(mmv4mms::Active(),"load the independent MMV4MMS renderer");
        alembic_export::Options options;
        options.lastFrame=2;
        const auto path=out/L"evaluated.abc";
        auto abc=alembic_export::Export(*app,path,options);
        std::printf("MMV export: %d %s\n",abc.success,abc.error.c_str());
        Check(abc.success,"export the MMV geometry output");
        auto expected=Read(path,3,0,1.0/30);
        Check(std::abs(expected[0].positions.front().x-3)<.01f&&std::abs(expected[2].positions.front().x-5)<.01f,
              "the ABC captures mesh shader displacement and bone motion together");
        options.writeAbc=false;options.bakeIntoProject=true;
        auto baked=alembic_export::Export(*app,{},options);
        std::printf("MMV bake: %d %s\n",baked.success,baked.error.c_str());
        Check(baked.success&&mesh_bake_cache::ActiveAt(raw,0),"install MMV geometry in the project cache");
        m.boneKeys[1].position[0]=12;
        options.writeAbc=true;options.bakeIntoProject=false;
        const auto replay=out/L"replay.abc";
        auto cached=alembic_export::Export(*app,replay,options);
        std::printf("MMV cached export: %d %s\n",cached.success,cached.error.c_str());
        Check(cached.success,"export the cached MMV geometry");
        Same(Read(replay,3,0,1.0/30),expected,"mesh replay does not run the baked effect twice");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::puts("PASS: MMV mesh effect capture and bake roundtrip");return 0;
    }
    if(mode==L"mme-storage"){
        mme_storage::Run(*app,out,*storage);
        Check(unexpectedDialogs==0,"snapshot storage mode requires no dialogs");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        return 0;
    }
    if(mode==L"storage"){
        bake_storage::Run(*app,out,*storage);
        Check(unexpectedDialogs==0,"storage mode requires no dialogs");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        return 0;
    }
    if(mode==L"native"){
        // Resampling must carry animated stretch/shear at the inserted frame,
        // not repeat an endpoint or take only the three diagonal components.
        const auto originalScale=bone_scale::Capture(raw);
        const bone_scale::Matrix endScale{{3,.4f,0,0,2,0,0,0,.75f}};
        bone_scale::SetKey(raw,1,endScale);
        const auto expected=bone_scale::Sample(raw,0,1.f);
        bake::Request request;request.physics=false;request.keyframes=true;request.lastFrame=2;request.settings=bake::BulletDefaults();
        const auto sampled=bake::Compute(*app,request);
        Check(sampled.error==bake::Error::None,"resample animated bone scale without physics baking");
        bool inserted=false;
        for(const auto& entry:sampled.changes)if(entry.key.frame==1){
            const auto found=sampled.scales.find(entry.keyIndex);
            Check(found!=sampled.scales.end()&&found->second==expected,"inserted key retains all nine interpolated scale components");
            Check(std::abs(entry.key.position[0]-1.f)<.001f,"inserted key retains interpolated translation");inserted=true;
        }
        Check(inserted&&expected!=endScale&&!bone_scale::Identity(expected),"animated scale test exercises an intermediate key");
        Check(bone_scale::Key(raw,1)==endScale,"resampling leaves source scale unchanged");
        bone_scale::Restore(raw,originalScale);
    }
    for(int i=0;i<3;++i)Frame(*app);
    if(mode==L"recording-focus"){
        const auto edit=GetDlgItem(app->MainWindow(),panel::kCurrentFrameEdit);
        Check(edit!=nullptr,"real frame edit exists");
        for(bool pending:{false,true}){
            SetWindowTextA(edit,"0");app->CurrentFrame()=60;app->state.enterKeyState=0;
            app->FrameStepPlayback()=pending?0:1;app->state.recordPlaybackStartPending=pending?1:0;
            EditSubclassProc(edit,WM_KILLFOCUS,reinterpret_cast<WPARAM>(app->MainWindow()),0);
            Check(app->CurrentFrame()==60,"recording focus restore does not seek to stale frame zero");
            Check(app->state.enterKeyState!=1,"recording focus restore does not manufacture Enter registration");
        }
        app->FrameStepPlayback()=app->state.recordPlaybackStartPending=0;
        SetWindowTextA(edit,"25");app->state.enterKeyState=0;
        EditSubclassProc(edit,WM_KILLFOCUS,reinterpret_cast<WPARAM>(app->MainWindow()),0);
        Check(app->CurrentFrame()==25,"ordinary frame edits still commit outside recording");
        Check(app->state.enterKeyState!=1,"committing an edit consumes Enter rather than registers a key");
        const auto initialized=MH_Initialize();Check(initialized==MH_OK||initialized==MH_ERROR_ALREADY_INITIALIZED,"initialize recording restore hook");
        Check(MH_CreateHook(reinterpret_cast<void*>(&ShowWindow),reinterpret_cast<void*>(&RecordingWindowRestore),reinterpret_cast<void**>(&realShowWindow))==MH_OK,"hook recording window restoration");
        Check(MH_EnableHook(reinterpret_cast<void*>(&ShowWindow))==MH_OK,"enable recording window restoration hook");
        for(bool stopAtEnd:{false,true}){
            app->state.playbackReturnsToStartFrame=stopAtEnd?1:0;
            app->CurrentFrame()=17;app->state.recordSavedFrame=17;
            app->AviRecordStartFrame()=10;app->AviRecordEndFrame()=60;
            app->PlaybackCursorSeconds()=2.f;app->FrameStepPlayback()=1;app->state.enterKeyState=0;
            app->state.recRTW=app->Renderer()->screenWidth;app->state.recRTH=app->Renderer()->screenHeight;
            FinishAviRecord(app,true);
            Check(app->CurrentFrame()==(stopAtEnd?60:17),"recording completion preserves the chosen stop frame");
            Check(app->state.enterKeyState!=1&&app->FrameStepPlayback()==0,"recording completion creates no Enter press and exits recording");
        }
        Check(restoredRecordingWindows==2,"both stop-position choices exercise production window restoration");
        MH_DisableHook(reinterpret_cast<void*>(&ShowWindow));MH_RemoveHook(reinterpret_cast<void*>(&ShowWindow));
        CheckPlaybackStopFrames(*app);
        Check(!IsWindowVisible(app->MainWindow())&&m.boneKeys[0].next==1&&m.boneKeys[1].next==0,"focus regression stays hidden and creates no bone keyframes");
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::puts("PASS: Recording focus restoration");return 0;
    }
    if(mode==L"layout"){
        const auto initialized=MH_Initialize();Check(initialized==MH_OK||initialized==MH_ERROR_ALREADY_INITIALIZED,"initialize layout work-area hook");
        Check(MH_CreateHook(reinterpret_cast<void*>(&GetMonitorInfoW),reinterpret_cast<void*>(&SmallWorkArea),reinterpret_cast<void**>(&realMonitorInfo))==MH_OK,"create process-local work-area hook");
        Check(MH_EnableHook(reinterpret_cast<void*>(&GetMonitorInfoW))==MH_OK,"enable process-local work-area hook");
        inspectExport=inspectLayout=true;
        for(const auto size:std::vector<std::pair<int,int>>{{800,600},{640,480},{640,320}}){workWidth=size.first;workHeight=size.second;for(int language=0;language<3;++language){app->EnglishUI()=language;alembic_export::ShowDialog(app);alembic_export::ShowBakeDialog(app);}}
        inspectExport=inspectLayout=false;workWidth=workHeight=0;
        MH_DisableHook(reinterpret_cast<void*>(&GetMonitorInfoW));MH_RemoveHook(reinterpret_cast<void*>(&GetMonitorInfoW));
        ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);
        std::printf("layout failures=%d\n",layoutFailures);return layoutFailures?1:0;
    }
    inspectExport=true;for(int language=0;language<3;++language){app->EnglishUI()=language;alembic_export::ShowDialog(app);}inspectExport=false;app->EnglishUI()=1;
    Check(warningCount==0,"native range controls verified without global FX-disable warnings in three languages");
    auto saved=std::make_unique<mdl::ModelRecord>(m);std::vector<mdl::BoneRecord> bones(m.boneTable,m.boneTable+m.boneCount);
    const auto scale=bone_scale::Capture(raw);const int frame=app->CurrentFrame(),modified=app->SceneModified();
    const auto unchanged=[&]{Check(!std::memcmp(saved.get(),&m,sizeof m),"model record restored");Check(!std::memcmp(bones.data(),m.boneTable,bones.size()*sizeof bones[0]),"bone pose restored");Check(bone_scale::Capture(raw).pose==scale.pose,"scale restored");Check(app->CurrentFrame()==frame&&app->SceneModified()==modified&&!app->PlaybackActive(),"timeline and modified state restored");};
    alembic_export::Options options;options.lastFrame=2;
    app->CameraMode()=0;
    KeyframeMenuState(*app,true,"ordinary animated model");
    bool checkedBusy=false;
    const auto base=out/L"基础网格.abc";auto result=alembic_export::Export(*app,base,options,[&](int,int){
        if(!checkedBusy){KeyframeMenuState(*app,false,"ABC export in progress");checkedBusy=true;}
        return true;
    });
    std::printf("export success=%d samples=%u meshes=%u error=%s\n",result.success,result.samples,result.meshes,result.error.c_str());Check(result.success,"base export succeeds");unchanged();
    Check(checkedBusy,"export progress exercises command guard");KeyframeMenuState(*app,true,"export completed");
    auto data=Read(base,3,0,1.0/30);Check(data[0].faces==(extra&&!varying?2:1),"source topology including generated MMV material");
    Check(data[0].positions.size()==(extra&&!varying?6:3),"source vertex count including generated MMV vertices");
    if(varying)Check(data[1].faces==2&&data[1].positions.size()==6&&data[2].faces==1&&data[2].positions.size()==3,"generated topology appears and disappears with explicit empty samples");
    if(!extra){Check(std::abs(data[0].positions[0].x)<.005f,"base geometry position");Check(std::abs(data[2].positions[0].x-2)<.005f,"animated bone reaches exported positions");}
    std::ofstream(out/L"cancel.abc")<<"keep";auto cancel=alembic_export::Export(*app,out/L"cancel.abc",options,[](int f,int){return f<1;});
    Check(cancel.cancelled&&!cancel.success,"cancel export");std::ifstream old(out/L"cancel.abc");std::string value;old>>value;Check(value=="keep","cancel preserves previous file");unchanged();
    options.firstFrame=1;options.framesPerSecond=60;result=alembic_export::Export(*app,out/L"range.abc",options);Check(result.success,"range export");Read(out/L"range.abc",3,1.0/30,1.0/60);unchanged();options.firstFrame=0;options.framesPerSecond=30;
    if(mode==L"native"){
        alembic_export::Options patch;patch.firstFrame=1;patch.lastFrame=1;patch.writeAbc=false;patch.bakeIntoProject=true;patch.explicitSelection=true;
        alembic_export::Selection selection;selection.slot=0;selection.vertices={0};patch.selection={selection};
        result=alembic_export::Export(*app,{},patch);std::printf("partial bake success=%d error=%s\n",result.success,result.error.c_str());Check(result.success,"bake one source vertex only");
        Check(mesh_bake_cache::RangeLimited(raw)&&!mesh_bake_cache::ActiveAt(raw,0)&&mesh_bake_cache::ActiveAt(raw,1./30.)&&!mesh_bake_cache::ActiveAt(raw,2./30.),"partial cache follows selected frame range");
        m.boneKeys[1].position[0]=12;
        auto verification=alembic_export::Export(*app,out/L"partial-vertices.abc",options);Check(verification.success,"render a partially baked mesh");
        const auto partial=Read(out/L"partial-vertices.abc",3,0,1./30.);
        Check(std::abs(partial[1].positions[0].x-1)<.02f&&std::abs(partial[1].positions[1].x-7)<.02f&&std::abs(partial[1].positions[2].x-6)<.02f,"only selected vertex freezes; other vertices still follow source bones");
        Check(std::abs(partial[0].positions[0].x)<.02f&&std::abs(partial[2].positions[0].x-12)<.02f,"native animation remains live outside bake range");
        native_mesh::ClearMeshBake(app,false);m.boneKeys[1].position[0]=2;
        Check(mesh_bake_cache::Empty(),"partial test removes only its own cache");
    }
    if(mme){
        auto pmm=out/L"effects.pmm",emm=out/L"effects.emm",fx=out/L"offset.fx";
        wcscpy_s(app->EnvFileName(),256,pmm.c_str());SaveSceneFile(app);
        for(int i=0;i<4;++i)Frame(*app); // consume MME's queued autosave before replacing the fixture EMM
        std::ofstream(fx)<<R"FX(float4x4 WVP:WORLDVIEWPROJECTION;
float4 VS(float4 p:POSITION):POSITION{p.x+=3;return mul(p,WVP);}float4 PS():COLOR{return float4(.8,.2,.1,1);}
technique Main<string MMDPass="object";>{pass P{CullMode=NONE;VertexShader=compile vs_3_0 VS();PixelShader=compile ps_3_0 PS();}}
technique MainSS<string MMDPass="object_ss";>{pass P{CullMode=NONE;VertexShader=compile vs_3_0 VS();PixelShader=compile ps_3_0 PS();}})FX";
        std::ofstream(emm)<<"[Info]\nVersion = 3\n[Object]\nPmd1 = "<<modelPath.string()<<"\n[Effect]\nDefault = none\nPmd1 = "<<fx.string()<<"\n";
        NotifyEffectFileOpen(pmm.c_str());
        for(int i=0;i<4;++i)Frame(*app);
        if(mmv){
            auto meshFx=out/L"mesh.fx";std::ofstream(meshFx)<<R"FX(#include "mmv.fxh"
float MMVConfig<string MMVBackend="DX12";>;
[numthreads(64,1,1)]void CS(uint id:SV_DispatchThreadID){if(id>=MMVVertexCount())return;MMVVertex v=MMVVertices[id];v.position.x+=2;MMVStoreVertex(id,v);}
technique Main<string MMVType="Mesh";>{pass P{ComputeShader=compile cs_5_1 CS();}})FX";
            std::ofstream(out/L"effects.vmm")<<"[Info]\nType=MMV\nVersion=1\nKind=Project\nAutoLoad=true\nAutoSave=true\n[Binding.0]\nObjectKind=0\nObjectPath="<<modelPath.generic_u8string()<<"\nInstance=0\nOwner=\nTarget=Main\nMaterial=\nEffect="<<meshFx.generic_u8string()<<"\nEnabled=true\nController=false\n";
            native_mesh::ProjectOpened(app,pmm.c_str());
        }
        for(int i=0;i<4;++i)Frame(*app);
        auto effectResult=alembic_export::Export(*app,out/L"effect.abc",options);std::printf("effect success=%d error=%s\n",effectResult.success,effectResult.error.c_str());Check(effectResult.success,"effect export succeeds");
        auto effect=Read(out/L"effect.abc",3,0,1.0/30);
        for(int sample=0;sample<3;++sample){Check(effect[sample].positions.size()==data[sample].positions.size(),"effect vertex count");for(size_t i=0;i<data[sample].positions.size();++i){
            const auto delta=effect[sample].positions[i]-data[sample].positions[i];
            std::printf("delta frame=%d vertex=%zu (%g,%g,%g)\n",sample,i,delta.x,delta.y,delta.z);
            Check(std::abs(delta.x-(mmv?5.f:3.f))<.01f&&std::abs(delta.y)<.01f&&std::abs(delta.z)<.01f,"ABC contains post MME/MMV deformation");}}
    }
    {
        const auto expected=Read(mme?out/L"effect.abc":base,3,0,1.0/30);
        options.writeAbc=false;options.bakeIntoProject=true;
        auto cancelled=alembic_export::Export(*app,{},options,[](int f,int){return f<1;});
        Check(cancelled.cancelled&&!cancelled.baked&&mesh_bake_cache::Empty(),"cancelled bake changes neither cache nor effects");
        result=alembic_export::Export(*app,{},options);
        std::printf("bake success=%d baked=%d error=%s\n",result.success,result.baked,result.error.c_str());
        Check(result.success&&result.baked&&!result.abcWritten&&mesh_bake_cache::Has(raw),"bake-only installs cache without exporting a user ABC");
        KeyframeMenuState(*app,false,"current model has a mesh bake");
        for(int i=0;i<4;++i)Frame(*app);
        Check(native_mesh::RenderModel(raw)!=raw,"baked mesh uses a renderer proxy");
        m.boneKeys[1].position[0]=12;
        options.writeAbc=true;options.bakeIntoProject=false;
        result=alembic_export::Export(*app,out/L"baked-output.abc",options);
        std::printf("cached export success=%d error=%s\n",result.success,result.error.c_str());Check(result.success,"export cached geometry");
        Same(Read(out/L"baked-output.abc",3,0,1.0/30),expected,"bone edits and disabled FX do not deform the cached mesh again");
        options.bakeIntoProject=true;
        result=alembic_export::Export(*app,out/L"both.abc",options);
        Check(result.success&&result.baked&&result.abcWritten,"both output options execute together");
        const auto bakedProject=out/L"baked-project.pmm";wcscpy_s(app->EnvFileName(),256,bakedProject.c_str());SaveSceneFile(app);
        Check(app->SceneModified()==0,"save cached project and companion file");
        for(int i=0;i<4;++i)Frame(*app);
        if(mme)std::filesystem::copy_file(out/L"effects.emm",out/L"baked-project.emm",std::filesystem::copy_options::overwrite_existing);
        LoadSceneFile();Check(app->ModelSlot(0)&&mesh_bake_cache::Has(app->ModelSlot(0)),"PMM reload binds companion mesh cache");
        for(int i=0;i<4;++i)Frame(*app);
        options.bakeIntoProject=false;result=alembic_export::Export(*app,out/L"reopened.abc",options);
        std::printf("reopen export success=%d error=%s\n",result.success,result.error.c_str());Check(result.success,"export reopened cache");
        Same(Read(out/L"reopened.abc",3,0,1.0/30),expected,"PMM reload preserves the bake even with stale EMM assignments");
        clearScope=1;Check(bake::HandleCommand(app,bake::kClearMeshBakeMenuCommand),"clear command routed from Baking menu");clearScope=-1;
        Check(mesh_bake_cache::Empty(),"clear all mesh bakes through menu dialog");
        KeyframeMenuState(*app,true,"mesh bake cleared");
        result=alembic_export::Export(*app,out/L"cleared.abc",options);Check(result.success,"export after clearing cache");
        auto cleared=Read(out/L"cleared.abc",3,0,1.0/30);
        std::printf("cleared frame2 x=%g\n",cleared[2].positions[0].x);
        Check(std::abs(cleared[2].positions[0].x-(mme?15.f:12.f))<.02f,"clearing restores edited bone animation and preserves MME shading");
    }
    if(mode==L"native"){
        auto* accessory=LoadTriangleAccessory(*app,out);
        auto* keys=app->AccessoryKeys(0);keys[0].position[0]=4;keys[0].scale=2;
        options.writeAbc=true;options.bakeIntoProject=true;
        result=alembic_export::Export(*app,out/L"accessory.abc",options);Check(result.success,"bake transformed accessory and model together");
        const auto expected=Read(out/L"accessory.abc",3,0,1.0/30);Check(expected[0].positions.size()==6,"accessory geometry included");
        keys[0].position[0]=50;keys[0].scale=.5f;options.bakeIntoProject=false;
        result=alembic_export::Export(*app,out/L"accessory-cached.abc",options);Check(result.success,"sample accessory after transform edit");
        Same(Read(out/L"accessory-cached.abc",3,0,1.0/30),expected,"cached accessory cancels edited world transform");
        clearScope=0;bake::HandleCommand(app,bake::kClearMeshBakeMenuCommand);clearScope=-1;
        Check(!mesh_bake_cache::Has(app->SelectedModel())&&mesh_bake_cache::Has(accessory),"menu current-model clearing preserves accessory cache");
        KeyframeMenuState(*app,true,"only another object's mesh is cached");
        clearScope=1;bake::HandleCommand(app,bake::kClearMeshBakeMenuCommand);clearScope=-1;Check(mesh_bake_cache::Empty(),"menu all-objects clearing removes remaining accessory cache");
        enabledEditor=CreateWindowExW(0,L"STATIC",L"modeless editor",WS_OVERLAPPED,0,0,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        disabledEditor=CreateWindowExW(0,L"STATIC",L"disabled editor",WS_OVERLAPPED|WS_DISABLED,0,0,10,10,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        Check(enabledEditor&&disabledEditor,"create hidden editor witnesses");
        for(int action:{1,2}){
            inspectBakeRun=action;lockedProgress=0;alembic_export::ShowDialog(app);inspectBakeRun=0;
            Check(lockedProgress>0,"real mesh bake progress exercises UI lock");
            Check(mesh_bake_cache::Empty()==(action==1),"cancel remains transactional and completion installs cache");
        }
        native_mesh::ClearMeshBake(app,false);DestroyWindow(enabledEditor);DestroyWindow(disabledEditor);
    }
    Check(keyframeGuardFailures==0,"keyframe bake menu and direct command respect export and cache state");
    Check(unexpectedDialogs==0,"operation requires no unexpected modal dialogs");
    ShutdownCleanup(app);g_Block=nullptr;delete app;UnhookWindowsHookEx(hide);UnhookWindowsHookEx(dialogs);std::puts("PASS: Alembic deformed mesh roundtrip");return 0;
}
