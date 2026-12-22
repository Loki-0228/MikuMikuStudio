#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/ui_message.hpp"
#include "../io/mesh_diagnostic_text.hpp"
#include "mikumikustudio/ui_language.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <CommCtrl.h>
#include <CommDlg.h>
#include "mikumikustudio/alembic_export.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/recording_output_path.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/trackbar_wheel.hpp"
#include "mikumikustudio/channel_bake.hpp"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <string>
#include <vector>

namespace mikumikustudio::alembic_export {
namespace {
enum {First=120,Last,Rate,Selected,Bar,Status,WriteAbc,BakeProject,ClearBake,Objects,Materials,Vertices,BoneVertices,Layers};
struct Row { Selection selection;std::wstring materials,vertices; };
struct Placement {HWND window;RECT rect;};
struct Context {MMDApp* app;bool running=false,cancel=false,initializing=false,bakeDefault=false;int row=-1;std::vector<Row> rows;std::vector<std::uint32_t> layers;
    std::vector<Placement> body;int scrollX=0,scrollY=0,bodyWidth=0,bodyHeight=0,viewportHeight=0;bool layoutReady=false,layingOut=false;};
void Layout(HWND d,Context& c) {
    if(!c.layoutReady||c.layingOut)return;
    c.layingOut=true;
    RECT units{0,0,12,13};MapDialogRect(d,&units);
    const int margin=units.right,bottom=units.bottom,gap=std::max(4,margin/2);
    RECT clear{},run{},close{};
    GetWindowRect(GetDlgItem(d,ClearBake),&clear);GetWindowRect(GetDlgItem(d,IDOK),&run);GetWindowRect(GetDlgItem(d,IDCANCEL),&close);
    const int cw=clear.right-clear.left,rw=run.right-run.left,bw=close.right-close.left,h=run.bottom-run.top;
    RECT client{};bool stacked=false;int buttonTop=0;
    // Scrollbars reduce the client area; settle their visibility before placing controls.
    for(int pass=0;pass<3;++pass){
        GetClientRect(d,&client);
        stacked=client.right<cw+rw+bw+margin*2+gap*2;
        buttonTop=client.bottom-bottom-h;
        c.viewportHeight=std::max(1,buttonTop-gap-(stacked?h+gap:0));
        ShowScrollBar(d,SB_HORZ,c.bodyWidth>client.right);
        ShowScrollBar(d,SB_VERT,c.bodyHeight>c.viewportHeight);
    }
    GetClientRect(d,&client);
    c.scrollX=std::clamp(c.scrollX,0,std::max(0,c.bodyWidth-int(client.right)));
    c.scrollY=std::clamp(c.scrollY,0,std::max(0,c.bodyHeight-c.viewportHeight));
    SCROLLINFO horizontal{sizeof(SCROLLINFO),SIF_RANGE|SIF_PAGE|SIF_POS,0,c.bodyWidth-1,UINT(client.right),c.scrollX};
    SCROLLINFO vertical{sizeof(SCROLLINFO),SIF_RANGE|SIF_PAGE|SIF_POS,0,c.bodyHeight-1,UINT(c.viewportHeight),c.scrollY};
    SetScrollInfo(d,SB_HORZ,&horizontal,TRUE);SetScrollInfo(d,SB_VERT,&vertical,TRUE);
    MoveWindow(GetDlgItem(d,ClearBake),margin,buttonTop-(stacked?h+gap:0),cw,h,TRUE);
    MoveWindow(GetDlgItem(d,IDOK),client.right-margin-bw-gap-rw,buttonTop,rw,h,TRUE);
    MoveWindow(GetDlgItem(d,IDCANCEL),client.right-margin-bw,buttonTop,bw,h,TRUE);
    for(const auto& item:c.body){
        const auto& r=item.rect;const int x=r.left-c.scrollX,y=r.top-c.scrollY,w=r.right-r.left,height=r.bottom-r.top;
        MoveWindow(item.window,x,y,w,height,FALSE);
        // Keep direct dialog children (and their IDs), but clip them above the fixed buttons.
        const int left=std::clamp(-x,0,w),top=std::clamp(-y,0,height);
        const int right=std::clamp(int(client.right)-x,left,w),end=std::clamp(c.viewportHeight-y,top,height);
        HRGN region=CreateRectRgn(left,top,right,end);
        if(!SetWindowRgn(item.window,region,FALSE))DeleteObject(region);
    }
    RedrawWindow(d,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_ALLCHILDREN);
    c.layingOut=false;
}
LRESULT CALLBACK BodyFocus(HWND window,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data){
    auto& c=*reinterpret_cast<Context*>(data);
    if((message==WM_MOUSEWHEEL||message==WM_MOUSEHWHEEL)&&GetDlgCtrlID(window)==Objects){
        // Keyboard focus can remain on the list while the pointer is on
        // the dialog scrollbar. The list may also be clipped by the footer.
        if(GetCapture())return 0;
        const HWND d=GetParent(window);
        RECT viewport{};
        POINT client{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
        if(!GetClientRect(d,&viewport)||!ScreenToClient(d,&client))return 0;
        viewport.bottom=c.viewportHeight;
        if(!PtInRect(&viewport,client)||!ui::WheelTargetsPanel(window,lp))
            return message==WM_MOUSEWHEEL?SendMessageW(d,message,wp,lp):0;
    }
    if(message==WM_SETFOCUS){
        const HWND d=GetParent(window);RECT client{};GetClientRect(d,&client);
        for(const auto& item:c.body)if(item.window==window){
            const auto& r=item.rect;
            if(r.left<c.scrollX)c.scrollX=r.left;else if(r.right>c.scrollX+client.right)c.scrollX=r.right-client.right;
            if(r.top<c.scrollY)c.scrollY=r.top;else if(r.bottom>c.scrollY+c.viewportHeight)c.scrollY=r.bottom-c.viewportHeight;
            Layout(d,c);break;
        }
    }
    if(message==WM_NCDESTROY)RemoveWindowSubclass(window,BodyFocus,id);
    return DefSubclassProc(window,message,wp,lp);
}
void FitToWorkArea(HWND d,Context& c){
    RECT client{};GetClientRect(d,&client);c.bodyWidth=client.right;
    for(HWND child=GetWindow(d,GW_CHILD);child;child=GetWindow(child,GW_HWNDNEXT)){
        const int id=GetDlgCtrlID(child);if(id==IDOK||id==IDCANCEL||id==ClearBake)continue;
        RECT r{};GetWindowRect(child,&r);MapWindowPoints(nullptr,d,reinterpret_cast<POINT*>(&r),2);
        c.body.push_back({child,r});c.bodyHeight=std::max(c.bodyHeight,int(r.bottom));
        SetWindowSubclass(child,BodyFocus,1,reinterpret_cast<DWORD_PTR>(&c));
    }
    MONITORINFO monitor{sizeof monitor};
    if(GetMonitorInfoW(MonitorFromWindow(d,MONITOR_DEFAULTTONEAREST),&monitor)){
        RECT window{};GetWindowRect(d,&window);const auto& work=monitor.rcWork;
        const int width=std::min(int(window.right-window.left),int(work.right-work.left)-16);
        const int height=std::min(int(window.bottom-window.top),int(work.bottom-work.top)-16);
        const int x=std::clamp(int(window.left),int(work.left)+8,int(work.right)-width-8);
        const int y=std::clamp(int(window.top),int(work.top)+8,int(work.bottom)-height-8);
        SetWindowPos(d,nullptr,x,y,width,height,SWP_NOZORDER|SWP_NOACTIVATE);
    }
    c.layoutReady=true;Layout(d,c);
}
const wchar_t* Text(const Context& c,const wchar_t* zh,const wchar_t* en,const wchar_t* ja) {
    return c.app->EnglishUI()==2?zh:c.app->EnglishUI()==1?en:ja;
}
HWND Control(HWND d,const wchar_t* kind,const wchar_t* caption,DWORD style,int id,int x,int y,int w,int h) {
    RECT r{x,y,x+w,y+h};MapDialogRect(d,&r);
    auto child=CreateWindowExW(!wcscmp(kind,L"EDIT")?WS_EX_CLIENTEDGE:0,kind,caption,WS_CHILD|WS_VISIBLE|style,
        r.left,r.top,r.right-r.left,r.bottom-r.top,d,reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
    SendMessageW(child,WM_SETFONT,SendMessageW(d,WM_GETFONT,0,0),TRUE);return child;
}
bool Integer(HWND d,int id,int& number) {
    wchar_t value[64]{};GetDlgItemTextW(d,id,value,64);wchar_t* end=nullptr;const long parsed=wcstol(value,&end,10);
    if(end==value||*end||parsed<0||parsed>frame_limits::maximum)return false;number=int(parsed);return true;
}
std::wstring EditText(HWND d,int id){const auto w=GetDlgItem(d,id);const int n=GetWindowTextLengthW(w);std::wstring s(size_t(n)+1,L'\0');GetWindowTextW(w,s.data(),n+1);s.resize(n);return s;}
void StoreRow(HWND d,Context& c){if(c.row<0||size_t(c.row)>=c.rows.size())return;auto& r=c.rows[c.row];r.materials=EditText(d,Materials);r.vertices=EditText(d,Vertices);r.selection.selectedBoneVertices=IsDlgButtonChecked(d,BoneVertices)==BST_CHECKED;}
void SelectRow(HWND d,Context& c,int row){StoreRow(d,c);c.row=row;if(row<0||size_t(row)>=c.rows.size())return;const auto& r=c.rows[row];SetDlgItemTextW(d,Materials,r.materials.c_str());SetDlgItemTextW(d,Vertices,r.vertices.c_str());CheckDlgButton(d,BoneVertices,r.selection.selectedBoneVertices?BST_CHECKED:BST_UNCHECKED);EnableWindow(GetDlgItem(d,BoneVertices),!r.selection.accessory);}
bool PickDestination(HWND d,const Context& c,recording_output_path::Selection& selected) {
    wchar_t file[32768]=L"scene.abc";OPENFILENAMEW dialog{sizeof dialog};dialog.hwndOwner=d;
    dialog.lpstrFilter=L"Alembic (*.abc)\0*.abc\0\0";dialog.lpstrFile=file;dialog.nMaxFile=32768;dialog.lpstrDefExt=L"abc";
    // Snapshot the actual file before asking about replacement. The common
    // dialog's overwrite prompt cannot tell us which file the user approved.
    dialog.Flags=OFN_EXPLORER|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
    if(!GetUiSaveFileNameW(&dialog))return false;
    const DWORD inspected=recording_output_path::ReadSelection(file,selected);
    if(inspected!=ERROR_SUCCESS){
        const auto message=std::wstring(Text(c,L"无法检查 ABC 输出文件。请选择其他文件后重试。",L"Cannot inspect the ABC output file. Choose another file and try again.",L"ABC 出力ファイルを確認できません。別のファイルを選んで再試行してください。"))+
            L"\n\n"+file+L"\nWin32 "+std::to_wstring(inspected);
        ShowUiMessageBox(c.app, d,message.c_str(),Text(c,L"导出 ABC",L"Export ABC",L"ABC 書き出し"),MB_OK|MB_ICONWARNING);
        return false;
    }
    if(!selected.existing)return true;
    const auto message=std::wstring(Text(c,L"以下 ABC 文件已存在，是否覆盖？",L"This ABC file already exists. Replace it?",L"次の ABC ファイルはすでに存在します。上書きしますか？"))+
        L"\n\n"+selected.path;
    return ShowUiMessageBox(c.app, d,message.c_str(),Text(c,L"确认覆盖",L"Confirm replacement",L"上書きの確認"),
        MB_YESNO|MB_ICONWARNING|MB_DEFBUTTON2)==IDYES;
}
void Run(HWND d,Context& c) {
    Options options;
    if(!Integer(d,First,options.firstFrame)||!Integer(d,Last,options.lastFrame)||options.lastFrame<options.firstFrame||
       !Integer(d,Rate,options.framesPerSecond)||options.framesPerSecond<1||options.framesPerSecond>120) {
        ShowUiMessageBox(c.app, d,Text(c,L"请输入有效帧范围和 1–120 之间的整数帧率。",L"Enter a valid frame range and an integer frame rate from 1 to 120.",L"有効なフレーム範囲と 1～120 の整数フレームレートを入力してください。"),
            Text(c,L"导出 ABC",L"Export ABC",L"ABC 書き出し"),MB_OK|MB_ICONWARNING);return;
    }
    StoreRow(d,c);options.explicitSelection=true;
    for(size_t i=0;i<c.rows.size();++i)if(ListView_GetCheckState(GetDlgItem(d,Objects),int(i))){
        auto selection=c.rows[i].selection;
        if(!IndexFilter::Parse(c.rows[i].materials,selection.materials)||!IndexFilter::Parse(c.rows[i].vertices,selection.vertices)){
            SetDlgItemTextW(d,Status,Text(c,L"编号格式：0,2,5-10；留空表示全部。",L"Use indices such as 0,2,5-10; leave blank for all.",L"番号は 0,2,5-10。空欄はすべてです。"));return;
        }
        options.selection.push_back(std::move(selection));
    }
    if(options.selection.empty()){SetDlgItemTextW(d,Status,Text(c,L"请勾选至少一个输出对象。",L"Select at least one output object.",L"出力対象を選択してください。"));return;}
    options.selectedOnly=false; // The explicit checkbox list is the authoritative output set.
    options.writeAbc=IsDlgButtonChecked(d,WriteAbc)==BST_CHECKED;
    options.bakeIntoProject=IsDlgButtonChecked(d,BakeProject)==BST_CHECKED;
    options.mmvLayerCutoff=-1;
    if(!options.writeAbc&&!options.bakeIntoProject){
        SetDlgItemTextW(d,Status,Text(c,L"请至少选择一种输出方式。",L"Choose at least one output.",L"出力先を選択してください。"));return;
    }
    recording_output_path::Selection destination;
    if(options.writeAbc&&!PickDestination(d,c,destination))return;
    c.running=true;c.cancel=false;
    EnableWindow(GetDlgItem(d,Layers),FALSE);
    for(int id:std::initializer_list<int>{First,Last,Rate,Selected,WriteAbc,BakeProject,ClearBake,IDOK,Objects,Materials,Vertices,BoneVertices})EnableWindow(GetDlgItem(d,id),FALSE);
    SetDlgItemTextW(d,IDCANCEL,Text(c,L"取消导出",L"Cancel export",L"書き出し中止"));
    SendDlgItemMessageW(d,Bar,PBM_SETRANGE32,0,options.lastFrame+1);
    Result result;
    try {
    bake::ScopedUiLock lock(d);
    options.preview=true;
    result=Export(*c.app,destination.path,options,[&](int frame,int last) {
        const auto message=std::wstring(frame<options.firstFrame?Text(c,L"预计算：",L"Preroll: ",L"事前計算："):Text(c,L"正在导出：",L"Exporting: ",L"書き出し中："))+
            std::to_wstring(frame)+L" / "+std::to_wstring(last);
        SetDlgItemTextW(d,Status,message.c_str());SendDlgItemMessageW(d,Bar,PBM_SETPOS,frame+1,0);
        MSG msg{};while(PeekMessageW(&msg,d,0,0,PM_REMOVE)){if(!IsDialogMessageW(d,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}}
        return !c.cancel;
    },options.writeAbc?&destination:nullptr);
    } catch(const std::exception& e) {result.error=e.what();}
    catch(...) {result.error="Cannot lock the editing windows for baking";}
    c.running=false;
    EnableWindow(GetDlgItem(d,Layers),c.layers.empty()?FALSE:TRUE);
    for(int id:std::initializer_list<int>{First,Last,Rate,WriteAbc,BakeProject,IDOK,Objects,Materials,Vertices,BoneVertices})EnableWindow(GetDlgItem(d,id),TRUE);
    EnableWindow(GetDlgItem(d,Selected),c.app->SelectedModel()!=nullptr);
    EnableWindow(GetDlgItem(d,ClearBake),!mesh_bake_cache::Empty());
    SetDlgItemTextW(d,IDCANCEL,Text(c,L"关闭",L"Close",L"閉じる"));
    if(result.success) {
        const auto message=std::wstring(result.baked?Text(c,L"网格已烧录到工程。",L"Meshes baked into project. ",L"プロジェクトにベイクしました。"):L"")+std::wstring(result.abcWritten?Text(c,L"ABC 已导出。",L"ABC exported. ",L"ABC を書き出しました。"):L"")+std::to_wstring(result.samples)+
            Text(c,L" 个采样，",L" samples, ",L" サンプル、")+std::to_wstring(result.meshes)+Text(c,L" 个网格。",L" meshes.",L" メッシュ。");
        SetDlgItemTextW(d,Status,message.c_str());
    } else if(result.cancelled)SetDlgItemTextW(d,Status,Text(c,L"已取消，目标文件未更改。",L"Cancelled. The destination file was not changed.",L"中止しました。出力先は変更されていません。"));
    else {
        const auto* changed=Text(c,L"ABC 输出文件已发生变化。请重新选择输出路径并确认。",L"The ABC output file changed. Choose the output path and confirm again.",L"ABC 出力ファイルが変更されました。出力先を選び直して確認してください。");
        SetDlgItemTextW(d,Status,result.abcWritten?
            Text(c,L"ABC 已导出，但烧录回工程失败。",L"ABC exported, but project baking failed.",L"ABC 出力は完了しましたが、ベイクに失敗しました。"):
            result.destinationChanged?changed:
            Text(c,L"执行失败。",L"Export failed.",L"書き出しに失敗しました。"));
        auto message=result.destinationChanged?std::wstring(changed):
            std::wstring(Text(c,L"无法完成网格导出或烘焙。\n\n",L"Could not finish mesh export or baking.\n\n",L"メッシュ出力またはベイクを完了できませんでした。\n\n"))+
            mesh_diagnostic::Text(c.app->EnglishUI(),result.error);
        if(result.destinationChanged)message+=L"\n\n"+destination.path;
        if(!result.retainedPrevious.empty())message+=std::wstring(L"\n\n")+Text(c,L"先前的 ABC 文件保留在：",L"The previous ABC file was kept at:",L"以前の ABC ファイルの保存先：")+L"\n"+result.retainedPrevious;
        ShowUiMessageBox(c.app,d,message.c_str(),Text(c,L"导出 ABC",L"Export ABC",L"ABC 書き出し"),MB_OK|MB_ICONWARNING);
    }
    if(result.success&&!result.retainedPrevious.empty()){
        const auto message=std::wstring(Text(c,L"导出成功。先前的 ABC 文件保留在：",L"Export succeeded. The previous ABC file was kept at:",L"出力は完了しました。以前の ABC ファイルの保存先："))+
            L"\n\n"+result.retainedPrevious;
        ShowUiMessageBox(c.app, d,message.c_str(),Text(c,L"导出 ABC",L"Export ABC",L"ABC 書き出し"),MB_OK|MB_ICONWARNING);
    }
}
INT_PTR CALLBACK Proc(HWND d,UINT message,WPARAM wp,LPARAM lp) {
    auto* c=reinterpret_cast<Context*>(GetWindowLongPtrW(d,DWLP_USER));
    if(message==WM_INITDIALOG) {
        c=reinterpret_cast<Context*>(lp);SetWindowLongPtrW(d,DWLP_USER,lp);
        SetWindowTextW(d,c->bakeDefault?Text(*c,L"烘焙网格",L"Bake meshes",L"メッシュをベイク"):Text(*c,L"导出 ABC",L"Export ABC",L"ABC 書き出し"));
        Control(d,L"STATIC",Text(*c,L"起始帧",L"Start frame",L"開始フレーム"),0,-1,8,10,49,10);
        Control(d,L"EDIT",L"0",WS_TABSTOP|ES_NUMBER,First,58,8,40,13);
        Control(d,L"STATIC",Text(*c,L"结束帧",L"End frame",L"終了フレーム"),0,-1,109,10,50,10);
        Control(d,L"EDIT",L"0",WS_TABSTOP|ES_NUMBER,Last,160,8,40,13);
        unsigned last=0;
        for(int i=0;i<kModelSlotCount;++i)
            if(auto* model=c->app->ModelSlot(i))last=std::max(last,mdl::Mdl(model)->maxFrame);
        SetDlgItemInt(d,Last,std::min(last,unsigned(frame_limits::maximum)),FALSE);
        Control(d,L"STATIC",Text(*c,L"采样帧率",L"Sample FPS",L"サンプル FPS"),0,-1,211,10,55,10);
        Control(d,L"EDIT",L"30",WS_TABSTOP|ES_NUMBER,Rate,271,8,40,13);
        Control(d,L"BUTTON",Text(*c,L"导出 ABC",L"Export ABC",L"ABC 出力"),WS_TABSTOP|BS_AUTOCHECKBOX,WriteAbc,8,28,82,13);
        Control(d,L"BUTTON",Text(*c,L"烧录回工程",L"Bake into project",L"プロジェクトにベイク"),WS_TABSTOP|BS_AUTOCHECKBOX,BakeProject,95,28,103,13);
        CheckDlgButton(d,WriteAbc,c->bakeDefault?BST_UNCHECKED:BST_CHECKED);
        CheckDlgButton(d,BakeProject,c->bakeDefault?BST_CHECKED:BST_UNCHECKED);
        Control(d,L"BUTTON",Text(*c,L"输出对象",L"Objects",L"出力対象"),BS_GROUPBOX,-1,6,49,150,99);
        Control(d,L"BUTTON",Text(*c,L"网格筛选",L"Mesh filters",L"メッシュの絞り込み"),BS_GROUPBOX,-1,162,49,152,99);
        auto list=Control(d,WC_LISTVIEWW,L"",WS_TABSTOP|WS_BORDER|LVS_REPORT|LVS_SINGLESEL|LVS_NOCOLUMNHEADER,Objects,12,62,138,61);
        SendMessageW(list,CCM_SETUNICODEFORMAT,TRUE,0);
        ListView_SetExtendedListViewStyle(list,LVS_EX_CHECKBOXES|LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);
        RECT client{};GetClientRect(list,&client);
        LVCOLUMNW column{};column.mask=LVCF_WIDTH;column.cx=client.right-GetSystemMetrics(SM_CXVSCROLL);
        SendMessageW(list,LVM_INSERTCOLUMNW,0,reinterpret_cast<LPARAM>(&column));
        Control(d,L"BUTTON",Text(*c,L"只选当前模型",L"Select current model",L"選択モデルのみ"),WS_TABSTOP|BS_PUSHBUTTON,Selected,12,128,138,14);
        EnableWindow(GetDlgItem(d,Selected),c->app->SelectedModel()!=nullptr);
        Control(d,L"STATIC",Text(*c,L"材质编号",L"Material indices",L"材質番号"),0,-1,168,63,61,10);
        Control(d,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,Materials,232,61,76,13);
        Control(d,L"STATIC",Text(*c,L"顶点编号",L"Vertex indices",L"頂点番号"),0,-1,168,81,61,10);
        Control(d,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,Vertices,232,79,76,13);
        Control(d,L"BUTTON",Text(*c,L"仅已选骨骼的权重顶点",L"Vertices weighted to selected bones",L"選択ボーンのウェイト頂点のみ"),WS_TABSTOP|BS_AUTOCHECKBOX,BoneVertices,168,98,140,14);
        Control(d,L"STATIC",Text(*c,L"留空选全部。例：0,2,5-10",L"Blank: all. Example: 0,2,5-10",L"空欄はすべて。例：0,2,5-10"),0,-1,168,123,138,13);
        c->initializing=true;
        const auto add=[&](Selection choice,const std::wstring& label){const int i=int(c->rows.size());c->rows.push_back({choice,{},{}});LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=i;item.pszText=const_cast<wchar_t*>(label.c_str());SendMessageW(list,LVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&item));ListView_SetCheckState(list,i,TRUE);};
        for(int i=0;i<kModelSlotCount;++i)if(auto* model=c->app->ModelSlot(i)){Selection choice;choice.slot=i;add(choice,text_encoding::ModelName(*mdl::Mdl(model),UiUsesEnglishNames(c->app->EnglishUI())));}
        for(int i=0;i<255;++i)if(auto* accessory=c->app->AccessorySlot(i)){Selection choice;choice.accessory=true;choice.slot=i;add(choice,L".x  "+std::filesystem::path(accessory->sourcePath).filename().wstring());}
        c->initializing=false;if(!c->rows.empty()){SelectRow(d,*c,0);ListView_SetItemState(list,0,LVIS_SELECTED,LVIS_SELECTED);}
        Control(d,PROGRESS_CLASSW,L"",PBS_SMOOTH,Bar,8,154,304,7);
        Control(d,L"STATIC",L"",0,Status,8,164,304,12);
        Control(d,L"BUTTON",Text(*c,L"执行…",L"Run…",L"実行…"),WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK,176,184,62,15);
        Control(d,L"BUTTON",Text(*c,L"关闭",L"Close",L"閉じる"),WS_TABSTOP,IDCANCEL,245,184,62,15);
        Control(d,L"BUTTON",Text(*c,L"清除网格烧录",L"Clear mesh bake",L"ベイク解除"),WS_TABSTOP,ClearBake,8,184,92,15);
        EnableWindow(GetDlgItem(d,ClearBake),!mesh_bake_cache::Empty());
        FitToWorkArea(d,*c);
        return TRUE;
    }
    if(!c)return FALSE;
    if(message==WM_SIZE){Layout(d,*c);return TRUE;}
    if(((message==WM_VSCROLL||message==WM_HSCROLL)&&lp==0)||message==WM_MOUSEWHEEL){
        const bool horizontal=message==WM_HSCROLL;int& position=horizontal?c->scrollX:c->scrollY;
        RECT client{};GetClientRect(d,&client);
        const int page=horizontal?int(client.right):c->viewportHeight;
        if(message==WM_MOUSEWHEEL){
            if(GetCapture()||!ui::WheelTargetsPanel(d,lp))return TRUE;
            const int next=std::clamp(position-GET_WHEEL_DELTA_WPARAM(wp)/WHEEL_DELTA*48,
                                      0,std::max(0,c->bodyHeight-page));
            if(next==position)return TRUE;
            position=next;
        }
        else switch(LOWORD(wp)){
            case SB_LINEUP:position-=24;break;case SB_LINEDOWN:position+=24;break;
            case SB_PAGEUP:position-=page;break;case SB_PAGEDOWN:position+=page;break;
            case SB_TOP:position=0;break;case SB_BOTTOM:position=horizontal?c->bodyWidth:c->bodyHeight;break;
            case SB_THUMBTRACK:case SB_THUMBPOSITION:{SCROLLINFO info{sizeof info,SIF_TRACKPOS};GetScrollInfo(d,horizontal?SB_HORZ:SB_VERT,&info);position=info.nTrackPos;break;}
        }
        Layout(d,*c);return TRUE;
    }
    // Disabled controls can still receive queued commands. Only cancellation
    // may change state while the exporter owns the scene.
    if(c->running&&(message==WM_CLOSE||message==WM_COMMAND)) {
        if(message==WM_CLOSE||LOWORD(wp)==IDCANCEL)c->cancel=true;
        return TRUE;
    }
    if(message==WM_COMMAND&&LOWORD(wp)==ClearBake&&!c->running){
        std::vector<const void*> objects;
        for(size_t i=0;i<c->rows.size();++i)if(ListView_GetCheckState(GetDlgItem(d,Objects),int(i))){const auto& row=c->rows[i].selection;objects.push_back(row.accessory?static_cast<const void*>(c->app->AccessorySlot(row.slot)):static_cast<const void*>(c->app->ModelSlot(row.slot)));}
        native_mesh::ClearMeshBakeObjects(c->app,objects);
        EnableWindow(GetDlgItem(d,ClearBake),!mesh_bake_cache::Empty());
        SetDlgItemTextW(d,Status,Text(*c,L"已清除勾选对象的网格缓存。FX 开关键帧保留，可在参数中编辑。",L"Selected mesh caches cleared. FX enable keys are retained and can be edited in Parameters.",L"選択対象のキャッシュを解除しました。FX の有効キーはパラメータで編集できます。"));return TRUE;
    }
    if(message==WM_COMMAND&&LOWORD(wp)==Selected&&HIWORD(wp)==BN_CLICKED){
        for(size_t i=0;i<c->rows.size();++i){const auto& row=c->rows[i];const bool current=!row.selection.accessory&&c->app->ModelSlot(row.selection.slot)==c->app->SelectedModel();ListView_SetCheckState(GetDlgItem(d,Objects),int(i),current);}
        return TRUE;
    }
    if(message==WM_NOTIFY&&!c->running&&!c->initializing){
        const auto* header=reinterpret_cast<const NMHDR*>(lp);
        if(header->idFrom==Objects&&header->code==LVN_ITEMCHANGED){const auto* changed=reinterpret_cast<const NMLISTVIEW*>(lp);if((changed->uChanged&LVIF_STATE)&&(changed->uNewState&LVIS_SELECTED)&&!(changed->uOldState&LVIS_SELECTED))SelectRow(d,*c,changed->iItem);}
    }
    if(message==WM_COMMAND&&LOWORD(wp)==BakeProject&&HIWORD(wp)==BN_CLICKED){
        SetDlgItemTextW(d,Status,Text(*c,L"工程烘焙保存原生网格；区间内回放缓存，区间外继续原生动画。MME 继续着色。",L"Project baking records native geometry. Cached meshes play in range; native animation resumes outside. MME shading remains active.",L"標準の形状をベイク。範囲内はキャッシュを再生し、範囲外は元のアニメーションを再開します。MME 描画は保持します。"));return TRUE;
    }
    if(message==WM_CLOSE||(message==WM_COMMAND&&LOWORD(wp)==IDCANCEL)) {
        if(c->running)c->cancel=true;else EndDialog(d,IDCANCEL);return TRUE;
    }
    if(message==WM_COMMAND&&LOWORD(wp)==IDOK&&!c->running){Run(d,*c);return TRUE;}
    return FALSE;
}
}
void ShowDialogImpl(MMDApp* app,bool bakeDefault) {
    if(bake::UiLocked()||!CanExport(app))return;
    INITCOMMONCONTROLSEX controls{sizeof controls,ICC_PROGRESS_CLASS|ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&controls);
    std::vector<WORD> storage(128,0);auto* dialog=reinterpret_cast<DLGTEMPLATE*>(storage.data());
    dialog->style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_SETFONT;
    dialog->cx=320;dialog->cy=210;
    auto* tail=reinterpret_cast<WORD*>(dialog+1);*tail++=0;*tail++=0;*tail++=0;*tail++=9;
    const wchar_t font[]=L"Microsoft YaHei UI";memcpy(tail,font,sizeof font);
    Context context{app};context.bakeDefault=bakeDefault;DialogBoxIndirectParamW(GetModuleHandleW(nullptr),dialog,app->MainWindow(),Proc,reinterpret_cast<LPARAM>(&context));
}
void ShowDialog(MMDApp* app){ShowDialogImpl(app,false);}
void ShowBakeDialog(MMDApp* app){ShowDialogImpl(app,true);}

}
