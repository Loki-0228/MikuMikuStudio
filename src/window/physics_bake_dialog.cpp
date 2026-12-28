#include "baking_menu_commands.hpp"
#include "bake_error_text.hpp"
#include "physics_settings_controls.hpp"
#include "physics_dialog_layout.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/ui_translation.hpp"
#include "mikumikustudio/ui_message.hpp"
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <CommCtrl.h>
#include <CommDlg.h>
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/physics_backend.hpp"
#include "mikumikustudio/physics_bake.hpp"
#include "mikumikustudio/model_motion_bake.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../physics/physics_engine_settings.hpp"
#include "../plugins/json.hpp"
#include "../plugins/physics_solver_registry.hpp"
#endif
#include "../io/vmd_save_output.hpp"
#include "mikumikustudio/alembic_export.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/ui_language.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <charconv>
#include <clocale>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace mikumikustudio::bake {
namespace {
constexpr int Start=100,End=101,Last=102,Keys=104,Selected=105,Presets=106,Advanced=107,Details=108,
    Bar=109,Status=110,Name=126,Save=127,Load=128,
    ClearCurrent=130,ClearAll=131,ClearNote=132,Info=133,
    Step=140,Channels=141,ChannelSummary=142,Preview=145,Engine=146,EngineLabel=147,
    ModeList=170,StepLabel=171,
    PositionTolerance=172,RotationTolerance=173,ScaleTolerance=174,
    PositionLabel=175,RotationLabel=176,ScaleLabel=177,OmitLegacyScale=178,
    GroupList=160,FieldList=161,FieldAll=162,FieldNone=163,ChannelNote=164,GroupLabel=165,GroupAll=167,
    EngineSettingsBase=3710;
enum class BakeKind { Keyframes, Physics };
constexpr int OptionsRow(BakeKind kind) { return kind==BakeKind::Physics?114:46; }
constexpr int MainHeight(BakeKind kind) { return OptionsRow(kind)+87; }
bool previewEnabled = true;
struct EngineChoice {
    physics_backend::Engine builtin = physics_backend::Engine::Bullet275;
    std::uint64_t solver = 0;
};
#if !MMD_ORIGINAL_PROFILE
struct EngineSettingControl {
    const physics_engine_settings::Item* item = nullptr;
    HWND label = nullptr;
    HWND control = nullptr;
    HWND range = nullptr;
    int id = 0;
};
#endif
struct Context {
    MMDApp* app{};Request request;bool advanced=false,details=false,running=false,cancel=false,clear=false,channels=false;
    physics_settings_controls::Editor controls;
    BakeKind kind=BakeKind::Keyframes;
    bool sceneKeyframes=false;
    HWND tooltip{};std::map<int,std::wstring> tips;
    std::vector<channel_bake::Group> groups;
    int shown=-1;
    model_motion_bake::Mode mode=model_motion_bake::Mode::Resample;
    std::vector<EngineChoice> engines;
#if !MMD_ORIGINAL_PROFILE
    physics_engine_settings::Schema engineSchema;
    std::vector<EngineSettingControl> engineControls;
    HWND solverGroup = nullptr;
    HWND presetGroup = nullptr;
    physics_dialog_layout::ScrollState advancedScroll;
#endif
};
void EnableInputs(HWND d,Context& c,bool enabled);
bool IsPhysics(const Context& c) { return c.kind==BakeKind::Physics; }
bool IsModel(const Context& c) { return c.request.channelScope==channel_bake::Scope::Model; }
using MotionMode=model_motion_bake::Mode;
bool HasModes(const Context& c){return !IsPhysics(c)&&IsModel(c);}
bool UsesTolerance(const Context& c){return c.mode==MotionMode::Reduce||c.mode==MotionMode::LegacyFile;}
bool VisibleGroup(const Context& c,const channel_bake::Group& group){
    return c.mode==MotionMode::Resample||group.kind==channel_bake::Kind::Bones||
        (c.mode==MotionMode::LegacyFile&&group.kind==channel_bake::Kind::Morph);
}
const wchar_t* Text(const Context& c,const wchar_t* zh,const wchar_t* en,const wchar_t* ja) {
    return c.app->EnglishUI()==kUiChinese?zh:c.app->EnglishUI()==kUiEnglish?en:ja;
}
std::wstring Value(HWND dlg,int id) {
    HWND edit=GetDlgItem(dlg,id);int n=GetWindowTextLengthW(edit);
    std::wstring text(n+1,L'\0');GetWindowTextW(edit,text.data(),n+1);text.resize(n);return text;
}
void Set(HWND dlg,int id,const std::wstring& value){SetDlgItemTextW(dlg,id,value.c_str());}
bool Integer(HWND dlg,int id,int& value){char text[256]{};GetDlgItemTextA(dlg,id,text,sizeof text);return frame_limits::Parse(text,value);}
HWND Control(HWND dlg,const wchar_t* kind,const wchar_t* text,DWORD style,int id,int x,int y,int w,int h) {
    RECT r{x,y,x+w,y+h};MapDialogRect(dlg,&r);
    auto child=CreateWindowExW(wcscmp(kind,L"EDIT")==0?WS_EX_CLIENTEDGE:0,kind,text,
        WS_CHILD|WS_VISIBLE|style,r.left,r.top,r.right-r.left,r.bottom-r.top,dlg,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
#if !MMD_ORIGINAL_PROFILE
    if (_wcsicmp(kind, WC_COMBOBOXW) == 0) ui::GuardTrackbarSelector(child, true);
#endif
    SendMessageW(child,WM_SETFONT,SendMessageW(dlg,WM_GETFONT,0,0),TRUE);return child;
}
void Label(HWND d,const wchar_t* t,int x,int y,int w,int h=12){Control(d,L"STATIC",t,0,-1,x,y,w,h);}
void Tip(HWND d,Context& c,int id,const wchar_t* text) {
    c.tips[id]=text;TOOLINFOW info{sizeof info};info.uFlags=TTF_IDISHWND|TTF_SUBCLASS;info.hwnd=d;
    info.uId=reinterpret_cast<UINT_PTR>(GetDlgItem(d,id));info.lpszText=c.tips[id].data();
    SendMessageW(c.tooltip,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&info));
}
std::wstring Wide(const std::string& input) {
    if(input.empty())return std::wstring();
    const int n=MultiByteToWideChar(CP_UTF8,0,input.c_str(),-1,nullptr,0);
    if(n<=0)return std::wstring();
    std::wstring out(size_t(n),L'\0');MultiByteToWideChar(CP_UTF8,0,input.c_str(),-1,out.data(),n);
    out.resize(size_t(n)-1);return out;
}
const wchar_t* MainTitle(const Context& c) {
    return IsPhysics(c)?Text(c,L"物理烧录",L"Physics baking",L"物理焼き込み")
                       :Text(c,L"关键帧烧录",L"Keyframe baking",L"キー焼き込み");
}
void ErrorBox(HWND dlg, Context& c, const wchar_t* message) {
    std::wstring storage;
    ShowUiMessageBox(c.app, dlg, DisplayBakeError(c.app->EnglishUI(), message, storage),
                     MainTitle(c), MB_OK | MB_ICONWARNING);
}
// ---- channel selection -----------------------------------------------------
// The list of selectable channels follows the page the main window shows.  The
// model page offers the selected model's own tracks only, so a bake started
// there can never reach another object in the scene; the camera/light/accessory
// page offers the scene-wide tracks and every loaded .x object.
//
// The bone channel is a channel of bake::Compute/Commit, not of this module:
// the bone pools are written there and the selection entry only carries the
// scope.  Its sub-parameters are the bones themselves (field i is bone i), so
// the picker selects individual bones instead of only switching the model on or
// off.  Whole means every bone of the model, Selected the scene's own bone
// selection (the existing selectedOnly semantics) and Explicit the ticked list;
// a checked source is therefore never widened to the whole model.
const channel_bake::Group* BonesGroup(const std::vector<channel_bake::Group>& groups) {
    for(const auto& group:groups)if(group.kind==channel_bake::Kind::Bones)return &group;
    return nullptr;
}
std::vector<int> CheckedBones(const Context& c,const channel_bake::Group& bones) {
    std::vector<int> checked;
    const auto* choice=c.request.channels.Find(channel_bake::Kind::Bones,0);
    for(std::size_t i=0;i<bones.fields.size();++i){
        const bool on=!choice||choice->fields.empty()||
                      (i<choice->fields.size()?choice->fields[i]:true);
        if(on)checked.push_back(static_cast<int>(i));
    }
    return checked;
}
// Writes what the picker shows into the entry as an explicit scope: the whole
// model when every bone is ticked, the scene's selection when the keyframe
// settings ask for it, and the ticked list otherwise.
void DeriveBoneScope(Context& c,const channel_bake::Group& bones) {
    auto& choice=c.request.channels.Touch(channel_bake::Kind::Bones,0,bones.fields.size());
    const auto checked=CheckedBones(c,bones);
    if(checked.size()==bones.fields.size()){
        choice.coverage=c.request.selectedOnly?channel_bake::Coverage::Selected
                                              :channel_bake::Coverage::Whole;
        choice.indices.clear();
        return;
    }
    choice.coverage=channel_bake::Coverage::Explicit;
    choice.indices=checked;
}
bool GroupIncluded(const Context& c,const channel_bake::Group& group) {
    return c.request.channels.Active(group.kind,group.slot);
}
void SetIncluded(Context& c,const channel_bake::Group& group,bool on) {
    if(on) {
        c.request.channels.Touch(group.kind,group.slot,group.fields.size());
        if(group.kind==channel_bake::Kind::Bones)DeriveBoneScope(c,group);
    }else c.request.channels.Remove(group.kind,group.slot);
}
void RefreshChannels(HWND d,Context& c) {
    const bool scenePhysicsOnly=IsPhysics(c)&&!IsModel(c)&&!c.sceneKeyframes;
    if(scenePhysicsOnly){Set(d,ChannelSummary,L"");return;}
    auto groups=c.groups;
    groups.erase(std::remove_if(groups.begin(),groups.end(),[&](const auto& g){return !VisibleGroup(c,g);}),groups.end());
    Set(d,ChannelSummary,channel_bake::Summary(*c.app,c.request.channelScope,groups,c.request.channels));
}
// The field list of the shown entry, and the write-back of both lists into the
// request.  Selecting an entry includes it; the field list is its
// sub-parameters, and an entry whose fields are all cleared is dropped.
void ShowFields(HWND d,Context& c,int index) {
    HWND fields=GetDlgItem(d,FieldList);
    SendMessageW(fields,LB_RESETCONTENT,0,0);
    c.shown=index;
    if(index<0||index>=static_cast<int>(c.groups.size()))return;
    const auto& group=c.groups[index];
    for(const auto& field:group.fields)SendMessageW(fields,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(field.label.c_str()));
    const auto* choice=c.request.channels.Find(group.kind,group.slot);
    const bool included=GroupIncluded(c,group);
    for(std::size_t i=0;i<group.fields.size();++i){
        bool on=included;
        if(on&&choice)on=choice->fields.empty()||i>=choice->fields.size()||choice->fields[i];
        SendMessageW(fields,LB_SETSEL,on?TRUE:FALSE,static_cast<LPARAM>(i));
    }
}
void SyncFields(HWND d,Context& c,bool includeGroup=true) {
    if(c.shown<0||c.shown>=static_cast<int>(c.groups.size()))return;
    const auto& group=c.groups[c.shown];
    HWND fields=GetDlgItem(d,FieldList);
    const int selected=static_cast<int>(SendMessageW(fields,LB_GETSELCOUNT,0,0));
    // The bone entry's field list is the per-bone picker, so it writes its own
    // mask and then derives the scope from it.
    if(group.kind==channel_bake::Kind::Bones){
        if(selected<=0){
            // No bone ticked: remove the channel without changing the dialog mode.
            SendMessageW(GetDlgItem(d,GroupList),LB_SETSEL,FALSE,static_cast<LPARAM>(c.shown));
            c.request.channels.Remove(channel_bake::Kind::Bones,0);
            return;
        }
        if(includeGroup)SendMessageW(GetDlgItem(d,GroupList),LB_SETSEL,TRUE,static_cast<LPARAM>(c.shown));
        auto& choice=c.request.channels.Touch(channel_bake::Kind::Bones,0,group.fields.size());
        choice.fields.assign(group.fields.size(),false);
        std::vector<int> indices(static_cast<std::size_t>(selected));
        SendMessageW(fields,LB_GETSELITEMS,static_cast<WPARAM>(selected),reinterpret_cast<LPARAM>(indices.data()));
        for(const int index:indices)
            if(index>=0&&index<static_cast<int>(choice.fields.size()))choice.fields[static_cast<std::size_t>(index)]=true;
        DeriveBoneScope(c,group);
        return;
    }
    // Clearing every sub-parameter drops the channel, and the channel list says
    // so: the two lists must never disagree about what the bake includes.
    if(selected<=0){
        SendMessageW(GetDlgItem(d,GroupList),LB_SETSEL,FALSE,static_cast<LPARAM>(c.shown));
        c.request.channels.Remove(group.kind,group.slot);
        return;
    }
    if(includeGroup)SendMessageW(GetDlgItem(d,GroupList),LB_SETSEL,TRUE,static_cast<LPARAM>(c.shown));
    auto& choice=c.request.channels.Touch(group.kind,group.slot,group.fields.size());
    choice.fields.assign(group.fields.size(),false);
    std::vector<int> indices(static_cast<std::size_t>(selected));
    SendMessageW(fields,LB_GETSELITEMS,static_cast<WPARAM>(selected),reinterpret_cast<LPARAM>(indices.data()));
    for(const int index:indices)
        if(index>=0&&index<static_cast<int>(choice.fields.size()))choice.fields[static_cast<std::size_t>(index)]=true;
}
void SyncGroups(HWND d,Context& c) {
    HWND groups=GetDlgItem(d,GroupList);
    const int count=static_cast<int>(SendMessageW(groups,LB_GETCOUNT,0,0));
    for(int i=0;i<count&&i<static_cast<int>(c.groups.size());++i)
        SetIncluded(c,c.groups[i],SendMessageW(groups,LB_GETSEL,static_cast<WPARAM>(i),0)>0);
}
const wchar_t* SettingMessage(Context& c,SettingsError e) {
    switch(e){
    case SettingsError::InvalidErp:return Text(c,L"ERP 必须是 0 到 1 之间的有限数值。",L"ERP must be a finite value from 0 to 1.",L"ERP は 0～1 の有限数値を入力してください。");
    case SettingsError::InvalidCfm:return Text(c,L"CFM 必须是非负有限数值。",L"CFM must be finite and nonnegative.",L"CFM は非負の有限数値を入力してください。");
    case SettingsError::InvalidSubsteps:return Text(c,L"物理子步数必须是 正整数。",L"Physics substeps must be a positive integer.",L"物理サブステップ数は 正の整数を入力してください。");
    case SettingsError::InvalidMultiplier:return Text(c,L"内部计算倍率必须是 正整数。",L"The simulation rate multiplier must be a positive integer.",L"内部計算倍率は 正の整数を入力してください。");
    case SettingsError::InvalidReferenceRate:
    case SettingsError::InvalidBaseRate:return Text(c,L"有效物理帧率须为可表示的正整数。",L"The effective physics rate must be a representable positive integer.",L"有効物理周波数は表現可能な正の整数です。");
    case SettingsError::InvalidIterations:return Text(c,L"迭代次数须为正整数。",L"Iterations must be a positive integer.",L"反復回数は正の整数です。");
    case SettingsError::InvalidName:return Text(c,L"预设名称不得超过 128 个字符或包含控制字符。",L"Use a preset name of up to 128 characters without control characters.",L"プリセット名は制御文字を含まない 128 文字以内にしてください。");
    case SettingsError::IoRead:return Text(c,L"无法读取预设文件。请检查文件路径和读取权限。",L"Cannot read the preset. Check the path and read permissions.",L"プリセットを読み込めません。パスと読み取り権限を確認してください。");
    case SettingsError::IoWrite:return Text(c,L"无法保存预设。请检查目标文件夹的写入权限。原文件未更改。",L"Cannot save the preset. Check write permissions. The original file was not changed.",L"保存できません。書き込み権限を確認してください。元のファイルは変更されていません。");
    case SettingsError::UnsupportedVersion:return Text(c,L"此预设的格式或版本不受支持。",L"This preset format or version is not supported.",L"このプリセット形式またはバージョンには対応していません。");
    case SettingsError::TooLarge:return Text(c,L"预设文件超过 64 KiB 的大小限制。",L"The preset exceeds the 64 KiB size limit.",L"プリセットが 64 KiB の上限を超えています。");
    default:return Text(c,L"预设内容无效。请检查 UTF-8 JSON 格式、重复或缺失字段及参数类型。当前参数未更改。",L"Invalid preset. Check the UTF-8 JSON, duplicate or missing fields, and value types. Current settings were not changed.",L"プリセットが無効です。UTF-8 JSON、重複または不足した項目と型を確認してください。現在の設定は変更されていません。");
    }
}
void FillSettings(HWND d,Context& c) {
    c.controls.Set(c.request.settings);
    Set(d,Name,c.request.settings.name);
}
bool ReadSettings(HWND d,Context& c,Settings& s) {
    std::wstring message;
    if (!c.controls.Read(s,message)) { ErrorBox(d,c,message.c_str()); return false; }
    s.name=Value(d,Name);
    SettingsError error;
    if (!ValidateSettings(s,error)) { ErrorBox(d,c,SettingMessage(c,error)); return false; }
    return true;
}
void PresetFile(HWND d,Context& c,bool save) {
    Settings s;if(save&&!ReadSettings(d,c,s))return;
    wchar_t file[MAX_PATH]=L"physics-preset.json";OPENFILENAMEW ofn{sizeof ofn};ofn.hwndOwner=d;
    ofn.lpstrFilter=L"Physics preset (*.json)\0*.json\0All files (*.*)\0*.*\0\0";ofn.lpstrFile=file;ofn.nMaxFile=MAX_PATH;ofn.lpstrDefExt=L"json";
    ofn.Flags=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|(save?OFN_OVERWRITEPROMPT:OFN_FILEMUSTEXIST);
    ofn.lpstrTitle=save?Text(c,L"保存物理预设",L"Save physics preset",L"物理プリセットを保存"):Text(c,L"读取物理预设",L"Load physics preset",L"物理プリセットを読み込み");
    if(!(save?GetUiSaveFileNameW(&ofn):GetUiOpenFileNameW(&ofn)))return;
    SettingsError error;bool ok=save?SavePreset(file,s,error):LoadPreset(file,s,error);
    if(!ok){ErrorBox(d,c,SettingMessage(c,error));return;}
    c.request.settings=s;FillSettings(d,c);
}
INT_PTR CALLBACK Proc(HWND,UINT,WPARAM,LPARAM);
INT_PTR Dialog(HWND owner,Context& c,int height) {
    std::vector<WORD> data((sizeof(DLGTEMPLATE)+1)/2,0);auto* tpl=reinterpret_cast<DLGTEMPLATE*>(data.data());
    tpl->style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_SETFONT|DS_CENTER;
    tpl->cx=c.channels?364:(c.details||c.clear)?300:324;
    tpl->cy=static_cast<short>(height);
    data.push_back(0);data.push_back(0);data.push_back(0);data.push_back(9);
    const wchar_t font[]=L"Segoe UI";data.insert(data.end(),font,font+std::size(font));
    return DialogBoxIndirectParamW(GetModuleHandleW(nullptr),reinterpret_cast<DLGTEMPLATE*>(data.data()),owner,Proc,reinterpret_cast<LPARAM>(&c));
}
void FillBakeEngines(HWND d, Context& c) {
    HWND combo = GetDlgItem(d, Engine);
    if (!combo) return;
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    c.engines.clear();
    int selectedIndex = -1;
    const auto add = [&](const wchar_t* name, EngineChoice choice, bool selected) {
        const auto item = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
        if (item < 0) return;
        c.engines.push_back(choice);
        if (selected) selectedIndex = static_cast<int>(item);
    };
    const auto builtin = c.request.useEngineOverride ? c.request.engine : physics_backend::Selected();
    const auto activeSolver = c.request.useEngineOverride ? c.request.externalSolver : 0;
    add(L"Bullet 2.75", {physics_backend::Engine::Bullet275, 0},
        activeSolver == 0 && builtin == physics_backend::Engine::Bullet275);
#if !MMD_ORIGINAL_PROFILE
    for (const auto& solver : physics_solver::BakeChoices())
        add(solver.name.c_str(), {builtin, static_cast<std::uint64_t>(solver.handle)},
            activeSolver == static_cast<std::uint64_t>(solver.handle));
#endif
    if (selectedIndex < 0 && !c.engines.empty()) selectedIndex = 0;
    if (selectedIndex >= 0) {
        SendMessageW(combo, CB_SETCURSEL, selectedIndex, 0);
        const auto& picked = c.engines[static_cast<std::size_t>(selectedIndex)];
        c.request.useEngineOverride = true;
        c.request.engine = picked.builtin;
        c.request.externalSolver = picked.solver;
    }
}
#if !MMD_ORIGINAL_PROFILE
std::wstring NumberText(double value) {
    wchar_t text[64]{};
    swprintf(text, std::size(text), L"%.9g", value);
    return text;
}
plugins::Json NumberJson(std::string text) {
    plugins::Json value;
    value.kind = plugins::Json::Number;
    value.text = std::move(text);
    return value;
}
bool DrawBakeEngineOption(const DRAWITEMSTRUCT& item) {
    if (item.CtlType != ODT_COMBOBOX || !item.hwndItem) return false;
    const bool available = SendMessageW(item.hwndItem, CB_GETITEMDATA,
        static_cast<WPARAM>(item.itemID), 0) != 0;
    wchar_t text[512]{};
    SendMessageW(item.hwndItem, CB_GETLBTEXT, static_cast<WPARAM>(item.itemID),
        reinterpret_cast<LPARAM>(text));
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    FillRect(item.hDC, &item.rcItem, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, GetSysColor(selected ? COLOR_HIGHLIGHTTEXT
        : available ? COLOR_WINDOWTEXT : COLOR_GRAYTEXT));
    RECT rect = item.rcItem;
    rect.left += 4;
    DrawTextW(item.hDC, text, -1, &rect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if (item.itemState & ODS_FOCUS) DrawFocusRect(item.hDC, &item.rcItem);
    return true;
}
void BuildAdvancedEngineControls(HWND d, Context& c) {
    physics_dialog_layout::ResetScroll(d, c.advancedScroll);
    c.engineControls.clear();
    c.engineSchema = {};
    constexpr int groupTop = 174;
    constexpr int rowStart = groupTop + 12;
    constexpr int rowPitch = 18;
    constexpr int baseWidth = 324;
    physics_dialog_layout::GridPlan plan{};
    plan.dialogWidthDlu = baseWidth;
    const auto solver = static_cast<MmsHandle>(c.request.externalSolver);
    if (solver && physics_solver::HasEngineSettings(solver)) {
        const auto schemaJson = physics_solver::EngineSettingsSchemaJson(solver);
        std::string parseError;
        if (!schemaJson.empty() &&
            physics_engine_settings::ParseSchema(schemaJson, c.engineSchema, parseError)) {
            std::string initialJson = c.request.engineSettingsJson;
            const auto engine = physics_solver::EngineNameUtf8(solver);
            if (initialJson.empty() && !engine.empty()) {
                initialJson = physics_engine_settings::LoadPersisted(engine);
            }
            plugins::Json values;
            bool repaired = false;
            physics_engine_settings::ParseValues(c.engineSchema, initialJson, values, repaired);
            const int language = c.app->EnglishUI();
            std::size_t visibleCount = 0;
            for (const auto& item : c.engineSchema.items) {
                if (values.object.find(item.id) != values.object.end()) ++visibleCount;
            }
            if (visibleCount > 0) {
                plan = physics_dialog_layout::ComputeEngineGrid(
                    d, baseWidth, groupTop + 32, static_cast<int>(visibleCount),
                    296, 12, rowPitch);
                std::wstring groupTitle = Text(c, L"引擎参数", L"Engine settings", L"エンジン設定");
                if (!engine.empty()) {
                    groupTitle += L" — ";
                    groupTitle += plugins::Wide(engine);
                }
                Control(d, L"BUTTON", groupTitle.c_str(), BS_GROUPBOX, -1, 8, groupTop,
                        plan.dialogWidthDlu - 16, plan.groupHeightDlu);
            }
            int visibleIdx = 0;
            for (std::size_t i = 0; i < c.engineSchema.items.size(); ++i) {
                const auto& item = c.engineSchema.items[i];
                const auto found = values.object.find(item.id);
                if (found == values.object.end()) continue;
                const auto& value = found->second;
                EngineSettingControl control;
                control.item = &item;
                control.id = EngineSettingsBase + static_cast<int>(i);
                const int col = plan.rowsPerCol > 0 ? (visibleIdx / plan.rowsPerCol) : 0;
                const int row = plan.rowsPerCol > 0 ? (visibleIdx % plan.rowsPerCol) : visibleIdx;
                const int colX = 16 + col * (plan.colWidthDlu + plan.colGapDlu);
                const int y = rowStart + row * rowPitch;
                const auto label = physics_engine_settings::Pick(item.label, language);
                control.label = Control(d, L"STATIC", label.c_str(), SS_LEFT | SS_ENDELLIPSIS, -1, colX, y + 2, 116, 12);
                std::wstring rangeText;
                if ((item.kind == physics_engine_settings::Kind::Int ||
                     item.kind == physics_engine_settings::Kind::Float) &&
                    (item.hasMinimum || item.hasMaximum)) {
                    if (item.hasMinimum) rangeText += NumberText(item.minimum);
                    rangeText += L"\u2013";
                    if (item.hasMaximum) rangeText += NumberText(item.maximum);
                }
                switch (item.kind) {
                case physics_engine_settings::Kind::Enum: {
                    control.control = Control(d, L"COMBOBOX", L"",
                        WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL,
                        control.id, colX + 118, y, 174, 110);
                    int selection = 0;
                    for (std::size_t option = 0; option < item.options.size(); ++option) {
                        const auto optionText = physics_engine_settings::Pick(item.options[option].label, language);
                        const auto added = SendMessageW(control.control, CB_ADDSTRING, 0,
                            reinterpret_cast<LPARAM>(optionText.c_str()));
                        if (added < 0) continue;
                        SendMessageW(control.control, CB_SETITEMDATA, added,
                            item.options[option].available ? 1 : 0);
                        if (item.options[option].value == value.text)
                            selection = static_cast<int>(added);
                    }
                    SendMessageW(control.control, CB_SETCURSEL, selection, 0);
                    break;
                }
                case physics_engine_settings::Kind::Int: {
                    const auto initial = plugins::Wide(value.text);
                    control.control = Control(d, L"EDIT", initial.c_str(),
                        WS_TABSTOP | ES_AUTOHSCROLL | ES_NUMBER, control.id, colX + 118, y, 66, 14);
                    SendDlgItemMessageW(d, control.id, EM_SETLIMITTEXT, 16, 0);
                    if (!rangeText.empty()) {
                        control.range = Control(d, L"STATIC", rangeText.c_str(), SS_LEFT, -1, colX + 188, y + 2, 104, 12);
                    }
                    break;
                }
                case physics_engine_settings::Kind::Float: {
                    const auto initial = plugins::Wide(value.text);
                    control.control = Control(d, L"EDIT", initial.c_str(),
                        WS_TABSTOP | ES_AUTOHSCROLL, control.id, colX + 118, y, 66, 14);
                    SendDlgItemMessageW(d, control.id, EM_SETLIMITTEXT, 32, 0);
                    if (!rangeText.empty()) {
                        control.range = Control(d, L"STATIC", rangeText.c_str(), SS_LEFT, -1, colX + 188, y + 2, 104, 12);
                    }
                    break;
                }
                case physics_engine_settings::Kind::Bool:
                    control.control = Control(d, L"BUTTON", L"",
                        WS_TABSTOP | BS_AUTOCHECKBOX, control.id, colX + 118, y, 20, 14);
                    SendMessageW(control.control, BM_SETCHECK,
                        value.text == "true" ? BST_CHECKED : BST_UNCHECKED, 0);
                    break;
                }
                c.engineControls.push_back(control);
                ++visibleIdx;
            }
        }
    }
    if (c.solverGroup) {
        RECT r{8, 6, plan.dialogWidthDlu - 8, 132};
        MapDialogRect(d, &r);
        MoveWindow(c.solverGroup, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
    }
    if (c.presetGroup) {
        RECT r{8, 137, plan.dialogWidthDlu - 8, 169};
        MapDialogRect(d, &r);
        MoveWindow(c.presetGroup, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
    }
    const int buttonsY = plan.groupHeightDlu > 0 ? (groupTop + plan.groupHeightDlu + 7) : 176;
    const auto moveButton = [&](int id, int x, int w) {
        HWND button = GetDlgItem(d, id);
        if (!button) return;
        RECT r{x, buttonsY, x + w, buttonsY + 17};
        MapDialogRect(d, &r);
        MoveWindow(button, r.left, r.top, r.right - r.left, r.bottom - r.top, TRUE);
    };
    moveButton(IDOK, plan.dialogWidthDlu - 128, 56);
    moveButton(IDCANCEL, plan.dialogWidthDlu - 66, 58);
    physics_dialog_layout::ResizeAndClampDialog(d, plan.dialogWidthDlu, buttonsY + 25, c.advancedScroll);
}
bool ReadAdvancedEngineValues(HWND d, Context& c, std::string& valuesJson, std::wstring& error) {
    if (c.engineControls.empty()) {
        valuesJson.clear();
        return true;
    }
    plugins::Json values;
    values.kind = plugins::Json::Object;
    for (const auto& control : c.engineControls) {
        const auto& item = *control.item;
        plugins::Json parsed;
        switch (item.kind) {
        case physics_engine_settings::Kind::Enum: {
            const int selected = static_cast<int>(SendDlgItemMessageW(d, control.id, CB_GETCURSEL, 0, 0));
            if (selected < 0 || static_cast<std::size_t>(selected) >= item.options.size() ||
                SendDlgItemMessageW(d, control.id, CB_GETITEMDATA, selected, 0) == 0) {
                error = Text(c, L"该选项在当前物理引擎中不可用。",
                    L"That option is unavailable for this physics engine.",
                    L"このオプションは現在の物理エンジンでは使用できません。");
                return false;
            }
            parsed.kind = plugins::Json::StringValue;
            parsed.text = item.options[static_cast<std::size_t>(selected)].value;
            break;
        }
        case physics_engine_settings::Kind::Int: {
            char text[34]{};
            GetDlgItemTextA(d, control.id, text, static_cast<int>(std::size(text)));
            int value = 0;
            if (!frame_limits::Parse(text, value) ||
                (item.hasMinimum && double(value) < item.minimum) ||
                (item.hasMaximum && double(value) > item.maximum)) {
                error = Text(c, L"物理引擎设置含有无效或超出范围的数字。",
                    L"A physics engine setting has an invalid or out-of-range number.",
                    L"物理エンジン設定に無効または範囲外の数値があります。");
                return false;
            }
            parsed = NumberJson(std::to_string(value));
            break;
        }
        case physics_engine_settings::Kind::Float: {
            wchar_t text[64]{};
            GetDlgItemTextW(d, control.id, text, static_cast<int>(std::size(text)));
            const auto locale = _create_locale(LC_NUMERIC, "C");
            if (!locale) {
                error = Text(c, L"物理引擎设置含有无效或超出范围的数字。",
                    L"A physics engine setting has an invalid or out-of-range number.",
                    L"物理エンジン設定に無効または範囲外の数値があります。");
                return false;
            }
            wchar_t* end = nullptr;
            const double value = _wcstod_l(text, &end, locale);
            _free_locale(locale);
            if (end == text || *end != 0 || !std::isfinite(value) ||
                (item.hasMinimum && value < item.minimum) ||
                (item.hasMaximum && value > item.maximum)) {
                error = Text(c, L"物理引擎设置含有无效或超出范围的数字。",
                    L"A physics engine setting has an invalid or out-of-range number.",
                    L"物理エンジン設定に無効または範囲外の数値があります。");
                return false;
            }
            char buffer[64];
            const auto formatted = std::to_chars(buffer, buffer + sizeof buffer, value);
            if (formatted.ec != std::errc()) {
                error = Text(c, L"物理引擎设置含有无效或超出范围的数字。",
                    L"A physics engine setting has an invalid or out-of-range number.",
                    L"物理エンジン設定に無効または範囲外の数値があります。");
                return false;
            }
            parsed = NumberJson(std::string(buffer, formatted.ptr));
            break;
        }
        case physics_engine_settings::Kind::Bool:
            parsed.kind = plugins::Json::Boolean;
            parsed.text = SendDlgItemMessageW(d, control.id, BM_GETCHECK, 0, 0) == BST_CHECKED
                ? "true" : "false";
            break;
        }
        values.object.emplace(item.id, std::move(parsed));
    }
    valuesJson = physics_engine_settings::SerializeValues(values);
    if (valuesJson.empty()) {
        error = Text(c, L"物理引擎设置含有无效或超出范围的数字。",
            L"A physics engine setting has an invalid or out-of-range number.",
            L"物理エンジン設定に無効または範囲外の数値があります。");
        return false;
    }
    return true;
}
#endif
void InitAdvanced(HWND d,Context& c) {
    SetWindowTextW(d,Text(c,L"烘焙物理设置",L"Bake physics settings",L"ベイク物理設定"));
    HWND sg = Control(d,L"BUTTON",Text(c,L"求解器参数",L"Solver parameters",L"ソルバー設定"),BS_GROUPBOX,-1,8,6,308,126);
    c.controls.Create(d,c.app->EnglishUI(),16,18,292,c.request.settings);
    HWND pg = Control(d,L"BUTTON",Text(c,L"预设",L"Preset",L"プリセット"),BS_GROUPBOX,-1,8,137,308,32);
#if !MMD_ORIGINAL_PROFILE
    c.solverGroup = sg;
    c.presetGroup = pg;
#else
    (void)sg; (void)pg;
#endif
    Label(d,Text(c,L"名称",L"Name",L"名前"),16,150,42);
    Control(d,L"EDIT",c.request.settings.name.c_str(),WS_TABSTOP|ES_AUTOHSCROLL,Name,60,148,140,14);
    SendDlgItemMessageW(d,Name,EM_SETLIMITTEXT,128,0);
    Control(d,L"BUTTON",Text(c,L"读取…",L"Load…",L"読込…"),WS_TABSTOP|BS_PUSHBUTTON,Load,206,147,48,16);
    Control(d,L"BUTTON",Text(c,L"保存…",L"Save…",L"保存…"),WS_TABSTOP|BS_PUSHBUTTON,Save,258,147,50,16);
    Control(d,L"BUTTON",Text(c,L"确定",L"OK",L"OK"),WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK,196,176,56,17);
    Control(d,L"BUTTON",Text(c,L"取消",L"Cancel",L"キャンセル"),WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL,258,176,58,17);
#if !MMD_ORIGINAL_PROFILE
    BuildAdvancedEngineControls(d, c);
#endif
}
const wchar_t* ScopeNote(const Context& c) {
    if(IsPhysics(c))return IsModel(c)
        ?Text(c,L"写入当前模型。场景中的所有模型参与碰撞。",L"Writes to the current model. All scene models participate in collisions.",L"現在のモデルに記録します。全モデルが衝突に参加します。")
        :Text(c,L"烧录场景中所有模型的物理骨骼。",L"Bakes physics-driven bones on all scene models.",L"シーンの全モデルの物理ボーンを焼き込みます。");
    return IsModel(c)
        ?Text(c,L"当前模型：骨骼、表情、显示与 IK。",L"Current model: bones, morphs, visibility and IK.",L"現在のモデル：ボーン・モーフ・表示・IK。")
        :Text(c,L"场景：相机、灯光、自阴影、重力和附件。",L"Scene: camera, light, self shadow, gravity and accessories.",L"シーン：カメラ・照明・セルフ影・重力・アクセサリ。");
}
void InitMain(HWND d,Context& c) {
    SetWindowTextW(d,MainTitle(c));
    Label(d,Text(c,L"起始帧",L"Start",L"開始"),8,10,44);
    Control(d,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,Start,54,8,70,15);
    Label(d,Text(c,L"结束帧",L"End",L"終了"),132,10,44);
    Control(d,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,End,178,8,70,15);
    Control(d,L"BUTTON",Text(c,L"末帧",L"Last",L"最終"),WS_TABSTOP|BS_PUSHBUTTON,Last,256,8,60,16);

    if(IsPhysics(c)){
        Control(d,L"BUTTON",Text(c,L"物理设置",L"Physics settings",L"物理演算設定"),BS_GROUPBOX,-1,8,28,308,66);
        Control(d,L"STATIC",Text(c,L"物理引擎",L"Physics engine",L"物理エンジン"),SS_LEFT,EngineLabel,16,39,56,12);
        Control(d,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,Engine,74,37,234,110);
        FillBakeEngines(d,c);
        Control(d,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,Presets,16,56,210,75);
        SendDlgItemMessageW(d,Presets,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(Text(c,L"Bullet 默认",L"Bullet defaults",L"Bullet 既定値")));
        SendDlgItemMessageW(d,Presets,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"MMD 60 Hz"));
        SendDlgItemMessageW(d,Presets,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(Text(c,L"自定义 / 已读取预设",L"Custom / loaded preset",L"カスタム / 読み込み済み")));
        SendDlgItemMessageW(d,Presets,CB_SETCURSEL,0,0);
        Control(d,L"BUTTON",Text(c,L"高级设置…",L"Advanced…",L"詳細設定…"),WS_TABSTOP|BS_PUSHBUTTON,Advanced,232,55,76,16);
        Control(d,L"BUTTON",Text(c,L"视窗滚动预览",L"Viewport preview",L"プレビュー"),WS_TABSTOP|BS_AUTOCHECKBOX,Preview,16,75,140,13);
        CheckDlgButton(d,Preview,c.request.preview?BST_CHECKED:BST_UNCHECKED);
        Control(d,L"BUTTON",IsModel(c)
            ?Text(c,L"同时重采样骨骼关键帧",L"Also resample bones",L"ボーンも再サンプリング")
            :Text(c,L"同时重采样场景通道",L"Also resample scene",L"シーンも再サンプリング"),
            WS_TABSTOP|BS_AUTOCHECKBOX,Keys,160,75,148,13);
        Tip(d,c,Engine,Text(c,L"选择本次离线烘焙使用的物理引擎，不影响实时视口当前激活的物理引擎。",L"Select the physics engine for this offline bake without changing the live viewport engine.",L"このベイクに使用する物理エンジンを選択します。リアルタイム表示のエンジン設定は変更されません。"));
        Tip(d,c,Preview,Text(c,L"随烘焙进度显示模拟结果。关闭预览不影响烧录结果。",L"Shows simulation samples as baking progresses. Turning preview off does not change the baked result.",L"焼き込みの進行に合わせて計算結果を表示します。無効にしても結果は変わりません。"));
        Tip(d,c,Presets,Text(c,L"Bullet 默认使用 ERP 0.2、CFM 0、1 个子步和 60 Hz。MMD 60 Hz 采用同样频率，不保证与原版运动结果逐位一致。",L"Bullet defaults: ERP 0.2, CFM 0, one substep, 60 Hz. MMD 60 Hz uses the same rate; motion is not guaranteed to match MMD bit for bit.",L"Bullet 既定値：ERP 0.2、CFM 0、サブステップ 1、60 Hz。MMD とのビット単位の一致は保証しません。"));
    }
    const int y=OptionsRow(c.kind)+(HasModes(c)?16:0);
    const int extra=HasModes(c)?19:0;
    if(HasModes(c)){
        Label(d,Text(c,L"烘焙模式",L"Bake mode",L"焼き込み方法"),8,30,54);
        Control(d,L"COMBOBOX",L"",WS_TABSTOP|CBS_DROPDOWNLIST|WS_VSCROLL,ModeList,64,28,252,103);
        for(const auto* title:{Text(c,L"等间隔重采样",L"Fixed-step resampling",L"等間隔で再サンプリング"),
            Text(c,L"动作减帧（保留原曲线格式）",L"Reduce motion keys (preserve format)",L"モーション間引き（形式を保持）"),
            L"FK → IK",L"IK → FK",Text(c,L"导出标准 VMD 0002…",L"Export standard VMD 0002…",L"標準 VMD 0002 に出力…"),
            Text(c,L"导出 FBX（逐帧烘焙）…",L"Export FBX (bake every frame)…",L"FBX 出力（毎フレーム焼き込み）…"),
            Text(c,L"导出 FBX（保留原曲线）…",L"Export FBX (preserve source curves)…",L"FBX 出力（元のカーブを保持）…"),
            Text(c,L"烘焙外亲（转本地并解除）",L"Bake outside parent (detach to local)",L"外部親焼き込み（ローカル化・解除）")})
            SendDlgItemMessageW(d,ModeList,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(title));
        SendDlgItemMessageW(d,ModeList,CB_SETCURSEL,int(c.mode),0);
        Control(d,L"STATIC",Text(c,L"位移误差",L"Pos err",L"移動誤差"),0,PositionLabel,8,y+23,42,12);
        Control(d,L"EDIT",L"0.01",WS_TABSTOP|ES_AUTOHSCROLL,PositionTolerance,51,y+21,42,14);
        Control(d,L"STATIC",Text(c,L"旋转误差(°)",L"Ang (°)",L"角度(°)"),0,RotationLabel,99,y+23,50,12);
        Control(d,L"EDIT",L"0.25",WS_TABSTOP|ES_AUTOHSCROLL,RotationTolerance,150,y+21,42,14);
        Control(d,L"STATIC",Text(c,L"缩放误差",L"Scale err",L"倍率誤差"),0,ScaleLabel,198,y+23,44,12);
        Control(d,L"EDIT",L"0.001",WS_TABSTOP|ES_AUTOHSCROLL,ScaleTolerance,244,y+21,72,14);
        Control(d,L"BUTTON",Text(c,L"忽略缩放／剪切",L"Omit scale/shear",L"スケール等を省略"),
            WS_TABSTOP|BS_AUTOCHECKBOX,OmitLegacyScale,200,y+22,116,13);
        Tip(d,c,OmitLegacyScale,Text(c,L"仅写入骨骼的局部位移和旋转。依赖缩放的子骨骼可能出现在不同位置。",
            L"Write local translation and rotation. Children of scaled bones may move differently.",
            L"ローカル移動と回転のみ出力します。スケールを受ける子ボーンの位置が変わる場合があります。"));
    }
    Control(d,L"STATIC",ScopeNote(c),0,Info,8,HasModes(c)?46:IsPhysics(c)?98:30,308,12);
    Control(d,L"STATIC",Text(c,L"步长",L"Step",L"ステップ"),0,StepLabel,8,y+2,30,12);
    Control(d,L"EDIT",L"",WS_TABSTOP|ES_AUTOHSCROLL,Step,40,y,44,15);
    Control(d,L"BUTTON",Text(c,L"通道…",L"Channels…",L"チャンネル…"),WS_TABSTOP|BS_PUSHBUTTON,Channels,92,y-1,108,17);
    if(IsModel(c))Control(d,L"BUTTON",Text(c,L"骨骼范围…",L"Bone scope…",L"ボーンの範囲…"),
        WS_TABSTOP|BS_PUSHBUTTON,Details,206,y-1,110,17);
    Control(d,L"STATIC",L"",SS_LEFT,ChannelSummary,8,y+21+extra,308,12);
    Control(d,L"STATIC",L"",SS_LEFT,Status,8,y+35+extra,308,11);
    HWND bar=Control(d,PROGRESS_CLASSW,L"",0,Bar,8,y+47+extra,308,8);
    ShowWindow(bar,SW_HIDE);
    Control(d,L"BUTTON",Text(c,L"开始烧录",L"Start baking",L"焼き込み開始"),WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK,166,y+61+extra,78,18);
    Control(d,L"BUTTON",Text(c,L"取消",L"Cancel",L"キャンセル"),WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL,250,y+61+extra,66,18);
    Set(d,Start,std::to_wstring(c.request.firstFrame));Set(d,End,std::to_wstring(c.request.lastFrame));
    Set(d,Step,std::to_wstring(c.request.step));
    Tip(d,c,Step,Text(c,L"每隔多少帧记录一个关键帧，最小为 1。",L"Frames between recorded keys, at least 1.",L"キーを記録する間隔（最小 1）。"));
    RefreshChannels(d,c);
    EnableInputs(d,c,true);
}
void InitChannels(HWND d,Context& c) {
    SetWindowTextW(d,Text(c,L"烧录通道",L"Channels to bake",L"焼き込むチャンネル"));
    Control(d,L"STATIC",Text(c,
        L"左栏选择通道，右栏选择该通道的子参数或单根骨骼。",
        L"Choose a channel on the left, then its parameters or individual bones on the right.",
        L"左でチャンネルを、右でパラメータやボーンを選びます。"),
        0,ChannelNote,8,8,348,18);
    Label(d,Text(c,L"通道",L"Channels",L"チャンネル"),8,29,170,11);
    Label(d,Text(c,L"子参数",L"Sub-parameters",L"子パラメータ"),186,29,170,11);
    HWND groups=Control(d,L"LISTBOX",L"",WS_TABSTOP|WS_BORDER|WS_VSCROLL|LBS_NOTIFY|LBS_EXTENDEDSEL,
        GroupList,8,42,170,156);
    Control(d,L"LISTBOX",L"",WS_TABSTOP|WS_BORDER|WS_VSCROLL|LBS_NOTIFY|LBS_EXTENDEDSEL,
        FieldList,186,42,170,156);
    Control(d,L"BUTTON",Text(c,L"当前全选",L"Select current",L"現在の項目を全選択"),WS_TABSTOP|BS_PUSHBUTTON,FieldAll,186,202,82,17);
    Control(d,L"BUTTON",Text(c,L"全部清除",L"Clear all",L"選択解除"),WS_TABSTOP|BS_PUSHBUTTON,FieldNone,274,202,82,17);
    Control(d,L"STATIC",L"",0,GroupLabel,8,202,170,28);
    Control(d,L"BUTTON",Text(c,L"全选所有通道",L"Select all channels",L"全チャンネルを選択"),WS_TABSTOP|BS_PUSHBUTTON,GroupAll,8,236,116,18);
    Control(d,L"BUTTON",Text(c,L"确定",L"OK",L"OK"),WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK,226,236,62,18);
    Control(d,L"BUTTON",Text(c,L"取消",L"Cancel",L"キャンセル"),WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL,294,236,62,18);
    int caret=-1;
    for(std::size_t i=0;i<c.groups.size();++i){
        SendMessageW(groups,LB_ADDSTRING,0,reinterpret_cast<LPARAM>(c.groups[i].label.c_str()));
        if(GroupIncluded(c,c.groups[i])){
            SendMessageW(groups,LB_SETSEL,TRUE,static_cast<LPARAM>(i));
            if(caret<0)caret=static_cast<int>(i);
        }
    }
    if(caret<0)caret=c.groups.empty()?-1:0;
    if(caret>=0)SendMessageW(groups,LB_SETCARETINDEX,static_cast<WPARAM>(caret),FALSE);
    ShowFields(d,c,caret);
    Set(d,GroupLabel,caret>=0?c.groups[static_cast<std::size_t>(caret)].label:std::wstring());
}
void InitClear(HWND d,Context& c) {
    SetWindowTextW(d,Text(c,L"清除网格烧录",L"Clear mesh bake",L"ベイク解除"));
    const bool current=mesh_bake_cache::Has(c.app->SelectedModel());
    Control(d,L"BUTTON",Text(c,L"当前模型",L"Current model",L"現在のモデル"),
        WS_TABSTOP|WS_GROUP|BS_AUTORADIOBUTTON,ClearCurrent,8,10,284,14);
    Control(d,L"BUTTON",Text(c,L"全部对象",L"All objects",L"すべてのオブジェクト"),
        WS_TABSTOP|BS_AUTORADIOBUTTON,ClearAll,8,28,284,14);
    EnableWindow(GetDlgItem(d,ClearCurrent),current?TRUE:FALSE);
    EnableWindow(GetDlgItem(d,ClearAll),mesh_bake_cache::Empty()?FALSE:TRUE);
    CheckDlgButton(d,current?ClearCurrent:ClearAll,BST_CHECKED);
    Control(d,L"STATIC",Text(c,
        L"清除后骨骼、IK、表情与物理重新影响网格；原 FX 保持停用，可手动恢复。",
        L"After clearing, bones, IK, morphs and physics drive the mesh again. The original FX stay disabled and can be restored manually.",
        L"解除するとボーン・IK・モーフ・物理が再びメッシュに反映されます。元の FX は無効のままで、手動で戻せます。"),
        0,ClearNote,8,48,284,28);
    Control(d,L"BUTTON",Text(c,L"清除",L"Clear",L"解除"),WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK,166,84,64,18);
    Control(d,L"BUTTON",Text(c,L"取消",L"Cancel",L"キャンセル"),WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL,236,84,56,18);
    EnableWindow(GetDlgItem(d,IDOK),current||!mesh_bake_cache::Empty()?TRUE:FALSE);
}
void EnableInputs(HWND d,Context& c,bool enabled) {
    const auto enable=[&](int id,bool on){if(HWND child=GetDlgItem(d,id))EnableWindow(child,enabled&&on);};
    for(int id:{Start,End,Last,Step,Preview,Engine,Presets,Advanced,IDOK})enable(id,true);
    enable(Keys,IsModel(c)||!c.groups.empty());
    enable(Details,BonesGroup(c.groups)!=nullptr);
    enable(Channels,!c.groups.empty()&&(!IsPhysics(c)||IsModel(c)||c.sceneKeyframes));
    if(HasModes(c)){
        enable(ModeList,true);
        const bool step=c.mode==MotionMode::Resample;
        const int y=OptionsRow(c.kind)+16;
        const int extra=UsesTolerance(c)?19:0;
        const auto move=[&](int id,int x,int top){
            RECT r{0,0,x,top};MapDialogRect(d,&r);
            SetWindowPos(GetDlgItem(d,id),nullptr,r.right,r.bottom,0,0,SWP_NOZORDER|SWP_NOSIZE|SWP_NOACTIVATE);
        };
        move(Channels,step?92:8,y-1);move(Details,step?206:122,y-1);
        const int footer=(!step&&enabled)?y+39+extra:y+61+extra;
        move(ChannelSummary,8,y+21+extra);move(Status,8,y+35+extra);move(Bar,8,y+47+extra);
        ShowWindow(GetDlgItem(d,Status),!step&&enabled?SW_HIDE:SW_SHOW);
        move(IDOK,166,footer);move(IDCANCEL,250,footer);
        RECT client{},window{},size{0,0,0,footer+26};
        MapDialogRect(d,&size);GetWindowRect(d,&window);GetClientRect(d,&client);
        SetWindowPos(d,nullptr,0,0,window.right-window.left,window.bottom-window.top-client.bottom+size.bottom,
            SWP_NOZORDER|SWP_NOMOVE|SWP_NOACTIVATE);
        for(int id:{StepLabel,Step})ShowWindow(GetDlgItem(d,id),step?SW_SHOW:SW_HIDE);
        for(int id:{PositionLabel,PositionTolerance,RotationLabel,RotationTolerance,ScaleLabel,ScaleTolerance}){
            const bool shown=UsesTolerance(c)&&((id!=ScaleLabel&&id!=ScaleTolerance)||c.mode==MotionMode::Reduce);
            ShowWindow(GetDlgItem(d,id),shown?SW_SHOW:SW_HIDE);enable(id,shown);
        }
        const bool legacy=c.mode==MotionMode::LegacyFile;
        ShowWindow(GetDlgItem(d,OmitLegacyScale),legacy?SW_SHOW:SW_HIDE);enable(OmitLegacyScale,legacy);
        const wchar_t* note=ScopeNote(c);
        switch(c.mode){
        case MotionMode::Reduce: note=Text(c,L"按骨骼原格式减帧，误差按整数帧检查。",L"Uses each bone’s curve format. Errors are checked at integer frames.",L"各ボーンの形式を保ち、整数フレームの誤差を確認します。");break;
        case MotionMode::FkToIk:note=Text(c,L"选择链节、末端或 IK 骨。记录控制骨位置并启用对应 IK。",L"Select a link, tip or IK bone. Keys the controller and enables its chain.",L"リンク・先端・IK ボーンを選択。制御位置を記録し IK を有効化します。");break;
        case MotionMode::IkToFk:note=Text(c,L"选择链节、末端或 IK 骨。记录解算姿态并关闭对应 IK。",L"Select a link, tip or IK bone. Keys the solved pose and disables its chain.",L"リンク・先端・IK ボーンを選択。解いた姿勢を記録し IK を無効化します。");break;
        case MotionMode::FbxFile: note=Text(c,L"导出所选骨骼及祖先，逐帧保留旋转和缩放。",L"Exports selected bones and their ancestors, with rotation and scale baked per frame.",L"選択ボーンと親の回転・スケールを各フレームに出力します。");break;
        case MotionMode::FbxSourceCurves: note=Text(c,L"保留骨骼原键和插值。需要求解的通道会逐帧烘焙。",L"Preserves bone keys and interpolation. Channels that require evaluation are baked per frame.",L"元のボーンキーと補間を保持し、評価が必要なチャンネルは各フレームに焼き込みます。");break;
        case MotionMode::OutsideParentBake: note=Text(c,L"将所选骨骼的外亲结果烘焙为本地关键帧，并在区间内解除外亲绑定。",L"Bakes outside-parent motion into local keys and detaches parent bindings in range.",L"選択ボーンの外部親結果をローカルキーに焼き込み、範囲内の外部親を解除します。");break;
        case MotionMode::LegacyFile: note=Text(c,L"所选骨骼、表情及显示／IK 另存为 VMD，起始帧对应文件第 0 帧。",L"Exports selected bones, morphs and visibility/IK. Start becomes frame 0.",L"選択ボーン・モーフと表示・IK を出力。開始を 0 フレームにします。");break;
        default:break;
        }
        Set(d,Info,note);
        Set(d,IDOK,IsFbxExport(c.mode)?Text(c,L"导出 FBX…",L"Export FBX…",L"FBX に出力…"):c.mode==MotionMode::LegacyFile?Text(c,L"导出 VMD…",L"Export VMD…",L"VMD に出力…"):Text(c,L"开始烧录",L"Start baking",L"焼き込み開始"));
    }
}
const wchar_t* BakeError(Context& c,Error e){switch(e){
    case Error::NoBones:return Text(c,L"没有可烧录的骨骼。请检查模型、所选骨骼及烧录选项。",L"No bones to bake. Check the model, bone selection, and bake options.",L"焼き込むボーンがありません。モデル、選択と設定を確認してください。");
    case Error::Capacity:return Text(c,L"关键帧数量超过模型容量。请缩短范围或减少目标骨骼。",L"The model's keyframe capacity would be exceeded. Reduce the range or target bones.",L"キーフレーム数が上限を超えます。範囲またはボーン数を減らしてください。");
    case Error::Allocation:return Text(c,L"内存不足，未写入任何烧录结果。",L"Not enough memory. No baked keys were written.",L"メモリが不足しています。結果は記録されていません。");
    default:return Text(c,L"无法完成烧录。请检查模型与参数。原动作和物理状态未更改。",L"Baking failed. Check the model and settings. The original motion and physics state were not changed.",L"焼き込みに失敗しました。モデルと設定を確認してください。元の動作と物理状態は変更されていません。");}}
bool ReadTolerance(HWND d,int id,double& result){
    char text[64]{};
    if(GetWindowTextLengthW(GetDlgItem(d,id))>=int(sizeof text))return false;
    GetDlgItemTextA(d,id,text,sizeof text);
    const auto end=text+std::strlen(text);
    const auto parsed=std::from_chars(text,end,result);
    return parsed.ec==std::errc{}&&parsed.ptr==end&&std::isfinite(result)&&result>0;
}
void RunMotion(HWND d,Context& c){
    model_motion_bake::Request req;
    req.mode=c.mode;req.first=c.request.firstFrame;req.last=c.request.lastFrame;
    req.omitLegacyScale=c.mode==MotionMode::LegacyFile&&IsDlgButtonChecked(d,OmitLegacyScale)==BST_CHECKED;
    if(UsesTolerance(c)&&(!ReadTolerance(d,PositionTolerance,req.tolerance.position)||
        !ReadTolerance(d,RotationTolerance,req.tolerance.angleDegrees)||
        (c.mode==MotionMode::Reduce&&!ReadTolerance(d,ScaleTolerance,req.tolerance.scale)))){
        ErrorBox(d,c,Text(c,L"误差须为正数。",L"Enter a positive value for each tolerance.",L"誤差には正の値を入力してください。"));return;
    }
    std::wstring message;
    if(auto* bones=BonesGroup(c.groups);bones&&GroupIncluded(c,*bones)){
        DeriveBoneScope(c,*bones);
        if(channel_bake::ResolveBones(*c.app,c.request.channels,req.bones,message)!=channel_bake::Error::None){
            ErrorBox(d,c,message.c_str());return;
        }
    }
    if(c.mode==MotionMode::LegacyFile)for(const auto& group:c.groups)
        if(group.kind==channel_bake::Kind::Morph&&GroupIncluded(c,group))req.morphs.push_back(group.slot);
    if(req.bones.empty()&&req.morphs.empty()){
        ErrorBox(d,c,Text(c,L"请在「通道」中选择要烘焙的目标。",L"Select the tracks to bake under Channels.",L"チャンネルで対象を選択してください。"));return;
    }
    recording_output_path::Selection destination;
    if(c.mode==MotionMode::LegacyFile||IsFbxExport(c.mode)){
        wchar_t path[32768]{};
        OPENFILENAMEW picker{sizeof(picker)};picker.hwndOwner=d;picker.lpstrFile=path;picker.nMaxFile=DWORD(std::size(path));
        picker.lpstrFilter=L"Vocaloid Motion Data (*.vmd)\0*.vmd\0";picker.lpstrDefExt=L"vmd";
        if(IsFbxExport(c.mode)){picker.lpstrFilter=L"FBX (*.fbx)\0*.fbx\0";picker.lpstrDefExt=L"fbx";}
        picker.Flags=OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER;
        if(!GetSaveFileNameW(&picker)||!vmd_save::ConfirmDestination(d,path,c.app->EnglishUI(),destination))return;
        req.destination=&destination;
    }else{
        auto note=std::wstring(Text(c,L"将改写当前模型的目标关键帧，范围 ",L"Replace the affected model keys in frames ",L"対象のモデルキーを書き換えます。範囲 "))+std::to_wstring(req.first)+L" – "+std::to_wstring(req.last);
        if(ShowUiMessageBox(c.app,d,note.c_str(),MainTitle(c),MB_OKCANCEL|MB_ICONQUESTION)!=IDOK)return;
    }
    c.running=true;c.cancel=false;EnableInputs(d,c,false);ShowWindow(GetDlgItem(d,Bar),SW_SHOW);
    model_motion_bake::Result result;
    try{
        auto lock=std::make_unique<ScopedUiLock>(d);
        auto lastUpdate=GetTickCount64();
        result=model_motion_bake::Run(*c.app,req,[&](int frame,int){
            const auto now=GetTickCount64();
            if(now-lastUpdate<40&&!c.cancel)return true;
            lastUpdate=now;SendDlgItemMessageW(d,Bar,PBM_SETRANGE32,req.first,req.last);
            SendDlgItemMessageW(d,Bar,PBM_SETPOS,frame,0);
            Set(d,Status,std::to_wstring(frame)+L" / "+std::to_wstring(req.last));
            MSG msg{};
            while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){
                if(msg.message==WM_QUIT){c.cancel=true;PostQuitMessage(int(msg.wParam));break;}
                if(!IsDialogMessageW(d,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
            }
            return !c.cancel;
        },[&]{lock.reset();});
    }catch(...){result.message=BakeError(c,Error::Allocation);}
    c.running=false;EnableInputs(d,c,true);ShowWindow(GetDlgItem(d,Bar),SW_HIDE);
    if(result.cancelled){Set(d,Info,Text(c,L"已取消，原动作保留。",L"Cancelled. Original motion preserved.",L"キャンセルしました。元のモーションを保持しました。"));return;}
    if(!result.success){ErrorBox(d,c,result.message.c_str());return;}
    if(c.mode!=MotionMode::LegacyFile&&!IsFbxExport(c.mode)){
        SeekSelectedModelToCurrentFrame(c.app);InvalidateRect(c.app->MainWindow(),nullptr,FALSE);
    }
    std::wstring summary;
    if(c.mode==MotionMode::FbxSourceCurves){
        summary=std::wstring(Text(c,L"已导出 FBX。逐帧烘焙的通道数：",L"FBX exported. Channels baked per frame: ",L"FBX を出力しました。各フレームに焼き込んだチャンネル数："))+std::to_wstring(result.fbxBakedChannels);
    }else summary=std::wstring(c.mode==MotionMode::LegacyFile||IsFbxExport(c.mode)?Text(c,L"已导出。采样数 → 文件键数  ",L"Exported. Samples → file keys  ",L"出力完了。サンプル → キー数  "):
        Text(c,L"已完成。区间骨骼键数  ",L"Complete. Bone keys in range  ",L"完了。範囲内のボーンキー数  "))+
        std::to_wstring(result.before)+L" → "+std::to_wstring(result.after);
    if(!result.message.empty())summary+=L"\n"+result.message;
    ShowUiMessageBox(c.app,d,summary.c_str(),MainTitle(c),MB_OK|MB_ICONINFORMATION);EndDialog(d,IDOK);
}
void Run(HWND d,Context& c) {
    c.request.keepLayerEffects=false;
    if(!Integer(d,Start,c.request.firstFrame)||!Integer(d,End,c.request.lastFrame)||c.request.firstFrame>c.request.lastFrame) {
        ErrorBox(d,c,Text(c,L"起止帧须为有效的非负整数，起始帧不能大于结束帧。",L"Use valid nonnegative frame numbers, with start no later than end.",L"有効な非負のフレーム番号を入力し、開始を終了以前にしてください。"));return;
    }
    if(HasModes(c)&&c.mode!=MotionMode::Resample){RunMotion(d,c);return;}
    if(!Integer(d,Step,c.request.step)||c.request.step<1||c.request.step>frame_limits::maximum){
        ErrorBox(d,c,Text(c,L"步长须为有效的正整数。",L"Use a valid positive integer step.",L"ステップは有効な正の整数を入力してください。"));return;
    }
    const bool modelPage=IsModel(c);
    c.request.physics=IsPhysics(c);
#if !MMD_ORIGINAL_PROFILE
    if (c.request.physics && c.request.useEngineOverride && c.request.externalSolver != 0 &&
        !physics_solver::IsRegistered(static_cast<MmsHandle>(c.request.externalSolver))) {
        c.request.externalSolver = 0;
        c.request.engine = physics_backend::Selected();
        c.request.engineSettingsJson.clear();
        FillBakeEngines(d, c);
        ErrorBox(d, c, Text(c, L"所选物理引擎已卸载，请重新选择。",
            L"The selected physics engine was unloaded. Choose another engine.",
            L"選択した物理エンジンがアンロードされました。選び直してください。"));
        return;
    }
#endif
    const bool scenePhysics=!modelPage&&c.request.physics;
    c.sceneKeyframes=!modelPage&&(!c.request.physics||IsDlgButtonChecked(d,Keys)==BST_CHECKED);
    const auto* bones=modelPage?BonesGroup(c.groups):nullptr;
    const bool bonesIncluded=bones&&GroupIncluded(c,*bones);
    c.request.keyframes=bonesIncluded&&(!c.request.physics||IsDlgButtonChecked(d,Keys)==BST_CHECKED);
    if(c.request.physics&&modelPage&&!bonesIncluded){ErrorBox(d,c,BakeError(c,Error::NoBones));return;}
    if(bonesIncluded)DeriveBoneScope(c,*bones);
    // The picker is resolved into a concrete bone list and handed to Compute, so
    // the bone transaction and the per-bone FX keys cover exactly the ticked
    // bones - physics only included.  An explicit list supersedes the coarse
    // "selected bones only" switch, which would otherwise intersect two
    // different notions of the target set.
    if(bonesIncluded){
        std::vector<int> targets;std::wstring boneMessage;
        const channel_bake::Error resolved=channel_bake::ResolveBones(*c.app,c.request.channels,targets,boneMessage);
        if(resolved!=channel_bake::Error::None){
            ErrorBox(d,c,boneMessage.empty()?channel_bake::ErrorText(*c.app,resolved):boneMessage.c_str());return;
        }
        const auto* choice=c.request.channels.Find(channel_bake::Kind::Bones,0);
        c.request.boneCoverage=choice?choice->coverage:channel_bake::Coverage::Whole;
        if(c.request.boneCoverage==channel_bake::Coverage::Explicit){
            c.request.boneIndices=targets;
            c.request.selectedOnly=false;
        }else{
            c.request.boneIndices.clear();
        }
    }
    const bool channels=(modelPage||c.sceneKeyframes)&&!c.request.channels.Empty();
    if(!c.request.physics&&!c.request.keyframes&&!channels){ErrorBox(d,c,Text(c,L"请至少选择一个通道。",L"Select at least one channel to bake.",L"焼き込むチャンネルを 1 つ以上選択してください。"));return;}
    bool existing=HasExistingKeys(c.app->SelectedModel(),c.request);
    if(scenePhysics){Request all=c.request;all.selectedOnly=false;all.boneCoverage=channel_bake::Coverage::Whole;all.boneIndices.clear();
        existing=false;for(int slot=0;slot<kModelSlotCount;++slot)if(auto* raw=c.app->ModelSlot(slot))existing=HasExistingKeys(raw,all)||existing;
    }
    if(existing) {
        const auto message=std::wstring(scenePhysics?Text(c,L"将覆盖全场景模型物理骨骼在以下范围内的关键帧：",L"Replace physics bone keys on all scene models in this range: ",L"全シーンモデルの物理ボーンで、次の範囲のキーを上書きします："):Text(c,L"将覆盖当前模型目标骨骼在以下范围内的关键帧：",L"Replace keys on the target bones of the current model in this range: ",L"現在のモデルの対象ボーンで、次の範囲のキーを上書きします："))+
            std::to_wstring(c.request.firstFrame)+L" – "+std::to_wstring(c.request.lastFrame);
        if(ShowUiMessageBox(c.app,d,message.c_str(),Text(c,L"覆盖关键帧",L"Replace keyframes",L"キーの上書き"),MB_OKCANCEL|MB_ICONWARNING)!=IDOK)return;
    }
    c.running=true;c.cancel=false;EnableInputs(d,c,false);ShowWindow(GetDlgItem(d,Bar),SW_SHOW);
    // The interface is locked for the whole simulation and the commit, like
    // MMD's recording: this dialog stays enabled and keeps Cancel usable while
    // every other window of the thread stops taking input.  Completion,
    // cancellation, failure and an unexpected exception all restore the inputs
    // and c.running through Finish.
    std::unique_ptr<ScopedUiLock> lock;
    const auto Finish=[&]{
        lock.reset();
        c.running=false;EnableInputs(d,c,true);ShowWindow(GetDlgItem(d,Bar),SW_HIDE);
        if(c.request.preview){
            c.app->state.messageSeen=1;
            InvalidateRect(c.app->MainWindow(),nullptr,FALSE);
            if(c.app->FloatingWindow())InvalidateRect(c.app->FloatingWindow(),nullptr,FALSE);
        }
    };
    channel_bake::Plan plan;
    bool allTracksWritten=false;
    try{
        lock=std::make_unique<ScopedUiLock>(d);
        // The channel bake is prepared first: it reads and resamples on private
        // copies and refuses an invalid range, a missing track or a pool that
        // cannot hold the baked keys, so a refused bake never rewrites the
        // tracks that come before the failing one.  The physics simulation then
        // runs on its own private world, exactly as it did before, and the
        // commit order below keeps the bone transaction and the channel
        // transaction recoverable on a failed commit.
        Result result;SceneResult sceneResult;
        const auto progress=[&](int frame,int last){
            SendDlgItemMessageW(d,Bar,PBM_SETRANGE32,0,std::max(1,last));SendDlgItemMessageW(d,Bar,PBM_SETPOS,frame,0);
            const auto prefix=c.request.physics?Text(c,L"模拟帧：",L"Simulating frame: ",L"計算中：")
                                               :Text(c,L"采样帧：",L"Sampling frame: ",L"サンプリング中：");
            Set(d,Status,std::wstring(prefix)+std::to_wstring(frame)+L" / "+std::to_wstring(last));
            MSG msg{};while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)) {
                if(msg.message==WM_QUIT){c.cancel=true;PostQuitMessage(static_cast<int>(msg.wParam));break;}
                if(!IsDialogMessageW(d,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
            }return !c.cancel;
        };
        if(channels){
            Set(d,Status,Text(c,L"正在准备通道…",L"Preparing channels…",L"チャンネルを準備中…"));
            channel_bake::Request channelRequest;
            channelRequest.scope=c.request.channelScope;channelRequest.firstFrame=c.request.firstFrame;
            channelRequest.lastFrame=c.request.lastFrame;channelRequest.step=c.request.step;
            channelRequest.selection=c.request.channels;
            std::wstring message;
            const channel_bake::Error prepared=channel_bake::Prepare(*c.app,channelRequest,plan,message);
            if(prepared!=channel_bake::Error::None){
                Finish();ErrorBox(d,c,message.empty()?channel_bake::ErrorText(*c.app,prepared):message.c_str());return;}
        }
        if(c.request.physics||c.request.keyframes){
            if(scenePhysics){sceneResult=ComputeScene(*c.app,c.request,progress);result.error=sceneResult.error;}
            else result=Compute(*c.app,c.request,progress);
        }
        if(result.error==Error::Cancelled){Finish();Set(d,Status,Text(c,L"已取消，原动作未更改。",L"Cancelled. The original motion was not changed.",L"キャンセルしました。元の動作は変更されていません。"));return;}
        if(result.error==Error::LayerRefused){
            Finish();ErrorBox(d,c,result.layerMessage.empty()?Text(c,L"该层组合无法忠实烘焙，已拒绝以免丢失结果。",L"This layer combination cannot be baked faithfully; refused to avoid losing results.",L"この層の組み合わせは正確にベイクできないため中止しました。"):result.layerMessage.c_str());return;}
        if(result.error!=Error::None){Finish();ErrorBox(d,c,BakeError(c,result.error));return;}
        {
            if(plan.Valid()){
                std::wstring message;
                const channel_bake::Error committed=channel_bake::Commit(*c.app,plan,message);
                if(committed!=channel_bake::Error::None){
                    Finish();ErrorBox(d,c,message.empty()?channel_bake::ErrorText(*c.app,committed):message.c_str());return;}
            }
            if(c.request.physics||c.request.keyframes){
                if(!(scenePhysics?CommitScene(*c.app,sceneResult,c.app->CurrentFrame()):Commit(c.app->SelectedModel(),result,c.app->CurrentFrame()))){
                    // The bones could not be staged, so the channel tracks that were
                    // already written go back to their original values.
                    channel_bake::Rollback(*c.app,plan);
                    Finish();ErrorBox(d,c,BakeError(c,Error::Allocation));return;}
            }
        }
        allTracksWritten=true;
        c.app->SceneModified()=1;
        // Replace the last progress line with the completion status.
        Set(d,Status,Text(c,L"烧录完成。",L"Baking complete.",L"焼き込み完了。"));
        if(c.app->SelectedModel())SeekSelectedModelToCurrentFrame(c.app);
        InvalidateRect(c.app->MainWindow(),nullptr,FALSE);
    }
    catch(...){
        if(!allTracksWritten)channel_bake::Rollback(*c.app,plan);
        Finish();
        ErrorBox(d,c,Text(c,L"烧录未能完成：界面锁定或写入过程出错。请检查模型状态后重试。",L"The bake could not be completed: locking the interface or writing the result failed. Check the model state and try again.",L"焼き込みを完了できませんでした。インターフェースのロックまたは書き込みに失敗しました。モデルの状態を確認して再試行してください。"));
        return;
    }
    Finish();
    EndDialog(d,IDOK);
}
INT_PTR CALLBACK Proc(HWND d,UINT msg,WPARAM wp,LPARAM lp) {
    auto* c=reinterpret_cast<Context*>(GetWindowLongPtrW(d,DWLP_USER));
    if(msg==WM_INITDIALOG){c=reinterpret_cast<Context*>(lp);SetWindowLongPtrW(d,DWLP_USER,lp);
        c->tooltip=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,d,nullptr,GetModuleHandleW(nullptr),nullptr);
        SendMessageW(c->tooltip,TTM_SETMAXTIPWIDTH,0,520);SendMessageW(c->tooltip,TTM_SETDELAYTIME,TTDT_AUTOPOP,15000);
        if(c->clear)InitClear(d,*c);
        else if(c->advanced)InitAdvanced(d,*c);
        else if(c->channels)InitChannels(d,*c);
        else if(c->details){
            SetWindowTextW(d,Text(*c,L"骨骼范围",L"Bone scope",L"ボーンの範囲"));
            Control(d,L"BUTTON",Text(*c,L"只烧录当前选中的骨骼",L"Bake selected bones only",L"選択したボーンだけを焼き込む"),WS_TABSTOP|BS_AUTOCHECKBOX,Selected,8,10,284,14);
            CheckDlgButton(d,Selected,c->request.selectedOnly?BST_CHECKED:BST_UNCHECKED);
            Label(d,Text(*c,L"在「通道…」中逐根指定骨骼时，使用通道中的选择。",L"An explicit bone list in Channels takes precedence.",L"「チャンネル…」で個別に指定したボーンが優先されます。"),8,28,284,24);
            Control(d,L"BUTTON",Text(*c,L"确定",L"OK",L"OK"),WS_TABSTOP|BS_DEFPUSHBUTTON,IDOK,176,64,56,18);
            Control(d,L"BUTTON",Text(*c,L"取消",L"Cancel",L"キャンセル"),WS_TABSTOP|BS_PUSHBUTTON,IDCANCEL,238,64,54,18);
        }else InitMain(d,*c);return TRUE;}
    if(!c)return FALSE;
    if(!c->clear&&msg==WM_CTLCOLORDLG)return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_3DFACE));
    if(!c->clear&&msg==WM_CTLCOLORSTATIC){
        wchar_t cls[16]{};
        GetClassNameW(reinterpret_cast<HWND>(lp),cls,static_cast<int>(std::size(cls)));
        if(!_wcsicmp(cls,L"STATIC")){
            auto dc=reinterpret_cast<HDC>(wp);
            SetTextColor(dc,GetSysColor(COLOR_BTNTEXT));
            SetBkColor(dc,GetSysColor(COLOR_3DFACE));
            return reinterpret_cast<INT_PTR>(GetSysColorBrush(COLOR_3DFACE));
        }
    }
    if(msg==WM_CLOSE){if(c->running)c->cancel=true;else EndDialog(d,IDCANCEL);return TRUE;}
#if !MMD_ORIGINAL_PROFILE
    if(c && c->advanced && physics_dialog_layout::HandleDialogScroll(d, msg, wp, lp, c->advancedScroll))
        return TRUE;
    if(c && c->advanced && msg==WM_DRAWITEM && lp){
        const auto& item=*reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if(item.CtlType==ODT_COMBOBOX)return DrawBakeEngineOption(item)?TRUE:FALSE;
    }
#endif
    if(c && c->advanced && c->controls.Handle(msg,wp,lp))return TRUE;
    if(msg==WM_COMMAND){const int id=LOWORD(wp),code=HIWORD(wp);
        if(id==IDCANCEL){if(c->running)c->cancel=true;else EndDialog(d,IDCANCEL);return TRUE;}
        if(c->running)return TRUE;
        if(id==Preview&&code==BN_CLICKED&&GetDlgItem(d,Preview)){
            previewEnabled=c->request.preview=IsDlgButtonChecked(d,Preview)==BST_CHECKED;
            return TRUE;
        }
        if(c->clear){
            if(id==IDOK){const bool current=IsDlgButtonChecked(d,ClearCurrent)==BST_CHECKED;
                if(current?mesh_bake_cache::Has(c->app->SelectedModel()):!mesh_bake_cache::Empty()){
                    native_mesh::ClearMeshBake(c->app,current);RefreshMenu(c->app);
                }
                EndDialog(d,IDOK);}
            return TRUE;
        }
        if(c->channels){
            // Two multi-select lists: the left one is the channel list of the
            // current page, the right one the sub-parameters of the entry the
            // left list has the caret on.  Switching entries stores the fields
            // of the entry that was shown, and OK stores the last one.
            if(id==GroupAll){
                // This explicit global action includes every field and removes
                // the selected-bones filter; per-entry edits keep their scope.
                c->request.selectedOnly=false;
                HWND groups=GetDlgItem(d,GroupList);
                for(size_t row=0;row<c->groups.size();++row){
                    const auto& group=c->groups[row];
                    auto& choice=c->request.channels.Touch(group.kind,group.slot,group.fields.size());
                    choice.fields.assign(group.fields.size(),true);
                    choice.coverage=channel_bake::Coverage::Whole;choice.indices.clear();
                    SetIncluded(*c,group,true);
                    SendMessageW(groups,LB_SETSEL,TRUE,static_cast<LPARAM>(row));
                }
                ShowFields(d,*c,c->shown);
                return TRUE;
            }
            if(id==GroupList&&code==LBN_SELCHANGE){
                SyncFields(d,*c,false);
                SyncGroups(d,*c);
                int caret=static_cast<int>(SendMessageW(GetDlgItem(d,GroupList),LB_GETCARETINDEX,0,0));
                if(caret<0||caret>=static_cast<int>(c->groups.size()))caret=c->groups.empty()?-1:0;
                ShowFields(d,*c,caret);
                Set(d,GroupLabel,caret>=0?c->groups[static_cast<std::size_t>(caret)].label:std::wstring());
                return TRUE;
            }
            if(id==FieldAll||id==FieldNone){
                HWND fields=GetDlgItem(d,FieldList);const int count=static_cast<int>(SendMessageW(fields,LB_GETCOUNT,0,0));
                for(int i=0;i<count;++i)SendMessageW(fields,LB_SETSEL,id==FieldAll?TRUE:FALSE,static_cast<LPARAM>(i));
                SyncFields(d,*c);
                return TRUE;
            }
            if(id==IDOK){SyncFields(d,*c);SyncGroups(d,*c);EndDialog(d,IDOK);return TRUE;}
            return TRUE;
        }
        if(c->advanced){
            if(id==Save||id==Load){PresetFile(d,*c,id==Save);return TRUE;}
            if(id==IDOK){
                Settings settings;
                if(!ReadSettings(d,*c,settings))return TRUE;
#if !MMD_ORIGINAL_PROFILE
                std::string engineJson;
                std::wstring engineError;
                if(!ReadAdvancedEngineValues(d,*c,engineJson,engineError)){
                    ErrorBox(d,*c,engineError.c_str());
                    return TRUE;
                }
                c->request.engineSettingsJson=std::move(engineJson);
#endif
                c->request.settings=settings;
                EndDialog(d,IDOK);
                return TRUE;
            }
        }else if(c->details){if(id==IDOK){c->request.selectedOnly=IsDlgButtonChecked(d,Selected)==BST_CHECKED;EndDialog(d,IDOK);return TRUE;}}
        else {
            if(id==ModeList&&code==CBN_SELCHANGE&&HasModes(*c)){
                const auto index=SendDlgItemMessageW(d,ModeList,CB_GETCURSEL,0,0);
                if(index>=0&&index<=int(MotionMode::OutsideParentBake))c->mode=MotionMode(index);
                RefreshChannels(d,*c);Set(d,Status,L"");EnableInputs(d,*c,true);return TRUE;
            }
            if(id==Last){
                const int end=c->mode==MotionMode::Resample?channel_bake::SceneLastFrame(*c->app):
                    channel_bake::LastFrame(*c->app,channel_bake::Scope::Model);
                Set(d,End,std::to_wstring(end));return TRUE;
            }
            if(id==Keys&&code==BN_CLICKED&&IsPhysics(*c)){
                if(!IsModel(*c))c->sceneKeyframes=IsDlgButtonChecked(d,Keys)==BST_CHECKED;
                RefreshChannels(d,*c);
                EnableInputs(d,*c,true);
                return TRUE;
            }
            if(IsPhysics(*c)&&id==Engine&&code==CBN_SELCHANGE){
                const int selected=static_cast<int>(SendDlgItemMessageW(d,Engine,CB_GETCURSEL,0,0));
                if(selected>=0&&static_cast<std::size_t>(selected)<c->engines.size()){
                    const auto& picked=c->engines[static_cast<std::size_t>(selected)];
                    if(c->request.externalSolver!=picked.solver)c->request.engineSettingsJson.clear();
                    c->request.useEngineOverride=true;
                    c->request.engine=picked.builtin;
                    c->request.externalSolver=picked.solver;
                }
                return TRUE;
            }
            if(IsPhysics(*c)&&id==Presets&&code==CBN_SELCHANGE){
                const int selected=static_cast<int>(SendDlgItemMessageW(d,Presets,CB_GETCURSEL,0,0));
                if(selected>=0&&selected<2){c->request.settings=BulletDefaults();if(selected==1)c->request.settings.name=L"MMD 60 Hz";}
                return TRUE;
            }
            if((id==Advanced&&IsPhysics(*c))||(id==Details&&IsModel(*c)&&BonesGroup(c->groups))){
                Context child;child.app=c->app;child.request=c->request;child.kind=c->kind;
                child.advanced=id==Advanced;child.details=id==Details;
                if(Dialog(d,child,child.advanced?201:92)==IDOK){
                    c->request=child.request;
                    if(child.advanced)SendDlgItemMessageW(d,Presets,CB_SETCURSEL,2,0);
                    if(const auto* bones=BonesGroup(c->groups);bones&&GroupIncluded(*c,*bones))DeriveBoneScope(*c,*bones);
                    RefreshChannels(d,*c);
                }
                return TRUE;
            }
            if(id==Channels&&IsWindowEnabled(GetDlgItem(d,Channels))){
                Context child;child.app=c->app;child.request=c->request;child.kind=c->kind;child.channels=true;child.groups=c->groups;
                child.groups.erase(std::remove_if(child.groups.begin(),child.groups.end(),[&](const auto& g){return !VisibleGroup(*c,g);}),child.groups.end());
                if(Dialog(d,child,262)==IDOK){c->request=child.request;RefreshChannels(d,*c);}
                return TRUE;
            }
            if(id==IDOK){Run(d,*c);return TRUE;}
        }
    }
    if(msg==WM_DESTROY&&c->tooltip){DestroyWindow(c->tooltip);c->tooltip=nullptr;}
    return FALSE;
}
}
// The baking commands share one top-level popup that sits directly to the
// left of the Help popup, in every language.  Help is located through one of its
// stable original commands, never through a fixed index: inserting in front of
// Help is exactly what moves Help one slot to the right.
//
// RefreshMenu runs for each popup opening and for each language change, so it
// recognises its own popup by its menu id, moves it only while it is not already
// in front of Help, and rewrites the captions instead of inserting a copy.
//
// MAINTENANCE: Help used to be top-level index 7, which stops being true as soon
// as this popup moves in front of it.  Every place in the port that needs the
// Help popup therefore resolves it through its About command (201) instead of an
// index: the positional title table and the "enhance model" submenu lookup of
// RefreshMenuLanguage in src/window/enhance_model_io.cpp, the startup state of
// that submenu in src/window/ui_init.cpp, and SetPhysicsMenuState in
// src/window/ui_model_reload.cpp.  Keep new lookups on that command too, because
// GetSubMenu(menu, 7) now returns this popup rather than Help.  No caller parks this popup any more: RefreshMenuLanguage ends by
// calling this function, which leaves the popup in front of Help for the whole
// pass.
namespace {
constexpr int kEditMenuIndex = 1;
// "About(&A)" (JP: version information), the last entry of the original Help
// popup and the only command id the resource templates place there.  It
// identifies the Help popup without relying on that popup's position.
constexpr UINT kHelpAboutCommand = 201;
// Id the previous build used for the entry it appended to the Edit popup.  It
// is not used to recognise our menu: 32100 also names the first skinning
// adapter entry, which lives in the View popup.
constexpr unsigned kLegacyEditBakeCommand = 32100;
// Top-level position of the popup carrying `id`, or -1.
int TopLevelPositionOf(HMENU menu,unsigned id) {
    const int count=GetMenuItemCount(menu);
    for(int i=0;i<count;++i) {
        MENUITEMINFOW item{sizeof item};item.fMask=MIIM_ID;
        if(GetMenuItemInfoW(menu,UINT(i),TRUE,&item)&&item.wID==id)return i;
    }
    return -1;
}
// Top-level position of the Help popup, or -1 when this bar has none.
int HelpMenuPosition(HMENU menu) {
    const int count=GetMenuItemCount(menu);
    for(int i=0;i<count;++i) {
        MENUITEMINFOW item{sizeof item};item.fMask=MIIM_ID|MIIM_SUBMENU;
        if(!GetMenuItemInfoW(menu,UINT(i),TRUE,&item)||!item.hSubMenu)continue;
        if(GetMenuState(item.hSubMenu,kHelpAboutCommand,MF_BYCOMMAND)!=UINT(-1))return i;
    }
    return -1;
}
void PutCommand(HMENU popup,unsigned id,const wchar_t* text,UINT state,int position=-1) {
    MENUITEMINFOW info{sizeof info};info.fMask=MIIM_ID|MIIM_STRING|MIIM_STATE;
    info.wID=id;info.dwTypeData=const_cast<wchar_t*>(text);info.fState=state;
    MENUITEMINFOW old{sizeof old};old.fMask=MIIM_ID;
    if(GetMenuItemInfoW(popup,id,FALSE,&old)) {
        if(position<0 || GetMenuItemID(popup,position)==id) {
            SetMenuItemInfoW(popup,id,FALSE,&info);
            return;
        }
        if(!RemoveMenu(popup,id,MF_BYCOMMAND))return;
    }
    InsertMenuItemW(popup,position<0?GetMenuItemCount(popup):position,TRUE,&info);
}
bool HasBonePool(const mdl::ModelRecord& model) {
    return model.boneTable&&model.boneKeys&&model.boneCount>0;
}
bool HasKeyframeTargets(const mdl::ModelRecord& model) {
    if(!HasBonePool(model))return false;
    for(unsigned bone=0;bone<model.boneCount;++bone)
        if(model.boneTable[bone].type!=mdl::BoneType::InertTip)return true;
    return false;
}
bool HasPhysicsTargets(const mdl::ModelRecord& model) {
    if(!HasBonePool(model)||!model.rigidTable)return false;
    for(unsigned i=0;i<model.rigidCount;++i){
        const auto& body=model.rigidTable[i];
        if(!body.staticFlag&&body.body&&body.boneIndex>=0&&unsigned(body.boneIndex)<model.boneCount&&
           model.boneTable[body.boneIndex].hasRigidBody)return true;
    }
    return false;
}
bool SceneTracksAvailable(MMDApp& app) {
    if(app.CameraKeys()||app.LightKeys()||app.ShadowKeys()||app.GravityKeys())return true;
    for(int slot=0;slot<255;++slot)if(app.AccessorySlot(slot))return true;
    return false;
}
bool CanOpenBake(MMDApp* app,BakeKind kind) {
    if(!app||UiLocked()||app->PlaybackActive()||app->RecordingWindow()||alembic_export::IsExporting())return false;
    const bool physics=kind==BakeKind::Physics;
    if(physics&&(!app->Physics()||!app->Physics()->world))return false;
    if(channel_bake::CurrentScope(*app)==channel_bake::Scope::Scene){
        if(!physics)return SceneTracksAvailable(*app); // Scene tracks need no model.
        for(int slot=0;slot<kModelSlotCount;++slot)
            if(auto* model=app->ModelSlot(slot);model&&HasPhysicsTargets(*mdl::Mdl(model)))return true;
        return false;
    }
    // As before, don't change live model keys while its mesh cache owns the
    // displayed result. Scene-scope behavior and mesh bake stay independent.
    const auto* selected=app->SelectedModel();
    if(!selected||mesh_bake_cache::Has(selected))return false;
    return physics?HasPhysicsTargets(*mdl::Mdl(selected)):HasKeyframeTargets(*mdl::Mdl(selected));
}
// One gate for the "Bake mesh..." entry and for a directly dispatched command.
bool CanBakeMesh(MMDApp* app) {
    return app && !UiLocked() && alembic_export::CanExport(app);
}
bool CanBakeOutsideParent(MMDApp* app) {
    if (!CanOpenBake(app, BakeKind::Keyframes)) return false;
    const auto* selected = app->SelectedModel();
    if (!selected) return false;
    const auto& model = *mdl::Mdl(selected);
    return model.boneOrderCount > 0;
}
void ShowBakeDialog(MMDApp* app,BakeKind kind,MotionMode initialMode=MotionMode::Resample) {
    if(!CanOpenBake(app,kind))return;
    Context c;c.app=app;c.kind=kind;c.mode=initialMode;c.request.settings=BulletDefaults();
    c.request.physics=IsPhysics(c);
    if(c.request.physics) {
        const auto& timing=app->PlaybackTiming();
        c.request.settings=timing.physics;
        if(timing.followPlaybackFps) c.request.settings.baseRateHz=timing.playbackFps;
        c.request.useEngineOverride=true;
        c.request.engine=physics_backend::Selected();
#if !MMD_ORIGINAL_PROFILE
        const auto activeSolver=physics_solver::Active();
        c.request.externalSolver=physics_solver::SupportsOfflineBake(activeSolver)
            ? static_cast<std::uint64_t>(activeSolver) : 0;
#else
        c.request.externalSolver=0;
#endif
    }
    c.request.preview=c.request.physics&&previewEnabled;
    c.request.channelScope=channel_bake::CurrentScope(*app);
    c.sceneKeyframes=!IsModel(c)&&!c.request.physics;
    c.request.firstFrame=std::max(0,app->CurrentFrame());
    c.request.lastFrame=std::max(c.request.firstFrame,channel_bake::SceneLastFrame(*app));
    std::wstring message;
    if(channel_bake::Enumerate(*app,c.request.channelScope,c.groups,message)!=channel_bake::Error::None)
        c.groups.clear();
    channel_bake::DefaultSelection(*app,c.request.channelScope,c.groups,c.request.channels);
    c.request.keyframes=IsModel(c)&&!c.request.physics;
    c.request.step=1;
    Dialog(app->MainWindow(),c,MainHeight(kind)+(HasModes(c)?16:0));
}
}
bool CanBake(MMDApp* app){return CanOpenBake(app,BakeKind::Keyframes);}
void RefreshMenu(MMDApp* app){
    if(!app||!app->MainWindow())return;HMENU menu=GetMenu(app->MainWindow());if(!menu)return;
    // The legacy entry is removed inside the Edit popup only, so an adapter
    // entry carrying the same id in another popup is left untouched.
    if(HMENU edit=GetSubMenu(menu,kEditMenuIndex))DeleteMenu(edit,kLegacyEditBakeCommand,MF_BYCOMMAND);
    Context c;c.app=app;const wchar_t* title=Text(c,L"烘焙",L"Baking",L"ベイク");
    MENUITEMINFOW entry{sizeof entry};entry.fMask=MIIM_SUBMENU;
    HMENU baking=GetMenuItemInfoW(menu,kBakingMenuId,FALSE,&entry)?entry.hSubMenu:nullptr;
    const int help=HelpMenuPosition(menu);
    const int current=TopLevelPositionOf(menu,kBakingMenuId);
    // Already directly in front of Help, or already the last popup of a bar
    // without a Help popup: nothing to move, so a repeated refresh cannot
    // append a second copy.
    const bool placed=current>=0&&(help>=0?current+1==help:current==GetMenuItemCount(menu)-1);
    if(!placed) {
        MENUITEMINFOW item{sizeof item};item.fMask=MIIM_ID|MIIM_SUBMENU|MIIM_STRING;
        item.wID=kBakingMenuId;item.dwTypeData=const_cast<wchar_t*>(title);
        if(!baking) {
            baking=CreatePopupMenu();if(!baking)return;
        } else {
            // RemoveMenu detaches the popup without destroying its submenu.  The
            // insertion point is looked up after the removal because Help shifts
            // left when the popup came from Help's own left.
            RemoveMenu(menu,UINT(current),MF_BYPOSITION);
        }
        item.hSubMenu=baking;
        const int refreshed=HelpMenuPosition(menu);
        const int target=refreshed>=0?refreshed:GetMenuItemCount(menu);
        if(!InsertMenuItemW(menu,UINT(target),TRUE,&item)&&
           !InsertMenuItemW(menu,UINT(GetMenuItemCount(menu)),TRUE,&item)){DestroyMenu(baking);return;}
        DrawMenuBar(app->MainWindow());
    }
    wchar_t currentTitle[64]{};
    MENUITEMINFOW readCaption{sizeof readCaption};
    readCaption.fMask=MIIM_STRING;
    readCaption.dwTypeData=currentTitle;
    readCaption.cch=UINT(std::size(currentTitle));
    if(!GetMenuItemInfoW(menu,kBakingMenuId,FALSE,&readCaption)||wcscmp(currentTitle,title)!=0) {
        MENUITEMINFOW caption{sizeof caption};caption.fMask=MIIM_STRING;caption.dwTypeData=const_cast<wchar_t*>(title);
        SetMenuItemInfoW(menu,kBakingMenuId,FALSE,&caption);
    }
    PutCommand(baking,kBakePhysicsMenuCommand,Text(c,L"烧录物理…",L"Bake physics…",L"物理焼き込み…"),
        CanOpenBake(app,BakeKind::Physics)?MFS_ENABLED:MFS_DISABLED,0);
    PutCommand(baking,kBakeMenuCommand,Text(c,L"烧录关键帧…",L"Bake keyframes…",L"キー焼き込み…"),
        CanBake(app)?MFS_ENABLED:MFS_DISABLED,1);
    PutCommand(baking,kBakeOutsideParentMenuCommand,Text(c,L"烘焙外亲…",L"Bake outside parent…",L"外部親焼き込み…"),
        CanBakeOutsideParent(app)?MFS_ENABLED:MFS_DISABLED,2);
    // Mesh baking still owns optional ABC export; don't recreate the old peer.
    DeleteMenu(baking,kExportMenuCommand,MF_BYCOMMAND);
    // Mesh baking and optional ABC export share this dialog.
    PutCommand(baking,kBakeMeshMenuCommand,Text(c,L"烘焙网格…",L"Bake mesh…",L"メッシュ焼き込み…"),
        CanBakeMesh(app)?MFS_ENABLED:MFS_DISABLED);
    // Clearing only means something while a mesh is cached, and it must not run
    // while the timeline plays or an AVI/ABC export drives the same frames.
    // CanExport carries the export-in-progress flag that playback and the
    // recording window alone do not cover.
    PutCommand(baking,kClearMeshBakeMenuCommand,Text(c,L"清除网格烧录…",L"Clear mesh bake…",L"ベイク解除…"),
        !UiLocked() && !mesh_bake_cache::Empty() && alembic_export::CanExport(app)?MFS_ENABLED:MFS_DISABLED);
}
void ShowDialog(MMDApp* app){ShowBakeDialog(app,BakeKind::Keyframes);}
// The scope dialog stays reachable with an empty cache so the disabled scopes
// remain visible, but an export in flight must refuse it outright.
void ClearMeshBakeDialog(MMDApp* app){
    if(!app||!app->MainWindow()||UiLocked()||!alembic_export::CanExport(app))return;
    Context c;c.app=app;c.clear=true;Dialog(app->MainWindow(),c,112);
}
bool HandleCommand(MMDApp* app,unsigned command){
    if(command==kBakeMenuCommand){ShowDialog(app);return true;}
    if(command==kBakePhysicsMenuCommand){ShowBakeDialog(app,BakeKind::Physics);return true;}
    if(command==kBakeOutsideParentMenuCommand){
        if(CanBakeOutsideParent(app))ShowBakeDialog(app,BakeKind::Keyframes,MotionMode::OutsideParentBake);
        return true;
    }
    if(command==kExportMenuCommand){alembic_export::ShowDialog(app);return true;}
    // The mesh bake dialog belongs to alembic_export; it is refused here with
    // the same gate the menu entry uses, so a stale menu or a shortcut can never
    // start it while the scene is busy.
    if(command==kBakeMeshMenuCommand){
        if(CanBakeMesh(app))alembic_export::ShowBakeDialog(app);
        return true;
    }
    if(command==kClearMeshBakeMenuCommand){ClearMeshBakeDialog(app);return true;}
    return false;
}
}
