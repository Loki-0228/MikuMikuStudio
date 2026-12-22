#include "mikumikustudio/system_settings_ui.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "mikumikustudio/progress_dialog.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "../plugins/history_runtime.hpp"
#include "../plugins/json.hpp"
#include "../plugins/shared_history.hpp"
#include "../plugins/localization_service.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "mikumikustudio/background_picture_policy.hpp"
#include "mikumikustudio/background_picture_source.hpp"
#endif
#include <Windows.h>
#include <shellapi.h>
#include <algorithm>
#include "settings_center.inc"
#include <stdexcept>

namespace mikumikustudio::system_settings_ui {
namespace {
const wchar_t* Text(MMDApp* app,const wchar_t* zh,const wchar_t* en,const wchar_t* ja) {
    return app->EnglishUI()==2?zh:app->EnglishUI()?en:ja;
}
bool ReadCacheEnabledPref() noexcept {
    try {
        std::string bytes;
        if (system_settings::ReadSection("cache", bytes) != system_settings::Result::Ok) return true;
        const auto section = plugins::Json::Parse(bytes);
        const auto field = section.object.find("enabled");
        if (field == section.object.end() || field->second.kind != plugins::Json::Boolean) return true;
        return field->second.text == "true";
    } catch (...) {
        return true;
    }
}
void ApplyCacheEnvVar(bool enabled) noexcept {
    SetEnvironmentVariableW(L"MMS_DISABLE_DISK_CACHE", enabled ? nullptr : L"1");
}
using Mode=plugins::SharedHistory::RecordingMode;
struct State {
    MMDApp* app;
    HistoryPreferences preference;
#if !MMD_ORIGINAL_PROFILE
    // Zero displays an empty field: an unreadable preference must not be
    // silently replaced by a seemingly valid default when the dialog saves.
    unsigned pictureSourcesMiB = 0;
#endif
};
bool Number(HWND dialog,int id,unsigned maximum,unsigned& result) {
    wchar_t text[16]{};const int length=GetWindowTextLengthW(GetDlgItem(dialog,id));
    if(length<1||length>=16)return false;
    GetDlgItemTextW(dialog,id,text,16);unsigned value=0;
    for(int i=0;i<length;++i){if(text[i]<L'0'||text[i]>L'9'||value>(maximum-unsigned(text[i]-L'0'))/10)return false;
        value=value*10+unsigned(text[i]-L'0');}
    if(!value||value>maximum)return false;result=value;return true;
}
HWND Control(HWND dialog,const wchar_t* cls,const wchar_t* text,DWORD style,int id,int x,int y,int w,int h,DWORD exStyle=0) {
    RECT rect{x,y,x+w,y+h};
    MapDialogRect(dialog,&rect);
    const auto child=CreateWindowExW(exStyle,cls,text,WS_CHILD|WS_VISIBLE|style,rect.left,rect.top,
        rect.right-rect.left,rect.bottom-rect.top,dialog,
        reinterpret_cast<HMENU>(INT_PTR(id)),GetModuleHandleW(nullptr),nullptr);
    if(!child)throw std::runtime_error("create system settings control");
    SendMessageW(child,WM_SETFONT,SendMessageW(dialog,WM_GETFONT,0,0),FALSE);
    return child;
}
INT_PTR ProcedureImpl(HWND dialog,UINT message,WPARAM wp,LPARAM lp) {
    auto* state=reinterpret_cast<State*>(GetWindowLongPtrW(dialog,DWLP_USER));
    if(message==WM_INITDIALOG) {
        state=reinterpret_cast<State*>(lp);SetWindowLongPtrW(dialog,DWLP_USER,lp);
        auto* app=state->app;
        SetWindowTextW(dialog,Text(app,L"系统设置",L"System settings",L"システム設定"));
        Control(dialog,L"BUTTON",Text(app,L"历史记录模式",L"History recording mode",L"履歴記録モード"),BS_GROUPBOX,-1,8,6,268,152);
        Control(dialog,L"BUTTON",Text(app,L"记录全部编辑操作",L"Record all editing operations",L"すべての編集操作を記録"),
            BS_AUTORADIOBUTTON|WS_GROUP|WS_TABSTOP,101,16,18,252,12);
        Control(dialog,L"STATIC",Text(app,L"对已支持的编辑操作，姿态、参数调整也记录撤销。",L"Includes pose and parameter adjustments for supported operations.",L"対応する編集操作では、ポーズやパラメータの調整も記録します。"),0,-1,26,31,242,18);
        Control(dialog,L"BUTTON",Text(app,L"仅记录显式提交",L"Record explicit commits only",L"確定した操作のみ記録"),
            BS_AUTORADIOBUTTON|WS_TABSTOP,102,16,51,252,12);
        Control(dialog,L"STATIC",Text(app,L"登记、导入、删除等提交操作产生撤销步骤。",L"Key registration, imports, deletions and other commits create undo steps.",L"登録、読込、削除などの確定操作を記録します。"),0,-1,26,64,242,18);
        Control(dialog,L"STATIC",Text(app,L"最大保留步数",L"Maximum history steps",L"最大履歴数"),0,-1,16,86,118,12);
        Control(dialog,L"EDIT",std::to_wstring(state->preference.steps).c_str(),ES_NUMBER|WS_TABSTOP,103,136,84,62,14,WS_EX_CLIENTEDGE);
        Control(dialog,L"STATIC",Text(app,L"历史内存预算（MB）",L"History memory budget (MB)",L"履歴メモリ上限（MB）"),0,-1,16,104,118,12);
        Control(dialog,L"EDIT",std::to_wstring(state->preference.memoryMiB).c_str(),ES_NUMBER|WS_TABSTOP,104,136,102,62,14,WS_EX_CLIENTEDGE);
        Control(dialog,L"BUTTON",Text(app,L"按本机计算建议值",L"Suggest limits for this PC",L"このPCの推奨値を計算"),BS_PUSHBUTTON|WS_TABSTOP,105,16,120,132,15);
        Control(dialog,L"STATIC",Text(app,L"达到上限时回收最旧记录。预算不代表程序总内存。",L"Oldest records are retired at the limit. Not a total process cap.",L"上限に達すると古い履歴を破棄します。全体メモリ上限ではありません。"),0,-1,16,138,252,18);
        int buttonY = 164;
#if !MMD_ORIGINAL_PROFILE
        Control(dialog,L"BUTTON",Text(app,L"资源预算",L"Resource budget",L"リソース上限"),BS_GROUPBOX,-1,8,162,268,48);
        Control(dialog,L"STATIC",Text(app,L"图片源数据预算（MiB）",L"Picture sources (MiB)",L"画像元データ上限（MiB）"),0,-1,16,174,118,12);
        Control(dialog,L"EDIT",state->pictureSourcesMiB?std::to_wstring(state->pictureSourcesMiB).c_str():L"",
            ES_NUMBER|WS_TABSTOP,106,136,172,62,14,WS_EX_CLIENTEDGE);
        Control(dialog,L"STATIC",Text(app,L"范围 16～4096。替换时新旧图片共同计费；降低上限保留已有图片。",
            L"16–4096. Replacing counts both sources. Lower limits keep existing pictures.",
            L"16～4096。置換中は新旧を合算します。上限を下げても既存画像は保持します。"),0,-1,16,190,252,18);
        buttonY = 216;
#endif
        Control(dialog,L"BUTTON",Text(app,L"进度条与缓存",L"Progress & Cache",L"進捗とキャッシュ"),BS_GROUPBOX,-1,8,buttonY-2,268,42);
        Control(dialog,L"BUTTON",Text(app,L"进度条置顶悬浮（显示在所有窗口上方）",L"Float progress bar above all windows",L"進捗ウィンドウを常に手前に表示"),
            BS_AUTOCHECKBOX|WS_TABSTOP,107,16,buttonY+10,252,12);
        Control(dialog,L"BUTTON",Text(app,L"启用全部缓存加速启动（关闭可避免占用磁盘）",L"Enable all startup caches (uncheck to save disk)",L"起動高速化キャッシュを有効にする"),
            BS_AUTOCHECKBOX|WS_TABSTOP,108,16,buttonY+24,252,12);
        CheckDlgButton(dialog,107,progress_dialog::DefaultTopmost()?BST_CHECKED:BST_UNCHECKED);
        CheckDlgButton(dialog,108,ReadCacheEnabledPref()?BST_CHECKED:BST_UNCHECKED);
        buttonY += 46;
        Control(dialog,L"BUTTON",Text(app,L"语言包 / 一键翻译…",L"Language Packs / Translate…",L"言語パック / 一括翻訳…"),
            BS_PUSHBUTTON|WS_TABSTOP,109,8,buttonY,148,16);
        Control(dialog,L"BUTTON",Text(app,L"保存",L"Save",L"保存"),BS_DEFPUSHBUTTON|WS_TABSTOP,IDOK,166,buttonY,52,16);
        Control(dialog,L"BUTTON",Text(app,L"取消",L"Cancel",L"キャンセル"),BS_PUSHBUTTON|WS_TABSTOP,IDCANCEL,224,buttonY,52,16);
        CheckRadioButton(dialog,101,102,state->preference.recordAdjustments?101:102);return TRUE;
    }
    if(!state)return FALSE;
    if(message==WM_CLOSE){EndDialog(dialog,IDCANCEL);return TRUE;}
    if(message==WM_COMMAND&&LOWORD(wp)==IDCANCEL){EndDialog(dialog,IDCANCEL);return TRUE;}
    if(message==WM_COMMAND&&LOWORD(wp)==109) {
        const auto count = plugins::GlobalLocalizationService().CurrentLanguage();
        wchar_t exeDir[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exeDir, MAX_PATH);
        std::wstring langDir(exeDir);
        const auto slash = langDir.find_last_of(L"\\/");
        if (slash != std::wstring::npos) langDir.resize(slash + 1);
        langDir += L"languages";
        CreateDirectoryW(langDir.c_str(), nullptr);
        std::wstring msg = Text(state->app,
            L"当前语言：", L"Current language: ", L"現在の言語: ");
        msg += std::wstring(count.begin(), count.end());
        msg += Text(state->app,
            L"\n语言包目录已打开（支持 .ods / JSON 语言包）。\n如需大模型一键翻译，请启用 llm_translator 插件。",
            L"\nOpened language pack folder (.ods / JSON).\nEnable the llm_translator plugin for one-click LLM translation.",
            L"\n言語パックフォルダを開きました（.ods / JSON 対応）。\n一括翻訳を使う場合は llm_translator プラグインを有効にしてください。");
        ShellExecuteW(dialog, L"open", langDir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        MessageBoxW(dialog, msg.c_str(),
            Text(state->app, L"语言包管理", L"Language Packs", L"言語パック管理"), MB_OK|MB_ICONINFORMATION);
        return TRUE;
    }
    if(message==WM_COMMAND&&LOWORD(wp)==105) {
        MEMORYSTATUSEX memory{};memory.dwLength=sizeof(memory);
        const unsigned budget=GlobalMemoryStatusEx(&memory)?unsigned(std::clamp<ULONGLONG>(memory.ullAvailPhys/(16ull*1024*1024),16,256)):64;
        auto* history=plugins::NativeHistory(state->app);
        const auto count=history?history->UndoCount()+history->RedoCount():0;
        const auto average=count?std::max<std::uint64_t>(1,history->RetainedBytes()/count):2ull*1024*1024;
        const unsigned steps=unsigned(std::clamp<std::uint64_t>(std::uint64_t(budget)*1024*1024/average,1,100000));
        SetDlgItemInt(dialog,103,steps,FALSE);SetDlgItemInt(dialog,104,budget,FALSE);return TRUE;
    }
    if(message==WM_COMMAND&&LOWORD(wp)==IDOK) {
        const bool record=IsDlgButtonChecked(dialog,101)==BST_CHECKED;
        unsigned steps=0,memoryMiB=0;
        if(!Number(dialog,103,100000,steps)||!Number(dialog,104,16384,memoryMiB)||memoryMiB<16) {
            MessageBoxW(dialog,Text(state->app,L"步数范围为 1 至 100000，内存预算范围为 16 至 16384 MB。",L"Steps: 1–100000. Memory budget: 16–16384 MB.",L"履歴数は1～100000、メモリ上限は16～16384 MBです。"),L"MMS",MB_OK|MB_ICONINFORMATION);return TRUE;
        }
#if !MMD_ORIGINAL_PROFILE
        unsigned pictureMiB = 0;
        if(!Number(dialog,106,4096,pictureMiB)||pictureMiB<16) {
            MessageBoxW(dialog,Text(state->app,L"图片源数据预算范围为 16 至 4096 MiB。",L"Picture source budget: 16–4096 MiB.",
                L"画像元データの上限は16～4096 MiBです。"),L"MMS",MB_OK|MB_ICONINFORMATION);return TRUE;
        }
#endif
        auto* history=plugins::NativeHistory(state->app);
        const auto next=record?Mode::AllOperations:Mode::ExplicitOnly;
        MmsResult saved=MMS_E_FAILED;
        try {
            const std::string body=std::string("{\"recordAdjustments\":")+(record?"true":"false")+",\"steps\":"+
                std::to_string(steps)+",\"memoryMiB\":"+std::to_string(memoryMiB)+"}";
#if !MMD_ORIGINAL_PROFILE
            // Obtain all potentially allocating state before persistence. Both
            // sections share one lock and file replacement; no half-save.
            auto& budget=media::GlobalPictureSourceBudget();
            const auto sections=std::string("{\"history\":")+body+",\"resources\":{\"backgroundPictureSourcesMiB\":"+
                std::to_string(pictureMiB)+"},\"progress\":{\"topmost\":"+
                (IsDlgButtonChecked(dialog,107)==BST_CHECKED?"true":"false")+
                "},\"cache\":{\"enabled\":"+
                (IsDlgButtonChecked(dialog,108)==BST_CHECKED?"true":"false")+"}}";
            const auto persist=[&]()->MmsResult {
                if(system_settings::WriteSections(sections)!=system_settings::Result::Ok)return MMS_E_FAILED;
                budget.Configure(std::uint64_t(pictureMiB)*1024*1024);
                progress_dialog::SetDefaultTopmost(IsDlgButtonChecked(dialog,107)==BST_CHECKED);
                ApplyCacheEnvVar(IsDlgButtonChecked(dialog,108)==BST_CHECKED);
                return MMS_OK;
            };
#else
            const auto persist=[&]()->MmsResult{return system_settings::WriteSection("history",body)==system_settings::Result::Ok?MMS_OK:MMS_E_FAILED;};
#endif
            saved=history?history->Configure(next,steps,std::uint64_t(memoryMiB)*1024*1024,persist):persist();
        } catch(...) { /* Keep the dialog and old runtime settings on failure. */ }
        if(saved!=MMS_OK) {
            MessageBoxW(dialog,Text(state->app,L"设置未能保存，已保留原设置。",L"The setting could not be saved. The previous setting was kept.",L"設定を保存できなかったため、元の設定を保持しました。"),
                Text(state->app,L"系统设置",L"System settings",L"システム設定"),MB_OK|MB_ICONERROR);return TRUE;
        }
        if(history)history->Collect();
        EndDialog(dialog,IDOK);return TRUE;
    }
    return FALSE;
}
INT_PTR CALLBACK Procedure(HWND dialog,UINT message,WPARAM wp,LPARAM lp) {
    try { return ProcedureImpl(dialog,message,wp,lp); }
    catch(...) {
        // Creation and advisory-value calculation can allocate too. Never let
        // an exception escape the Windows callback or save incomplete controls.
        OutputDebugStringW(L"MMS: system settings dialog could not complete its operation.\n");
        EndDialog(dialog,IDCANCEL);
        return TRUE;
    }
}
}
HistoryPreferences HistoryPreference() noexcept {
    HistoryPreferences preference;
    try {
        std::string bytes;
        if(system_settings::ReadSection("history",bytes)!=system_settings::Result::Ok)return preference;
        const auto section=plugins::Json::Parse(bytes);
        const auto field=section.object.find("recordAdjustments");
        preference.recordAdjustments=field!=section.object.end()&&field->second.kind==plugins::Json::Boolean&&field->second.text=="true";
        const auto steps=section.object.find("steps"),memory=section.object.find("memoryMiB");
        if(steps!=section.object.end()){const auto value=steps->second.UInt();if(value>=1&&value<=100000)preference.steps=value;}
        if(memory!=section.object.end()){const auto value=memory->second.UInt();if(value>=16&&value<=16384)preference.memoryMiB=value;}
    } catch(...) {}
    return preference;
}
bool RecordAdjustmentsPreference() noexcept {return HistoryPreference().recordAdjustments;}
static void RefreshLanguageShortcut(HMENU popup) {
    const auto next = plugins::GlobalLocalizationService().NextLanguage();
    if (next.code.empty()) return;
    std::wstring name;
    try { name = plugins::Wide(next.displayName); }
    catch (const std::invalid_argument&) { name.assign(next.code.begin(), next.code.end()); }
    // Win32 interprets '&' as a mnemonic and tabs as a shortcut column.
    std::wstring caption;
    for (const wchar_t c : name) {
        if (c == L'&') caption += L'&';
        caption += c < L' ' ? L' ' : c;
    }
    MENUITEMINFOW item{sizeof item};
    item.fMask = MIIM_STRING;
    item.dwTypeData = caption.data();
    SetMenuItemInfoW(popup, 260, FALSE, &item);
}
void EnsureItem(MMDApp* app) {
    if(!app||!app->MainWindow())return;
    const auto bar=GetMenu(app->MainWindow());if(!bar)return;
    for(int i=0;i<GetMenuItemCount(bar);++i) {
        const auto popup=GetSubMenu(bar,i);if(!popup||GetMenuState(popup,201,MF_BYCOMMAND)==UINT(-1))continue;
        RefreshLanguageShortcut(popup);
        const auto label=Text(app,L"系统设置…",L"System settings…",L"システム設定…");
        if(GetMenuState(popup,kCommand,MF_BYCOMMAND)==UINT(-1))InsertMenuW(popup,201,MF_BYCOMMAND|MF_STRING,kCommand,label);
        else ModifyMenuW(popup,kCommand,MF_BYCOMMAND|MF_STRING,kCommand,label);
#if !MMD_ORIGINAL_PROFILE
        const auto center = Text(app,L"设置…",L"Settings…",L"設定…");
        if(GetMenuState(popup,kCenterCommand,MF_BYCOMMAND)==UINT(-1)) InsertMenuW(popup,201,MF_BYCOMMAND|MF_STRING,kCenterCommand,center);
        else ModifyMenuW(popup,kCenterCommand,MF_BYCOMMAND|MF_STRING,kCenterCommand,center);
#endif
        break;
    }
}
bool HandleCommand(MMDApp* app,unsigned command) {
#if !MMD_ORIGINAL_PROFILE
    if (command == kCenterCommand && app) {
        if (!GetCapture()) ShowSettingsCenter(app);
        return true;
    }
#endif
    if(command!=kCommand||!app)return false;
    if(GetCapture())return true;
    State state{app,HistoryPreference()};
#if !MMD_ORIGINAL_PROFILE
    std::uint64_t sourceLimit=0;
    if(media::ReadBackgroundPictureSourceLimit(sourceLimit)==system_settings::Result::Ok)
        state.pictureSourcesMiB=static_cast<unsigned>(sourceLimit/(1024*1024));
#endif
    DLGTEMPLATE layout{};
    layout.style=WS_POPUP|WS_CAPTION|WS_SYSMENU|DS_MODALFRAME|DS_SETFONT|DS_CENTER;
    layout.dwExtendedStyle=WS_EX_DLGMODALFRAME;layout.cx=284;layout.cy=186;
#if !MMD_ORIGINAL_PROFILE
    layout.cy=238;
#endif
    std::vector<WORD> data((sizeof(layout)+1)/2,0);
    std::memcpy(data.data(),&layout,sizeof(layout));
    data.insert(data.end(),{0,0,0,9});
    constexpr wchar_t font[]=L"Segoe UI";
    data.insert(data.end(),std::begin(font),std::end(font));
    DialogBoxIndirectParamW(GetModuleHandleW(nullptr),reinterpret_cast<const DLGTEMPLATE*>(data.data()),app->MainWindow(),Procedure,reinterpret_cast<LPARAM>(&state));
    return true;
}
}
