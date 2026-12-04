#define NOMINMAX
#include "mikumikustudio/rotation_edit.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "../plugins/native_pose_scope.hpp"
#include "../plugins/native_pose_axis.hpp"
#include "../plugins/native_bone_curve_write.hpp"
#include "../plugins/native_curve_commands.hpp"
#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/animation_curve_editor.hpp"
#include <cmath>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>

namespace mikumikustudio { void LayoutViewportPanels(MMDApp*); }

namespace mikumikustudio::rotation_edit {
namespace {
bool loaded = false, quaternionInput = false;
const wchar_t* Text(MMDApp* app, const wchar_t* zh, const wchar_t* en, const wchar_t* jp) {
    return app->EnglishUI() == 2 ? zh : app->EnglishUI() == 1 ? en : jp;
}
mdl::BoneRecord* Selected(MMDApp* app) {
    if (!app || app->CameraMode() || !app->SelectedModel()) return nullptr;
    auto* model = mdl::Mdl(app->SelectedModel());
    return model->boneTable && model->selectedBone >= 0 &&
        unsigned(model->selectedBone) < model->boneCount ? model->boneTable + model->selectedBone : nullptr;
}
void Store(MMDApp* app, const float* q) {
    if (!Selected(app)) return;
#if !MMD_ORIGINAL_PROFILE
    plugins::ApplyQuaternionPose(app, q);
#endif
}
}
bool QuaternionInput() {
    if (build_profile::original) return false;
    if (!loaded) {
        loaded = true;
        const auto path = local_data::File(L"rotation.ini");
        wchar_t value[32]{};
        if (!path.empty()) GetPrivateProfileStringW(L"rotation", L"input", L"euler", value, 32, path.c_str());
        quaternionInput = _wcsicmp(value, L"quaternion") == 0;
    }
    return quaternionInput;
}
void SetInputForTest(bool enabled) { loaded = true; quaternionInput = enabled; }
bool Normalize(float* q) {
    double norm = 0;
    for (int i = 0; i < 4; ++i) { if (!std::isfinite(q[i])) return false; norm += double(q[i]) * q[i]; }
    if (!(norm > 0)) return false;
    norm = std::sqrt(norm);
    for (int i = 0; i < 4; ++i) q[i] = float(q[i] / norm);
    return true;
}
bool CommitComponent(MMDApp* app, HWND edit) {
    if (!edit || !QuaternionInput() || app->CameraMode()) return false;
    const HWND owner = app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow();
    if (GetParent(edit) != owner) return false;
    const int axis = GetDlgCtrlID(edit) - panel::kReadoutRotXEdit;
    if (axis < 0 || axis > 3) return false;
#if !MMD_ORIGINAL_PROFILE
    if (plugins::BoneCommandHistory(app) && !SendMessageW(edit, EM_GETMODIFY, 0, 0)) return true;
#endif
    SendMessageW(edit, EM_SETMODIFY, FALSE, 0);
    auto* bone = Selected(app);
    if (bone) {
        char text[128]{}; GetWindowTextA(edit, text, sizeof text);
        char* end = nullptr; const double value = std::strtod(text, &end);
        const bool empty = end == text;
        while (*end && std::isspace(static_cast<unsigned char>(*end))) ++end;
        float q[4]; std::memcpy(q, bone->rotQuat, sizeof q);
        const bool valid = !empty && !*end && GetWindowTextLengthA(edit) < sizeof(text) &&
            std::isfinite(value) && std::abs(value) <= (std::numeric_limits<float>::max)();
        if (!valid) MessageBeep(MB_ICONWARNING);
        else if (q[axis] == float(value)) Store(app, q);
        else {
            q[axis] = float(value);
            if (Normalize(q)) Store(app, q); else MessageBeep(MB_ICONWARNING);
        }
    }
    PostViewRefresh(app);
    return true;
}
bool ResetComponent(MMDApp* app, int axis) {
    if (!QuaternionInput() || app->CameraMode() || axis < 0 || axis > 3) return false;
#if !MMD_ORIGINAL_PROFILE
    if (plugins::HasBoneBatch(*app))
        return plugins::TryResetBoundPoseAxis(app, plugins::NativePoseAxisKind::Rotation, axis);
#endif
    if (auto* bone = Selected(app)) {
        const HWND owner = app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow();
        SendDlgItemMessageW(owner, panel::kReadoutRotXEdit + axis, EM_SETMODIFY, FALSE, 0);
        float q[4]; std::memcpy(q, bone->rotQuat, sizeof q);
        const float reset = axis == 3 ? 1.f : 0.f;
        if (q[axis] != reset) {
            q[axis] = reset;
            if (!Normalize(q)) { q[0] = q[1] = q[2] = 0; q[3] = 1; }
        }
        Store(app, q);
    }
    PostViewRefresh(app); return true;
}
void ConfigureDialog(HWND dialog, MMDApp* app) {
    if (!QuaternionInput()) return;
    RECT extra{0, 0, 0, 16};
    MapDialogRect(dialog, &extra);
    RECT bounds{};
    GetWindowRect(dialog, &bounds);
    SetWindowPos(dialog, nullptr, 0, 0, bounds.right - bounds.left,
                 bounds.bottom - bounds.top + extra.bottom,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    for (int id : {IDOK, IDCANCEL}) {
        HWND button = GetDlgItem(dialog, id);
        GetWindowRect(button, &bounds);
        MapWindowPoints(nullptr, dialog, reinterpret_cast<POINT*>(&bounds), 2);
        SetWindowPos(button, nullptr, bounds.left, bounds.top + extra.bottom, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
    RECT header{8,62,0,0}; MapDialogRect(dialog,&header);
    for (HWND child=GetWindow(dialog,GW_CHILD); child; child=GetWindow(child,GW_HWNDNEXT)) {
        GetWindowRect(child,&bounds); MapWindowPoints(nullptr,dialog,reinterpret_cast<POINT*>(&bounds),2);
        if (std::abs(bounds.top-header.top)<=1 && std::abs(bounds.left-header.left)<=1)
            SetWindowTextW(child,Text(app,L"四元数",L"Quaternion",L"クォータニオン"));
    }
    const auto font=SendMessageW(GetDlgItem(dialog,642),WM_GETFONT,0,0);
    for (bool edit : {false,true}) {
        RECT r=edit?RECT{40,115,75,127}:RECT{21,118,39,130}; MapDialogRect(dialog,&r);
        HWND child=CreateWindowExW(0,edit?L"EDIT":L"STATIC",edit?L"":L"W",WS_CHILD|WS_VISIBLE|(edit?WS_BORDER|WS_TABSTOP:0),
            r.left,r.top,r.right-r.left,r.bottom-r.top,dialog,reinterpret_cast<HMENU>(INT_PTR(edit?644:-1)),GetModuleHandleW(nullptr),nullptr);
        SendMessageW(child,WM_SETFONT,font,TRUE);
        if (edit) SetWindowPos(child, GetDlgItem(dialog, 642), 0, 0, 0, 0,
                               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}
void RefreshMenu(MMDApp* app) {
    if (!app || build_profile::original) return;
    HMENU bar=GetMenu(app->MainWindow()), popup=nullptr;
    for(int i=0;i<GetMenuItemCount(bar);++i) {
        HMENU sub=GetSubMenu(bar,i);
        if(sub && GetMenuState(sub,201,MF_BYCOMMAND)!=UINT(-1)) { popup=sub; break; }
    }
    if (!popup) return;
    const auto* bone=Selected(app);
    const int index=bone?mdl::Mdl(app->SelectedModel())->selectedBone:-1;
    const bool free=bone && bone_curve::Has(app->SelectedModel(),index);
    for(unsigned id : {kInputCommand,kInterpolationCommand}) {
        const bool input=id==kInputCommand;
        const wchar_t* label=input?Text(app,L"骨骼四元数旋转输入",L"Quaternion bone rotation input",L"ボーン回転をクォータニオン入力"):
            Text(app,L"当前骨骼自由曲线：四元数线性插值",L"Current bone free curves: quaternion slerp",L"現在のボーン自由カーブ：クォータニオン補間");
        if(GetMenuState(popup,id,MF_BYCOMMAND)==UINT(-1)) InsertMenuW(popup,201,MF_BYCOMMAND|MF_STRING,id,label);
        MENUITEMINFOW item{sizeof item}; item.fMask=MIIM_STRING|MIIM_STATE;item.dwTypeData=const_cast<wchar_t*>(label);
        item.fState=(input||free?MFS_ENABLED:MFS_DISABLED)|
            ((input?QuaternionInput():free&&bone_curve::QuaternionInterpolation(app->SelectedModel(),index))?MFS_CHECKED:MFS_UNCHECKED);
        SetMenuItemInfoW(popup,id,FALSE,&item);
    }
}
bool HandleCommand(MMDApp* app, unsigned id) {
    if (id!=kInputCommand && id!=kInterpolationCommand) return false;
    if (build_profile::original) return true;
    if (id==kInputCommand) {
        // Commit the focused field using its old representation before switching.
        SetFocus(app->MainWindow());
        const bool enabled=!QuaternionInput(); quaternionInput=enabled; loaded=true;
        const auto path=local_data::File(L"rotation.ini"); std::error_code error;
        if (!path.empty()) std::filesystem::create_directories(path.parent_path(),error);
        if(path.empty() || error || !WritePrivateProfileStringW(L"rotation",L"input",enabled?L"quaternion":L"euler",path.c_str()))
            MessageBoxW(app->MainWindow(),Text(app,L"本次切换已生效，但无法保存旋转输入设置。",L"The input mode changed, but could not be saved.",L"入力モードを変更しましたが、設定を保存できません。"),L"MMS",MB_OK|MB_ICONWARNING);
        LocalizeUI(app); HandleWindowSize(app);
        if (app->CameraMode() || Selected(app)) PostViewRefresh(app);
        InvalidateRect(app->FloatingWindow()?app->FloatingWindow():app->MainWindow(),nullptr,FALSE);
    } else if (auto* bone=Selected(app)) {
        auto* model=app->SelectedModel(); const int index=mdl::Mdl(model)->selectedBone;
        if (bone_curve::Has(model,index)) {
            const bool enabled = !bone_curve::QuaternionInterpolation(model,index);
#if !MMD_ORIGINAL_PROFILE
            if (plugins::BoundNativePoseHistory(app)) {
                plugins::BoneCurveEdit edit;
                edit.bone = unsigned(index);
                edit.quaternionInterpolation = enabled;
                std::wstring error;
                if (!plugins::WriteBoundBoneCurves(*app, app->SelectedModelSlot(), {std::move(edit)}, nullptr, error))
                    MessageBoxW(app->MainWindow(), error.c_str(), L"MMS", MB_OK | MB_ICONWARNING);
                RefreshMenu(app);
                return true;
            }
#endif
            PushBoneEditUndo(app);
            bone_curve::SetQuaternionInterpolation(model,index,enabled);
            app->SceneModified()=1;
            RefreshMainWindowViewport(app); PostViewRefresh(app);
            curve_editor::NotifyOwnedChanged(app->MainWindow());
        }
    }
    RefreshMenu(app); return true;
}
}
