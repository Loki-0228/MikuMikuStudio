#include "mikumikustudio/frame_limits.hpp"
#include "curve_editor_selection.hpp"
#include "../animation/native_curve_sample.hpp"
#include "../animation/bone_curve_limits.hpp"
#include "../animation/value_handle.hpp"
#include "../animation/negative_value.hpp"
#include "../animation/negative_selection.hpp"
#include "mikumikustudio/display_capacity.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/ui_translation.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/autosave.hpp"
#include <commctrl.h>
#include <commdlg.h>
#include "mikumikustudio/animation_curve_host.hpp"
#include "interpolation_curve_handles.hpp"
#include "curve_publication.hpp"
#include "interpolation_link_state.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/animation_curve_motion.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/bottom_panel_resize.hpp"
#include <windowsx.h>
#include <map>
#include <optional>
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/morph_curve.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <cstdlib>
#include <limits>
#include "mikumikustudio/global_key_layout.hpp"
#include "../plugins/timeline_selection_signal.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../plugins/history_runtime.hpp"
#include "../plugins/native_history_commands.hpp"
#include "../plugins/native_pose_scope.hpp"
#include "../plugins/native_object_commands.hpp"
#include "../plugins/shared_history.hpp"
#include "../plugins/native_curve_commands.hpp"
#include "../plugins/native_bone_curve_write.hpp"
#include "../plugins/ui_curve_draft.hpp"
#include "../plugins/ui_curve_options.hpp"
#include "mikumikustudio/trackbar_wheel.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#endif
#include "ui_control_layout.hpp"
#include "settings_json.hpp"
#include "mikumikustudio/local_data_path.hpp"

namespace mikumikustudio {
void RefreshAfterFrameApply(MMDApp*);
void CurvePanelRepaint(MMDApp*);
}

namespace mikumikustudio::curve_host {
namespace {
#if !MMD_ORIGINAL_PROFILE
constexpr int kInterpolationMode = 32940;
constexpr int kInterpolationRate = kMainRateInterpolationCommand, kInterpolationAxis = 32943;
struct MiniValueDrag {
    unsigned char* model = nullptr;
    MorphModelIdentity identity;
    const void* camera = nullptr;
    int bone = -1;
    int axis = 0;
    std::size_t end = 0;
    bool outgoing = true;
    animation_curve::Track original, edited;
    double bottom = 0, top = 1;
    POINT pointer{};
    RECT plot{};
    std::wstring label;
    std::vector<int> selected;
    std::uint64_t scene = 0;
    int channel = -1;
    negative_frames::ValueSource incoming;
    interpolation_ui::DraftSource journal;
};
struct MiniValuePanel {
    bool mainRoutedPress = false;
    std::optional<MiniValueDrag> drag;
};
struct InterpolationEditor {
    InterpolationSettings settings;
    MiniValuePanel panel;
    HWND channel = nullptr, link = nullptr;
};
thread_local std::map<const MMDApp*,InterpolationEditor> interpolationEditors;
void ChangeChannel(InterpolationSettings& settings, bool camera, int channel) noexcept {
    if (settings.channel == channel && settings.cameraChannel == camera) return;
    const auto axes = plugins::ChannelAxes(camera ? MMS_TIMELINE_CAMERA : MMS_TIMELINE_BONE, unsigned(channel));
    if (settings.cameraChannel != camera || settings.axis < axes.first || settings.axis >= axes.last)
        settings.axis = -1;
    settings.channel = channel;
    settings.cameraChannel = camera;
    ++settings.revision;
}
void ChangeLink(MMDApp& app, InterpolationSettings& settings, bool linked) noexcept {
    if (settings.linked == linked) return;
    settings.linked = linked;
    interpolation_ui::LinkChanged(app);
}

void SyncControl(MMDApp& app, HWND child, bool combo) {
    // A message can re-enter and destroy the owner. Never hold a map
    // reference across the call or transfer a value to a replacement view.
    const auto current = SendMessageW(child,combo ? CB_GETCURSEL : BM_GETCHECK,0,0);
    const auto it = interpolationEditors.find(&app);
    if (it == interpolationEditors.end()) return;
    auto& editor = it->second;
    if (combo && editor.channel == child) ChangeChannel(editor.settings,app.CameraMode()!=0,int(current));
    if (!combo && editor.link == child) ChangeLink(app,editor.settings,current == BST_CHECKED);
}

// Programmatic combo/checkbox changes do not send a notification to the
// parent. Listen at the native adapter, including loads and keyboard toggles.
LRESULT CALLBACK InterpolationControl(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR data) {
    auto* app = reinterpret_cast<MMDApp*>(data);
    const bool combo = id == panel::kInterpCurveCombo;
    if (msg == WM_NCDESTROY) {
        const auto it = interpolationEditors.find(app);
        if (it != interpolationEditors.end()) {
            auto& bound = combo ? it->second.channel : it->second.link;
            if (bound == hwnd) bound = nullptr;
        }
        RemoveWindowSubclass(hwnd,InterpolationControl,id);
    }
    const auto result = DefSubclassProc(hwnd,msg,wp,lp);
    if (combo ? (msg == CB_SETCURSEL || (msg == CB_RESETCONTENT && !ResettingChannelList(*app)) || msg == CB_DELETESTRING ||
                 msg == CB_SELECTSTRING || msg == CB_INSERTSTRING) : msg == BM_SETCHECK) {
        if (IsWindow(hwnd) && interpolationEditors.count(app)) SyncControl(*app,hwnd,combo);
    }
    return result;
}

void BindInterpolationControl(MMDApp& app, HWND child, int id, bool restore) {
    if (!child || (id != panel::kInterpCurveCombo && id != panel::kPhysicsFrameCheckbox)) return;
    auto it = interpolationEditors.find(&app);
    if (it == interpolationEditors.end()) return;
    const bool combo = id == panel::kInterpCurveCombo;
    const auto settings = it->second.settings;
    if ((combo ? it->second.channel : it->second.link) == child) return;
    if (restore) {
        if (combo) {
            EnsureInterpChannelCombo(&app,true);
            const auto* live=Settings(app);
            if (!live || GetDlgItem(app.MainWindow(),id)!=child) return;
            SendMessageW(child,CB_SETCURSEL,live->Valid(app.CameraMode()!=0) ? live->channel : -1,0);
        } else SendMessageW(child,BM_SETCHECK,settings.linked ? BST_CHECKED : BST_UNCHECKED,0);
        it = interpolationEditors.find(&app);
        if (it == interpolationEditors.end() || GetDlgItem(app.MainWindow(),id) != child) return;
    }
    if (!SetWindowSubclass(child,InterpolationControl,id,reinterpret_cast<DWORD_PTR>(&app))) return;
    (combo ? it->second.channel : it->second.link) = child;
    SyncControl(app,child,combo);
}
MiniValuePanel* ActiveValuePanel(MMDApp&);
int MiniAxis(MMDApp&);
void UpdateInterpolationCaption(MMDApp&);
bool InterpolationPanelMessage(MMDApp&,UINT,WPARAM,LPARAM,bool fromMain = false);
#endif

const wchar_t* Text(unsigned lang,const wchar_t*ja,const wchar_t*en,const wchar_t*zh){return lang==0?ja:lang==1?en:zh;}
std::wstring Title(unsigned l,Kind k){
    switch(k){case Kind::Camera:return Text(l,L"カメラ",L"Camera",L"摄像机");
    case Kind::Light:return Text(l,L"照明",L"Light",L"灯光");case Kind::Shadow:return Text(l,L"セルフ影",L"Self shadow",L"自阴影");
    case Kind::Gravity:return Text(l,L"重力",L"Gravity",L"重力");default:return Text(l,L"アクセサリ",L"Accessory",L"附件");}
}
std::wstring Title(MMDApp&app,Kind k){return Title(app.EnglishUI(),k);}
RECT Rect(HWND owner,int id){return ui::ReadLayoutRect(owner,GetDlgItem(owner,id));}
void Move(HWND owner,int id,int x,int y,int w,int h){MoveWindow(GetDlgItem(owner,id),x,y,w,h,TRUE);}
void Refresh(MMDApp&app){
    if(app.Renderer())RefreshAfterFrameApply(&app);
    else {
        for(auto kind:{Kind::Camera,Kind::Light,Kind::Shadow,Kind::Gravity})Apply(&app,kind,app.CurrentFrame());
        for(int slot=0;slot<255;++slot)if(app.AccessorySlot(slot))Apply(&app,Kind::Accessory,app.CurrentFrame(),slot);
        if(app.SelectedModel()){
            morph_curve::Evaluate(app.SelectedModel(),app.CurrentFrame());
            bone_scale::Evaluate(app.SelectedModel(),app.CurrentFrame());
            bone_curve::Evaluate(app.SelectedModel(),app.CurrentFrame());
        }
    }
    InvalidateRect(app.MainWindow(),nullptr,FALSE);
}
// The frame-apply chain needs the renderer and the model's display and bone
// tables, so a caller without a live main window (the background regression)
// must not run it.
void RefreshMain(MMDApp& app) {
    if (!IsWindow(app.MainWindow())) return;
    Refresh(app);
#if !MMD_ORIGINAL_PROFILE
    if (app.CurveDC()) SelectionReeval(&app);
#endif
}
bool CommonCurveHistory(MMDApp& app) {
#if !MMD_ORIGINAL_PROFILE
    return plugins::BoundNativePoseHistory(&app)!=nullptr||plugins::NativeHistory(&app)!=nullptr;
#else
    (void)app;return false;
#endif
}
void BindCommonCurveHistory(curve_editor::Session& session,MMDApp* app){
#if !MMD_ORIGINAL_PROFILE
    auto* bound=plugins::BoundNativePoseHistory(app);
    auto* history=bound?bound:plugins::NativeHistory(app);
    if(!history)return;
    const bool ordinary=!bound;
    const auto binding=bound?plugins::BoundNativePoseGeneration(app):0;
    const auto current=[app,history,binding,ordinary]{
        if(!IsWindow(app->MainWindow()))return false;
        return ordinary?(!plugins::BoundNativePoseHistory(app)&&plugins::NativeHistory(app)==history)
                       :(plugins::BoundNativePoseGeneration(app)==binding&&plugins::BoundNativePoseHistory(app)==history);
    };
    session.history.query=[app,history,current](curve_editor::HistoryState& out,std::wstring& error){
        if(!current()){error=Text(app->EnglishUI(),L"共通履歴の接続が変更されました。カーブウィンドウを開き直してください。",L"The history binding changed. Reopen the curve window.",L"共同历史绑定已改变，请重新打开曲线窗口。");return false;}
        std::uint64_t revision=0;
        if(history->Revision(revision)!=MMS_OK){error=Text(app->EnglishUI(),L"共通履歴を一時的に利用できません。",L"The shared history is temporarily unavailable.",L"共同历史暂不可用。");return false;}
        out={revision,history->UndoCount()!=0,history->RedoCount()!=0};return true;
    };
    session.history.traverse=[app,history,current,ordinary](bool redo,std::wstring& error){
        if(!current()){error=Text(app->EnglishUI(),L"共通履歴の接続が変更されました。カーブウィンドウを開き直してください。",L"The history binding changed. Reopen the curve window.",L"共同历史绑定已改变，请重新打开曲线窗口。");return false;}
        MmsResult result=MMS_OK;
        if(!ordinary)result=plugins::RunBoundObjectHistory(*app,*history,redo);
        else {
            result=plugins::CheckOrdinarySharedTraversal(*app,*history,redo);
            if(result==MMS_OK&&!plugins::TryOrdinaryLegacySceneHistory(app,redo))result=MMS_E_NOT_READY;
        }
        if(result!=MMS_OK){
            runtime_log::Trace("PLUGIN_ABI curve history refused redo=%d result=%d",int(redo),result);
            error=Text(app->EnglishUI(),L"現在、共通履歴を操作できません。",L"Shared history is currently busy.",L"当前无法执行共同历史操作。");return false;
        }
        return true;
    };
#else
    (void)session;(void)app;
#endif
}
// Transport changes are navigation, but still must respect scene publication,
// save and modal operation locks while those operations dispatch messages.
bool TransportReady(MMDApp& app){
#if !MMD_ORIGINAL_PROFILE
    if(plugins::InCallback()||plugins::NativeObjectOperationActive(&app)||plugins::NativeObjectUiPending(&app))return false;
    if(auto* history=plugins::BoundNativePoseHistory(&app)?plugins::BoundNativePoseHistory(&app):plugins::NativeHistory(&app))
        if(history->CheckNativeNavigation()!=MMS_OK)return false;
#endif
    return IsWindow(app.MainWindow())&&IsWindowEnabled(app.MainWindow())&&
        GetWindowThreadProcessId(app.MainWindow(),nullptr)==GetCurrentThreadId()&&
        !bake::UiLocked()&&!SceneSaveBlocksEdits()&&!app.SceneMutationInProgress()&&
        !app.FrameStepPlayback()&&!app.state.recordPlaybackStartPending&&
        !app.FrameRangeDialog()&&!app.state.frameCopyDialog&&!app.RecordingWindow()&&
        !app.GravitySettingDialog()&&!app.GroundShadowColorDialog()&&!app.AccessoryOrderArray()&&
        !app.state.accessoryEditDialogOpen&&!app.state.edgeThicknessDialog;
}
void SeekMain(MMDApp& app,int frame){
    if(!TransportReady(app))return;
    app.CurrentFrame()=std::clamp(frame,0,frame_limits::maximum);
    Refresh(app);
    // RefreshAfterFrameApply updates the timeline and pose, but does not echo
    // the current-frame field or the viewport's selected-object readouts.
    const auto text=std::to_wstring(app.CurrentFrame());
    SetDlgItemTextW(app.MainWindow(),panel::kCurrentFrameEdit,text.c_str());
    if(app.Renderer())PostViewRefresh(&app);
}
// Use the same playback command as the main window, including audio/physics.
void BindTransport(curve_editor::Session& session,MMDApp* app){
    session.theme.enabled=true;
    session.theme.text=RGB(app->UiTextRed(),app->UiTextGreen(),app->UiTextBlue());
    for(int i=0;i<35;++i)session.theme.colors[i]=app->ThemeColorAt(i);
    session.currentFrame=[app]{return app->PlaybackActive()?double(app->PlaybackCursorSeconds())*30.0:double(app->CurrentFrame());};
    session.isPlaying=[app]{return IsWindow(app->MainWindow())&&app->PlaybackActive()!=0;};
    session.setPlaying=[app](bool playing){
        if(!TransportReady(*app)||playing==(app->PlaybackActive()!=0))return;
        const int frame=std::max(0,int(std::lround(double(app->PlaybackCursorSeconds())*30.0)));
        const auto startsAtCurrent=app->PlaybackStartsAtCurrentFrame();
        if(playing)app->PlaybackStartsAtCurrentFrame()=1;
        SendMessageW(app->MainWindow(),WM_COMMAND,MAKEWPARAM(panel::kPlayButton,BN_CLICKED),reinterpret_cast<LPARAM>(GetDlgItem(app->MainWindow(),panel::kPlayButton)));
        app->PlaybackStartsAtCurrentFrame()=startsAtCurrent;
        if(!playing)SeekMain(*app,frame);
    };
    const auto seek=session.seek;
    const auto stop=session.setPlaying;
    session.seek=[app,seek,stop](int frame){
        if(!TransportReady(*app))return;
        if(app->PlaybackActive())stop(false);
        if(app->PlaybackActive())return;
        if(seek)seek(std::clamp(frame,0,mikumikustudio::frame_limits::maximum));
    };
}
std::uint8_t& SelectionFlag(mdl::BoneKey& key){return key.allocated;}
std::uint8_t& SelectionFlag(mdl::MorphKey& key){return key.allocated;}
std::uint8_t& SelectionFlag(mdl::DisplayKey& key){return key.allocated;}
template<class Key> std::uint8_t& SelectionFlag(Key& key){return key.selected;}
template<class Key>
std::vector<int> NativeSelection(Key* keys,std::size_t capacity,std::size_t root,const std::vector<int>* selected){
    std::vector<int> frames;std::vector<std::size_t> chain;
    if(!keys||root>=capacity)return frames;
    std::size_t slot=root;
    for(std::size_t visited=0;visited<capacity;++visited){
        if(selected)chain.push_back(slot);
        else if(SelectionFlag(keys[slot]))frames.push_back(int(keys[slot].frame));
        if(!keys[slot].next)break;
        const auto next=std::size_t(keys[slot].next);
        if(next>=capacity||keys[next].frame<=keys[slot].frame||visited+1==capacity)return {};
        slot=next;
    }
    if(selected){
        curve_editor::FrameSelectionCursor wanted(*selected);
        for(auto index:chain)SelectionFlag(keys[index])=wanted.Contains(int(keys[index].frame));
    }
    for(auto index:chain){auto& key=keys[index];
        if(SelectionFlag(key))frames.push_back(int(key.frame));
    }
    return frames;
}
template<class Callback>
void BindSelection(curve_editor::Source& source,MMDApp* app,Callback callback){
    source.readKeySelection=[callback](const std::string& channel){return callback(channel,nullptr);};
    source.writeKeySelection=[app,callback](const std::string& channel,const std::vector<int>& frames){
        if(app->PlaybackActive())return;
        if(callback(channel,nullptr)==frames)return;
        callback(channel,&frames);
        plugins::NotifyTimelineSelectionChanged(app);
        // This updates selected keys, not a native timeline drag. Arming
        // TimelineSelectionChanged here makes viewport mouse moves re-seek
        // the model and discard manually edited bone rotation/translation.
        if(app->Renderer()){SelectionReeval(app);PanelPaint(app);}
        InvalidateRect(app->MainWindow(),nullptr,FALSE);
    };
}
std::wstring Wide(const std::string&text){
    int n=MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),nullptr,0);std::wstring out(n,0);
    if(n)MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),out.data(),n);return out;
}
bool Motion(MMDApp&app,Kind kind,int slot,HWND owner,bool save,const std::vector<curve_editor::Channel>*supplied,std::wstring&error){
    const auto main = app.MainWindow();
    const auto generation = app.SceneGeneration();
    const auto revision = app.SceneRevision();
    const auto editorSession = curve_editor::CaptureWindowSession(owner);
    const bool ownedEditor = !editorSession.expired();
    const auto accessory = kind==Kind::Accessory ? app.AccessorySlot(slot) : nullptr;
    const auto language = app.EnglishUI();
#if !MMD_ORIGINAL_PROFILE
    auto* const boundHistory = plugins::BoundNativePoseHistory(&app);
    const auto history = boundHistory ? boundHistory : plugins::NativeHistory(&app);
    const auto historyGeneration = boundHistory ? plugins::BoundNativePoseGeneration(&app) : 0;
    std::uint64_t historyRevision=0;
    if(history&&history->Revision(historyRevision)!=MMS_OK)return false;
#endif
    std::vector<curve_editor::Channel> channels;
    if(supplied)channels=*supplied;else if(!Read(app,kind,slot,channels,error))return false;
    wchar_t path[32768]{};OPENFILENAMEW dialog{sizeof(dialog)};dialog.hwndOwner=owner;
    dialog.lpstrFilter=L"VMD (*.vmd)\0*.vmd\0\0";dialog.lpstrFile=path;dialog.nMaxFile=32768;dialog.lpstrDefExt=L"vmd";
    std::wstring title=Title(app,kind)+L" · "+Text(app.EnglishUI(),save?L"VMD 保存":L"VMD 読込",save?L"Export VMD":L"Read VMD",save?L"导出 VMD":L"读取 VMD");
    if(kind==Kind::Accessory&&app.AccessorySlot(slot))title+=L" · "+text_encoding::Display(app.AccessorySlot(slot)->name);
    dialog.lpstrTitle=title.c_str();dialog.Flags=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    if(!(save?GetUiSaveFileNameW(&dialog):GetUiOpenFileNameW(&dialog)))return false;
    // File pickers run nested message loops. Reset/close can retire the editor,
    // replace an accessory or create a new scene before they return.
    if((ownedEditor&&!curve_editor::IsWindowSessionCurrent(owner,editorSession))||!IsWindow(owner)||!IsWindow(main))return false;
    if(app.SceneGeneration()!=generation||app.SceneRevision()!=revision||(kind==Kind::Accessory&&app.AccessorySlot(slot)!=accessory)||
#if !MMD_ORIGINAL_PROFILE
       (boundHistory ? (plugins::BoundNativePoseHistory(&app)!=history||plugins::BoundNativePoseGeneration(&app)!=historyGeneration)
                     : (plugins::BoundNativePoseHistory(&app)!=nullptr||plugins::NativeHistory(&app)!=history))||
#endif
       !TransportReady(app)||app.PlaybackActive()){
        error=Text(language,L"読み込み元が変更されました。カーブウィンドウを開き直してください。",
            L"The source changed. Reopen the curve window.",L"来源已改变，请重新打开曲线窗口。");
        return false;
    }
#if !MMD_ORIGINAL_PROFILE
    std::uint64_t currentRevision=0;
    if(history&&(history->Revision(currentRevision)!=MMS_OK||currentRevision!=historyRevision)){
        error=Text(language,L"履歴が変更されました。もう一度実行してください。",
            L"The history changed. Retry the operation.",L"历史已改变，请重试操作。");
        return false;
    }
#endif
    curve_motion::Motion motion;motion.kind=static_cast<curve_motion::Kind>(kind);std::string detail;
    if(save){
        std::vector<curve_editor::Channel> prepared;
        if(!PrepareMotionChannels(channels,prepared,error))return false;
        motion=curve_motion::CaptureChannels(static_cast<curve_motion::Kind>(kind),prepared);
        if(!curve_motion::Save(path,motion,detail)){error=Wide(detail);return false;}return true;
    }
    if(!curve_motion::Load(path,motion.kind,motion,detail)){error=Wide(detail);return false;}
    // Read into the explicit source, never infer the recipient from VMD names.
    // Matching channels replace this source's tracks; other channels survive.
    bool matched=false;
    for(const auto& c:channels)if(std::any_of(motion.tracks.begin(),motion.tracks.end(),[&](const auto& t){return t.id==c.id;}))matched=true;
    if(!curve_motion::RestoreChannels(motion,channels,detail)){error=Wide(detail);return false;}
    for(auto&c:channels){
        if(std::none_of(motion.tracks.begin(),motion.tracks.end(),[&](const auto& t){return t.id==c.id;}))continue;
        if(c.track.keys.empty())continue;
        if(c.track.keys.front().frame>0){auto base=c.track.keys.front();base.frame=0;c.track.keys.insert(c.track.keys.begin(),base);
            if(!c.nativeControls.empty()){
                const auto rootControls=c.nativeControls.front();c.nativeControls.insert(c.nativeControls.begin(),rootControls);
                // This new constant prefix is a real interval. Original root
                // bytes may use the unused 128..255 range; keep those at the
                // new unused root and give the prefix legal diagonal timing.
                c.nativeControls[1]={20,20,107,107};
                auto& a=c.track.keys[0];auto& b=c.track.keys[1];
                a.outWeight=20.0/127.0;b.inWeight=1.0-107.0/127.0;a.outSlope=b.inSlope=0;
                b.interpolation=animation_curve::Interpolation::Bezier;
            }
            if(!c.controlGeometry.empty()){
                c.controlGeometry.insert(c.controlGeometry.begin(),std::array<double,4>{});
                for(std::size_t end=1;end<c.track.keys.size();++end){const auto& a=c.track.keys[end-1];const auto& b=c.track.keys[end];
                    c.controlGeometry[end]={a.outWeight,a.outSlope,b.inWeight,b.inSlope};}
            }
        }
        if(kind==Kind::Camera&&!c.nativeControls.empty())InstallImportedCameraTiming(c);
    }
    if(!matched){error=Text(app.EnglishUI(),L"一致するトラックがありません。",L"No matching tracks.",L"没有可匹配的轨道。");return false;}
    if(!Write(app,kind,slot,channels,error))return false;
    if(!CommonCurveHistory(app))Refresh(app);return true;
}
// ---------------------------------------------------------------------------
// Expression (morph) sources.
//
// Every expression of the model's four user panels becomes one channel, and
// Channel::group is the panel minus one, so the editor's same-group,
// four-group and free comparison modes work on the data as it already is.  A
// panel-0 morph is a system morph: the timeline hides it and the editor must
// not offer it either, so it stays out of the list altogether.
// ---------------------------------------------------------------------------
constexpr int kMorphComboIds[kMorphLaneCount] = {
    panel::kMorphCombo0,panel::kMorphCombo1,panel::kMorphCombo2,panel::kMorphCombo3};
// The four selectors' left-hand "previous" arrows, at 507/512/517/522.  The
// expression band places each selector 16 px right of its own arrow (618
// against 602), and nothing else moves those arrows.
constexpr int kMorphPrevArrowIds[kMorphLaneCount] = {507,512,517,522};
constexpr int kMorphNextArrowIds[kMorphLaneCount] = {508,513,518,523};
constexpr int kMorphSliderIds[kMorphLaneCount] = {
    panel::kMorphSlider0,panel::kMorphSlider1,panel::kMorphSlider2,panel::kMorphSlider3};
constexpr int kMorphComboArrowOffset = 16;
constexpr int kMorphLauncherWidth = 22;
constexpr int kMorphLauncherHeight = 22;
// The selector keeps the rest of its original 92 px.
constexpr int kMorphComboNarrowWidth = 92 - kMorphLauncherWidth;
// The height the option band itself passes for all four selectors.  It is
// repeated here instead of reading it back, because a drop-down list's own
// rectangle is not the geometry the band asked for: only the band's number
// leaves the drop-down exactly as it was.
constexpr int kMorphComboHeight = 500;

// Measure the popup when it opens, after any project, font or list change.
void FitNameDropDown(HWND combo){
    if(!combo)return;
    HDC dc=GetDC(combo);
    if(!dc)return;
    const auto font=reinterpret_cast<HFONT>(SendMessageW(combo,WM_GETFONT,0,0));
    HGDIOBJ previous=font?SelectObject(dc,font):nullptr;
    int textWidth=0;
    const int count=static_cast<int>(SendMessageW(combo,CB_GETCOUNT,0,0));
    for(int row=0;row<count;++row){
        const LRESULT length=SendMessageW(combo,CB_GETLBTEXTLEN,row,0);
        if(length==CB_ERR||length<0)continue;
        std::vector<wchar_t> text(static_cast<std::size_t>(length)+1);
        if(SendMessageW(combo,CB_GETLBTEXT,row,reinterpret_cast<LPARAM>(text.data()))==CB_ERR)continue;
        SIZE size{};
        if(GetTextExtentPoint32W(dc,text.data(),static_cast<int>(length),&size))
            textWidth=std::max(textWidth,static_cast<int>(size.cx));
    }
    if(previous&&previous!=HGDI_ERROR)SelectObject(dc,previous);
    ReleaseDC(combo,dc);
    RECT rect{};GetWindowRect(combo,&rect);
    int width=std::max(static_cast<int>(rect.right-rect.left),
                       textWidth+GetSystemMetrics(SM_CXVSCROLL)+24);
    MONITORINFO monitor{sizeof(MONITORINFO)};
    if(GetMonitorInfoW(MonitorFromWindow(combo,MONITOR_DEFAULTTONEAREST),&monitor))
        width=std::min(width,static_cast<int>(monitor.rcWork.right-monitor.rcWork.left)-16);
    SendMessageW(combo,CB_SETDROPPEDWIDTH,width,0);
    // Win32 resets CB_SETITEMHEIGHT(-1) on CB_SETDROPPEDWIDTH.
    ui::ReapplyComboCollapsedHeight(combo);
}
// One key of one INI beside the executable.  Only the values 1..3 are stored;
// anything else reads back as the same-group default.
constexpr wchar_t kSettingsSection[] = L"CurveEditor";
constexpr wchar_t kSettingsKey[] = L"MorphComparison";

// The morph table digest, with the same coverage the backend's own fingerprint
// uses: the count, every twenty-byte name, the panel and the type.  A model
// reloaded in place keeps the pointers and the count, so only this catches it.
std::uint64_t MorphTableDigest(const mdl::ModelRecord& record){
    std::uint64_t hash=1469598103934665603ull;
    const auto feed=[&hash](const void* bytes,std::size_t size){
        const auto* data=static_cast<const std::uint8_t*>(bytes);
        for(std::size_t index=0;index<size;++index){hash^=data[index];hash*=1099511628211ull;}
    };
    feed(&record.morphCount,sizeof(record.morphCount));
    const mdl::MorphRecord* morphs=record.morphs;
    if(morphs==nullptr)return hash;
    for(std::uint32_t index=0;index<record.morphCount;++index){
        feed(morphs[index].name,sizeof(morphs[index].name));
        feed(&morphs[index].panel,sizeof(morphs[index].panel));
        feed(&morphs[index].type,sizeof(morphs[index].type));
    }
    return hash;
}

bool ModelPresent(const MMDApp& app,const unsigned char* model){
    if(model==nullptr)return false;
    for(int slot=0;slot<kModelSlotCount;++slot)if(app.ModelSlot(slot)==model)return true;
    return false;
}

// Live and every captured field still equal.  The slot lookup runs first, so a
// caller that gets true may dereference the model safely; a recycled address
// passes the lookup and then fails on the table, bone or path comparison.
bool IdentityMatches(const MMDApp& app,const MorphModelIdentity& identity){
    if(identity.model==nullptr||!ModelPresent(app,identity.model))return false;
    const mdl::ModelRecord& record=*mdl::Mdl(identity.model);
    const bool samePool=identity.keyPoolIdentity
        ?identity.keyPoolIdentity==mdl::MorphKeyPoolIdentity(record.morphKeys)
        :identity.keys==record.morphKeys;
    if(identity.morphs!=record.morphs||!samePool||
       identity.morphCount!=record.morphCount)return false;
    if(identity.bones!=record.boneTable||identity.boneCount!=record.boneCount)return false;
    if(std::memcmp(identity.path,record.path,sizeof(record.path))!=0)return false;
    return identity.digest==MorphTableDigest(record);
}

// What a source reports when the object it captured is no longer the one it may
// touch.  A model at a recycled address is a different case from a deleted one,
// and a model that is merely no longer selected is a third; all are
// three-language.
std::wstring ModelGoneMessage(MMDApp& app,const MorphModelIdentity& identity){
    if(!ModelPresent(app,identity.model))
        return Text(app.EnglishUI(),L"モデルが読み込まれていません。",L"The model is no longer loaded.",L"模型已被移除。");
    if(!IdentityMatches(app,identity))
        return Text(app.EnglishUI(),L"モデルが読み込み直されました。",L"The model has been reloaded or replaced.",L"模型已被重新加载或替换。");
    return Text(app.EnglishUI(),L"選択中のモデルが変わりました。",L"The selected model has changed.",L"当前选中的模型已改变。");
}

std::wstring MorphTitle(unsigned language,const MorphModelIdentity& identity){
    const std::wstring tail=Text(language,L"表情カーブ",L"Expression curves",L"表情曲线");
    if(identity.model==nullptr||identity.morphs==nullptr)return tail;
    return text_encoding::ModelLabel(*mdl::Mdl(identity.model),UiUsesEnglishNames(static_cast<unsigned char>(language)))+L" · "+tail;
}

std::wstring MorphCaption(unsigned language,int lane){
    return std::wstring(morph_curve::PanelLabel(static_cast<std::uint8_t>(lane+1),language))+L" · "+
        Text(language,L"表情カーブを開く",L"Open expression curve",L"打开表情曲线");
}

// The four launchers are the four expression panels: lane i is morph_curve's
// group i, and the model keeps the four selectors in selectedMorphs[0..3].
static_assert(kMorphLaneCount==4,"the four expression lanes are the four morph panels");

// A lane is usable only when that panel's selector currently names a morph of
// that very panel.  "The panel holds some morph" is not enough: the launcher
// opens the editor on the selector's current morph, so a stale selection or one
// that belongs to another panel has nothing to open and must not be clickable.
unsigned MorphLaneMask(MMDApp& app){
    unsigned mask=0;
    for(int lane=0;lane<kMorphLaneCount;++lane)
        if(!MorphLaneInitial(app,lane).empty())mask|=1u<<lane;
    return mask;
}

bool SameCurveKey(const animation_curve::Key& left,const animation_curve::Key& right){
    return left.frame==right.frame&&left.value==right.value&&left.inSlope==right.inSlope&&
        left.outSlope==right.outSlope&&left.inWeight==right.inWeight&&left.outWeight==right.outWeight&&
        left.interpolation==right.interpolation&&left.tangent==right.tangent;
}

bool SameCurve(const animation_curve::Track& left,const animation_curve::Track& right){
    if(left.discrete!=right.discrete||left.keys.size()!=right.keys.size())return false;
    for(std::size_t index=0;index<left.keys.size();++index)
        if(!SameCurveKey(left.keys[index],right.keys[index]))return false;
    return true;
}


struct MorphSourceState{MorphModelIdentity identity;std::vector<curve_editor::Channel> baseline;};

void ShowMorphControls(MMDApp* app){
    HWND hwnd=app->MainWindow();
    if(hwnd==nullptr)return;
    // The expression band is a model-mode band: it collapses with the camera
    // panels, and its own expand toggle is optflag[5] (the same flag the
    // 504..528 visibility group in PostModelReload2 uses).
    const bool visible=app->state.optflag[0]==0&&app->state.optflag[5]!=0;
    const unsigned mask=visible?MorphLaneMask(*app):0u;
    for(int lane=0;lane<kMorphLaneCount;++lane){
        HWND button=GetDlgItem(hwnd,kMorphCurveLane[lane]);
        if(button==nullptr)continue;
        if(!visible){ShowWindow(button,SW_HIDE);continue;}
        ShowWindow(button,SW_SHOWNA);
        EnableWindow(button,(mask&(1u<<lane))!=0);
    }
}
#if !MMD_ORIGINAL_PROFILE
// Windows can deliver a wheel directly to the focused selector. A selection
// change can replace a single slider's target or the entire model panel.
constexpr int kPanelComboIds[] = {
    panel::kInterpCurveCombo,panel::kRegisterScopeCombo,panel::kMainComboModel,panel::kIkChainCombo,
    panel::kMainComboNormal,panel::kBoneRegisterCombo,panel::kAccessoryCombo,
    panel::kMainComboGround,panel::kAttachBoneCombo};
void BindPanelSelector(HWND child,int id){
    if(!child)return;
    if(std::find(std::begin(kPanelComboIds),std::end(kPanelComboIds),id)==std::end(kPanelComboIds)&&
       std::find(std::begin(kMorphComboIds),std::end(kMorphComboIds),id)==std::end(kMorphComboIds))return;
    wchar_t type[32]{};
    if(GetClassNameW(child,type,ARRAYSIZE(type))&&_wcsicmp(type,L"ComboBox")==0)
        ui::GuardTrackbarSelector(child);
}
#endif
LRESULT CALLBACK Parent(HWND hwnd,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR,DWORD_PTR data){
    auto*app=reinterpret_cast<MMDApp*>(data);
    if(msg==WM_MOUSEWHEEL){
        // Buttons forward wheel input to their parent. Keep the selector's
        // native wheel behavior over the curve launcher that shares its row.
        // Modified wheel messages are ignored by combos and sent back here.
        const POINT point{static_cast<short>(LOWORD(lp)),static_cast<short>(HIWORD(lp))};
        for(int lane=0;lane<kMorphLaneCount;++lane){
            HWND button=GetDlgItem(hwnd,kMorphCurveLane[lane]);RECT rect{};
            if(!button||(GetWindowLongPtrW(button,GWL_STYLE)&WS_VISIBLE)==0||
               !GetWindowRect(button,&rect)||!PtInRect(&rect,point))continue;
            HWND combo=GetDlgItem(hwnd,kMorphComboIds[lane]);
            if(IsWindowEnabled(hwnd)&&IsWindowEnabled(button)&&IsWindowEnabled(combo)&&
               app->state.optflag[0]==0&&app->state.optflag[5]!=0&&
               (LOWORD(wp)&(MK_CONTROL|MK_SHIFT))==0&&
               static_cast<short>(HIWORD(wp))!=0&&SendMessageW(combo,CB_GETCOUNT,0,0)>0)
                SendMessageW(combo,WM_MOUSEWHEEL,wp,lp);
            return 0;
        }
    }
    if(msg==WM_COMMAND&&HIWORD(wp)==CBN_DROPDOWN){
        const int id=LOWORD(wp);
        if(id==436||id==443||id==449||id==450||id==471||id==474||id==475||
           std::find(std::begin(kMorphComboIds),std::end(kMorphComboIds),id)!=std::end(kMorphComboIds))
            FitNameDropDown(reinterpret_cast<HWND>(lp));
    }
#if !MMD_ORIGINAL_PROFILE
    if(msg==WM_PARENTNOTIFY && LOWORD(wp)==WM_CREATE){
        BindPanelSelector(reinterpret_cast<HWND>(lp),HIWORD(wp));
        BindInterpolationControl(*app,reinterpret_cast<HWND>(lp),HIWORD(wp),true);
    }
    if(InterpolationPanelMessage(*app,msg,wp,lp))return 0;
#endif
    if(msg==WM_COMMAND&&LOWORD(wp)==curve_editor::kAccessoryCurve){Open(app);return 0;}
    if(msg==WM_COMMAND&&LOWORD(wp)==curve_editor::kInterpolationCurve){OpenInterpolation(app);return 0;}
    if(msg==WM_COMMAND){for(int lane=0;lane<kMorphLaneCount;++lane)
        if(LOWORD(wp)==kMorphCurveLane[lane]){OpenMorph(app,lane);return 0;}}
    if(msg==WM_COMMAND&&LOWORD(wp)==curve_editor::kAccessoryMotionMenu){
        if(app->CameraMode()==0)return 0;
        std::wstring error;const int slot=app->SelectedAccessorySlot();
        if(app->AccessorySlot(slot))Motion(*app,Kind::Accessory,slot,hwnd,false,nullptr,error);
        else error=Text(app->EnglishUI(),L"アクセサリを選択してください。",L"Select an accessory first.",L"请先选择附件。");
        if(!error.empty())MessageBoxW(hwnd,error.c_str(),L"VMD",MB_OK|MB_ICONWARNING);return 0;
    }
    if(msg==WM_INITMENUPOPUP){Localize(app);EnableMenuItem(GetMenu(hwnd),curve_editor::kAccessoryMotionMenu,MF_BYCOMMAND|(app->CameraMode()!=0&&app->AccessorySlot(app->SelectedAccessorySlot())?MF_ENABLED:MF_GRAYED));}
    if(msg==WM_DRAWITEM){auto*d=reinterpret_cast<DRAWITEMSTRUCT*>(lp);
        if(d){bool launcher=d->CtlID==curve_editor::kAccessoryCurve||d->CtlID==curve_editor::kInterpolationCurve;
            for(int lane=0;lane<kMorphLaneCount&&!launcher;++lane)launcher=d->CtlID==kMorphCurveLane[lane];
            if(launcher){curve_editor::DrawLauncher(d->hDC,d->rcItem.left,d->rcItem.top,d->rcItem.right-d->rcItem.left,d->rcItem.bottom-d->rcItem.top,
                (d->itemState&ODS_SELECTED)!=0,(d->itemState&ODS_DISABLED)!=0,(d->itemState&ODS_FOCUS)!=0);return TRUE;}
        }
    }
    if(msg==WM_NCDESTROY){
#if !MMD_ORIGINAL_PROFILE
        interpolation_ui::Forget(app);
        interpolationEditors.erase(app);
#endif
        Reset(app);RemoveWindowSubclass(hwnd,Parent,curve_editor::kAccessoryCurve);
    }
    return DefSubclassProc(hwnd,msg,wp,lp);
}
}
static void OpenScene(MMDApp*app,bool visible,const std::string&cameraChannel){
    if(!app)return;
    curve_editor::Session session;session.id="mms.scene";session.language=app->EnglishUI();
    BindCommonCurveHistory(session,app);
    session.currentFrame=[app]{return double(app->CurrentFrame());};
    session.seek=[app](int f){SeekMain(*app,f);};
    auto append=[&](Kind kind,int slot){
        auto*identity=kind==Kind::Accessory?app->AccessorySlot(slot):nullptr;
        curve_editor::Source source;source.id=std::to_string(int(kind))+"/"+std::to_string(slot);source.label=Title(*app,kind);
        source.externalHistory=bool(session.history.query);
        source.linkAdjacentControls=[app]{return LinkAdjacent(*app);};
        if(identity)source.label+=L" · "+text_encoding::Display(identity->name);
        const auto historyCurrent=session.history.query;
#if !MMD_ORIGINAL_PROFILE
        const MmsId stableAccessory=historyCurrent&&identity?plugins::SceneObjectIdentity(identity).id:MmsId{};
#endif
        auto alive=[app,slot,kind,identity,historyCurrent
#if !MMD_ORIGINAL_PROFILE
            ,stableAccessory
#endif
        ]{
            if(!IsWindow(app->MainWindow())||(kind==Kind::Accessory&&app->AccessorySlot(slot)!=identity))return false;
            if(CommonCurveHistory(*app)!=bool(historyCurrent))return false;
#if !MMD_ORIGINAL_PROFILE
            if(historyCurrent&&identity&&!plugins::SceneObjectPresent(identity,stableAccessory))return false;
#endif
            if(historyCurrent){curve_editor::HistoryState state;std::wstring error;if(!historyCurrent(state,error))return false;}
            return true;
        };
        BindSelection(source,app,[app,kind,slot,alive](const std::string&,const std::vector<int>* frames)->std::vector<int>{
            if(!alive())return {};
            switch(kind){
            case Kind::Camera:return NativeSelection(app->CameraKeys(), mdl::KeyPoolCapacity(app->CameraKeys()),0,frames);
            case Kind::Light:return NativeSelection(app->LightKeys(), mdl::KeyPoolCapacity(app->LightKeys()),0,frames);
            case Kind::Shadow:return NativeSelection(app->ShadowKeys(), mdl::KeyPoolCapacity(app->ShadowKeys()),0,frames);
            case Kind::Gravity:return NativeSelection(app->GravityKeys(), mdl::KeyPoolCapacity(app->GravityKeys()),0,frames);
            default:return NativeSelection(app->AccessoryKeys(slot), mdl::KeyPoolCapacity(app->AccessoryKeys(slot)),0,frames);
            }
        });
        source.localizedLabel=[app,kind,slot,alive](unsigned language){
            auto label=Title(language,kind);
            if(kind==Kind::Accessory&&alive())label+=L" · "+text_encoding::Display(app->AccessorySlot(slot)->name);
            return label;
        };
        source.read=[app,kind,slot,alive](auto&channels,auto&error){
            if(!alive()){error=L"The source has been removed.";return false;}
            if(!Read(*app,kind,slot,channels,error))return false;
            std::wstring object=Title(*app,kind);
            if(kind==Kind::Accessory)object+=L" · "+text_encoding::Display(app->AccessorySlot(slot)->name);
            for(auto&channel:channels){
                const std::string category=channel.id=="x"||channel.id=="y"||channel.id=="z"?"position":
                    channel.id=="rx"||channel.id=="ry"||channel.id=="rz"?"rotation":channel.id=="scale"?"scale":"parameters";
                const auto label=category=="position"?(kind==Kind::Light||kind==Kind::Gravity?Text(app->EnglishUI(),L"方向",L"Direction",L"方向"):Text(app->EnglishUI(),L"移動",L"Position",L"位移")):
                    category=="rotation"?Text(app->EnglishUI(),L"回転",L"Rotation",L"旋转"):
                    category=="scale"?Text(app->EnglishUI(),L"拡大",L"Scale",L"缩放"):Text(app->EnglishUI(),L"パラメータ",L"Parameters",L"参数");
                channel.collections={{"object",object},{category,label}};
            }
            return true;};
        source.apply=[app,kind,slot,alive](const auto&channels,auto&error){
            if(!alive()){error=L"The source has been removed.";return false;}
            if(!IsWindowEnabled(app->MainWindow())){error=Text(app->EnglishUI(),L"処理の終了を待ってください。",L"Wait for the active operation to finish.",L"请等待当前操作完成。");return false;}
            if(!Write(*app,kind,slot,channels,error))return false;
            if(!CommonCurveHistory(*app))Refresh(*app);return true;};
        source.subdivide=[alive](auto&channels,std::size_t channel,int frame,std::size_t&index,std::wstring&error){
            if(!alive()){error=L"The source has been removed.";return false;}
            return InsertPreservingShape(channels,channel,frame,index,error);
        };
        if(kind==Kind::Camera)source.initialMainChannel=cameraChannel;
        source.readMotion=[app,kind,slot,alive](void*owner,std::wstring&error){return alive()&&Motion(*app,kind,slot,static_cast<HWND>(owner),false,nullptr,error);};
        source.writeMotion=[app,kind,slot,alive](void*owner,const auto&channels,std::wstring&error){return alive()&&Motion(*app,kind,slot,static_cast<HWND>(owner),true,&channels,error);};
        if(kind==Kind::Accessory&&slot==app->SelectedAccessorySlot())session.initialSource=session.sources.size();
        session.sources.push_back(std::move(source));
    };
    for(auto k:{Kind::Camera,Kind::Light,Kind::Shadow,Kind::Gravity})append(k,0);
    for(int i=0;i<255;++i)if(app->AccessorySlot(i))append(Kind::Accessory,i);
    if(!cameraChannel.empty())session.initialSource=0;
    BindTransport(session,app);curve_editor::Open(app->Hwnd(),std::move(session),visible);
}
void Open(MMDApp*app,bool visible){OpenScene(app,visible,{});}
bool ReadMorphChannels(MMDApp&app,std::vector<curve_editor::Channel>&out,std::wstring&error){
    out.clear();
    const unsigned language=app.EnglishUI();
    if(app.SelectedModel()==nullptr){
        error=Text(language,L"モデルが読み込まれていません。",L"No model is loaded.",L"没有加载模型。");
        return false;
    }
    const auto infos=morph_curve::Enumerate(app,language);
    std::vector<int> indices;
    for(const auto&info:infos)if(morph_curve::PanelGroup(info.panel)>=0)indices.push_back(info.index);
    std::vector<animation_curve::Track> tracks;
#if !MMD_ORIGINAL_PROFILE
    if(CommonCurveHistory(app)){
        if(!morph_curve::ReadManyDetached(app,indices,tracks,error))return false;
    }else
#endif
    if(!morph_curve::ReadMany(app,indices,tracks,error))return false;
    std::size_t next=0;
    for(const auto&info:infos){
        const int group=morph_curve::PanelGroup(info.panel);
        // A system morph (panel 0) belongs to no comparison group.  The four
        // timeline panels hide it and the editor must not offer it either, so
        // it never becomes a channel.
        if(group<0)continue;
        auto& track=tracks[next++];
        curve_editor::Channel channel;
        channel.id=info.id;
        channel.label=info.label;
        channel.base=track.keys.empty()?0.0:track.keys.front().value;
        channel.minimum=0.0;channel.maximum=1.0;
        channel.selected=true;
        channel.group=group;
        channel.track=std::move(track);
        out.push_back(std::move(channel));
    }
    if(out.empty()){
        error=Text(language,L"編集できる表情がありません。",L"This model has no expression to edit.",L"该模型没有可编辑的表情。");
        return false;
    }
    return true;
}
std::vector<animation_curve::NamedTrack> ChangedMorphTracks(
    const std::vector<curve_editor::Channel>&next,
    const std::vector<curve_editor::Channel>&baseline){
    std::vector<animation_curve::NamedTrack> changed;
    for(std::size_t index=0;index<next.size();++index){
        if(index<baseline.size()&&baseline[index].id==next[index].id&&SameCurve(baseline[index].track,next[index].track))continue;
        changed.push_back({next[index].id,next[index].track});
    }
    return changed;
}
MorphModelIdentity MorphIdentityOf(const MMDApp&app,unsigned char*model){
    MorphModelIdentity identity;
    // An unknown model yields the all-zero identity, which matches nothing.
    if(model==nullptr||!ModelPresent(app,model))return identity;
    const mdl::ModelRecord& record=*mdl::Mdl(model);
    identity.model=model;
    identity.morphs=record.morphs;
    identity.keys=record.morphKeys;
    identity.keyPoolIdentity=mdl::MorphKeyPoolIdentity(record.morphKeys);
    identity.morphCount=record.morphCount;
    identity.bones=record.boneTable;
    identity.boneCount=record.boneCount;
    std::memcpy(identity.path,record.path,sizeof(record.path));
    identity.digest=MorphTableDigest(record);
    return identity;
}
bool MorphIdentityCurrent(const MMDApp&app,const MorphModelIdentity&identity){
    if(!IdentityMatches(app,identity))return false;
    // The write path targets the selected model, so the captured one has to be
    // it.  A live but unselected capture is refused rather than redirected.
    return app.SelectedModel()==identity.model;
}
void BindModelHistorySource(curve_editor::Source& source,const curve_editor::Session& session,
                            MMDApp* app,const MorphModelIdentity& identity){
    const auto historyCurrent=session.history.query;
    source.externalHistory=bool(historyCurrent);
#if !MMD_ORIGINAL_PROFILE
    const MmsId stableModel=historyCurrent?plugins::SceneObjectIdentity(identity.model).id:MmsId{};
#endif
    const auto current=[app,identity,historyCurrent
#if !MMD_ORIGINAL_PROFILE
        ,stableModel
#endif
    ]{
        if(!IsWindow(app->MainWindow())||CommonCurveHistory(*app)!=bool(historyCurrent))return false;
#if !MMD_ORIGINAL_PROFILE
        if(historyCurrent&&!plugins::SceneObjectPresent(identity.model,stableModel))return false;
#endif
        if(!MorphIdentityCurrent(*app,identity))return false;
        if(historyCurrent){curve_editor::HistoryState state;std::wstring error;if(!historyCurrent(state,error))return false;}
        return true;
    };
    const auto unavailable=[app](std::wstring& error){
        error=Text(app->EnglishUI(),L"モデルまたは履歴の接続が変更されました。カーブウィンドウを開き直してください。",
            L"The model or history binding changed. Reopen the curve window.",L"模型或历史绑定已改变，请重新打开曲线窗口。");return false;
    };
    if(source.read){auto read=std::move(source.read);source.read=[current,unavailable,read](auto& channels,auto& error){return current()?read(channels,error):unavailable(error);};}
    if(source.apply){auto apply=std::move(source.apply);source.apply=[current,unavailable,apply](const auto& channels,auto& error){return current()?apply(channels,error):unavailable(error);};}
    if(source.readKeySelection){auto read=std::move(source.readKeySelection);source.readKeySelection=[current,read](const auto& channel){return current()?read(channel):std::vector<int>{};};}
    if(source.writeKeySelection){auto write=std::move(source.writeKeySelection);source.writeKeySelection=[current,write](const auto& channel,const auto& frames){if(current())write(channel,frames);};}
    if(source.localizedLabel){auto label=std::move(source.localizedLabel);source.localizedLabel=[current,label](unsigned language){
        return current()?label(language):std::wstring(Text(language,L"モデル",L"Model",L"模型"));};}
}
std::string MorphLaneInitial(MMDApp&app,int lane){
    if(lane<0||lane>=kMorphLaneCount)return {};
    unsigned char* model=app.SelectedModel();
    if(model==nullptr)return {};
    const mdl::ModelRecord& record=*mdl::Mdl(model);
    const mdl::MorphRecord* morphs=record.morphs;
    if(morphs==nullptr)return {};
    const std::int32_t selected=record.selectedMorphs[lane];
    if(selected<0||static_cast<std::uint32_t>(selected)>=record.morphCount)return {};
    // Lane i is panel group i, so a selection that belongs to another panel is
    // not this lane's current morph.
    if(morph_curve::PanelGroup(static_cast<std::uint8_t>(morphs[selected].panel))!=lane)return {};
    return morph_curve::StableId(selected,morphs[selected].name);
}
int ReadMorphComparisonMode(){
    int stored=curve_editor::kCompareSameGroup;
    settings_json::Json json;system_settings::Result result;
    if(settings_json::Read("curveEditor",json,result))
        stored=settings_json::Integer(json,"morphComparisonMode",stored);
    else if(result==system_settings::Result::Missing){
        const auto path=local_data::File(L"curve_editor.ini");
        if(!path.empty())stored=static_cast<int>(GetPrivateProfileIntW(kSettingsSection,kSettingsKey,stored,path.c_str()));
        if(stored<curve_editor::kCompareSameGroup||stored>curve_editor::kCompareFree)stored=curve_editor::kCompareSameGroup;
        system_settings::CompareExchangeSection("curveEditor",nullptr,"{\"morphComparisonMode\":"+std::to_string(stored)+"}");
    }
    return stored>=curve_editor::kCompareSameGroup&&stored<=curve_editor::kCompareFree
        ?stored:curve_editor::kCompareSameGroup;
}
bool WriteMorphComparisonMode(unsigned language,int mode,std::wstring&error){
    if(mode<curve_editor::kCompareSameGroup||mode>curve_editor::kCompareFree){
        error=Text(language,L"比較モードが不正です。",L"The comparison mode is not valid.",L"比较模式不合法。");
        return false;
    }
    if(system_settings::WriteSection("curveEditor","{\"morphComparisonMode\":"+std::to_string(mode)+"}")!=system_settings::Result::Ok){
        error=Text(language,L"設定を書き込めませんでした。",L"The setting could not be written.",L"无法写入设置。");
        return false;
    }
    return true;
}

bool WriteMorphChannels(MMDApp&app,const MorphModelIdentity&identity,
                        const std::vector<curve_editor::Channel>&next,
                        const std::vector<curve_editor::Channel>&baseline,std::wstring&error){
    if(!MorphIdentityCurrent(app,identity)){
        error=ModelGoneMessage(app,identity);
        return false;
    }
#if !MMD_ORIGINAL_PROFILE
    if(CommonCurveHistory(app)){
        if(next.size()!=baseline.size()){
            error=L"表情通道集合已改变，请刷新后重试。";return false;
        }
        for(std::size_t i=0;i<next.size();++i){
            if(next[i].id!=baseline[i].id||next[i].track.discrete||
                next[i].nativeControls!=baseline[i].nativeControls){
                error=L"表情通道不匹配，请刷新后重试。";return false;
            }
        }
    }
#endif
    const auto changed=ChangedMorphTracks(next,baseline);
    // Nothing to write: returning here is what keeps a plain look at the window
    // from registering every native track as an authored curve.
    if(changed.empty())return true;
#if !MMD_ORIGINAL_PROFILE
    if(CommonCurveHistory(app))return plugins::WriteBoundMorphCurves(app,unsigned(app.SelectedModelSlot()),changed,error);
#endif
    // The identity check above proves the selected model is the captured one,
    // which is exactly the model the backend's MMDApp overload writes to.
    if(!morph_curve::Write(app,changed,error))return false;
    RefreshMain(app);
    return true;
}
void OpenMorph(MMDApp*app,int lane,bool visible){
    if(app==nullptr||lane<0||lane>=kMorphLaneCount)return;
    unsigned char*model=app->SelectedModel();
    if(model==nullptr)return;
    const mdl::ModelRecord*record=mdl::Mdl(model);
    if(record==nullptr||record->morphs==nullptr||record->morphCount==0)return;
    // Capture the whole identity once.  Every callback below re-checks it
    // before it dereferences the model, so a deleted model whose address was
    // handed to a different one is refused instead of read or written.
    const MorphModelIdentity identity=MorphIdentityOf(*app,model);
    if(identity.model==nullptr)return;
    // Open on the morph the addressed panel selector currently names.  When it
    // names none of that panel there is nothing to open, and the editor must
    // not be left to fall back to the first channel of the list.
    const std::string initial=MorphLaneInitial(*app,lane);
    if(initial.empty())return;

    curve_editor::Session session;session.id="mms.morph";session.language=app->EnglishUI();
    BindCommonCurveHistory(session,app);
    session.currentFrame=[app]{return double(app->CurrentFrame());};
    session.seek=[app,identity](int f){
        if(!MorphIdentityCurrent(*app,identity))return;
        SeekMain(*app,f);};

    auto state=std::make_shared<MorphSourceState>();
    state->identity=identity;

    curve_editor::Source source;
    source.id="morph";
    BindSelection(source,app,[app,identity](const std::string& channel,const std::vector<int>* frames)->std::vector<int>{
        if(!MorphIdentityCurrent(*app,identity)||channel.empty()||channel[0]!='m')return {};
        char* end=nullptr;const long morph=std::strtol(channel.c_str()+1,&end,10);
        if(!end||*end!=':'||morph<0||std::uint32_t(morph)>=mdl::Mdl(identity.model)->morphCount)return {};
        return NativeSelection(mdl::MorphKeys(identity.model),mdl::MorphKeyCapacity(mdl::MorphKeys(identity.model)),std::size_t(morph),frames);
    });
    source.linkAdjacentControls=[app]{return LinkAdjacent(*app);};
    source.label=MorphTitle(app->EnglishUI(),identity);
    source.localizedLabel=[app,identity](unsigned language){
        return IdentityMatches(*app,identity)?MorphTitle(language,identity)
                                            :std::wstring(Text(language,L"表情",L"Expressions",L"表情"));};
    source.read=[app,state](std::vector<curve_editor::Channel>&channels,std::wstring&error){
        if(!MorphIdentityCurrent(*app,state->identity)){
            error=ModelGoneMessage(*app,state->identity);
            return false;}
        if(!ReadMorphChannels(*app,channels,error))return false;
        static const wchar_t*const zh[]={L"眉",L"眼",L"口",L"其他"};
        static const wchar_t*const en[]={L"Eyebrows",L"Eyes",L"Mouth",L"Other"};
        static const wchar_t*const ja[]={L"眉",L"目",L"口",L"その他"};
        for(auto&channel:channels){const int group=std::clamp(channel.group,0,3);
            const auto label=app->EnglishUI()==0?ja[group]:app->EnglishUI()==1?en[group]:zh[group];
            channel.collections={{"object",text_encoding::ModelLabel(*mdl::Mdl(state->identity.model),UiUsesEnglishNames(app->EnglishUI()))},{"expression"+std::to_string(group),label}};
        }
        // The baseline is what the editor was handed, so the apply below can
        // tell an edit from an untouched curve.
        state->baseline=channels;
        return true;};
    source.apply=[app,state](const std::vector<curve_editor::Channel>&channels,std::wstring&error){
        if(!MorphIdentityCurrent(*app,state->identity)){
            error=ModelGoneMessage(*app,state->identity);
            return false;}
        if(!IsWindowEnabled(app->MainWindow())){error=Text(app->EnglishUI(),L"処理の終了を待ってください。",L"Wait for the active operation to finish.",L"请等待当前操作完成。");return false;}
        if(!WriteMorphChannels(*app,state->identity,channels,state->baseline,error))return false;
        state->baseline=channels;
        return true;};
    source.comparisonEnabled=true;
    source.initialMainChannel=initial;
    source.readComparisonMode=[]{return ReadMorphComparisonMode();};
    source.writeComparisonMode=[app](int mode,std::wstring&error){return WriteMorphComparisonMode(app->EnglishUI(),mode,error);};
    BindModelHistorySource(source,session,app,identity);
    session.sources.push_back(std::move(source));
    session.initialSource=0;
    BindTransport(session,app);curve_editor::Open(app->Hwnd(),std::move(session),visible);
}
namespace {
struct BoneGraphKey {
    std::uint32_t frame=0,index=0;
    std::array<double,4> rotation{};
    bone_scale::Matrix scale;
    std::array<double,9> values{};
    std::array<bone_scale::Curve,5> controls{};
};
using BoneGraph=std::vector<BoneGraphKey>;
std::array<double,4> GraphQuaternion(const float* q){
    double norm=0;for(int c=0;c<4;++c)norm+=double(q[c])*q[c];
    if(!(norm>1e-20))return {0,0,0,1};
    const double length=std::sqrt(norm);
    return {q[0]/length,q[1]/length,q[2]/length,q[3]/length};
}
std::array<double,3> GraphAngles(const std::array<double,4>&q){
    const double x=q[0],y=q[1],z=q[2],w=q[3],degrees=180.0/3.14159265358979323846;
    // Same row-vector Y-X-Z decomposition as MMS's bone readout.
    const double m21=2*(y*z-x*w),m20=2*(x*z+y*w),m22=1-2*(x*x+y*y);
    const double m01=2*(x*y+z*w),m11=1-2*(x*x+z*z);
    const double rx=std::asin(std::clamp(-m21,-1.0,1.0));
    if(std::abs(std::cos(rx))<1e-7){
        // At gimbal lock choose zero roll and retain the equivalent yaw.
        const double m02=2*(x*z-y*w),m00=1-2*(y*y+z*z);
        return {rx*degrees,std::atan2(-m02,m00)*degrees,0};
    }
    return {rx*degrees,std::atan2(m20,m22)*degrees,std::atan2(m01,m11)*degrees};
}
double GraphScale(const bone_scale::Matrix&m,int axis){
    double square=0;for(int c=0;c<3;++c)square+=double(m.v[axis*3+c])*m.v[axis*3+c];
    return std::sqrt(square);
}
double NearAngle(double angle,double reference){return angle+360.0*std::round((reference-angle)/360.0);}
int GraphLane(int channel){return channel<3?channel:channel<6?3:4;}
double GraphValue(const BoneGraph&keys,const curve_editor::Channel&channel,int axis,double frame,bool smooth=false){
    if(keys.empty())return 0;
    if(frame<=keys.front().frame)return keys.front().values[axis];
    if(frame>=keys.back().frame)return keys.back().values[axis];
    const auto at=std::upper_bound(keys.begin(),keys.end(),frame,
        [](double value,const BoneGraphKey&key){return value<key.frame;});
    const std::size_t end=static_cast<std::size_t>(at-keys.begin());
    const auto&a=keys[end-1];const auto&b=keys[end];
    const double raw=(frame-a.frame)/double(b.frame-a.frame);
    std::array<double,4> controls{};
    if(!curve_editor::ReadChannelControls(channel,end,controls))
        for(int c=0;c<4;++c)controls[c]=b.controls[GraphLane(axis)][c];
    bone_scale::Curve native{};for(int c=0;c<4;++c)native[c]=static_cast<std::uint8_t>(controls[c]);
    const double eased=smooth?native_curve_sample::Evaluate(controls,raw).value:
        bone_scale::CurveTime(native,static_cast<float>(raw));
    if(axis<3)return a.values[axis]+(b.values[axis]-a.values[axis])*eased;
    if(axis>=6)return GraphScale(bone_scale::Interpolate(a.scale,b.scale,static_cast<float>(eased)),axis-6);
    auto qb=b.rotation;double dot=0;for(int c=0;c<4;++c)dot+=a.rotation[c]*qb[c];
    if(dot<0){dot=-dot;for(double&value:qb)value=-value;}
    double wa=1-eased,wb=eased;
    if(dot<0.9995){const double angle=std::acos(std::clamp(dot,0.0,1.0));
        wa=std::sin((1-eased)*angle)/std::sin(angle);wb=std::sin(eased*angle)/std::sin(angle);}
    std::array<double,4> q{};double norm=0;
    for(int c=0;c<4;++c){q[c]=a.rotation[c]*wa+qb[c]*wb;norm+=q[c]*q[c];}
    if(norm>1e-20)for(double&value:q)value/=std::sqrt(norm);
    const double angle=GraphAngles(q)[axis-3];
    return NearAngle(angle,a.values[axis]+(b.values[axis]-a.values[axis])*raw);
}
void SetBoneGraphRate(curve_editor::Channel& channel, std::size_t end, const bone_scale::Curve& curve) {
    auto& a=channel.track.keys[end-1];
    auto& b=channel.track.keys[end];
    const double x1=std::clamp(curve[0]/127.0,0.0002,0.9996);
    const double x2=std::clamp(curve[2]/127.0,x1+0.0002,0.9998);
    const double rate=(b.value-a.value)/double(b.frame-a.frame);
    a.outWeight=x1;b.inWeight=1-x2;
    a.outSlope=curve[1]/127.0/x1*rate;
    b.inSlope=(1-curve[3]/127.0)/(1-x2)*rate;
    for(int k=0;k<4;++k)channel.nativeControls[end][k]=curve[k];
    channel.controlGeometry[end]={a.outWeight,a.outSlope,b.inWeight,b.inSlope};
}

#if !MMD_ORIGINAL_PROFILE
// The nine native graphs describe one linked pose. Prepare their common
// new row together. The writer evaluates the actual quaternion and matrix
// from the original model, then the editor re-reads the committed channels.
bool SubdivideNativeBone(const BoneGraph& graph, curve_editor::Channel* lanes, int frame, std::size_t& index) {
    if (graph.empty() || frame <= 0 || frame > frame_limits::maximum) return false;
    const auto next=std::lower_bound(graph.begin(),graph.end(),unsigned(frame),
        [](const BoneGraphKey& key,unsigned at){return key.frame<at;});
    if (next==graph.begin() || (next!=graph.end() && next->frame==unsigned(frame))) return false;
    index=std::size_t(next-graph.begin());
    std::array<bone_scale::Curve,5> left{},right{};
    if (next==graph.end()) left.fill(bone_scale::LinearCurve());
    else {
        const auto start=(next-1)->frame;
        if (!plugins::SplitNativeBoneControls(next->controls,double(frame-start)/(next->frame-start),left,right))
            return false;
    }
    for (int axis=0;axis<9;++axis) {
        auto& lane=lanes[axis];
        auto& keys=lane.track.keys;
        if (keys.size()!=graph.size() || lane.nativeControls.size()!=keys.size() ||
            lane.controlGeometry.size()!=keys.size()) return false;
        animation_curve::Key key{};
        key.frame=frame;
        key.value=GraphValue(graph,lane,axis,frame);
        key.interpolation=animation_curve::Interpolation::Bezier;
        key.tangent=animation_curve::Tangent::Free;
        keys.insert(keys.begin()+index,key);
        lane.nativeControls.emplace(lane.nativeControls.begin()+index);
        lane.controlGeometry.emplace(lane.controlGeometry.begin()+index);
        SetBoneGraphRate(lane,index,left[GraphLane(axis)]);
        if (next!=graph.end()) SetBoneGraphRate(lane,index+1,right[GraphLane(axis)]);
    }
    return true;
}
#endif
bool PrepareNativeBoneRows(unsigned char* model,int bone,const BoneGraph& before,
                           const std::vector<curve_editor::Channel>& channels,
                           const char*const* ids,BoneGraph& rows,std::wstring& error){
    const auto* keys=mdl::BoneKeys(model);
    const auto capacity=mdl::BoneKeyCapacity(*mdl::Mdl(model));
    if(!keys||before.empty()){error=L"骨骼关键帧不可用。";return false;}
    rows=before;
    std::uint32_t slot=bone;
    for(std::size_t row=0;row<rows.size();++row){
        const auto& original=before[row];
        auto& target=rows[row];
        if(slot>=capacity||slot!=original.index||keys[slot].frame!=original.frame){
            error=L"骨骼关键帧已改变，请等待同步。";return false;
        }
        for(int c=0;c<9;++c){
            const auto& lane=channels[c];
            if(lane.id!=ids[c]||lane.track.keys.size()!=rows.size()||
                lane.track.keys[row].value!=original.values[c]){
                error=L"原生插值支持移动整条骨骼关键帧。修改独立通道数值请切换自由曲线。";return false;
            }
            const int frame=lane.track.keys[row].frame;
            if(!c){
                if((!row&&frame!=0)||(row&&(frame<=0||frame>frame_limits::maximum||
                    std::uint32_t(frame)<=rows[row-1].frame))){
                    error=L"骨骼关键帧不能移过相邻关键帧或移走零帧。";return false;
                }
                target.frame=std::uint32_t(frame);
            }else if(frame!=int(target.frame)){
                error=L"同一骨骼的全部原生通道必须共用帧号。";return false;
            }
            if(!row)continue;
            std::array<double,4> controls{};
            if(!curve_editor::ReadChannelControls(lane,row,controls)){
                error=L"插值控制点无法读取。";return false;
            }
            bone_scale::Curve native{};
            for(int k=0;k<4;++k){
                if(!std::isfinite(controls[k])||controls[k]<0||controls[k]>127){
                    error=L"插值控制点超出范围。";return false;
                }
                native[k]=std::uint8_t(std::lround(controls[k]));
            }
            const int group=GraphLane(c);
            if(c==4||c==5||c==7||c==8){
                if(target.controls[group]!=native){error=L"旋转或缩放各轴必须使用同一插值控制点。";return false;}
            }else target.controls[group]=native;
        }
        slot=keys[slot].next;
        if((row+1==rows.size())!=(slot==0)){
            error=L"骨骼关键帧已改变，请等待同步。";return false;
        }
    }
    return true;
}
}
#if !MMD_ORIGINAL_PROFILE
using BoneCurveCollector=std::function<bool(const std::vector<curve_editor::Channel>&,
    std::vector<plugins::BoneCurveEdit>&,plugins::DisplayCurveRows&,bool&,std::wstring&)>;
#endif
static curve_editor::Source BoneSource(MMDApp*app,const MorphModelIdentity&identity,int bone,bool includeDisplay,bool freeCurves
#if !MMD_ORIGINAL_PROFILE
    ,BoneCurveCollector* collect=nullptr
#endif
){
    const auto*record=mdl::Mdl(identity.model);
    const auto alive=[app,identity,bone]{return MorphIdentityCurrent(*app,identity)&&bone>=0&&std::uint32_t(bone)<mdl::Mdl(identity.model)->boneCount;};
    static const char*const ids[]={"x","y","z","rx","ry","rz","sx","sy","sz"};
    static const wchar_t*const labelsZh[]={L"位移 X",L"位移 Y",L"位移 Z",L"旋转 X",L"旋转 Y",L"旋转 Z",L"缩放 X",L"缩放 Y",L"缩放 Z"};
    static const wchar_t*const labelsEn[]={L"Position X",L"Position Y",L"Position Z",L"Rotation X",L"Rotation Y",L"Rotation Z",L"Scale X",L"Scale Y",L"Scale Z"};
    static const wchar_t*const labelsJa[]={L"移動 X",L"移動 Y",L"移動 Z",L"回転 X",L"回転 Y",L"回転 Z",L"拡大 X",L"拡大 Y",L"拡大 Z"};
    auto graph=std::make_shared<BoneGraph>();
    auto discrete=std::make_shared<std::vector<curve_editor::Channel>>();
#if !MMD_ORIGINAL_PROFILE
    auto readBaseline=std::make_shared<std::vector<curve_editor::Channel>>();
    auto authoredMode=std::make_shared<bool>(false);
#endif
    curve_editor::Source source;source.id="bone/"+std::to_string(bone);
    source.linkAdjacentControls=[app]{return LinkAdjacent(*app);};
    source.label=text_encoding::ModelLabel(*record,UiUsesEnglishNames(app->EnglishUI()))+L" · "+text_encoding::BoneLabel(record->boneTable[bone],UiUsesEnglishNames(app->EnglishUI()));
    source.read=[app,identity,bone,alive,graph,discrete,includeDisplay,freeCurves
#if !MMD_ORIGINAL_PROFILE
        ,readBaseline,authoredMode
#endif
    ](std::vector<curve_editor::Channel>&channels,std::wstring&error){
        if(!alive()){error=Text(app->EnglishUI(),L"選択中のモデルまたはボーンが変わりました。",L"The selected model or bone has changed.",L"当前选中的模型或骨骼已改变。");return false;}
        const auto&modelRecord=*mdl::Mdl(identity.model);const auto*keys=mdl::BoneKeys(identity.model);
        const auto capacity=mdl::BoneKeyCapacity(modelRecord);BoneGraph fresh;
        if(!keys||std::size_t(bone)>=capacity){error=L"骨骼关键帧不可用。";return false;}
        std::uint32_t index=bone;bool ended=false;
        for(std::size_t visited=0;visited<capacity;++visited){
            if(index>=capacity||(visited&&keys[index].frame<=fresh.back().frame)){error=L"骨骼关键帧链表无效。";return false;}
            const auto&native=keys[index];BoneGraphKey key;key.index=index;key.frame=native.frame;
            key.rotation=GraphQuaternion(native.rotation);key.scale=bone_scale::Key(identity.model,index);
            auto angles=GraphAngles(key.rotation);
            for(int axis=0;axis<3;++axis){
                key.values[axis]=native.position[axis];
                key.values[3+axis]=fresh.empty()?angles[axis]:NearAngle(angles[axis],fresh.back().values[3+axis]);
                key.values[6+axis]=GraphScale(key.scale,axis);
                key.controls[axis]={native.interpolation[axis],native.interpolation[4+axis],native.interpolation[8+axis],native.interpolation[12+axis]};
            }
            key.controls[3]={native.interpolation[3],native.interpolation[7],native.interpolation[11],native.interpolation[15]};
            key.controls[4]=bone_scale::KeyCurve(identity.model,index);
            for(double value:key.values)if(!std::isfinite(value)){error=L"骨骼关键帧包含无效数值。";return false;}
            fresh.push_back(key);if(native.next==0){ended=true;break;}index=native.next;
        }
        if(!ended){error=L"骨骼关键帧链表未结束。";return false;}
        auto snapshot=std::make_shared<const BoneGraph>(fresh);channels.clear();
        for(int c=0;c<9;++c){
            curve_editor::Channel channel;channel.id=ids[c];
            channel.label=app->EnglishUI()==0?labelsJa[c]:app->EnglishUI()==1?labelsEn[c]:labelsZh[c];
            channel.minimum=-1e12;channel.maximum=1e12;channel.base=fresh.front().values[c];
            if(c>=3&&c<6)channel.unit=L"°";
            channel.interpolationGroup="bone/"+std::to_string(GraphLane(c));
            channel.keyFrameGroup="bone/"+std::to_string(bone);
            for(const auto&native:fresh){animation_curve::Key key;key.frame=native.frame;key.value=native.values[c];
                key.interpolation=animation_curve::Interpolation::Bezier;key.tangent=animation_curve::Tangent::Free;channel.track.keys.push_back(key);}
            channel.nativeControls.resize(fresh.size());channel.controlGeometry.resize(fresh.size());
            for(std::size_t end=1;end<fresh.size();++end)
                SetBoneGraphRate(channel,end,fresh[end].controls[GraphLane(c)]);
            channel.sample=[snapshot,c](const curve_editor::Channel&current,double frame){
                const double value=GraphValue(*snapshot,current,c,frame);
                double derivative=0;
                if(snapshot->size()>1&&frame>=snapshot->front().frame&&frame<=snapshot->back().frame){
                    auto at=std::upper_bound(snapshot->begin(),snapshot->end(),frame,
                        [](double f,const BoneGraphKey& key){return f<key.frame;});
                    const auto end=std::min(std::size_t(at-snapshot->begin()),snapshot->size()-1);
                    const auto&a=(*snapshot)[end-1];const auto&b=(*snapshot)[end];
                    const double span=double(b.frame)-a.frame;
                    const double width=std::max(1e-4,span*1e-4);
                    const double low=std::max(double(a.frame),frame-width),high=std::min(double(b.frame),frame+width);
                    if(c<3){
                        std::array<double,4> controls{};
                        if(!curve_editor::ReadChannelControls(current,end,controls))
                            for(int i=0;i<4;++i)controls[i]=b.controls[c][i];
                        derivative=(b.values[c]-a.values[c])/span*native_curve_sample::Evaluate(controls,(frame-a.frame)/span).slope;
                    }else if(high>low)derivative=(GraphValue(*snapshot,current,c,high,true)-GraphValue(*snapshot,current,c,low,true))/(high-low);
                }
                return animation_curve::Sample{value,derivative};
            };
            channels.push_back(std::move(channel));
        }
        bone_curve::Tracks authored;
        bool hasAuthored=false,quaternion=false;
#if !MMD_ORIGINAL_PROFILE
        if(CommonCurveHistory(*app))hasAuthored=bone_curve::ReadDetached(identity.model,bone,authored,&quaternion);
        else
#endif
        {
            hasAuthored=bone_curve::Read(identity.model,bone,authored);
            quaternion=freeCurves&&hasAuthored&&bone_curve::QuaternionInterpolation(identity.model,bone);
        }
        const auto rotation=freeCurves&&hasAuthored&&quaternion
            ?std::make_shared<const bone_curve::Tracks>(std::move(authored)):nullptr;
        if(freeCurves)for(int c=0;c<9;++c){
            auto& channel=channels[c];
            if(rotation)channel.track=(*rotation)[c];
            else if(hasAuthored)channel.track=std::move(authored[c]);
            channel.sample={};channel.nativeControls.clear();channel.controlGeometry.clear();channel.interpolationGroup.clear();
            channel.keyFrameGroup.clear();
            if(c>=3 && c<6 && rotation) {
                channel.sample=[rotation,c](const curve_editor::Channel& current,double frame) {
                    const double value=bone_curve::SampleQuaternionAngle(*rotation,frame,c-3,&current.track);
                    const double derivative=(bone_curve::SampleQuaternionAngle(*rotation,frame+0.001,c-3,&current.track)-bone_curve::SampleQuaternionAngle(*rotation,frame-0.001,c-3,&current.track))/0.002;
                    return animation_curve::Sample{value,derivative};
                };
            }
            if(c>=6){channel.minimum=0.001;channel.maximum=1000;}
        }
        // Visibility and IK are the model's separate discrete master track.
        const auto*display=mdl::DisplayKeys(identity.model);discrete->clear();
        if(display&&includeDisplay){
            if(modelRecord.ikChainCount<0){error=L"IK 通道数量无效。";return false;}
            const auto ikCount=static_cast<std::uint32_t>(modelRecord.ikChainCount);
            for(std::uint32_t c=0;c<=ikCount;++c){
                curve_editor::Channel channel;channel.id=c==0?"visible":"ik/"+std::to_string(c-1);
                channel.label=c==0?Text(app->EnglishUI(),L"表示",L"Visible",L"模型显示"):L"IK "+std::to_wstring(c);
                if(c>0&&modelRecord.ikChains){const int target=modelRecord.ikChains[c-1].boneIndex;
                    if(target>=0&&std::uint32_t(target)<modelRecord.boneCount)channel.label=L"IK · "+text_encoding::BoneLabel(modelRecord.boneTable[target],UiUsesEnglishNames(app->EnglishUI()));}
                channel.minimum=0;channel.maximum=1;channel.track.discrete=true;
                std::uint32_t slot=0;bool complete=false;
                for(std::size_t visited=0;visited<mdl::KeyPoolCapacity(display);++visited){
                    if(slot>=mdl::KeyPoolCapacity(display)||(visited&&std::int64_t(display[slot].frame)<=std::int64_t(channel.track.keys.back().frame))){error=L"IK 关键帧链表无效。";return false;}
                    const auto&key=display[slot];if(c>0&&!key.ikStates){error=L"IK 关键帧状态不可用。";return false;}
                    animation_curve::Key point;point.frame=key.frame;point.value=c==0?(key.visible?1:0):(key.ikStates[c-1]?1:0);point.interpolation=animation_curve::Interpolation::Step;
                    channel.track.keys.push_back(point);if(key.next==0){complete=true;break;}slot=key.next;
                }
                if(!complete){error=L"IK 关键帧链表未结束。";return false;}
                channel.base=channel.track.keys.front().value;discrete->push_back(channel);channels.push_back(std::move(channel));
            }
        }
        *graph=std::move(fresh);
#if !MMD_ORIGINAL_PROFILE
        *readBaseline=channels;*authoredMode=freeCurves;
#endif
        return true;
    };
#if !MMD_ORIGINAL_PROFILE
    if(!freeCurves && CommonCurveHistory(*app)) {
        source.subdivide=[graph,alive](auto& lanes,std::size_t selected,int frame,std::size_t& index,std::wstring& error) {
            if(!alive() || selected>=9 || lanes.size()<9 || !SubdivideNativeBone(*graph,lanes.data(),frame,index)){
                error=L"当前骨骼无法在该位置插帧，请刷新曲线后重试。";
                return false;
            }
            return true;
        };
    }
    BoneCurveCollector collector=[app,identity,bone,alive,graph,discrete,readBaseline,authoredMode](const auto& channels,
        auto& edits,auto& displayRows,bool& hasDisplay,std::wstring& error){
        if(!alive()||!IsWindowEnabled(app->MainWindow())){error=L"当前模型或骨骼已改变，或仍在处理操作。";return false;}
        if(channels.size()!=9+discrete->size()||readBaseline->size()!=channels.size()||graph->empty()){
            error=L"骨骼通道不匹配，请刷新后重试。";return false;}
        bool boneChanged=false;
        for(std::size_t c=0;c<9;++c){
            if(channels[c].id!=ids[c]||channels[c].track.discrete||
                (*authoredMode&&channels[c].nativeControls!=(*readBaseline)[c].nativeControls)){
                error=L"骨骼通道不匹配。";return false;}
            boneChanged=boneChanged||!SameCurve(channels[c].track,(*readBaseline)[c].track)||
                channels[c].nativeControls!=(*readBaseline)[c].nativeControls;
        }
        plugins::BoneCurveEdit edit;edit.bone=unsigned(bone);edit.freeCurves=*authoredMode;
        if(boneChanged){
            if(edit.freeCurves){for(int c=0;c<9;++c)edit.tracks[c]=channels[c].track;}
            else if (channels[0].track.keys.size()==graph->size()+1) {
                // Only accept a complete subdivision of the unchanged source.
                // An arbitrary extra scalar key must never replace a full pose.
                std::size_t row=0;
                const auto& keys=channels[0].track.keys;
                while(row<graph->size() && keys[row].frame==int((*graph)[row].frame)) ++row;
                auto expected=*readBaseline;
                std::size_t at=0;
                if(!SubdivideNativeBone(*graph,expected.data(),keys[row].frame,at) || at!=row) {
                    error=L"骨骼插帧位置无效。";return false;
                }
                for(int axis=0;axis<9;++axis) {
                    if(!SameCurve(expected[axis].track,channels[axis].track) ||
                        expected[axis].nativeControls!=channels[axis].nativeControls) {
                        error=L"请在原生骨骼曲线上右键或双击插入完整的骨骼关键帧。";return false;
                    }
                }
                edit.insertFrame=keys[row].frame;
                for(const auto& original:*graph)
                    edit.nativeControls.push_back({int(original.frame),original.controls});
            }
            else{
                BoneGraph rows;
                if(!PrepareNativeBoneRows(identity.model,bone,*graph,channels,ids,rows,error))return false;
                edit.nativeControls.reserve(rows.size());
                for(std::size_t row=0;row<rows.size();++row){
                    edit.nativeControls.push_back({int((*graph)[row].frame),rows[row].controls,int(rows[row].frame)});
                }
            }
        }
        bool displayChanged=false;
        for(std::size_t c=0;c<discrete->size();++c){const auto& next=channels[9+c];const auto& before=(*discrete)[c];
            if(next.id!=before.id||!next.track.discrete||next.nativeControls!=before.nativeControls||next.track.keys.size()!=before.track.keys.size()){
                error=L"IK 通道不匹配。";return false;}
            for(std::size_t key=0;key<next.track.keys.size();++key){
                if(next.track.keys[key].frame!=before.track.keys[key].frame||(next.track.keys[key].value!=0&&next.track.keys[key].value!=1)){
                    error=L"IK 关键帧应保持原有帧号，状态只能为 0 或 1。";return false;}
            }
            displayChanged=displayChanged||!SameCurve(next.track,before.track);
        }
        if(displayChanged){
            if(hasDisplay){error=L"一次事务包含重复的显示状态来源。";return false;}
            displayRows.resize(channels[9].track.keys.size());
            for(std::size_t key=0;key<displayRows.size();++key){auto& row=displayRows[key];
                row.frame=channels[9].track.keys[key].frame;row.visible=std::uint8_t(channels[9].track.keys[key].value);
                for(std::size_t c=1;c<discrete->size();++c)row.ik.push_back(std::uint8_t(channels[9+c].track.keys[key].value));
            }
            hasDisplay=true;
        }
        if(boneChanged)edits.push_back(std::move(edit));return true;
    };
    if(collect)*collect=collector;
#endif
    source.apply=[app,identity,bone,alive,graph,discrete,freeCurves
#if !MMD_ORIGINAL_PROFILE
        ,collector
#endif
    ](const std::vector<curve_editor::Channel>&channels,std::wstring&error){
#if !MMD_ORIGINAL_PROFILE
        if(CommonCurveHistory(*app)){
            std::vector<plugins::BoneCurveEdit> edits;plugins::DisplayCurveRows display;bool hasDisplay=false;
            return collector(channels,edits,display,hasDisplay,error)&&plugins::WriteBoundBoneCurves(*app,unsigned(app->SelectedModelSlot()),edits,hasDisplay?&display:nullptr,error);
        }
#endif
        if(!alive()||!IsWindowEnabled(app->MainWindow())){error=L"当前模型或骨骼已改变，或仍在处理操作。";return false;}
        if(channels.size()!=9+discrete->size()){error=L"骨骼通道不匹配。";return false;}
        // Discrete keys are edited as 0/1 values, retaining their native frame positions.
        auto*display=mdl::DisplayKeys(identity.model);
        for(std::size_t c=0;c<discrete->size();++c){
            const auto&next=channels[9+c];const auto&baseline=(*discrete)[c];
            if(next.id!=baseline.id||!next.track.discrete||next.track.keys.size()!=baseline.track.keys.size()){error=L"IK 通道不匹配。";return false;}
            std::uint32_t index=0;
            for(std::size_t k=0;k<next.track.keys.size();++k){const auto&key=next.track.keys[k];
                if(!display||index>=mdl::KeyPoolCapacity(display)||key.frame!=display[index].frame||(key.value!=0&&key.value!=1)||(c>0&&!display[index].ikStates)){
                    error=L"IK 关键帧应保持原有帧号，状态只能为 0 或 1。";return false;}
                index=display[index].next;
                if((k+1<next.track.keys.size())==(index==0)){
                    error=L"IK 关键帧已改变，请等待同步。";return false;}
            }
        }
        if(freeCurves){
            bone_curve::Tracks tracks;
            for(int c=0;c<9;++c){if(channels[c].id!=ids[c]){error=L"骨骼通道不匹配。";return false;}tracks[c]=channels[c].track;}
            bone_curve::Tracks previous;
            const bool authored=bone_curve::Read(identity.model,bone,previous);
            bool same=authored;std::string reason;
            for(int c=0;c<9&&same;++c){std::vector<std::uint8_t> a,b;animation_curve::Encode({{"curve",tracks[c]}},a,reason);animation_curve::Encode({{"curve",previous[c]}},b,reason);same=a==b;}
            if(!same&&!bone_curve::Write(identity.model,bone,tracks,reason)){error=Wide(reason);return false;}
            for(std::size_t c=0;c<discrete->size();++c){std::uint32_t index=0;
                for(const auto& key:channels[9+c].track.keys){if(c==0)display[index].visible=std::uint8_t(key.value);else display[index].ikStates[c-1]=std::uint8_t(key.value);index=display[index].next;}
                (*discrete)[c]=channels[9+c];}
            app->LastRegisteredFrame()=std::max(app->LastRegisteredFrame(),static_cast<std::uint32_t>(mdl::Mdl(identity.model)->maxFrame));
            app->SceneModified()=1;Refresh(*app);SelectionReeval(app);return true;
        }
        BoneGraph rows;
        if(!PrepareNativeBoneRows(identity.model,bone,*graph,channels,ids,rows,error))return false;
        auto& model=*mdl::Mdl(identity.model);
        auto* keys=model.boneKeys;
        bool retimed=false;
        for(std::size_t end=1;end<rows.size();++end){
            const auto& row=rows[end];
            auto& key=keys[row.index];
            retimed|=key.frame!=row.frame;
            key.frame=row.frame;
            for(int lane=0;lane<4;++lane)for(int k=0;k<4;++k)key.interpolation[lane+k*4]=row.controls[lane][k];
            if(row.controls[4]!=(*graph)[end].controls[4])
                bone_scale::SetKeyCurve(identity.model,row.index,row.controls[4]);
        }
        if(retimed){
            model.maxFrame=std::max(model.maxFrame,rows.back().frame);
            app->LastRegisteredFrame()=std::max(app->LastRegisteredFrame(),model.maxFrame);
            if(model.boneKeyCursors)model.boneKeyCursors[bone]=unsigned(bone);
        }
        graph->swap(rows);
        for(std::size_t c=0;c<discrete->size();++c){std::uint32_t index=0;
            for(const auto&key:channels[9+c].track.keys){if(c==0)display[index].visible=static_cast<std::uint8_t>(key.value);else display[index].ikStates[c-1]=static_cast<std::uint8_t>(key.value);index=display[index].next;}
            (*discrete)[c]=channels[9+c];}
        app->SceneModified()=1;Refresh(*app);return true;
    };
    return source;
}

#if !MMD_ORIGINAL_PROFILE
const InterpolationSettings* Settings(const MMDApp& app) noexcept {
    const auto it = interpolationEditors.find(&app);
    return it == interpolationEditors.end() ? nullptr : &it->second.settings;
}
bool LinkAdjacent(MMDApp& app) noexcept {
    if (const auto* settings=Settings(app)) return settings->linked;
    return IsDlgButtonChecked(app.MainWindow(),panel::kPhysicsFrameCheckbox)==BST_CHECKED;
}
bool LinkAdjacent(HWND owner) noexcept {
    if (!owner) return false;
    for (const auto& [app, editor] : interpolationEditors)
        if (app->state.hwnd == owner) return editor.settings.linked;
    return IsDlgButtonChecked(owner,panel::kPhysicsFrameCheckbox)==BST_CHECKED;
}
void SetLinkAdjacent(MMDApp& app, bool linked) {
    const auto it=interpolationEditors.find(&app);
    if (it != interpolationEditors.end()) ChangeLink(app,it->second.settings,linked);
    if (const auto child=GetDlgItem(app.MainWindow(),panel::kPhysicsFrameCheckbox))
        SendMessageW(child,BM_SETCHECK,linked ? BST_CHECKED : BST_UNCHECKED,0);
}

MmsResult ApplyEditorOptions(MMDApp& app, const MmsUiCurveOptionsV1& options) {
    const auto it=interpolationEditors.find(&app);
    const bool camera=app.CameraMode()!=0;
    if (it==interpolationEditors.end()||!it->second.settings.Valid(camera)) return MMS_E_NOT_READY;
    if (!plugins::ValidCurveOptions(camera?MMS_TIMELINE_CAMERA:MMS_TIMELINE_BONE,options)) return MMS_E_ARGUMENT;
    const auto previous=it->second.settings;
    auto next=previous;
    next.value=options.mode==MMS_UI_CURVE_VALUE;
    next.channel=int(options.channel);
    next.axis=options.axis==MMS_UI_CURVE_AXIS_AUTO?-1:int(options.axis);
    next.linked=(options.flags&MMS_UI_CURVE_LINKED)!=0;
    const bool plotChanged=next.value!=previous.value||next.channel!=previous.channel||next.axis!=previous.axis;
    if (!plotChanged&&next.linked==previous.linked) return MMS_OK;
    if (plotChanged) ++next.revision;
    const auto window=app.MainWindow();
    const auto generation=app.SceneGeneration();
    // Publish all fields together. Adapter messages can synchronously
    // replace a child or retire this session. Never forward WM_COMMAND.
    it->second.settings=next;
    if (next.linked!=previous.linked) interpolation_ui::LinkChanged(app);
    const auto current=[&]() -> const InterpolationEditor* {
        const auto live=interpolationEditors.find(&app);
        if (live==interpolationEditors.end()||app.MainWindow()!=window||app.SceneGeneration()!=generation||
            live->second.settings.revision!=next.revision||live->second.settings.linked!=next.linked||
            bool(app.CameraMode())!=camera) return nullptr;
        return &live->second;
    };
    if (next.channel!=previous.channel) {
        // Repair a truncated adapter before selecting a possibly missing item.
        // As with repaint, the logical choice is already published. The
        // adapter can reenter or disappear while refreshing the captions.
        try {
            if (const auto* live=current(); live&&live->channel) EnsureInterpChannelCombo(&app);
            if (const auto* live=current(); live&&live->channel)
                SendMessageW(live->channel,CB_SETCURSEL,next.channel,0);
        } catch (...) { runtime_log::Write("Curve channel refresh deferred"); }
    }
    if (next.linked!=previous.linked) {
        if (const auto* live=current(); live&&live->link)
            SendMessageW(live->link,BM_SETCHECK,next.linked?BST_CHECKED:BST_UNCHECKED,0);
    }
    if (next.value!=previous.value&&current()) UpdateInterpolationCaption(app);
    if (plotChanged&&current()&&app.CurveDC()&&!app.SceneMutationInProgress()) {
        // A presentation failure cannot roll back an already visible choice.
        // The old mapping fails its revision check until the next repaint.
        try { CurvePanelRepaint(&app); }
        catch (...) { runtime_log::Write("Curve settings repaint deferred"); }
    }
    return MMS_OK;
}
static void SetInterpolationChannel(MMDApp& app,int channel) {
    const auto it = interpolationEditors.find(&app);
    if (it != interpolationEditors.end()) ChangeChannel(it->second.settings,app.CameraMode()!=0,channel);
    if (HWND child=GetDlgItem(app.MainWindow(),panel::kInterpCurveCombo))
        SendMessageW(child,CB_SETCURSEL,channel,0);
}
void ResetInterpolationChannel(MMDApp& app) {
    SetInterpolationChannel(app,3);
}
static int EntryChannel(bool camera, int previous) noexcept {
    // Channels 4 and 5 mean different operations in the two modes.
    // The model panel always resets to rotation. Only shared channels
    // can carry over when entering the camera panel.
    return camera && previous>=0 && previous<4 ? previous : 3;
}
bool ReconcileInterpolationMode(MMDApp& app) {
    const auto it=interpolationEditors.find(&app);
    if (it==interpolationEditors.end()) return false;
    auto& settings=it->second.settings;
    const bool camera=app.CameraMode()!=0;
    if (settings.cameraChannel==camera) return false;
    ChangeChannel(settings,camera,EntryChannel(camera,settings.channel));
    return true;
}
void EnterInterpolationMode(MMDApp& app) {
    const auto* settings = Settings(app);
    const int previous = settings ? settings->channel :
        int(SendDlgItemMessageW(app.MainWindow(),panel::kInterpCurveCombo,CB_GETCURSEL,0,0));
    const bool camera=app.CameraMode()!=0;
    const int channel=EntryChannel(camera,previous);
    // Rebuilding the native list can produce a transient selected index.
    // Always publish the semantic choice once the new entries are present.
    EnsureInterpChannelCombo(&app,true);
    if (camera == (app.CameraMode()!=0)) SetInterpolationChannel(app,channel);
}
namespace {
using interpolation_ui::kMiniFirstX;
using interpolation_ui::kMiniLastX;
using interpolation_ui::kMiniFirstY;
using interpolation_ui::kMiniLastY;
using interpolation_ui::MiniPoint;

MiniValuePanel* ActiveValuePanel(MMDApp& app) {
    const auto it=interpolationEditors.find(&app);
    return it!=interpolationEditors.end()&&it->second.settings.value ? &it->second.panel : nullptr;
}
std::pair<int,int> MiniAxes(MMDApp& app) {
    const auto* settings=Settings(app);
    if(!settings||!settings->Valid(app.CameraMode()!=0))return {-1,-1};
    const auto axes=plugins::ChannelAxes(app.CameraMode()?MMS_TIMELINE_CAMERA:MMS_TIMELINE_BONE,
                                         unsigned(settings->channel));
    return {axes.first,axes.last};
}
int MiniAxis(MMDApp& app) {
    const auto [first,last]=MiniAxes(app);
    if(first<0)return -1;
    const int axis=Settings(app)->axis;
    return axis>=first&&axis<last?axis:first;
}

struct MiniValueSource {
    bool unsupportedSelection = false;
    negative_frames::ValueSource incoming;
    curve_editor::Source source;
    std::vector<curve_editor::Channel> channels;
    unsigned char* model = nullptr;
    int bone = -1, axis = 0;
    std::size_t end = 0;
    std::vector<int> selected;
};
bool ReadMiniAxis(MMDApp& app,int axis,MiniValueSource& view) {
    if(axis<0||(!app.CameraMode()&&app.SelectedModelSlot()>=kModelSlotCount))return false;
    view.axis=axis;
    auto& selected=view.selected;
    std::wstring error;
    if(app.CameraMode()) {
        auto* keys=app.CameraKeys();
        selected=NativeSelection(keys,mdl::KeyPoolCapacity(keys),0,nullptr);
    } else {
        view.model=app.SelectedModel();
        const auto* record=view.model?mdl::Mdl(view.model):nullptr;
        if(!record||!record->boneTable||record->selectedBone<0||
            unsigned(record->selectedBone)>=record->boneCount)return false;
        view.bone=record->selectedBone;
        selected=NativeSelection(mdl::BoneKeys(view.model),mdl::BoneKeyCapacity(*record),view.bone,nullptr);
    }
    // The positive reader uses the playhead when several keys are marked.
    // Never clamp a negative playhead onto the first positive interval.
    if(selected.size()>1&&int(app.CurrentFrame())<0) {
        view.unsupportedSelection=true;
        return false;
    }
    animation_curve::Track track;
    const auto result=negative_frames::ReadValue(app,view.bone,unsigned(axis),!selected.empty(),view.incoming,track);
    if(result==MMS_OK) {
        view.channels.resize(axis+1);
        auto& lane=view.channels[axis];
        lane.track=std::move(track);
        lane.label=axis==6?Text(app.EnglishUI(),L"距離",L"Distance",L"距离"):
            axis==7?Text(app.EnglishUI(),L"視野角",L"FOV",L"视角"):std::wstring(1,L"XYZ"[axis%3]);
        if(view.incoming.selected)selected.push_back(view.incoming.last);
        view.end=1;
        return true;
    }
    if(result!=MMS_E_NOT_FOUND) {
        view.unsupportedSelection=result==MMS_E_UNSUPPORTED;
        return false;
    }
    if(view.model) {
        view.source=BoneSource(&app,MorphIdentityOf(app,view.model),view.bone,false,true);
        if(!view.source.read(view.channels,error))return false;
    } else if(!ReadCameraView(app,view.channels,error))return false;
    if(axis<0||std::size_t(axis)>=view.channels.size())return false;
    const auto& keys=view.channels[view.axis].track.keys;
    if(keys.size()<2)return false;
    const int frame=selected.size()==1?selected.front():int(app.CurrentFrame());
    const auto it=std::lower_bound(keys.begin()+1,keys.end(),frame,
        [](const auto& key,int f){return key.frame<f;});
    view.end=it==keys.end()?keys.size()-1:std::size_t(it-keys.begin());
    return true;
}
bool ReadMiniValue(MMDApp& app,MiniValueSource& view) {
    return ReadMiniAxis(app,MiniAxis(app),view);
}

std::array<double,4> MiniValues(const animation_curve::Track& track,std::size_t end) {
    return animation_curve::ValueControls(track.keys[end-1],track.keys[end]);
}
std::pair<double,double> MiniRange(const animation_curve::Track& track,std::size_t end) {
    const auto values=MiniValues(track,end);
    const auto [low,high]=std::minmax_element(values.begin(),values.end());
    const double pad=*low==*high?1.0:(*high-*low)*0.14;
    return {*low-pad,*high+pad};
}
std::array<POINT,4> MiniPoints(const animation_curve::Track& track,std::size_t end,double low,double high) {
    const auto& a=track.keys[end-1];const auto& b=track.keys[end];
    const auto v=MiniValues(track,end);
    return {MiniPoint(0,v[0],low,high),MiniPoint(a.outWeight,v[1],low,high),
        MiniPoint(1-b.inWeight,v[2],low,high),MiniPoint(1,v[3],low,high)};
}
MmsUiGeometryPointV1 MiniControl(const animation_curve::Track& track,std::size_t end,bool outgoing) {
    const auto& a=track.keys[end-1];
    const auto& b=track.keys[end];
    const double span=double(b.frame)-a.frame;
    return {outgoing?a.frame+a.outWeight*span:b.frame-b.inWeight*span,
            MiniValues(track,end)[outgoing?1:2]};
}
void PaintMiniCurve(HDC dc,const std::array<POINT,4>& points,bool step) {
    HPEN curve=CreatePen(PS_SOLID,2,RGB(45,103,190));
    if(!curve)return;
    const auto previous=SelectObject(dc,curve);
    if(step) {
        POINT stair[]{points[0],{points[3].x,points[0].y},points[3]};
        Polyline(dc,stair,3);
    } else {
        PolyBezier(dc,points.data(),4);
        interpolation_ui::DrawControlPair(dc,points.data());
    }
    SelectObject(dc,previous);
    DeleteObject(curve);
}
bool ShowBoneGroupPreview(MMDApp& app) {
    if(app.CameraMode()||app.SelectedModelSlot()>=kModelSlotCount||Settings(app)->axis>=0)return false;
    const auto [first,last]=MiniAxes(app);
    auto* model=app.SelectedModel();
    return last-first>1&&model&&bone_curve::HasAuthoredTrack(model,mdl::Mdl(model)->selectedBone)&&
        app.CurrentFrame()>=0&&!negative_frames::HasSelectedInterpolationKey(app,model,mdl::Mdl(model)->selectedBone);
}
void UpdateInterpolationCaption(MMDApp& app) {
    const auto lang=app.EnglishUI();
    const auto text=ActiveValuePanel(app)?Text(lang,L"ベジェ ▾",L"Bézier ▾",L"贝塞尔 ▾"):
        Text(lang,L"補間率 ▾",L"Rate ▾",L"速率 ▾");
    SetWindowTextW(GetDlgItem(app.MainWindow(),kInterpolationMode),text);
}
void ShowInterpolationMenu(MMDApp& app,const InterpolationSettings& panel) {
    HMENU menu=CreatePopupMenu();
    if(!menu)return;
    const auto lang=app.EnglishUI();
    AppendMenuW(menu,MF_STRING|(panel.value?0:MF_CHECKED),kInterpolationRate,Text(lang,L"MMD 補間率",L"MMD rate",L"MMD 速率"));
    AppendMenuW(menu,MF_STRING|(panel.value?MF_CHECKED:0),kMainValueInterpolationCommand,Text(lang,L"値ベジェ",L"Value Bézier",L"数值贝塞尔"));
    const auto [first,last]=MiniAxes(app);
    if(last-first>1){
        const wchar_t* const boneNames[]={L"X",L"Y",L"Z",L"Rx",L"Ry",L"Rz",L"Sx",L"Sy",L"Sz"};
        const wchar_t* const cameraNames[]={L"X",L"Y",L"Z",L"Rx",L"Ry",L"Rz",
            Text(lang,L"距離",L"Distance",L"距离"),Text(lang,L"視野角",L"Field of view",L"视角")};
        AppendMenuW(menu,MF_SEPARATOR,0,nullptr);
        for(int i=first;i<last;++i)
            AppendMenuW(menu,MF_STRING|((panel.value&&i==panel.axis)?MF_CHECKED:0),kInterpolationAxis+i,
                app.CameraMode()?cameraNames[i]:boneNames[i]);
    }
    RECT screen{};GetWindowRect(GetDlgItem(app.MainWindow(),kInterpolationMode),&screen);
    const int choice=TrackPopupMenu(menu,TPM_RETURNCMD|TPM_NONOTIFY|TPM_BOTTOMALIGN,
        screen.left,screen.top,0,app.MainWindow(),nullptr);
    DestroyMenu(menu);
    if(choice)SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(choice,0),0);
}
// Both native and plugin gestures start each move from the same two
// endpoints. Converting a straight interval must preserve its opposite side.
bool SetMiniHandle(animation_curve::Track& track,std::size_t end,bool outgoing,MmsUiGeometryPointV1 point) {
    return !track.discrete && animation_curve::SetValueHandle(
        track.keys[end-1],track.keys[end],outgoing,point.x,point.y);
}
void MoveMiniHandle(MiniValueDrag& drag,POINT point) {
    const auto& a=drag.original.keys[drag.end-1];const auto& b=drag.original.keys[drag.end];
    drag.edited.keys[drag.end-1]=a;
    drag.edited.keys[drag.end]=b;
    if(point.x==drag.pointer.x&&point.y==drag.pointer.y)return;
    const double span=double(b.frame)-a.frame;
    const double px=double(drag.plot.right-drag.plot.left-1)/127;
    const double py=double(drag.plot.bottom-drag.plot.top-1)/127;
    const auto origin=MiniControl(drag.original,drag.end,drag.outgoing);
    const double dx=(point.x-drag.pointer.x)*span/((kMiniLastX-kMiniFirstX)*px);
    const double dy=(drag.pointer.y-point.y)*(drag.top-drag.bottom)/((kMiniLastY-kMiniFirstY)*py);
    if(!SetMiniHandle(drag.edited,drag.end,drag.outgoing,{origin.x+dx,origin.y+dy})||
       !negative_frames::ValidCameraValue(drag.incoming,drag.edited.keys[drag.end-1],drag.edited.keys[drag.end])) {
        drag.edited.keys[drag.end-1]=a;
        drag.edited.keys[drag.end]=b;
    }
}

class ValueDraft final : public plugins::UiCurveDraft {
    MMDApp& app_;
    const MmsUiCurveParametersV1 view_;
    const bool outgoing_;
    MiniValueSource baseline_;
    animation_curve::Track segment_;
    MorphModelIdentity identity_{};
    std::array<std::uint64_t,2> cameraStamp_{};

    bool ReadSource(MiniValueSource& source) const {
        // The owner republishes and validates the plot before commit. Read
        // the resolved axis without another reentrant combo-box message.
        const auto* plot=interpolation_ui::CurrentSelection(&app_);
        if(!plot||plot->revision!=view_.curveRevision||!plot->valueMode||plot->preview||
           plot->axis!=view_.axis||plot->channel!=view_.channel||!CommonCurveHistory(app_))return false;
        if(!Current()||!ReadMiniAxis(app_,int(view_.axis),source)||!Current())return false;
        return unsigned(source.bone)==view_.boneIndex&&
               source.selected.size()==view_.selectedCount;
    }
    bool SameSource(const MiniValueSource& source) const {
        if(!(source.incoming==baseline_.incoming)||source.model!=baseline_.model||source.end!=baseline_.end||
           source.selected!=baseline_.selected||source.channels.size()!=baseline_.channels.size())return false;
        // The common writer consumes the complete camera or bone. Refuse to
        // combine a stale request with a replacement on another lane.
        for(std::size_t i=0;i<source.channels.size();++i) {
            const auto& a=baseline_.channels[i];
            const auto& b=source.channels[i];
            if(a.id!=b.id||a.nativeControls!=b.nativeControls||a.controlGeometry!=b.controlGeometry||
               a.preservedCameraIntervals!=b.preservedCameraIntervals||a.sample.target_type()!=b.sample.target_type()||
               !SameCurve(a.track,b.track))return false;
        }
        return source.model?MorphIdentityCurrent(app_,identity_):CameraAuthoringStamp(app_)==cameraStamp_;
    }
    void ResetSegment() {
        const auto& keys=baseline_.channels[view_.axis].track.keys;
        segment_.keys[0]=keys[baseline_.end-1];
        segment_.keys[1]=keys[baseline_.end];
    }
public:
    ValueDraft(MMDApp& app,const MmsUiCurveParametersV1& view,unsigned handle)
        :app_(app),view_(view),outgoing_(handle==MMS_UI_CURVE_FIRST){}

private:
    MmsResult Prepare() {
        if(!ReadSource(baseline_))return MMS_E_STALE;
        segment_.keys.resize(2);
        ResetSegment();
        if(segment_.keys[1].interpolation==animation_curve::Interpolation::Step||
           (segment_.keys[1].interpolation==animation_curve::Interpolation::Linear)!=bool(view_.flags&MMS_UI_CURVE_LINEAR)||
           segment_.keys[0].value!=view_.startValue||segment_.keys[1].value!=view_.endValue||
           segment_.keys[0].outWeight!=view_.weights[0]||segment_.keys[1].inWeight!=view_.weights[1]||
           segment_.keys[0].frame!=view_.xMin||segment_.keys[1].frame!=view_.xMax||
           MiniRange(segment_,1)!=std::make_pair(view_.yMin,view_.yMax))return MMS_E_STALE;
        for(unsigned i=0;i<2;++i) {
            const auto grip=MiniControl(segment_,1,i==0);
            const auto expected=view_.controls[i];
            if(grip.x!=expected.x||grip.y!=expected.y)return MMS_E_STALE;
        }
        return MMS_OK;
    }
public:
    MmsResult Start() {
        if(const auto r=Prepare())return r;
        // Keep only value data across callbacks. Rebuild the controlled
        // source on release, including its private native read baseline.
        baseline_.source={};
        if(baseline_.model)identity_=MorphIdentityOf(app_,baseline_.model);
        else cameraStamp_=CameraAuthoringStamp(app_);
        return MMS_OK;
    }
    bool Current() const noexcept override {
        const auto* settings=Settings(app_);
        if(!settings||!settings->value||unsigned(settings->channel)!=view_.channel||
           unsigned(MiniAxis(app_))!=view_.axis||ValueDragActive(app_)||
           app_.SceneRevision()!=view_.sceneRevision)return false;
        if(app_.CameraMode())return view_.kind==MMS_TIMELINE_CAMERA;
        if(view_.kind!=MMS_TIMELINE_BONE||view_.ownerSlot>=kModelSlotCount||
           view_.ownerSlot!=app_.SelectedModelSlot())return false;
        const auto* model=app_.SelectedModel();
        return model&&(!baseline_.model||model==baseline_.model)&&
               unsigned(mdl::Mdl(model)->selectedBone)==view_.boneIndex;
    }
    MmsResult Update(MmsUiGeometryPointV1 value,MmsUiGeometryPointV1& effective) override {
        if(!Current())return MMS_E_STALE;
        // Allow overshoot beyond the frozen display range, but never send
        // an unrepresentable value into the native float pose evaluator.
        if(!std::isfinite(value.x)||value.x<view_.xMin||value.x>view_.xMax||
           !std::isfinite(value.y)||std::abs(value.y)>(std::numeric_limits<float>::max)())return MMS_E_ARGUMENT;
        const auto origin=view_.controls[outgoing_?0:1];
        ResetSegment();
        if(value.x==origin.x&&value.y==origin.y) {
            effective=origin;
            return MMS_OK;
        }
        if(!SetMiniHandle(segment_,1,outgoing_,value)||
           !negative_frames::ValidCameraValue(baseline_.incoming,segment_.keys[0],segment_.keys[1]))return MMS_E_ARGUMENT;
        if(view_.kind==MMS_TIMELINE_BONE){
            const auto& key=segment_.keys[outgoing_?0:1];
            if(!bone_curve::ValidHandle(view_.axis,key.value,outgoing_?key.outSlope:key.inSlope,
                    outgoing_?key.outWeight:key.inWeight,view_.xMax-view_.xMin,outgoing_))return MMS_E_ARGUMENT;
        }
        const auto result=MiniControl(segment_,1,outgoing_);
        if(!std::isfinite(result.x)||!std::isfinite(result.y)||
           (view_.xMax<0&&view_.kind==MMS_TIMELINE_CAMERA&&std::abs(result.y)>1e8))return MMS_E_ARGUMENT;
        effective=result;
        return MMS_OK;
    }
    void Paint() const noexcept override {
        if(!Current())return;
        const HDC dc=app_.CurveDC();
        const int saved=SaveDC(dc);
        if(!saved)return;
        const RECT plot{0,kMiniFirstY,128,128};
        IntersectClipRect(dc,plot.left,plot.top,plot.right,plot.bottom);
        FillRect(dc,&plot,static_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
        PaintMiniCurve(dc,MiniPoints(segment_,1,view_.yMin,view_.yMax),false);
        RestoreDC(dc,saved);
    }
    MmsResult Commit() override {
        if(GetCapture()||app_.PlaybackActive()||app_.SceneMutationInProgress())return MMS_E_BUSY;
        MiniValueSource live;
        if(!Current()||!ReadSource(live)||!SameSource(live)||!CommonCurveHistory(app_))return MMS_E_STALE;
        return WriteSegment(live);
    }
    MmsResult ApplyParameter(MmsUiGeometryPointV1 request,MmsUiGeometryPointV1 expected) {
        // The direct command has already left the DLL. There is no callback
        // between the fresh read and this write, so reuse the same lanes.
        interpolation_ui::DraftSource journal;
        if(!journal.Start(app_))return MMS_E_NOT_READY;
        if(const auto r=Prepare())return r;
        MmsUiGeometryPointV1 result{};
        if(const auto r=Update(request,result))return r;
        const auto* plot=interpolation_ui::CurrentSelection(&app_);
        if(!plot||plot->revision!=view_.curveRevision||result.x!=expected.x||result.y!=expected.y||
           !journal.Current(app_)||GetCapture()||app_.PlaybackActive()||!Current())return MMS_E_STALE;
        return WriteSegment(baseline_);
    }
private:
    MmsResult WriteSegment(MiniValueSource& live) {
        auto& keys=live.channels[live.axis].track.keys;
        auto& a=keys[live.end-1];
        auto& b=keys[live.end];
        if(SameCurveKey(a,segment_.keys[0])&&SameCurveKey(b,segment_.keys[1]))return MMS_OK;
        a=segment_.keys[0];
        b=segment_.keys[1];
        std::wstring error;
        const bool written=live.incoming.last<0?plugins::CommitSignedValue(app_,live.incoming,segment_,error):
            live.model?live.source.apply(live.channels,error):
            plugins::WriteBoundGlobalCurves(app_,Kind::Camera,0,live.channels,error);
        return written?MMS_OK:MMS_E_FAILED;
    }
};

bool InterpolationPanelMessage(MMDApp& app,UINT message,WPARAM wp,LPARAM lp,bool fromMain) {
    const int command=LOWORD(wp);
    if(message==WM_COMMAND && lp &&
       ((command==panel::kInterpCurveCombo && HIWORD(wp)==CBN_SELCHANGE) ||
        (command==panel::kPhysicsFrameCheckbox && HIWORD(wp)==BN_CLICKED))) {
        const auto child=reinterpret_cast<HWND>(lp);
        if(GetDlgItem(app.MainWindow(),command)==child)
            SyncControl(app,child,command==panel::kInterpCurveCombo);
    }
    const auto it=interpolationEditors.find(&app);
    if(it==interpolationEditors.end())return false;
    auto& panel=it->second.panel;
    auto& settings=it->second.settings;
    const bool press=message==WM_LBUTTONDOWN||message==WM_LBUTTONDBLCLK;
    // Only a fresh press is routed through MainWndProc. An existing native
    // capture still owns its moves, release and cancellation in Parent.
    if(press&&panel.mainRoutedPress!=fromMain)return false;
    const bool channelChange=message==WM_COMMAND&&HIWORD(wp)==CBN_SELCHANGE&&
        (command==panel::kInterpCurveCombo||command==panel::kMainComboModel);
    const bool modeChange=message==WM_COMMAND&&command>=kInterpolationMode&&command<kInterpolationAxis+9;
    const bool cancel=message==WM_CANCELMODE||message==WM_CAPTURECHANGED||message==WM_KILLFOCUS||
        (message==WM_ACTIVATEAPP&&!wp)||(message==WM_SHOWWINDOW&&!wp)||
        message==WM_DPICHANGED||message==WM_SIZE||(message==WM_KEYDOWN&&wp==VK_ESCAPE)||
        (message==WM_MOUSEMOVE&&!(wp&MK_LBUTTON))||
        (panel.drag&&panel.mainRoutedPress&&(message==WM_MOUSEMOVE||message==WM_LBUTTONUP)&&
         (GetCapture()!=app.MainWindow()||!panel.drag->journal.Current(app)));
    if((panel.drag||app.PendingTimelineSelectionRow()!=TimelineSelectionRow::None) &&
       (channelChange||modeChange||cancel||press)) {
        if(message==WM_CAPTURECHANGED&&GetCapture()==app.MainWindow())return false;
        // Retire only the native gesture. The plugin router owns its capture
        // independently and validates its own binding after the command.
        panel.drag.reset();
        interpolation_ui::CancelRateDraft(app);
        app.PendingTimelineSelectionRow()=TimelineSelectionRow::None;
        if(GetCapture()==app.MainWindow())ReleaseCapture();
        if(Settings(app)!=&settings)return true;
        if(cancel||press) {
            if(app.CurveDC())SelectionReeval(&app);
            return press||message==WM_KEYDOWN||message==WM_MOUSEMOVE||message==WM_LBUTTONUP;
        }
    }
    if(message==WM_COMMAND&&LOWORD(wp)==kInterpolationMode) {
        ShowInterpolationMenu(app,settings);
        return true;
    }
    if(message==WM_COMMAND&&command>=kInterpolationRate&&command<kInterpolationAxis+9) {
        const bool value=command!=kInterpolationRate;
        const int axis=command>=kInterpolationAxis?command-kInterpolationAxis:-1;
        if(settings.value!=value||settings.axis!=axis) {
            settings.value=value;
            settings.axis=axis;
            ++settings.revision;
        }
        UpdateInterpolationCaption(app);
        SelectionReeval(&app);
        return true;
    }
    if(!settings.value)return false;
    if(press&&panel.drag)return true;
    if(!panel.drag&&!press)return false;
    HWND hwnd=app.MainWindow();RECT client{};GetClientRect(hwnd,&client);
    const RECT plot=BottomCurveRect(&app,client.bottom);
    const POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    if(press&&PtInRect(&plot,point)) {
        if(app.PlaybackActive()||app.SceneMutationInProgress()||!IsWindowEnabled(hwnd)||
           plot.right-plot.left<=1||plot.bottom-plot.top<=1)return true;
        MiniValueSource view;
        if(ShowBoneGroupPreview(app)||!ReadMiniValue(app,view))return true;
        const auto& track=view.channels[view.axis].track;
        if(track.keys[view.end].interpolation==animation_curve::Interpolation::Step)return true;
        const auto [low,high]=MiniRange(track,view.end);
        const auto handles=MiniPoints(track,view.end,low,high);
        const auto design=BottomCurveDesignPoint(plot,point);
        const auto handle=interpolation_ui::HitControl(true,design,handles[1],handles[2]);
        if(!handle)return true;
        const bool outgoing=handle==1;
        const auto identity=view.model?MorphIdentityOf(app,view.model):MorphModelIdentity{};
        const int channel=settings.channel;
        panel.drag=MiniValueDrag{view.model,identity,view.model?nullptr:app.CameraKeys(),view.bone,view.axis,view.end,outgoing,track,track,
            low,high,point,plot,view.channels[view.axis].label,std::move(view.selected),app.SceneGeneration(),channel,view.incoming};
        if(panel.mainRoutedPress&&!panel.drag->journal.Start(app)){panel.drag.reset();return true;}
        SetCapture(hwnd);
        if(GetCapture()!=hwnd && ActiveValuePanel(app)==&panel)panel.drag.reset();
        return true;
    }
    if(!panel.drag)return false;
    if(message==WM_MOUSEMOVE||message==WM_LBUTTONUP) {
        MoveMiniHandle(*panel.drag,point);
        if(message==WM_MOUSEMOVE){SelectionReeval(&app);return true;}
        auto drag=std::move(*panel.drag);panel.drag.reset();
        const bool mainRouted=panel.mainRoutedPress;
        if(GetCapture()==hwnd)ReleaseCapture();
        const auto* current=ActiveValuePanel(app);
        if(!current||current!=&panel||current->drag||!GetClientRect(hwnd,&client))return true;
        const auto released=BottomCurveRect(&app,client.bottom);
        MiniValueSource view;
        if(!GetCapture()&&(!mainRouted||drag.journal.Current(app))&&!app.PlaybackActive()&&
            !app.SceneMutationInProgress()&&EqualRect(&released,&drag.plot)&&
            app.SceneGeneration()==drag.scene&&drag.channel==settings.channel&&
            !SameCurve(drag.original,drag.edited)&&
            (drag.model?MorphIdentityCurrent(app,drag.identity):drag.camera==app.CameraKeys())&&
            ReadMiniValue(app,view)&&
            view.incoming==drag.incoming&&view.model==drag.model&&view.bone==drag.bone&&view.selected==drag.selected&&
            view.axis==drag.axis&&view.end==drag.end&&SameCurve(view.channels[view.axis].track,drag.original)) {
            view.channels[view.axis].track=std::move(drag.edited);
            std::wstring error;
            const bool written=view.incoming.last<0?
                plugins::CommitSignedValue(app,view.incoming,view.channels[view.axis].track,error):
                view.model?view.source.apply(view.channels,error):
                CommonCurveHistory(app)?plugins::WriteBoundGlobalCurves(app,Kind::Camera,0,view.channels,error):
                Write(app,Kind::Camera,0,view.channels,error);
            if(written) {
                if(view.model)NotifyModelRegistered(&app,false);
                else {if(!CommonCurveHistory(app))Refresh(app);NotifyRegistered(&app,Kind::Camera);}
            } else if(!error.empty()) {
                MessageBoxW(hwnd,error.c_str(),Text(app.EnglishUI(),L"値ベジェ",L"Value Bézier",L"数值贝塞尔"),MB_OK|MB_ICONWARNING);
            }
        }
        SelectionReeval(&app);
        return true;
    }
    return false;
}
} // namespace

MmsResult CreateValueDraft(MMDApp& app,const MmsUiCurveParametersV1& view,unsigned handle,
                           std::unique_ptr<plugins::UiCurveDraft>& out) {
    if(view.mode!=MMS_UI_CURVE_VALUE||(handle!=MMS_UI_CURVE_FIRST&&handle!=MMS_UI_CURVE_SECOND))
        return MMS_E_ARGUMENT;
    if(!(view.flags&MMS_UI_CURVE_EDITABLE)||!(view.flags&MMS_UI_CURVE_CONTROLS)||
       (view.flags&(MMS_UI_CURVE_STEP|MMS_UI_CURVE_PREVIEW))||!CommonCurveHistory(app))return MMS_E_NOT_READY;
    auto draft=std::make_unique<ValueDraft>(app,view,handle);
    if(const auto r=draft->Start())return r;
    out=std::move(draft);
    return MMS_OK;
}

MmsResult CommitValueParameter(MMDApp& app,const MmsUiCurveParametersV1& view,unsigned handle,
                               MmsUiGeometryPointV1 request,MmsUiGeometryPointV1 expected) {
    if(view.mode!=MMS_UI_CURVE_VALUE||(handle!=MMS_UI_CURVE_FIRST&&handle!=MMS_UI_CURVE_SECOND))
        return MMS_E_ARGUMENT;
    return ValueDraft(app,view,handle).ApplyParameter(request,expected);
}

void RouteCurvePressThroughMain(MMDApp& app) noexcept {
    const auto it=interpolationEditors.find(&app);
    if(it!=interpolationEditors.end())it->second.panel.mainRoutedPress=true;
}

bool MainRoutesCurvePress(MMDApp& app) noexcept {
    const auto it=interpolationEditors.find(&app);
    return it!=interpolationEditors.end()&&it->second.panel.mainRoutedPress;
}

bool CancelNativeCurveDrag(MMDApp& app) {
    if(!ValueDragActive(app)&&app.PendingTimelineSelectionRow()==TimelineSelectionRow::None)return false;
    InterpolationPanelMessage(app,WM_CANCELMODE,0,0);
    return true;
}

bool HandleCurvePress(MMDApp& app,UINT message,WPARAM wp,LPARAM lp) {
    if(!MainRoutesCurvePress(app))return false;
    if(CancelNativeCurveDrag(app))return true;
    const auto hwnd=app.MainWindow();
    RECT client{};
    GetClientRect(hwnd,&client);
    const auto plot=BottomCurveRect(&app,client.bottom);
    const POINT point{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
    if(!PtInRect(&plot,point))return false;
    const auto* before=interpolation_ui::Current(&app);
    if(!before||app.PlaybackActive()||!IsWindowEnabled(hwnd)||GetCapture())return true;
    const auto revision=before->revision;
    // Focus changes may synchronously commit a child editor, change the
    // selection, resize the plot or even destroy the window.
    if(GetFocus()!=hwnd)SetFocus(hwnd);
    if(GetFocus()!=hwnd||GetCapture()||!MainRoutesCurvePress(app)||!GetClientRect(hwnd,&client))return true;
    const auto currentPlot=BottomCurveRect(&app,client.bottom);
    // A selection can change synchronously without repainting. An identical
    // pixel on a different interval must not inherit the old hit target.
    interpolation_ui::PublishSelection(app);
    const auto* after=interpolation_ui::Current(&app);
    if(!after||after->revision!=revision||!EqualRect(&plot,&currentPlot))return true;
    if(after->valueMode)return InterpolationPanelMessage(app,message,wp,lp,true);
    if(!interpolation_ui::HitControl(false,BottomCurveDesignPoint(plot,point),
                                    after->controls[0].design,after->controls[1].design))return true;
    SetCapture(hwnd);
    if(GetCapture()!=hwnd)return true;
    app.MouseX()=point.x;
    app.MouseY()=point.y;
    if(!BeginInterpolationControlDrag(&app,point)&&GetCapture()==hwnd)ReleaseCapture();
    return true;
}

bool ValueDragActive(MMDApp& app) noexcept {
    const auto it=interpolationEditors.find(&app);
    return it!=interpolationEditors.end()&&it->second.panel.drag.has_value();
}
#endif

bool PublishValueInterpolation(MMDApp& app,interpolation_ui::Publication& publication) {
#if !MMD_ORIGINAL_PROFILE
    const auto* settings=Settings(app);
    if(!settings||!settings->value)return false;
    auto& p=publication.plot;
    p.valueMode=true;
    if(!p.camera) {
        if(app.SelectedModelSlot()>=kModelSlotCount||!app.SelectedModel())return true;
        p.boneIndex=unsigned(mdl::Mdl(app.SelectedModel())->selectedBone);
    }
    // The numeric path does not consume native drag state or call GDI.
    const auto* panel=publication.Painting()?ActiveValuePanel(app):nullptr;
    const auto* drag=panel&&panel->drag?&*panel->drag:nullptr;
    if(!drag&&ShowBoneGroupPreview(app)) {
        if(publication.Painting())bone_curve::DrawPreview(app,int(p.channel));
        return true;
    }
    MiniValueSource view;
    const bool valid=drag||ReadMiniValue(app,view);
    publication.unsupportedSelection=view.unsupportedSelection;
    std::array<POINT,4> points{};
    std::wstring label;
    if(valid) {
        publication.incoming=drag?drag->incoming:view.incoming;
        const auto& track=drag?drag->edited:view.channels[view.axis].track;
        const auto end=drag?drag->end:view.end;
        const auto [low,high]=drag?std::make_pair(drag->bottom,drag->top):MiniRange(track,end);
        const auto& a=track.keys[end-1];
        const auto& b=track.keys[end];
        if(b.frame<=a.frame||!(high>low)||!std::isfinite(high-low))return true;
        points=MiniPoints(track,end,low,high);
        p.preview=drag!=nullptr;
        p.step=b.interpolation==animation_curve::Interpolation::Step;
        p.linear=b.interpolation==animation_curve::Interpolation::Linear;
        p.axis=unsigned(drag?drag->axis:view.axis);
        p.boneIndex=unsigned(drag?drag->bone:view.bone);
        p.xMin=a.frame;
        p.xMax=b.frame;
        p.yMin=low;
        p.yMax=high;
        publication.firstInterval=b.frame>=0&&end==1;
        publication.lastInterval=b.frame>=0&&end+1==track.keys.size();
        publication.startValue=a.value;
        publication.endValue=b.value;
        publication.outWeight=a.outWeight;
        publication.inWeight=b.inWeight;
        if(drag)p.selectedCount=unsigned(drag->selected.size());
        else for(int frame:view.selected)publication.Select(0,unsigned(frame));
        if(!p.step) {
            for(unsigned i=0;i<2;++i) {
                const auto grip=MiniControl(track,end,i==0);
                p.controls[i]={grip.x,grip.y,points[i+1]};
            }
        }
        if(!publication.Painting()) {
            publication.Finish();
            return true;
        }
        label=(drag?drag->label:view.channels[view.axis].label)+L" "+std::to_wstring(a.frame)+L"–"+std::to_wstring(b.frame);
    } else if(!publication.Painting())return true;

    const HDC dc=app.CurveDC();
    const int saved=SaveDC(dc);
    if(!saved)return true;
    SetBkMode(dc,TRANSPARENT);
    HFONT font=reinterpret_cast<HFONT>(SendMessageW(GetDlgItem(app.MainWindow(),530),WM_GETFONT,0,0));
    SelectObject(dc,font?font:GetStockObject(DEFAULT_GUI_FONT));
    RECT title{4,2,124,19};
    if(valid) {
        DrawTextW(dc,label.c_str(),-1,&title,DT_SINGLELINE|DT_CENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
        IntersectClipRect(dc,0,kMiniFirstY,128,128);
        PaintMiniCurve(dc,points,p.step);
        publication.Finish();
    } else {
        DrawTextW(dc,Text(app.EnglishUI(),L"区間がありません",L"No key interval",L"没有关键帧区间"),-1,&title,DT_SINGLELINE|DT_CENTER);
    }
    RestoreDC(dc,saved);
    return true;
#else
    return false;
#endif
}

static std::vector<curve_editor::Collection> BoneDisplayCollections(MMDApp*app,unsigned char*model){
    const auto&record=*mdl::Mdl(model);
    const auto*groups=mdl::DisplayGroups(model);
    const auto*rows=mdl::RigidGroups(model);
    std::vector<int> membership(record.boneCount,-1);
    // The native display table may list a bone more than once. Keep a single
    // editable track under its first display frame rather than duplicate keys.
    if(rows&&groups){
        for(std::uint32_t i=0;i<record.rigidBodyCount;++i){
            const auto&row=rows[i];
            if(mikumikustudio::mdl::FrameTargetIndex(row)<record.boneCount&&mikumikustudio::mdl::FrameGroupIndex(row)<mikumikustudio::mdl::DisplayGroupCount(record)&&
               membership[mikumikustudio::mdl::FrameTargetIndex(row)]<0)
                membership[mikumikustudio::mdl::FrameTargetIndex(row)]=mikumikustudio::mdl::FrameGroupIndex(row);
        }
    }
    if(groups&&mikumikustudio::mdl::DisplayGroupCount(record)>0&&record.displayRootBone<record.boneCount&&
       membership[record.displayRootBone]<0)
        membership[record.displayRootBone]=0;
    std::vector<curve_editor::Collection> result;
    result.reserve(record.boneCount);
    for(const int group:membership){
        if(group<0){
            result.push_back({"display-unassigned",Text(app->EnglishUI(),L"未分類",L"Unassigned",L"未分组")});
        }else{
            auto label=text_encoding::DisplayGroupLabel(groups[group],UiUsesEnglishNames(app->EnglishUI()));
            if(label.empty())label=Text(app->EnglishUI(),L"表示枠 ",L"Display frame ",L"显示枠 ")+std::to_wstring(group);
            result.push_back({"display"+std::to_string(group),std::move(label)});
        }
    }
    return result;
}

void OpenInterpolation(MMDApp*app,bool visible){
    if(!app)return;
    const int selected=
#if !MMD_ORIGINAL_PROFILE
        Settings(*app)?Settings(*app)->channel:
#endif
        int(SendMessageA(GetDlgItem(app->MainWindow(),panel::kInterpCurveCombo),CB_GETCURSEL,0,0));
    static const char*const mainIds[]={"x","y","z","rx","ry","rz","sx","sy","sz"};
    if(app->state.optflag[0]!=0){
#if !MMD_ORIGINAL_PROFILE
        if(ActiveValuePanel(*app)) {
            static const char* const cameraIds[]={"x","y","z","rx","ry","rz","distance","fov"};
            const int axis=MiniAxis(*app);
            if(axis>=0)OpenScene(app,visible,cameraIds[axis]);
            return;
        }
#endif
        static const char*const camera[]={"x","y","z","rx","distance","fov"};
        OpenScene(app,visible,camera[selected>=0&&selected<6?selected:3]);return;
    }
    unsigned char*model=app->SelectedModel();const auto*record=model?mdl::Mdl(model):nullptr;
    if(!record||!record->boneTable||record->selectedBone<0||std::uint32_t(record->selectedBone)>=record->boneCount)return;
    const int initialBone=record->selectedBone;const auto identity=MorphIdentityOf(*app,model);
    curve_editor::Session session;session.id="mms.interpolation.bone";session.language=app->EnglishUI();
    BindCommonCurveHistory(session,app);
    session.currentFrame=[app]{return double(app->CurrentFrame());};
    session.seek=[app,identity](int frame){
        if(MorphIdentityCurrent(*app,identity))SeekMain(*app,frame);};
    bool initiallyAuthored=false;
#if !MMD_ORIGINAL_PROFILE
    if(CommonCurveHistory(*app)){bone_curve::Tracks tracks;initiallyAuthored=bone_curve::ReadDetached(model,initialBone,tracks);}
    else
#endif
    initiallyAuthored=bone_curve::Has(model,initialBone);
    int initialAxis=selected>=0&&selected<3?selected:selected==4?6:3;
    session.initialSource=initiallyAuthored?1:0;
#if !MMD_ORIGINAL_PROFILE
    if(const auto* settings=Settings(*app)){
        session.initialSource=settings->value?1:0;
        if(settings->value)initialAxis=MiniAxis(*app);
        if(initialAxis<0)return;
    }
#endif
    for(bool freeCurves : {false,true}) {
    struct Entry{curve_editor::Source source;std::vector<curve_editor::Channel> baseline;
#if !MMD_ORIGINAL_PROFILE
        BoneCurveCollector collect;
#endif
    };
    auto entries=std::make_shared<std::vector<Entry>>();
    for(std::uint32_t bone=0;bone<record->boneCount;++bone){
        Entry entry;entry.source=BoneSource(app,identity,int(bone),int(bone)==initialBone,freeCurves
#if !MMD_ORIGINAL_PROFILE
            ,&entry.collect
#endif
        );entries->push_back(std::move(entry));
    }
    curve_editor::Source source;source.id=freeCurves?"bones.free":"bones";
    source.label=text_encoding::ModelLabel(*record,UiUsesEnglishNames(app->EnglishUI()))+L" · "+
        Text(app->EnglishUI(),freeCurves?L"値ベジェ":L"MMD 補間率",freeCurves?L"Value Bézier":L"MMD rate",freeCurves?L"数值贝塞尔":L"MMD 速率");
    source.initialMainChannel="bone"+std::to_string(initialBone)+"/"+mainIds[initialAxis];
    const auto displayCollections=BoneDisplayCollections(app,model);
    source.initialExpandedCollection="object/"+displayCollections[initialBone].id+"/bone"+std::to_string(initialBone);
    source.linkAdjacentControls=[app]{return LinkAdjacent(*app);};
    source.read=[app,identity,entries,initialBone](std::vector<curve_editor::Channel>&channels,std::wstring&error){
        if(!MorphIdentityCurrent(*app,identity)){error=ModelGoneMessage(*app,identity);return false;}
        const auto&record=*mdl::Mdl(identity.model);channels.clear();
        const auto displayCollections=BoneDisplayCollections(app,identity.model);
        for(std::size_t bone=0;bone<entries->size();++bone){
            auto&entry=(*entries)[bone];std::vector<curve_editor::Channel> part;
            if(!entry.source.read(part,error))return false;
            const std::string prefix="bone"+std::to_string(bone);
            const std::wstring object=text_encoding::ModelLabel(record,UiUsesEnglishNames(app->EnglishUI()));
            const std::wstring name=text_encoding::BoneLabel(record.boneTable[bone],UiUsesEnglishNames(app->EnglishUI()));
            for(std::size_t c=0;c<part.size();++c){
                auto&channel=part[c];channel.id=prefix+"/"+channel.id;
                channel.selected=int(bone)==initialBone;
                if(!channel.interpolationGroup.empty())channel.interpolationGroup=prefix+"/"+channel.interpolationGroup;
                if(c<9){
                    const char*category=c<3?"position":c<6?"rotation":"scale";
                    const auto label=c<3?Text(app->EnglishUI(),L"移動",L"Position",L"位移"):
                        c<6?Text(app->EnglishUI(),L"回転",L"Rotation",L"旋转"):Text(app->EnglishUI(),L"拡大",L"Scale",L"缩放");
                    channel.collections={{"object",object},displayCollections[bone],{prefix,name},{category,label}};
                }else channel.collections={{"object",object},{"state",Text(app->EnglishUI(),L"状態",L"State",L"状态")}};
            }
            entry.baseline=part;channels.insert(channels.end(),part.begin(),part.end());
        }
        return true;
    };
#if !MMD_ORIGINAL_PROFILE
    if(CommonCurveHistory(*app)) source.subdivide=[entries,freeCurves](auto& channels,std::size_t selected,
            int frame,std::size_t& index,std::wstring& error) {
        if (selected>=channels.size()) return false;
        std::size_t offset=0;
        for(const auto& entry:*entries) {
            const auto count=entry.baseline.size();
            if(count<9 || offset+count>channels.size()) return false;
            if(selected>=offset+count) {offset+=count;continue;}
            if(!freeCurves) {
                if(!entry.source.subdivide)return false;
                std::vector<curve_editor::Channel> part(channels.begin()+offset,channels.begin()+offset+count);
                if(!entry.source.subdivide(part,selected-offset,frame,index,error))return false;
                std::move(part.begin(),part.end(),channels.begin()+offset);
                return true;
            }
            // Quaternion playback interpolates between the union of rotation
            // frames. Sample all three Euler components before changing any.
            if (selected<offset+3 || selected>=offset+6) return false;
            for(std::size_t axis=offset+3;axis<offset+6;++axis) {
                auto& lane=channels[axis];
                if(!lane.sample)return false;
                const double value=lane.sample(lane,frame).value;
                std::size_t at=0;std::string detail;
                const auto result=animation_curve::InsertPreservingShape(lane.track,frame,at,detail);
                if(result==animation_curve::InsertResult::Rejected){error=L"无法在这里拆分旋转曲线。";return false;}
                if(result==animation_curve::InsertResult::Inserted)lane.track.keys[at].value=value;
                if(axis==selected)index=at;
            }
            return true;
        }
        return false;
    };
#endif
    source.apply=[app,entries](const std::vector<curve_editor::Channel>&channels,std::wstring&error){
        std::size_t offset=0;int changed=-1;std::vector<curve_editor::Channel> target;
#if !MMD_ORIGINAL_PROFILE
        std::vector<plugins::BoneCurveEdit> edits;plugins::DisplayCurveRows display;bool hasDisplay=false;
        if(CommonCurveHistory(*app)){
            // Validate every channel before selecting the changed bones. An
            // unchanged peer must not hide a malformed flag or foreign id.
            std::size_t at=0;
            for(const auto& entry:*entries)for(const auto& before:entry.baseline){
                if(at>=channels.size()||channels[at].id!=before.id||
                    channels[at].track.discrete!=before.track.discrete){
                    error=L"骨骼集合通道不匹配，请刷新后重试。";return false;
                }
                ++at;
            }
            if(at!=channels.size()){error=L"骨骼集合通道数量不匹配。";return false;}
        }
#endif
        const auto same=[](const curve_editor::Channel&a,const curve_editor::Channel&b){
            if(a.id!=b.id||a.nativeControls!=b.nativeControls||a.track.keys.size()!=b.track.keys.size())return false;
            for(std::size_t i=0;i<a.track.keys.size();++i){const auto&x=a.track.keys[i];const auto&y=b.track.keys[i];
                if(x.frame!=y.frame||x.value!=y.value||x.inWeight!=y.inWeight||x.outWeight!=y.outWeight||x.inSlope!=y.inSlope||x.outSlope!=y.outSlope||x.interpolation!=y.interpolation||x.tangent!=y.tangent)return false;}
            return true;
        };
        for(std::size_t bone=0;bone<entries->size();++bone){
            const auto&baseline=(*entries)[bone].baseline;
            if(offset+baseline.size()>channels.size()){error=L"骨骼集合通道不匹配。";return false;}
            bool different=false;
            for(std::size_t c=0;c<baseline.size();++c)different=different||!same(channels[offset+c],baseline[c]);
            if(different){
#if !MMD_ORIGINAL_PROFILE
                if(CommonCurveHistory(*app)){
                    std::vector<curve_editor::Channel> native(channels.begin()+offset,channels.begin()+offset+baseline.size());
                    const std::string prefix="bone"+std::to_string(bone)+"/";
                    for(auto& channel:native){if(channel.id.rfind(prefix,0)!=0){error=L"骨骼集合目标不匹配。";return false;}channel.id.erase(0,prefix.size());}
                    if(!(*entries)[bone].collect(native,edits,display,hasDisplay,error))return false;
                    offset+=baseline.size();continue;
                }
#endif
                if(changed>=0){error=L"一次操作只能编辑一根骨骼；跨骨骼集合用于对比查看。";return false;}
                changed=int(bone);target.assign(channels.begin()+offset,channels.begin()+offset+baseline.size());
            }
            offset+=baseline.size();
        }
        if(offset!=channels.size()){error=L"骨骼集合通道不匹配。";return false;}
#if !MMD_ORIGINAL_PROFILE
        if(CommonCurveHistory(*app))return plugins::WriteBoundBoneCurves(*app,unsigned(app->SelectedModelSlot()),edits,hasDisplay?&display:nullptr,error);
#endif
        if(changed<0)return true;
        auto native=target;
        const std::string prefix="bone"+std::to_string(changed)+"/";
        for(auto&channel:native){
            if(channel.id.rfind(prefix,0)!=0){error=L"骨骼集合目标不匹配。";return false;}
            channel.id.erase(0,prefix.size());
        }
        auto&entry=(*entries)[changed];
        if(!entry.source.apply(native,error))return false;
        entry.baseline=std::move(target);return true;
    };

    BindSelection(source,app,[app,identity](const std::string& channel,const std::vector<int>* frames)->std::vector<int>{
        if(!MorphIdentityCurrent(*app,identity)||channel.rfind("bone",0)!=0)return {};
        char* end=nullptr;const long bone=std::strtol(channel.c_str()+4,&end,10);
        const auto& record=*mdl::Mdl(identity.model);
        if(!end||*end!='/'||bone<0||std::uint32_t(bone)>=record.boneCount)return {};
        const std::string lane=end+1;
        if(lane=="visible"||lane.rfind("ik/",0)==0)
            return NativeSelection(mdl::DisplayKeys(identity.model), mdl::KeyPoolCapacity(mdl::DisplayKeys(identity.model)),0,frames);
        return NativeSelection(mdl::BoneKeys(identity.model),mdl::BoneKeyCapacity(record),std::size_t(bone),frames);
    });
    BindModelHistorySource(source,session,app,identity);
    session.sources.push_back(std::move(source));
    }
    BindTransport(session,app);curve_editor::Open(app->Hwnd(),std::move(session),visible);
}

void NotifyRegistered(MMDApp*app,Kind kind,int slot){
    if(app)curve_editor::NotifySourceChanged(app->Hwnd(),std::to_string(int(kind))+"/"+std::to_string(slot));
}
thread_local LegacyRegistrationBatch* LegacyRegistrationBatch::active_=nullptr;
LegacyRegistrationBatch::LegacyRegistrationBatch(MMDApp* app) noexcept:app_(app),previous_(active_){active_=this;}
void LegacyRegistrationBatch::Flush() noexcept {
    if(!app_||flushing_)return;
    flushing_=true;
    bool legacy=true;
#if !MMD_ORIGINAL_PROFILE
    legacy=plugins::BoundNativePoseHistory(app_)==nullptr;
#endif
    for(std::size_t index=0;index<frames_.size();++index){
        auto& frames=frames_[index];if(frames.empty())continue;
        const auto kind=index<4?static_cast<Kind>(index):Kind::Accessory;
        const int slot=index<4?0:static_cast<int>(index-4);
        if(legacy)try{
            std::sort(frames.begin(),frames.end());frames.erase(std::unique(frames.begin(),frames.end()),frames.end());
            ReconcileRegisteredFrames(*app_,kind,slot,frames);
        }catch(...){}
        // A failed best-effort reconciliation cannot be retried against a
        // different native state. Keep storage for subsequent batch writes.
        frames.clear();
        try{NotifyRegistered(app_,kind,slot);}catch(...){}
    }
    flushing_=false;
}
LegacyRegistrationBatch::~LegacyRegistrationBatch() noexcept {
    // Unlink before any reconciliation/notification can reenter a window.
    auto** link=&active_;
    while(*link&&*link!=this)link=&(*link)->previous_;
    if(*link==this)*link=previous_;
    Flush();
}
void FlushLegacyRegistrations(MMDApp* app) noexcept {
    if(!app)return;
    LegacyRegistrationBatch* outer=nullptr;
    for(auto* batch=LegacyRegistrationBatch::active_;batch;batch=batch->previous_)if(batch->app_==app)outer=batch;
    if(outer)outer->Flush();
}
void NotifyLegacyRegistered(MMDApp* app,Kind kind,int slot,int frame) noexcept {
    if(!app)return;
    // The unbound registrar has already written its key. A refresh failure
    // cannot roll it back or cross the window-procedure exception boundary.
    bool legacy=true;
#if !MMD_ORIGINAL_PROFILE
    legacy=plugins::BoundNativePoseHistory(app)==nullptr;
#endif
    if(legacy){
        LegacyRegistrationBatch* outer=nullptr;
        for(auto* batch=LegacyRegistrationBatch::active_;batch;batch=batch->previous_)if(batch->app_==app)outer=batch;
        if(outer){
            std::size_t index=0;bool valid=true;
            switch(kind){
            case Kind::Camera:index=0;break;case Kind::Light:index=1;break;
            case Kind::Shadow:index=2;break;case Kind::Gravity:index=3;break;
            case Kind::Accessory:valid=slot>=0&&slot<255;if(valid)index=std::size_t(slot)+4;break;
            default:valid=false;break;
            }
            if(valid&&frame>=0&&frame<=frame_limits::maximum)try{outer->frames_[index].push_back(frame);}catch(...){}
            return;
        }
        try{ReconcileRegisteredFrame(*app,kind,slot,frame);}catch(...){}
    }
    try{NotifyRegistered(app,kind,slot);}catch(...){}
}
void NotifyModelRegistered(MMDApp*app,bool morph){
    if(!app)return;
    unsigned char*model=app->SelectedModel();
    const mdl::ModelRecord*record=model?mdl::Mdl(model):nullptr;
    if(!record)return;
    if(morph)curve_editor::NotifySourceChanged(app->Hwnd(),"morph");
    else if(record->selectedBone>=0){
        curve_editor::NotifySourceChanged(app->Hwnd(),"bones");
        curve_editor::NotifySourceChanged(app->Hwnd(),"bones.free");
    }
}
void CreateControls(MMDApp*app,void*window){
    HWND hwnd=static_cast<HWND>(window);
    HWND button=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,22,22,hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(curve_editor::kAccessoryCurve)),GetModuleHandleW(nullptr),nullptr);
    SendMessageW(button,WM_SETFONT,SendMessageW(GetDlgItem(hwnd,472),WM_GETFONT,0,0),TRUE);
    HWND interpolation=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,22,22,hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(curve_editor::kInterpolationCurve)),GetModuleHandleW(nullptr),nullptr);
    SendMessageW(interpolation,WM_SETFONT,SendMessageW(GetDlgItem(hwnd,472),WM_GETFONT,0,0),TRUE);
#if !MMD_ORIGINAL_PROFILE
    const auto [editor,created]=interpolationEditors.try_emplace(app);
    // A shell without a native selector starts on the usual rotation
    // channel. A present but invalid native selection remains unavailable.
    if(created&&!GetDlgItem(hwnd,panel::kInterpCurveCombo))
        ChangeChannel(editor->second.settings,app->CameraMode()!=0,MMS_UI_CURVE_CHANNEL_ROTATION);
    for(int id:{panel::kInterpCurveCombo,panel::kPhysicsFrameCheckbox})
        BindInterpolationControl(*app,GetDlgItem(hwnd,id),id,!created);
    for(int id:kPanelComboIds)BindPanelSelector(GetDlgItem(hwnd,id),id);
    for(int id:kMorphComboIds)BindPanelSelector(GetDlgItem(hwnd,id),id);
    CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP,0,0,0,0,hwnd,
        reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kInterpolationMode)),GetModuleHandleW(nullptr),nullptr);
#endif
    // MMS: no panel "read" button - `.x` motion travels in the camera / light
    // VMD (accessory_motion_io.hpp); the File menu entry still imports a curve
    // motion into the selected accessory.
    // The four expression launchers live at the left edge of the four expression
    // panel selectors; LayoutMorphControls places them.
    for(int lane=0;lane<kMorphLaneCount;++lane){
        HWND morph=CreateWindowExW(0,L"BUTTON",L"",WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,
            kMorphLauncherWidth,kMorphLauncherHeight,hwnd,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kMorphCurveLane[lane])),GetModuleHandleW(nullptr),nullptr);
        SendMessageW(morph,WM_SETFONT,SendMessageW(GetDlgItem(hwnd,472),WM_GETFONT,0,0),TRUE);
    }
    SetWindowSubclass(hwnd,Parent,curve_editor::kAccessoryCurve,reinterpret_cast<DWORD_PTR>(app));
    Localize(app);
}
void LayoutControls(MMDApp*app){
    if(!app)return;HWND hwnd=app->MainWindow();if(!GetDlgItem(hwnd,curve_editor::kAccessoryCurve))return;
    const bool deferPaint=app->bottomPanelSizing.relayout||(!MMD_ORIGINAL_PROFILE&&ui::LayoutBatch::IsCollecting());
    const auto Move=[deferPaint](HWND owner,int id,int x,int y,int w,int h){
        ui::MoveLayoutControl(owner,id,x,y,w,h,deferPaint);
    };
    RECT anchor=Rect(hwnd,474),combo=Rect(hwnd,471);
    const int x=anchor.left;
    Move(hwnd,471,x,combo.top,99,150);
    Move(hwnd,curve_editor::kAccessoryCurve,x+103,combo.top-1,22,22);
    RECT autoBox=Rect(hwnd,530);
    const RECT interpolationCombo=Rect(hwnd,panel::kInterpCurveCombo);
#if !MMD_ORIGINAL_PROFILE
    RECT client{};GetClientRect(hwnd,&client);
    const auto layout=BottomTemplate(app,client.bottom);
    const int modeLeft=BottomPanelX(app,145);
    Move(hwnd,kInterpolationMode,modeLeft,layout.Y(client.bottom-157),
         BottomPanelX(app,212)-modeLeft,ui_scale::Pixels(17));
    SendMessageW(GetDlgItem(hwnd,kInterpolationMode),WM_SETFONT,
        SendMessageW(GetDlgItem(hwnd,530),WM_GETFONT,0,0),FALSE);
#endif
    constexpr int launcherSize=18;
    Move(hwnd,curve_editor::kInterpolationCurve,interpolationCombo.right-launcherSize,
         autoBox.top+(autoBox.bottom-autoBox.top-launcherSize)/2,launcherSize,launcherSize);
    // Equal field columns. Labels are right aligned separately, not embedded
    // into the field. The current native panel uses logical (virtualised) px.
    for(int row=0;row<3;++row)for(int col=0;col<(row==2?2:3);++col){
        int id=478+row*3+col;
        if(row==2)id=484+col;
        RECT old=Rect(hwnd,id);
        Move(hwnd,id,x+20+col*58,old.top,36,18);
        SendMessageW(GetDlgItem(hwnd,id),EM_SETMARGINS,EC_LEFTMARGIN|EC_RIGHTMARGIN,MAKELPARAM(4,4));
    }
    RECT last=Rect(hwnd,485);Move(hwnd,487,x+116,last.top-2,68,22);
    if(!deferPaint)
        ShowControls(app,app->state.optflag[0]!=0&&app->state.optflag[3]!=0);
}
void LayoutMorphControls(MMDApp*app){
    if(app==nullptr)return;
    HWND hwnd=app->MainWindow();
    if(hwnd==nullptr)return;
    const bool deferPaint=app->bottomPanelSizing.relayout||(!MMD_ORIGINAL_PROFILE&&ui::LayoutBatch::IsCollecting());
    const auto move=[&](int id,int x,int y,int w,int h){ui::MoveLayoutControl(hwnd,id,x,y,w,h,deferPaint);};
    for(int lane=0;lane<kMorphLaneCount;++lane){
        HWND button=GetDlgItem(hwnd,kMorphCurveLane[lane]);
        HWND combo=GetDlgItem(hwnd,kMorphComboIds[lane]);
        HWND arrow=GetDlgItem(hwnd,kMorphPrevArrowIds[lane]);
        if(button==nullptr||combo==nullptr||arrow==nullptr)continue;
        const RECT arrowRect=Rect(hwnd,kMorphPrevArrowIds[lane]);
        const RECT comboRect=Rect(hwnd,kMorphComboIds[lane]);
        // The selector's original left edge is a fixed 16 px right of its own
        // previous arrow, which no other code moves.  Deriving the position from
        // that arrow rather than from the selector's current rect is what keeps
        // this idempotent: a second relayout cannot narrow the selector again.
        const int left=arrowRect.left+kMorphComboArrowOffset;
        // The right edge is unchanged, so the forward arrow beside it stays put.
        move(kMorphComboIds[lane],left+kMorphLauncherWidth,comboRect.top,kMorphComboNarrowWidth,
             kMorphComboHeight);
        // Set dropped width before locking collapsed height: Win32 resets
        // CB_SETITEMHEIGHT(-1) on both MoveWindow and CB_SETDROPPEDWIDTH.
        SendMessageW(combo,CB_SETDROPPEDWIDTH,240,0);
        ui::SetComboCollapsedHeight(combo,kMorphLauncherHeight);
        // Align the entire row to the selector's actual collapsed rectangle (22 px);
        // ResizeBottomPanelControls re-applies the scaled height after font updates.
        const RECT aligned=Rect(hwnd,kMorphComboIds[lane]);
        const int rowTop=static_cast<int>(aligned.top);
        const int rowHeight=static_cast<int>(aligned.bottom-aligned.top);
        move(kMorphCurveLane[lane],left,rowTop,kMorphLauncherWidth,rowHeight);
        move(kMorphPrevArrowIds[lane],arrowRect.left,rowTop,
             arrowRect.right-arrowRect.left,rowHeight);
        const RECT next=Rect(hwnd,kMorphNextArrowIds[lane]);
        move(kMorphNextArrowIds[lane],next.left,rowTop,
             next.right-next.left,rowHeight);
        // Keep sibling windows disjoint so the slider never paints across the selector.
        HWND slider=GetDlgItem(hwnd,kMorphSliderIds[lane]);
        const RECT sliderRect=Rect(hwnd,kMorphSliderIds[lane]);
        const int sliderTop=rowTop+rowHeight+2;
        const int sliderHeight=std::max(1,std::min(25,
            rowTop+48-sliderTop));
        move(kMorphSliderIds[lane],sliderRect.left,sliderTop,
             sliderRect.right-sliderRect.left,sliderHeight);
        if(!deferPaint)for(HWND control:{arrow,button,combo,GetDlgItem(hwnd,kMorphNextArrowIds[lane]),slider})
            RedrawWindow(control,nullptr,nullptr,RDW_INVALIDATE|RDW_ERASE|RDW_FRAME);
    }
    if(!deferPaint)ShowMorphControls(app);
}
void Localize(MMDApp*app){
    if(!app)return;const unsigned lang=app->EnglishUI();HWND hwnd=app->MainWindow();
#if !MMD_ORIGINAL_PROFILE
    UpdateInterpolationCaption(*app);
#endif
    SetWindowTextW(GetDlgItem(hwnd,curve_editor::kAccessoryCurve),Text(lang,L"カーブエディターを開く",L"Open curve editor",L"打开曲线编辑器"));
    SetWindowTextW(GetDlgItem(hwnd,curve_editor::kInterpolationCurve),Text(lang,L"補間カーブエディターを開く",L"Open interpolation curve editor",L"打开插值曲线编辑器"));
    for(int lane=0;lane<kMorphLaneCount;++lane)
        SetWindowTextW(GetDlgItem(hwnd,kMorphCurveLane[lane]),MorphCaption(lang,lane).c_str());
    SetWindowTextW(GetDlgItem(hwnd,472),Text(lang,L"追加",L"Load",L"载入"));
    SetWindowTextW(GetDlgItem(hwnd,487),Text(lang,L"登録",L"Key",L"登记"));
    HMENU menu=GetMenu(hwnd),file=menu?GetSubMenu(menu,0):nullptr;
    if(file){const wchar_t*caption=Text(lang,L"選択中のアクセサリのモーション読込（VMD）…",L"Load selected accessory motion (VMD)…",L"载入当前附件动作（VMD）…");
        const UINT flags=MF_STRING|((app->CameraMode()!=0&&app->AccessorySlot(app->SelectedAccessorySlot()))?MF_ENABLED:MF_GRAYED);
        if (GetMenuState(file, curve_editor::kAccessoryMotionMenu, MF_BYCOMMAND) == UINT(-1)) {
            constexpr UINT kSaveMotionCommand = 210;
            const int count = GetMenuItemCount(file);
            UINT insertion = UINT(count);
            for (int position = 0; position < count; ++position) {
                if (GetMenuItemID(file, position) != kSaveMotionCommand) continue;
                insertion = UINT(position + 1);
                break;
            }
            InsertMenuW(file, insertion, MF_BYPOSITION | flags,
                        curve_editor::kAccessoryMotionMenu, caption);
        } else {
            ModifyMenuW(file, curve_editor::kAccessoryMotionMenu, MF_BYCOMMAND | flags,
                        curve_editor::kAccessoryMotionMenu, caption);
        }
    }
    curve_editor::SetLanguage(hwnd,lang);
}
void ShowControls(MMDApp*app,bool show){
    if(!app)return;
    ShowWindow(GetDlgItem(app->MainWindow(),curve_editor::kAccessoryCurve),show?SW_SHOWNA:SW_HIDE);
    bool targetAvailable=app->state.optflag[0]!=0;
    if(!targetAvailable){
        unsigned char*model=app->SelectedModel();
        const mdl::ModelRecord*record=model?mdl::Mdl(model):nullptr;
        targetAvailable=record!=nullptr&&record->boneTable!=nullptr&&record->selectedBone>=0&&
            static_cast<std::uint32_t>(record->selectedBone)<record->boneCount;
    }
    HWND interpolation=GetDlgItem(app->MainWindow(),curve_editor::kInterpolationCurve);
    ShowWindow(interpolation,SW_SHOWNA);
    EnableWindow(interpolation,targetAvailable?TRUE:FALSE);
    ShowMorphControls(app);
}
bool Command(MMDApp*app,unsigned id){
    if(id==curve_editor::kAccessoryCurve){Open(app);return true;}
    for(int lane=0;lane<kMorphLaneCount;++lane)
        if(id==kMorphCurveLane[lane]){OpenMorph(app,lane);return true;}
    return false;
}
void DrawLabels(MMDApp*app,void*dc){
    HWND hwnd=app->MainWindow();HDC hdc=static_cast<HDC>(dc);
    const wchar_t*labels[]={L"X",L"Y",L"Z",L"Rx",L"Ry",L"Rz",L"Si",L"Tr"};
    auto old=SelectObject(hdc,reinterpret_cast<HFONT>(SendMessageW(GetDlgItem(hwnd,478),WM_GETFONT,0,0)));
    int oldMode=SetBkMode(hdc,TRANSPARENT);
    auto oldColor=SetTextColor(hdc,RGB(app->UiTextRed(),app->UiTextGreen(),app->UiTextBlue()));
    for(int c=0;c<8;++c){RECT r=Rect(hwnd,478+c);r.right=r.left-4;r.left=r.right-17;DrawTextW(hdc,labels[c],-1,&r,DT_RIGHT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);}
    SetTextColor(hdc,oldColor);SetBkMode(hdc,oldMode);SelectObject(hdc,old);
}
}
