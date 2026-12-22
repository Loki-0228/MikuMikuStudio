#include "mikumikustudio/model_duplicate.hpp"
#if !MMD_ORIGINAL_PROFILE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <CommCtrl.h>
#include <commdlg.h>
#include <d3d9.h>

#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/d3dx_dyn.hpp"
#include "mikumikustudio/display_preview.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/modern_edit_tools.hpp"
#include "mikumikustudio/model_order_projection.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/scene_sampling.hpp"
#include "mikumikustudio/surface_ray_pick.hpp"
#include "../render/d3d12_viewport_indices.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include "mikumikustudio/pmm_extension.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/viewport_corner_settings.hpp"
#include "history_runtime.hpp"
#include "model_playback_links.hpp"
#include "native_object_commands.hpp"
#include "native_pose_scope.hpp"
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
#include "../app/viewport_gestures.hpp"
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace mikumikustudio {
int SeekModelFrame(unsigned char* model, int frameArg, int physicsMode);
void PushBoneEditUndo(MMDApp* app);
}

namespace mikumikustudio::model_duplicate {
namespace {

constexpr const char* kPmmLinksKey = "org.mikumikustudio.model.links.v1";
// Shift-JIS for "全ての親" (mother bone).
constexpr char kMotherBoneSjis[] = "\x91\x53\x82\xC4\x82\xCC\x90\x65";

const wchar_t* Local(const MMDApp* app, const wchar_t* zh, const wchar_t* en, const wchar_t* ja) noexcept {
    if (!app) return en;
    return app->EnglishUI() == kUiChinese ? zh : app->EnglishUI() == kUiJapanese ? ja : en;
}

int FindMotherBoneIndex(const mdl::ModelRecord& model) noexcept {
    if (!model.boneTable || !model.boneCount) return -1;
    for (std::uint32_t i = 0; i < model.boneCount; ++i) {
        if (std::strcmp(model.boneTable[i].name, kMotherBoneSjis) == 0)
            return static_cast<int>(i);
    }
    return -1;
}

int FindModelSlotById(const MMDApp& app, std::uint64_t lo, std::uint64_t hi) noexcept {
    if (!lo && !hi) return -1;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        const unsigned char* raw = app.ModelSlot(slot);
        if (!raw) continue;
        MmsObjectRef ref{};
        if (plugins::FindSceneObjectIdentity(raw, ref) && ref.id.lo == lo && ref.id.hi == hi)
            return slot;
    }
    return -1;
}

std::wstring ModelDisplayName(const MMDApp& app, int slot) {
    const unsigned char* raw = app.ModelSlot(slot);
    if (!raw) return L"(empty)";
    const auto& m = *mdl::Mdl(raw);
    const char* name = (app.EnglishUI() == 1 && m.nameEn[0]) ? m.nameEn : m.name;
    if (!name || !name[0]) return L"Model #" + std::to_wstring(slot);
    const int needed = MultiByteToWideChar(932, 0, name, -1, nullptr, 0);
    if (needed <= 1) return L"Model #" + std::to_wstring(slot);
    std::wstring out(static_cast<std::size_t>(needed - 1), L'\0');
    MultiByteToWideChar(932, 0, name, -1, out.data(), needed);
    return out;
}

bool SameId(const ModelLinkEntry& entry, const MmsObjectRef& ref) noexcept {
    return entry.copyIdLo == ref.id.lo && entry.copyIdHi == ref.id.hi;
}

bool CompatibleTracks(const mdl::ModelRecord& src, const mdl::ModelRecord& dst) noexcept {
    return src.boneCount == dst.boneCount && src.morphCount == dst.morphCount &&
        src.ikChainCount == dst.ikChainCount && src.boneOrderCount == dst.boneOrderCount;
}

MmsResult CopyAllKeyPools(unsigned char* sourceRaw, unsigned char* copyRaw) noexcept {
    const auto& src = *mdl::Mdl(sourceRaw);
    auto& dst = *mdl::Mdl(copyRaw);
    // The source file may have changed since the original model was imported.
    if (!CompatibleTracks(src, dst)) return MMS_E_STALE;
    const auto bones = mdl::BoneKeyCapacity(src);
    const auto morphs = mdl::MorphKeyCapacity(src);
    const auto displays = mdl::KeyPoolCapacity(src.displayKeys);
    // Never publish links into a partially copied pool if growth failed.
    if (!mdl::DisplayKeyPoolEnsure(dst, displays) ||
        (bones && !mdl::BoneKeyPoolEnsure(dst, bones)) ||
        (morphs && !mdl::MorphKeyPoolEnsure(dst, morphs))) return MMS_E_MEMORY;
    if (bones) std::memcpy(dst.boneKeys, src.boneKeys, bones * sizeof(mdl::BoneKey));
    if (morphs) std::memcpy(dst.morphKeys, src.morphKeys, morphs * sizeof(mdl::MorphKey));
    const auto ikCount = src.ikChainCount;
    const auto selectorCount = src.boneOrderCount;
    for (std::size_t i = 0; i < displays; ++i) {
        const auto& from = src.displayKeys[i];
        auto& to = dst.displayKeys[i];
        // Both payloads belong to the destination slot for its entire lifetime.
        to.frame = from.frame;
        to.previous = from.previous;
        to.next = from.next;
        to.visible = from.visible;
        to.allocated = from.allocated;
        if (ikCount && from.ikStates && to.ikStates)
            std::memcpy(to.ikStates, from.ikStates, ikCount);
        if (selectorCount && from.selectorStates && to.selectorStates)
            std::memcpy(to.selectorStates, from.selectorStates, selectorCount * sizeof(mdl::BoneReference));
    }
    return MMS_OK;
}

struct LinkDialogState {
    MMDApp* app = nullptr;
    std::vector<std::size_t> visibleIndices;
};

void PopulateLinkList(HWND dialog, LinkDialogState& st) {
    HWND list = GetDlgItem(dialog, 201);
    if (!list) return;
    const int prevSel = static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0));
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    st.visibleIndices.clear();
    auto& links = st.app->modelLinks;
    for (std::size_t i = 0; i < links.size(); ++i) {
        const auto& e = links[i];
        const int copySlot = FindModelSlotById(*st.app, e.copyIdLo, e.copyIdHi);
        const int srcSlot = FindModelSlotById(*st.app, e.sourceIdLo, e.sourceIdHi);
        if (copySlot < 0 || srcSlot < 0) continue;
        std::wstring line = L"[" + std::to_wstring(copySlot) + L"] " + ModelDisplayName(*st.app, copySlot) +
            L"  <-  [" + std::to_wstring(srcSlot) + L"] " + ModelDisplayName(*st.app, srcSlot) +
            L"  (" + Local(st.app, L"帧偏移: ", L"Offset: ", L"オフセット: ") +
            (e.frameOffset > 0 ? L"+" : L"") + std::to_wstring(e.frameOffset) + L", " +
            (e.enabled ? Local(st.app, L"同步中", L"Active", L"同期中")
                       : Local(st.app, L"已暂停", L"Paused", L"一時停止")) + L")";
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
        st.visibleIndices.push_back(i);
    }
    const int count = static_cast<int>(st.visibleIndices.size());
    const int sel = count > 0 ? (std::clamp)(prevSel < 0 ? 0 : prevSel, 0, count - 1) : -1;
    if (sel >= 0) {
        SendMessageW(list, LB_SETCURSEL, sel, 0);
        const auto& e = links[st.visibleIndices[static_cast<std::size_t>(sel)]];
        SetDlgItemTextW(dialog, 202, std::to_wstring(e.frameOffset).c_str());
        CheckDlgButton(dialog, 204, e.enabled ? BST_CHECKED : BST_UNCHECKED);
    } else {
        SetDlgItemTextW(dialog, 202, L"0");
        CheckDlgButton(dialog, 204, BST_UNCHECKED);
    }
    for (int id : {202, 203, 204, 205}) EnableWindow(GetDlgItem(dialog, id), sel >= 0);
}

HWND MakeCtrl(HWND dlg, const wchar_t* cls, const wchar_t* text, DWORD style,
              int id, int x, int y, int w, int h, DWORD ex = 0) {
    RECT r{x, y, x + w, y + h};
    MapDialogRect(dlg, &r);
    HWND child = CreateWindowExW(ex, cls, text, WS_CHILD | WS_VISIBLE | style,
        r.left, r.top, r.right - r.left, r.bottom - r.top,
        dlg, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
    if (child) SendMessageW(child, WM_SETFONT, SendMessageW(dlg, WM_GETFONT, 0, 0), FALSE);
    return child;
}

INT_PTR CALLBACK LinkDialogProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<LinkDialogState*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        st = reinterpret_cast<LinkDialogState*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, lp);
        MMDApp* app = st->app;
        SetWindowTextW(dlg, Local(app, L"模型关联管理", L"Model Link Manager", L"モデル連動管理"));
        MakeCtrl(dlg, L"STATIC", Local(app, L"关联副本列表（副本 <- 源模型）：", L"Linked copies (copy <- source):", L"連動コピー一覧（コピー <- 元モデル）："), 0, -1, 8, 8, 280, 12);
        MakeCtrl(dlg, L"LISTBOX", L"", WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT, 201, 8, 22, 284, 92, WS_EX_CLIENTEDGE);
        MakeCtrl(dlg, L"STATIC", Local(app, L"帧偏移（正负帧）：", L"Frame offset (signed):", L"フレームオフセット："), 0, -1, 8, 122, 92, 12);
        MakeCtrl(dlg, L"EDIT", L"0", WS_TABSTOP | ES_AUTOHSCROLL, 202, 102, 120, 56, 14, WS_EX_CLIENTEDGE);
        MakeCtrl(dlg, L"BUTTON", Local(app, L"应用偏移", L"Apply offset", L"適用"), BS_PUSHBUTTON | WS_TABSTOP, 203, 164, 119, 54, 16);
        MakeCtrl(dlg, L"BUTTON", Local(app, L"启用自动同步", L"Enable auto-sync", L"自動同期を有効"), BS_AUTOCHECKBOX | WS_TABSTOP, 204, 8, 142, 120, 14);
        MakeCtrl(dlg, L"BUTTON", Local(app, L"解除关联", L"Unlink", L"連動解除"), BS_PUSHBUTTON | WS_TABSTOP, 205, 164, 140, 54, 16);
        MakeCtrl(dlg, L"BUTTON", Local(app, L"关闭", L"Close", L"閉じる"), BS_DEFPUSHBUTTON | WS_TABSTOP, IDCANCEL, 238, 140, 54, 16);
        PopulateLinkList(dlg, *st);
        return TRUE;
    }
    if (!st || !st->app) return FALSE;
    if (msg == WM_CLOSE || (msg == WM_COMMAND && LOWORD(wp) == IDCANCEL)) {
        EndDialog(dlg, IDCANCEL);
        return TRUE;
    }
    if (msg == WM_COMMAND) {
        const int id = LOWORD(wp);
        const int code = HIWORD(wp);
        HWND list = GetDlgItem(dlg, 201);
        const int sel = static_cast<int>(SendMessageW(list, LB_GETCURSEL, 0, 0));
        const bool validSel = sel >= 0 && static_cast<std::size_t>(sel) < st->visibleIndices.size();
        if (id == 201 && code == LBN_SELCHANGE && validSel) {
            const auto& e = st->app->modelLinks[st->visibleIndices[static_cast<std::size_t>(sel)]];
            SetDlgItemTextW(dlg, 202, std::to_wstring(e.frameOffset).c_str());
            CheckDlgButton(dlg, 204, e.enabled ? BST_CHECKED : BST_UNCHECKED);
            return TRUE;
        }
        if (id == 203 && validSel) {
            wchar_t buf[32]{};
            GetDlgItemTextW(dlg, 202, buf, 32);
            char utf8[32]{};
            WideCharToMultiByte(CP_UTF8, 0, buf, -1, utf8, sizeof(utf8), nullptr, nullptr);
            std::int32_t offset = 0;
            if (!frame_limits::ParseSigned(utf8, offset)) {
                MessageBeep(MB_ICONWARNING);
                return TRUE;
            }
            const auto& e = st->app->modelLinks[st->visibleIndices[static_cast<std::size_t>(sel)]];
            const int copySlot = FindModelSlotById(*st->app, e.copyIdLo, e.copyIdHi);
            if (copySlot >= 0) SetLinkFrameOffset(st->app, static_cast<unsigned>(copySlot), offset);
            PopulateLinkList(dlg, *st);
            return TRUE;
        }
        if (id == 204 && validSel) {
            const bool en = IsDlgButtonChecked(dlg, 204) == BST_CHECKED;
            const auto& e = st->app->modelLinks[st->visibleIndices[static_cast<std::size_t>(sel)]];
            const int copySlot = FindModelSlotById(*st->app, e.copyIdLo, e.copyIdHi);
            if (copySlot >= 0) SetLinkEnabled(st->app, static_cast<unsigned>(copySlot), en);
            PopulateLinkList(dlg, *st);
            return TRUE;
        }
        if (id == 205 && validSel) {
            const auto& e = st->app->modelLinks[st->visibleIndices[static_cast<std::size_t>(sel)]];
            const int copySlot = FindModelSlotById(*st->app, e.copyIdLo, e.copyIdHi);
            if (copySlot >= 0) UnlinkModel(st->app, static_cast<unsigned>(copySlot));
            PopulateLinkList(dlg, *st);
            return TRUE;
        }
    }
    return FALSE;
}

void CopyPoseAndAppearance(unsigned char* sourceRaw, unsigned char* copyRaw) noexcept {
    auto& src = *mdl::Mdl(sourceRaw);
    auto& dst = *mdl::Mdl(copyRaw);

    if (src.boneTable && dst.boneTable) {
        const std::uint32_t count = (std::min)(src.boneCount, dst.boneCount);
        for (std::uint32_t i = 0; i < count; ++i) {
            std::memcpy(dst.boneTable[i].trans, src.boneTable[i].trans, sizeof(dst.boneTable[i].trans));
            std::memcpy(dst.boneTable[i].rotQuat, src.boneTable[i].rotQuat, sizeof(dst.boneTable[i].rotQuat));
            if (src.bonePhysicsState && dst.bonePhysicsState)
                dst.bonePhysicsState[i] = src.bonePhysicsState[i];
            if (bone_scale::HasPoseValue(sourceRaw, static_cast<int>(i)))
                bone_scale::SetPose(copyRaw, static_cast<int>(i), bone_scale::Pose(sourceRaw, static_cast<int>(i)));
        }
    }
    if (src.morphs && dst.morphs) {
        const std::uint32_t count = (std::min)(src.morphCount, dst.morphCount);
        for (std::uint32_t i = 0; i < count; ++i)
            dst.morphs[i].value = src.morphs[i].value;
    }
    dst.edgeScale = src.edgeScale;
    dst.loadComplete = src.loadComplete;
}

}  // namespace

void CloneModelAnimationAndAppearance(unsigned char* sourceRaw, unsigned char* copyRaw) noexcept {
    if (!sourceRaw || !copyRaw || sourceRaw == copyRaw) return;
    if (CopyAllKeyPools(sourceRaw, copyRaw) == MMS_OK) CopyPoseAndAppearance(sourceRaw, copyRaw);
}

bool DuplicateModelSlot(MMDApp* app, unsigned sourceSlot, bool linked,
                        std::int32_t frameOffset, unsigned* outCopySlot) noexcept {
    return DuplicateModelSlot(app, sourceSlot,
        linked ? DuplicateMode::KeepMotion : DuplicateMode::KeepAll,
        frameOffset, outCopySlot);
}

bool DuplicateModelSlot(MMDApp* app, unsigned sourceSlot, DuplicateMode mode,
                        std::int32_t frameOffset, unsigned* outCopySlot) noexcept {
    if (outCopySlot) *outCopySlot = kModelSlotCount;
    if (!app || app->PlaybackActive() || sourceSlot >= unsigned(kModelSlotCount)) return false;
    unsigned char* sourceRaw = app->ModelSlot(static_cast<int>(sourceSlot));
    if (!sourceRaw) return false;
    const auto& src = *mdl::Mdl(sourceRaw);
    if (!src.path[0]) return false;

    const bool copyKeys = (mode != DuplicateMode::Detached);
    const bool linked = (mode == DuplicateMode::KeepMotion);

    struct Duplicate {
        MMDApp* app;
        unsigned slot;
        unsigned char* source;
        std::uint64_t identity;
        bool copyKeys;
        unsigned char* copy = nullptr;
        bool Current() const noexcept {
            return app->ModelSlot(slot) == source && mdl::KeyPoolIdentity(mdl::Mdl(source)->displayKeys) == identity;
        }
    } duplicate{app, sourceSlot, sourceRaw, mdl::KeyPoolIdentity(src.displayKeys), copyKeys};
    const auto initialize = [](unsigned char* prepared, void* context) noexcept -> MmsResult {
        auto& request = *static_cast<Duplicate*>(context);
        if (!request.Current()) return MMS_E_STALE;
        request.copy = prepared;
        return request.copyKeys ? CopyAllKeyPools(request.source, prepared) : MMS_OK;
    };
    MmsResult importResult = MMS_E_FAILED;
    if (!plugins::TryImportModelWithHistory(app, src.path, false, importResult, initialize, &duplicate) ||
        importResult != MMS_OK || !duplicate.copy || !duplicate.Current())
        return false;

    int copySlot = -1;
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (app->ModelSlot(i) == duplicate.copy) {
            copySlot = i;
            break;
        }
    }
    if (copySlot < 0) return false;
    unsigned char* copyRaw = app->ModelSlot(copySlot);
    if (!copyRaw) return false;

    if (mode != DuplicateMode::Detached) {
        CopyPoseAndAppearance(sourceRaw, copyRaw);
    }

    if (linked) {
        MmsObjectRef srcRef{}, copyRef{};
        if (plugins::FindSceneObjectIdentity(sourceRaw, srcRef) &&
            plugins::FindSceneObjectIdentity(copyRaw, copyRef)) {
            app->modelLinks.push_back({
                copyRef.id.lo, copyRef.id.hi,
                srcRef.id.lo, srcRef.id.hi,
                frameOffset, true, app->SceneRevision()});
        }
    }

    plugins::PluginNotifyObjectDuplicated(app, sourceRaw, copyRaw, linked, frameOffset);
    app->SceneModified() = 1;
    if (linked) SyncLinkedModels(app, static_cast<double>(app->CurrentFrame()));
    updates::RequestViewport(app, false);
    if (outCopySlot) *outCopySlot = static_cast<unsigned>(copySlot);
    return true;
}

namespace {
int FindBoneByName(const mdl::ModelRecord& target, const char* jp, const char* en) noexcept {
    if (!target.boneTable || !target.boneCount) return -1;
    if (jp && jp[0]) {
        int match = -1;
        for (std::uint32_t i = 0; i < target.boneCount; ++i) {
            if (std::strncmp(target.boneTable[i].name, jp, sizeof(target.boneTable[i].name)) == 0) {
                if (match >= 0) return -1;
                match = static_cast<int>(i);
            }
        }
        if (match >= 0) return match;
    }
    if (en && en[0]) {
        int match = -1;
        for (std::uint32_t i = 0; i < target.boneCount; ++i) {
            if (std::strncmp(target.boneTable[i].nameEn, en, sizeof(target.boneTable[i].nameEn)) == 0) {
                if (match >= 0) return -1;
                match = static_cast<int>(i);
            }
        }
        if (match >= 0) return match;
    }
    return -1;
}

int FindMorphByName(const mdl::ModelRecord& target, const char* jp, const char* en) noexcept {
    if (!target.morphs || !target.morphCount) return -1;
    if (jp && jp[0]) {
        int match = -1;
        for (std::uint32_t i = 0; i < target.morphCount; ++i) {
            if (std::strncmp(target.morphs[i].name, jp, sizeof(target.morphs[i].name)) == 0) {
                if (match >= 0) return -1;
                match = static_cast<int>(i);
            }
        }
        if (match >= 0) return match;
    }
    if (en && en[0]) {
        int match = -1;
        for (std::uint32_t i = 0; i < target.morphCount; ++i) {
            if (std::strncmp(target.morphs[i].nameEn, en, sizeof(target.morphs[i].nameEn)) == 0) {
                if (match >= 0) return -1;
                match = static_cast<int>(i);
            }
        }
        if (match >= 0) return match;
    }
    return -1;
}

MmsResult TransferPoseByName(unsigned char* sourceRaw, unsigned char* targetRaw) noexcept {
    const auto& src = *mdl::Mdl(sourceRaw);
    auto& dst = *mdl::Mdl(targetRaw);
    if (src.boneTable && dst.boneTable && src.boneCount && dst.boneCount) {
        for (std::uint32_t i = 0; i < src.boneCount; ++i) {
            const int mapped = FindBoneByName(dst, src.boneTable[i].name, src.boneTable[i].nameEn);
            if (mapped < 0) continue;
            std::memcpy(dst.boneTable[mapped].trans, src.boneTable[i].trans, sizeof(dst.boneTable[mapped].trans));
            std::memcpy(dst.boneTable[mapped].rotQuat, src.boneTable[i].rotQuat, sizeof(dst.boneTable[mapped].rotQuat));
            if (bone_scale::HasPoseValue(sourceRaw, static_cast<int>(i)))
                bone_scale::SetPose(targetRaw, mapped, bone_scale::Pose(sourceRaw, static_cast<int>(i)));
        }
    }
    if (src.morphs && dst.morphs && src.morphCount && dst.morphCount) {
        for (std::uint32_t i = 0; i < src.morphCount; ++i) {
            const int mapped = FindMorphByName(dst, src.morphs[i].name, src.morphs[i].nameEn);
            if (mapped >= 0) dst.morphs[mapped].value = src.morphs[i].value;
        }
    }
    dst.edgeScale = src.edgeScale;
    dst.loadComplete = src.loadComplete;
    return MMS_OK;
}
}  // namespace

bool ReplaceModelSlotWithFile(MMDApp* app, unsigned sourceSlot, const wchar_t* filePath,
                              unsigned* outNewSlot) noexcept {
    if (outNewSlot) *outNewSlot = kModelSlotCount;
    if (!app || app->PlaybackActive() || sourceSlot >= unsigned(kModelSlotCount) || !filePath || !filePath[0])
        return false;
    unsigned char* sourceRaw = app->ModelSlot(static_cast<int>(sourceSlot));
    if (!sourceRaw) return false;

    struct ReplaceCtx {
        MMDApp* app;
        unsigned slot;
        unsigned char* source;
        unsigned char* loaded = nullptr;
        bool Current() const noexcept { return app->ModelSlot(slot) == source; }
    } ctx{app, sourceSlot, sourceRaw};
    const auto initialize = [](unsigned char* prepared, void* context) noexcept -> MmsResult {
        auto& request = *static_cast<ReplaceCtx*>(context);
        if (!request.Current()) return MMS_E_STALE;
        request.loaded = prepared;
        // Fast exact-topology copy preserves full key chains/interpolation verbatim.
        if (CopyAllKeyPools(request.source, prepared) == MMS_OK) return MMS_OK;
        return TransferPoseByName(request.source, prepared);
    };
    MmsResult importResult = MMS_E_FAILED;
    if (!plugins::TryImportModelWithHistory(app, filePath, false, importResult, initialize, &ctx) ||
        importResult != MMS_OK || !ctx.loaded || !ctx.Current())
        return false;

    int newSlot = -1;
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (app->ModelSlot(i) == ctx.loaded) { newSlot = i; break; }
    }
    if (newSlot < 0) return false;
    TransferPoseByName(sourceRaw, ctx.loaded);

    // Remap camera follow parent & accessory parent references to the replacement model by bone name.
    const auto& src = *mdl::Mdl(sourceRaw);
    const auto& dst = *mdl::Mdl(ctx.loaded);
    if (app->CameraParentModel() == static_cast<int>(sourceSlot)) {
        const int oldBone = app->CameraParentBone();
        const int mapped = (src.boneTable && oldBone >= 0 && static_cast<std::uint32_t>(oldBone) < src.boneCount)
            ? FindBoneByName(dst, src.boneTable[oldBone].name, src.boneTable[oldBone].nameEn)
            : -1;
        if (mapped >= 0) {
            app->CameraParentModel() = newSlot;
            app->CameraParentBone() = mapped;
        }
    }
    for (int i = 0; i < 255; ++i) {
        auto* acc = app->AccessorySlot(i);
        if (!acc || acc->parentModel != static_cast<int>(sourceSlot)) continue;
        const int oldBone = acc->parentBone;
        const int mapped = (src.boneTable && oldBone >= 0 && static_cast<std::uint32_t>(oldBone) < src.boneCount)
            ? FindBoneByName(dst, src.boneTable[oldBone].name, src.boneTable[oldBone].nameEn)
            : -1;
        if (mapped >= 0) {
            acc->parentModel = newSlot;
            acc->parentBone = mapped;
        }
    }
    app->SceneModified() = 1;
    updates::RequestViewport(app, false);
    if (outNewSlot) *outNewSlot = static_cast<unsigned>(newSlot);
    return true;
}

bool PromptAndReplaceModelSlot(MMDApp* app, unsigned sourceSlot) noexcept {
    if (!app || app->PlaybackActive() || sourceSlot >= unsigned(kModelSlotCount) || !app->ModelSlot(static_cast<int>(sourceSlot)))
        return false;
    wchar_t path[MAX_PATH * 4]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = app->MainWindow();
    ofn.lpstrFilter = L"PMX / PMD (*.pmx;*.pmd)\0*.pmx;*.pmd\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile = path;
    ofn.nMaxFile = static_cast<DWORD>(sizeof(path) / sizeof(path[0]));
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    return ReplaceModelSlotWithFile(app, sourceSlot, path, nullptr);
}

namespace {
thread_local const PlaybackLinks* playbackLinks = nullptr;

// ModelCopy borrows the editor's motion pools. Bind the source only for
// this read, leaving the copy's solver identity and playback cursors intact.
struct BorrowedTracks {
    mdl::ModelRecord& dst;
    mdl::BoneKey* bones;
    mdl::MorphKey* morphs;
    mdl::DisplayKey* display;
    BorrowedTracks(mdl::ModelRecord& copy, const mdl::ModelRecord& src) noexcept
        : dst(copy), bones(copy.boneKeys), morphs(copy.morphKeys), display(copy.displayKeys) {
        dst.boneKeys = src.boneKeys;
        dst.morphKeys = src.morphKeys;
        dst.displayKeys = src.displayKeys;
    }
    ~BorrowedTracks() {
        dst.boneKeys = bones;
        dst.morphKeys = morphs;
        dst.displayKeys = display;
    }
};
}  // namespace

PlaybackLinks::PlaybackLinks(const MMDApp& app, unsigned char* const* copies) {
    if (app.modelLinks.empty()) return;
    std::array<unsigned char*, kModelSlotCount> tracks;
    std::copy_n(copies, tracks.size(), tracks.begin());
    bindings_.reserve(app.modelLinks.size());
    for (const auto& link : app.modelLinks) {
        if (!link.enabled) continue;
        const int dst = FindModelSlotById(app, link.copyIdLo, link.copyIdHi);
        const int src = FindModelSlotById(app, link.sourceIdLo, link.sourceIdHi);
        if (dst < 0 || src < 0 || dst == src || !copies[dst] || !copies[src]) continue;
        if (link.frameOffset) {
            if (!CompatibleTracks(*mdl::Mdl(tracks[src]), *mdl::Mdl(copies[dst]))) continue;
            // Preserve the editor's link order for chains of offset copies.
            tracks[dst] = tracks[src];
        }
        bindings_.push_back({link.frameOffset ? tracks[src] : copies[src], copies[dst], dst, link.frameOffset});
    }
    app_ = &app;
    previous_ = playbackLinks;
    playbackLinks = this;
}

PlaybackLinks::~PlaybackLinks() {
    if (app_) playbackLinks = previous_;
}

void SyncLinkedModels(MMDApp* app, double timelineFrame) noexcept {
    if (!app || app->modelLinks.empty()) return;
    const auto sync = [&](unsigned char* srcRaw, unsigned char* copyRaw, int frameOffset) {
        auto& src = *mdl::Mdl(srcRaw);
        auto& dst = *mdl::Mdl(copyRaw);
        const int motherIdx = FindMotherBoneIndex(dst);

        float savedTrans[3]{};
        float savedRot[4]{0.f, 0.f, 0.f, 1.f};
        bool hasMother = motherIdx >= 0 && dst.boneTable && static_cast<std::uint32_t>(motherIdx) < dst.boneCount;
        if (hasMother) {
            std::memcpy(savedTrans, dst.boneTable[motherIdx].trans, sizeof(savedTrans));
            std::memcpy(savedRot, dst.boneTable[motherIdx].rotQuat, sizeof(savedRot));
        }

        if (frameOffset == 0) {
            if (src.boneTable && dst.boneTable) {
                const std::uint32_t count = (std::min)(src.boneCount, dst.boneCount);
                for (std::uint32_t i = 0; i < count; ++i) {
                    if (static_cast<int>(i) == motherIdx) continue;
                    std::memcpy(dst.boneTable[i].trans, src.boneTable[i].trans, sizeof(dst.boneTable[i].trans));
                    std::memcpy(dst.boneTable[i].rotQuat, src.boneTable[i].rotQuat, sizeof(dst.boneTable[i].rotQuat));
                    if (src.bonePhysicsState && dst.bonePhysicsState)
                        dst.bonePhysicsState[i] = src.bonePhysicsState[i];
                    if (bone_scale::HasPoseValue(srcRaw, static_cast<int>(i)))
                        bone_scale::SetPose(copyRaw, static_cast<int>(i), bone_scale::Pose(srcRaw, static_cast<int>(i)));
                }
            }
            if (src.morphs && dst.morphs) {
                const std::uint32_t count = (std::min)(src.morphCount, dst.morphCount);
                for (std::uint32_t i = 0; i < count; ++i)
                    dst.morphs[i].value = src.morphs[i].value;
            }
            dst.loadComplete = src.loadComplete;
        } else {
            const int sampleFrame = static_cast<int>(std::lround(timelineFrame + static_cast<double>(frameOffset)));
            SeekModelFrame(copyRaw, sampleFrame, app->PlaybackPhysicsMode());
        }

        if (hasMother) {
            std::memcpy(dst.boneTable[motherIdx].trans, savedTrans, sizeof(savedTrans));
            std::memcpy(dst.boneTable[motherIdx].rotQuat, savedRot, sizeof(savedRot));
        }
    };
    if (playbackLinks && playbackLinks->app_ == app) {
        for (const auto& link : playbackLinks->bindings_) {
            // Synchronous visitors restore live slots before invoking user code.
            if (app->ModelSlot(link.copySlot) != link.copy) continue;
            if (link.frameOffset) {
                const BorrowedTracks read(*mdl::Mdl(link.copy), *mdl::Mdl(link.source));
                sync(link.source, link.copy, link.frameOffset);
            } else {
                sync(link.source, link.copy, 0);
            }
        }
        return;
    }
    auto& links = app->modelLinks;
    for (auto it = links.begin(); it != links.end();) {
        const int copySlot = FindModelSlotById(*app, it->copyIdLo, it->copyIdHi);
        const int srcSlot = FindModelSlotById(*app, it->sourceIdLo, it->sourceIdHi);
        if (copySlot < 0 || srcSlot < 0 || copySlot == srcSlot) {
            it = links.erase(it);
            continue;
        }
        if (!it->enabled) {
            ++it;
            continue;
        }
        auto* source = app->ModelSlot(srcSlot);
        auto* copy = app->ModelSlot(copySlot);
        if (it->frameOffset && it->syncedSceneRevision != app->SceneRevision()) {
            if (CopyAllKeyPools(source, copy) != MMS_OK) {
                ++it;
                continue;
            }
            it->syncedSceneRevision = app->SceneRevision();
        }
        sync(source, copy, it->frameOffset);
        ++it;
    }
}

bool SetLinkFrameOffset(MMDApp* app, unsigned copySlot, std::int32_t frameOffset) noexcept {
    if (!app || copySlot >= unsigned(kModelSlotCount)) return false;
    unsigned char* raw = app->ModelSlot(static_cast<int>(copySlot));
    if (!raw) return false;
    MmsObjectRef ref{};
    if (!plugins::FindSceneObjectIdentity(raw, ref)) return false;
    for (auto& e : app->modelLinks) {
        if (SameId(e, ref)) {
            e.frameOffset = (std::clamp)(frameOffset, frame_limits::minimum, frame_limits::maximum);
            e.syncedSceneRevision = 0;
            app->SceneModified() = 1;
            SyncLinkedModels(app, static_cast<double>(app->CurrentFrame()));
            updates::RequestViewport(app, false);
            return true;
        }
    }
    return false;
}

bool SetLinkEnabled(MMDApp* app, unsigned copySlot, bool enabled) noexcept {
    if (!app || copySlot >= unsigned(kModelSlotCount)) return false;
    unsigned char* raw = app->ModelSlot(static_cast<int>(copySlot));
    if (!raw) return false;
    MmsObjectRef ref{};
    if (!plugins::FindSceneObjectIdentity(raw, ref)) return false;
    for (auto& e : app->modelLinks) {
        if (SameId(e, ref)) {
            e.enabled = enabled;
            e.syncedSceneRevision = 0;
            app->SceneModified() = 1;
            if (enabled) SyncLinkedModels(app, static_cast<double>(app->CurrentFrame()));
            updates::RequestViewport(app, false);
            return true;
        }
    }
    return false;
}

bool UnlinkModel(MMDApp* app, unsigned copySlot) noexcept {
    if (!app || copySlot >= unsigned(kModelSlotCount)) return false;
    unsigned char* raw = app->ModelSlot(static_cast<int>(copySlot));
    if (!raw) return false;
    MmsObjectRef ref{};
    if (!plugins::FindSceneObjectIdentity(raw, ref)) return false;
    auto& links = app->modelLinks;
    for (auto it = links.begin(); it != links.end(); ++it) {
        if (SameId(*it, ref)) {
            links.erase(it);
            app->SceneModified() = 1;
            return true;
        }
    }
    return false;
}

void CapturePmm(const MMDApp& app, pmm_extension::Document& document) {
    struct WireEntry {
        std::int32_t copySlot;
        std::int32_t sourceSlot;
        std::int32_t frameOffset;
        std::uint32_t flags;
    };
    std::vector<WireEntry> out;
    for (const auto& e : app.modelLinks) {
        const int copySlot = FindModelSlotById(app, e.copyIdLo, e.copyIdHi);
        const int srcSlot = FindModelSlotById(app, e.sourceIdLo, e.sourceIdHi);
        if (copySlot < 0 || srcSlot < 0 || copySlot == srcSlot) continue;
        out.push_back({copySlot, srcSlot, e.frameOffset, e.enabled ? 1u : 0u});
    }
    if (out.empty()) {
        pmm_extension::Erase(document, kPmmLinksKey);
        return;
    }
    std::vector<std::uint8_t> bytes(out.size() * sizeof(WireEntry));
    std::memcpy(bytes.data(), out.data(), bytes.size());
    pmm_extension::Set(document, kPmmLinksKey, std::move(bytes));
}

void LoadPmm(MMDApp& app, const pmm_extension::Document& document) {
    app.modelLinks.clear();
    const auto* rec = pmm_extension::Find(document, kPmmLinksKey);
    struct WireEntry {
        std::int32_t copySlot;
        std::int32_t sourceSlot;
        std::int32_t frameOffset;
        std::uint32_t flags;
    };
    if (!rec || rec->value.empty() || rec->value.size() % sizeof(WireEntry) != 0) return;
    const std::size_t count = rec->value.size() / sizeof(WireEntry);
    for (std::size_t i = 0; i < count; ++i) {
        WireEntry w{};
        std::memcpy(&w, rec->value.data() + i * sizeof(WireEntry), sizeof(WireEntry));
        if (w.copySlot < 0 || w.copySlot >= kModelSlotCount ||
            w.sourceSlot < 0 || w.sourceSlot >= kModelSlotCount || w.copySlot == w.sourceSlot) continue;
        const unsigned char* copyRaw = app.ModelSlot(w.copySlot);
        const unsigned char* srcRaw = app.ModelSlot(w.sourceSlot);
        if (!copyRaw || !srcRaw) continue;
        MmsObjectRef copyRef{}, srcRef{};
        if (!plugins::FindSceneObjectIdentity(copyRaw, copyRef) ||
            !plugins::FindSceneObjectIdentity(srcRaw, srcRef)) continue;
        app.modelLinks.push_back({
            copyRef.id.lo, copyRef.id.hi,
            srcRef.id.lo, srcRef.id.hi,
            (std::clamp)(w.frameOffset, frame_limits::minimum, frame_limits::maximum),
            (w.flags & 1u) != 0u, 0});
    }
}

void ShowLinkManagerDialog(MMDApp* app) noexcept {
    if (!app || !app->MainWindow()) return;
    struct alignas(4) DialogTemplate {
        DLGTEMPLATE header;
        WORD menu, cls, title, fontSize;
        wchar_t fontName[12];
    };
    DialogTemplate tmpl{};
    tmpl.header.style = DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    tmpl.header.cx = 300;
    tmpl.header.cy = 166;
    tmpl.fontSize = 9;
    wcscpy_s(tmpl.fontName, L"Segoe UI");
    LinkDialogState st{app, {}};
    DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &tmpl.header,
        app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow(),
        LinkDialogProc, reinterpret_cast<LPARAM>(&st));
}

bool HandleContextMenu(MMDApp* app, void* targetHwnd, std::intptr_t lParam) noexcept {
    if (!app || !app->MainWindow() || !targetHwnd) return false;
    const HWND main = app->MainWindow();
    const HWND combo = GetDlgItem(main, panel::kMainComboModel);
    const HWND target = static_cast<HWND>(targetHwnd);
    if (!combo || (target != combo && !IsChild(combo, target))) return false;
    const HMENU popup = CreatePopupMenu();
    if (!popup) return true;
    const bool hasModel = !app->CameraMode() && app->SelectedModel() != nullptr;
    const UINT modelFlags = MF_STRING | (hasModel && !app->PlaybackActive() ? MF_ENABLED : MF_GRAYED);
    const UINT panelFlags = MF_STRING | (!app->PlaybackActive() ? MF_ENABLED : MF_GRAYED);
    const wchar_t* labelLinked = Local(app, L"复制模型（保留动作·关联同步）", L"Duplicate model (keep motion, linked)", L"モデルを複製（モーション保持・連動）");
    const wchar_t* labelKeepAll = Local(app, L"复制模型（保留全部·独立副本）", L"Duplicate model (keep all, independent)", L"モデルを複製（すべて保持・独立）");
    const wchar_t* labelDetached = Local(app, L"复制模型（分离·仅模型）", L"Duplicate model (detached, model only)", L"モデルを複製（分離・モデルのみ）");
    const wchar_t* labelReplace = Local(app, L"替换模型…", L"Replace model…", L"モデルを差し替え…");
    const wchar_t* labelPanel = Local(app, L"模型关联管理…", L"Model link manager…", L"モデル連動管理…");
    AppendMenuW(popup, modelFlags, kDuplicateLinkedCommand, labelLinked);
    AppendMenuW(popup, modelFlags, kDuplicateUnlinkedCommand, labelKeepAll);
    AppendMenuW(popup, modelFlags, kDuplicateDetachedCommand, labelDetached);
    AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(popup, modelFlags, kReplaceModelCommand, labelReplace);
    AppendMenuW(popup, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(popup, panelFlags, kLinkPanelCommand, labelPanel);
    int x = static_cast<short>(LOWORD(static_cast<LPARAM>(lParam)));
    int y = static_cast<short>(HIWORD(static_cast<LPARAM>(lParam)));
    if (x == -1 && y == -1) {
        RECT rc{};
        GetWindowRect(combo, &rc);
        x = rc.left;
        y = rc.bottom;
    }
    const UINT chosen = TrackPopupMenuEx(
        popup, TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        x, y, main, nullptr);
    DestroyMenu(popup);
    if (chosen != 0) HandleCommand(app, chosen);
    return true;
}

namespace {
constexpr UINT_PTR kModelComboSubclassId = 0x4D445550u;

LRESULT CALLBACK ModelComboSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                        UINT_PTR id, DWORD_PTR data) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, ModelComboSubclassProc, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    auto* app = reinterpret_cast<MMDApp*>(data);
    if (msg == WM_RBUTTONDOWN && !SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0)) {
        return 0;
    }
    if (msg == WM_RBUTTONUP && !SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0)) {
        POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
        ClientToScreen(hwnd, &pt);
        HandleContextMenu(app, hwnd, static_cast<std::intptr_t>(MAKELPARAM(pt.x, pt.y)));
        return 0;
    }
    if (msg == WM_CONTEXTMENU && !SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0)) {
        HandleContextMenu(app, hwnd, static_cast<std::intptr_t>(lp));
        return 0;
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}
}  // namespace

void InstallModelComboContextHook(MMDApp* app, HWND combo) noexcept {
    if (!app || !combo) return;
    SetWindowSubclass(combo, ModelComboSubclassProc, kModelComboSubclassId,
                      reinterpret_cast<DWORD_PTR>(app));
}

namespace {
constexpr int kBatchEditX = 7101;
constexpr int kBatchEditY = 7102;
constexpr int kBatchEditZ = 7103;
constexpr int kBatchEditAux = 7104;  // distance (camera) or Rx deg (bone)
constexpr int kBatchEditAux2 = 7105; // FOV delta (camera) or Ry deg (bone)
constexpr int kBatchEditAux3 = 7106; // Rz deg (bone)

float ReadFloatDlg(HWND dlg, int id) noexcept {
    wchar_t buf[64]{};
    GetDlgItemTextW(dlg, id, buf, 64);
    wchar_t* end = nullptr;
    const double v = std::wcstod(buf, &end);
    return (end != buf && std::isfinite(v)) ? static_cast<float>(v) : 0.0f;
}

void EulerDegToQuat(float rxDeg, float ryDeg, float rzDeg, float out[4]) noexcept {
    constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
    const float hx = rxDeg * kDegToRad * 0.5f;
    const float hy = ryDeg * kDegToRad * 0.5f;
    const float hz = rzDeg * kDegToRad * 0.5f;
    const float cx = std::cos(hx), sx = std::sin(hx);
    const float cy = std::cos(hy), sy = std::sin(hy);
    const float cz = std::cos(hz), sz = std::sin(hz);
    out[0] = sx * cy * cz + cx * sy * sz;
    out[1] = cx * sy * cz - sx * cy * sz;
    out[2] = cx * cy * sz + sx * sy * cz;
    out[3] = cx * cy * cz - sx * sy * sz;
}

struct BatchAdjustState {
    MMDApp* app = nullptr;
    bool camera = false;
};

INT_PTR CALLBACK BatchAdjustProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<BatchAdjustState*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        st = reinterpret_cast<BatchAdjustState*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, reinterpret_cast<LONG_PTR>(st));
        const MMDApp* app = st->app;
        SetWindowTextW(dlg, st->camera
            ? Local(app, L"批量校正选中相机关键帧", L"Batch adjust camera keyframes", L"選択カメラキー一括補正")
            : Local(app, L"批量校正选中骨骼关键帧", L"Batch adjust bone keyframes", L"選択ボーンキー一括補正"));
        const HINSTANCE hInst = GetModuleHandleW(nullptr);
        auto addCtrl = [&](const wchar_t* cls, const wchar_t* txt, DWORD style, int id, int x, int y, int w, int h) {
            CreateWindowExW(std::wcscmp(cls, L"EDIT") == 0 ? WS_EX_CLIENTEDGE : 0, cls, txt,
                            WS_CHILD | WS_VISIBLE | style, x, y, w, h, dlg,
                            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), hInst, nullptr);
        };
        addCtrl(L"STATIC", L"ΔX:", 0, 0, 14, 16, 48, 18);
        addCtrl(L"EDIT", L"0", ES_AUTOHSCROLL | WS_TABSTOP, kBatchEditX, 74, 14, 96, 22);
        addCtrl(L"STATIC", L"ΔY:", 0, 0, 14, 44, 48, 18);
        addCtrl(L"EDIT", L"0", ES_AUTOHSCROLL | WS_TABSTOP, kBatchEditY, 74, 42, 96, 22);
        addCtrl(L"STATIC", L"ΔZ:", 0, 0, 14, 72, 48, 18);
        addCtrl(L"EDIT", L"0", ES_AUTOHSCROLL | WS_TABSTOP, kBatchEditZ, 74, 70, 96, 22);
        addCtrl(L"STATIC", st->camera ? L"ΔDist:" : L"ΔRx°:", 0, 0, 14, 100, 56, 18);
        addCtrl(L"EDIT", L"0", ES_AUTOHSCROLL | WS_TABSTOP, kBatchEditAux, 74, 98, 96, 22);
        addCtrl(L"STATIC", st->camera ? L"ΔFOV:" : L"ΔRy°:", 0, 0, 14, 128, 56, 18);
        addCtrl(L"EDIT", L"0", ES_AUTOHSCROLL | WS_TABSTOP, kBatchEditAux2, 74, 126, 96, 22);
        if (!st->camera) {
            addCtrl(L"STATIC", L"ΔRz°:", 0, 0, 14, 156, 56, 18);
            addCtrl(L"EDIT", L"0", ES_AUTOHSCROLL | WS_TABSTOP, kBatchEditAux3, 74, 154, 96, 22);
        }
        addCtrl(L"BUTTON", Local(app, L"应用", L"Apply", L"適用"), BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 188, 14, 80, 26);
        addCtrl(L"BUTTON", Local(app, L"取消", L"Cancel", L"キャンセル"), WS_TABSTOP, IDCANCEL, 188, 48, 80, 26);
        return TRUE;
    }
    if (msg == WM_COMMAND && st && st->app) {
        if (LOWORD(wp) == IDOK) {
            auto* history = plugins::NativeHistory(st->app);
            if (!history) { EndDialog(dlg, IDCANCEL); return TRUE; }
            const float dx = ReadFloatDlg(dlg, kBatchEditX);
            const float dy = ReadFloatDlg(dlg, kBatchEditY);
            const float dz = ReadFloatDlg(dlg, kBatchEditZ);
            uint32_t count = 0;
            MmsResult res = MMS_E_NOT_READY;
            if (st->camera) {
                plugins::CameraKeyAdjustment adj{};
                adj.eyeDelta[0] = adj.targetDelta[0] = dx;
                adj.eyeDelta[1] = adj.targetDelta[1] = dy;
                adj.eyeDelta[2] = adj.targetDelta[2] = dz;
                adj.distanceDelta = ReadFloatDlg(dlg, kBatchEditAux);
                adj.fovDelta = static_cast<int32_t>(std::lround(ReadFloatDlg(dlg, kBatchEditAux2)));
                res = plugins::ApplySelectedCameraKeyAdjustment(*st->app, *history, adj, &count);
            } else {
                plugins::BoneKeyAdjustment adj{};
                adj.positionDelta[0] = dx;
                adj.positionDelta[1] = dy;
                adj.positionDelta[2] = dz;
                EulerDegToQuat(ReadFloatDlg(dlg, kBatchEditAux),
                               ReadFloatDlg(dlg, kBatchEditAux2),
                               ReadFloatDlg(dlg, kBatchEditAux3),
                               adj.rotationDeltaQuat);
                res = plugins::ApplySelectedBoneKeyAdjustment(*st->app, *history,
                    static_cast<unsigned>(st->app->SelectedModelSlot()), adj, &count);
            }
            if (res == MMS_OK && count > 0) {
                st->app->SceneModified() = 1;
                updates::RequestViewport(st->app, false);
            }
            wchar_t msgBuf[128]{};
            if (res == MMS_OK) {
                swprintf_s(msgBuf, Local(st->app, L"已批量校正 %u 个关键帧。", L"Adjusted %u keyframes.", L"%u 件のキーを補正しました。"), count);
                MessageBoxW(dlg, msgBuf, L"MikuMikuStudio", MB_OK | MB_ICONINFORMATION);
            } else {
                swprintf_s(msgBuf, Local(st->app, L"批量校正失败（错误码 %d）。", L"Batch adjustment failed (error %d).", L"一括補正に失敗しました（エラー %d）。"), static_cast<int>(res));
                MessageBoxW(dlg, msgBuf, L"MikuMikuStudio", MB_OK | MB_ICONWARNING);
            }
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) { EndDialog(dlg, IDCANCEL); return TRUE; }
    }
    return FALSE;
}

constexpr int kTransferComboTarget = 7201;
constexpr int kTransferCheckCurrent = 7202;
constexpr int kTransferCheckKeys = 7203;

struct TransferState {
    MMDApp* app = nullptr;
    int childSlot = -1;
    std::vector<int> targetSlots;
};

INT_PTR CALLBACK TransferParentProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<TransferState*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        st = reinterpret_cast<TransferState*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, reinterpret_cast<LONG_PTR>(st));
        const MMDApp* app = st->app;
        SetWindowTextW(dlg, Local(app, L"外部亲批量迁移", L"Transfer external parent", L"外部親を別モデルへ移行"));
        const HINSTANCE hInst = GetModuleHandleW(nullptr);
        CreateWindowExW(0, L"STATIC", Local(app, L"目标父模型：", L"Target parent model:", L"移行先モデル："),
                        WS_CHILD | WS_VISIBLE, 14, 14, 200, 18, dlg, nullptr, hInst, nullptr);
        HWND combo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                                     WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                     14, 34, 250, 180, dlg,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTransferComboTarget)), hInst, nullptr);
        for (int slot = 0; slot < kModelSlotCount; ++slot) {
            if (slot == st->childSlot || !app->ModelSlot(slot)) continue;
            st->targetSlots.push_back(slot);
            const auto name = ModelDisplayName(*app, slot);
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        }
        if (!st->targetSlots.empty()) SendMessageW(combo, CB_SETCURSEL, 0, 0);
        HWND chkCur = CreateWindowExW(0, L"BUTTON", Local(app, L"迁移当前外部亲设置", L"Transfer current links", L"現在の外部親を移行"),
                                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                                      14, 68, 220, 20, dlg,
                                      reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTransferCheckCurrent)), hInst, nullptr);
        HWND chkKeys = CreateWindowExW(0, L"BUTTON", Local(app, L"迁移关键帧中的外部亲", L"Transfer display-key links", L"キーの外部親を移行"),
                                       WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                                       14, 92, 220, 20, dlg,
                                       reinterpret_cast<HMENU>(static_cast<INT_PTR>(kTransferCheckKeys)), hInst, nullptr);
        SendMessageW(chkCur, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(chkKeys, BM_SETCHECK, BST_CHECKED, 0);
        CreateWindowExW(0, L"BUTTON", Local(app, L"迁移", L"Transfer", L"移行"),
                        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                        96, 124, 80, 26, dlg, reinterpret_cast<HMENU>(IDOK), hInst, nullptr);
        CreateWindowExW(0, L"BUTTON", Local(app, L"取消", L"Cancel", L"キャンセル"),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                        184, 124, 80, 26, dlg, reinterpret_cast<HMENU>(IDCANCEL), hInst, nullptr);
        return TRUE;
    }
    if (msg == WM_COMMAND && st && st->app) {
        if (LOWORD(wp) == IDOK) {
            const int sel = static_cast<int>(SendDlgItemMessageW(dlg, kTransferComboTarget, CB_GETCURSEL, 0, 0));
            auto* history = plugins::NativeHistory(st->app);
            if (sel < 0 || static_cast<size_t>(sel) >= st->targetSlots.size() || !history) {
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            plugins::ExternalParentTransferRequest req{};
            req.childSlot = st->childSlot;
            req.targetParentSlot = st->targetSlots[sel];
            req.transferCurrent = (SendDlgItemMessageW(dlg, kTransferCheckCurrent, BM_GETCHECK, 0, 0) == BST_CHECKED);
            req.transferKeys = (SendDlgItemMessageW(dlg, kTransferCheckKeys, BM_GETCHECK, 0, 0) == BST_CHECKED);
            plugins::ExternalParentTransferResult stats{};
            const MmsResult res = plugins::TransferExternalParent(*st->app, *history, req, &stats);
            wchar_t msgBuf[192]{};
            if (res == MMS_OK) {
                st->app->SceneModified() = 1;
                updates::RequestViewport(st->app, false);
                swprintf_s(msgBuf,
                    Local(st->app,
                          L"迁移完成：当前 %u 项，关键帧 %u 项，未匹配跳过 %u 项。",
                          L"Done: current %u, keys %u, unmatched skipped %u.",
                          L"完了：現在 %u 件、キー %u 件、不一致スキップ %u 件。"),
                    stats.currentUpdated, stats.keysUpdated, stats.skippedUnmatched);
                MessageBoxW(dlg, msgBuf, L"MikuMikuStudio", MB_OK | MB_ICONINFORMATION);
            } else {
                swprintf_s(msgBuf,
                    Local(st->app, L"迁移失败（可能存在循环引用，错误码 %d）。",
                          L"Transfer failed (cycle or invalid target, error %d).",
                          L"移行に失敗しました（循環参照または無効な対象、エラー %d）。"),
                    static_cast<int>(res));
                MessageBoxW(dlg, msgBuf, L"MikuMikuStudio", MB_OK | MB_ICONWARNING);
            }
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) { EndDialog(dlg, IDCANCEL); return TRUE; }
    }
    return FALSE;
}
}  // namespace

void ShowBatchAdjustDialog(MMDApp* app) noexcept {
    if (!app || app->PlaybackActive()) return;
    struct DialogTemplate {
        DLGTEMPLATE header{};
        WORD menu = 0, cls = 0, title = 0;
        WORD fontSize = 9;
        wchar_t fontName[16]{};
    } tmpl{};
    tmpl.header.style = DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    tmpl.header.cx = 188;
    tmpl.header.cy = 128;
    tmpl.fontSize = 9;
    wcscpy_s(tmpl.fontName, L"Segoe UI");
    BatchAdjustState st{app, app->CameraMode() != 0};
    DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &tmpl.header,
        app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow(),
        BatchAdjustProc, reinterpret_cast<LPARAM>(&st));
}

void ShowTransferExternalParentDialog(MMDApp* app) noexcept {
    if (!app || app->PlaybackActive() || app->CameraMode() || !app->SelectedModel()) return;
    struct DialogTemplate {
        DLGTEMPLATE header{};
        WORD menu = 0, cls = 0, title = 0;
        WORD fontSize = 9;
        wchar_t fontName[16]{};
    } tmpl{};
    tmpl.header.style = DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    tmpl.header.cx = 184;
    tmpl.header.cy = 104;
    tmpl.fontSize = 9;
    wcscpy_s(tmpl.fontName, L"Segoe UI");
    TransferState st{app, app->SelectedModelSlot(), {}};
    DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &tmpl.header,
        app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow(),
        TransferParentProc, reinterpret_cast<LPARAM>(&st));
}

namespace {
constexpr int kSurfaceComboTarget = 7301;
constexpr int kSurfaceEditOffset = 7302;
constexpr int kSurfaceCheckDownward = 7303;

struct SurfaceAttachState {
    MMDApp* app = nullptr;
    int childSlot = -1;
    std::vector<int> targetSlots;
};

bool ExtractTargetMesh(unsigned char* raw, int slot,
                       std::vector<surface_pick::Vec3>& outVerts,
                       std::vector<uint32_t>& outIndices) noexcept {
    try {
        outVerts.clear();
        outIndices.clear();
        if (!raw) return false;
        const auto& model = *mdl::Mdl(raw);
        if (model.vertexCount < 3 || model.indexCount < 3 || model.indexCount % 3 ||
            !model.indices || !model.boneCount) return false;
        // Both loaders retain CPU records, even without a readable DX9 IB.
        // PMD indices occupy the low half of each four-byte record.
        if (!AppendViewportModelIndices(outIndices, ModelIndices(slot, model), 0)) return false;
        std::vector<mdl::SkinnedVertexBase> posed;
        if (!scene_sampling::SkinViewportModel(raw, posed)) return false;
        outVerts.reserve(posed.size());
        for (const auto& vertex : posed) {
            const auto& p = vertex.position;
            outVerts.push_back({p[0], p[1], p[2]});
        }
        return true;
    } catch (...) {
        return false;
    }
}

surface_pick::SurfaceHit PickVisibleMesh(const surface_pick::Ray& ray, const mdl::ModelRecord& model,
                                        const std::vector<surface_pick::Vec3>& verts,
                                        const std::vector<uint32_t>& indices) noexcept {
    if (!model.materialCount || !model.materials)
        return surface_pick::PickIndexedMesh(ray, verts.data(), verts.size(), indices.data(), indices.size());
    surface_pick::SurfaceHit best{};
    size_t first = 0;
    for (uint32_t i = 0; i < model.materialCount; ++i) {
        const auto& material = static_cast<const mdl::ModelMaterialRecord*>(model.materials)[i];
        const size_t count = material.faceVertexCount;
        if (count > indices.size() - first || count % 3) return {};
        const float alpha = model.displayState ? 0.5f : material.diffuse[3];
        if (count && alpha > 0.0f) {
            const bool doubleSided = model.physicsMode == 2 ? (material.flags & 1) != 0 : alpha < 1.0f;
            auto hit = surface_pick::PickIndexedMesh(ray, verts.data(), verts.size(),
                                                      indices.data() + first, count, doubleSided);
            if (hit.hit && hit.distance < best.distance) {
                hit.triangleIndex += static_cast<uint32_t>(first / 3);
                best = hit;
            }
        }
        first += count;
    }
    return best;
}

surface_pick::Vec3 BonePosition(const mdl::BoneRecord& bone) noexcept {
    const auto* m = bone.matInit;
    const auto* p = bone.position;
    return {p[0]*m[0] + p[1]*m[4] + p[2]*m[8]  + m[12],
            p[0]*m[1] + p[1]*m[5] + p[2]*m[9]  + m[13],
            p[0]*m[2] + p[1]*m[6] + p[2]*m[10] + m[14]};
}

bool AttachSelectedBone(MMDApp* app, const surface_pick::Vec3& point) {
    auto* child = mdl::Mdl(app->SelectedModel());
    if (!child || !child->boneTable || child->selectedBone < 0 ||
        static_cast<uint32_t>(child->selectedBone) >= child->boneCount) return false;
    const auto index = child->selectedBone;
    auto& bone = child->boneTable[index];
    const auto delta = surface_pick::Sub(point, BonePosition(bone));
    // The hit is in scene space. Translation is relative to the parent,
    // whose rotation-only basis is stored in matWorld.
    const auto* r = bone.matWorld;
    const surface_pick::Vec3 local{
        bone.trans[0] + r[0]*delta.x + r[1]*delta.y + r[2]*delta.z,
        bone.trans[1] + r[4]*delta.x + r[5]*delta.y + r[6]*delta.z,
        bone.trans[2] + r[8]*delta.x + r[9]*delta.y + r[10]*delta.z};
    if (!surface_pick::Finite(local)) return false;
    if (bone.trans[0] == local.x && bone.trans[1] == local.y && bone.trans[2] == local.z) return true;
    auto* history = plugins::BoneCommandHistory(app);
    plugins::NativePoseScope scope;
    if (history) {
        if (scope.BeginBoneCommand(*app, *history, "Attach bone to surface") != MMS_OK) return false;
    } else {
        PushBoneEditUndo(app);
    }
    bone.trans[0] = local.x;
    bone.trans[1] = local.y;
    bone.trans[2] = local.z;
    if (child->bonePhysicsState) child->bonePhysicsState[index] = 1;
    if (history) {
        bool changed = false;
        if (scope.Commit(changed) != MMS_OK) return false;
        if (changed) scope.PublishBoneCommand(*app, *history);
    } else {
        app->SceneModified() = 1;
        updates::RequestViewport(app, false);
    }
    return true;
}

INT_PTR CALLBACK SurfaceAttachProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<SurfaceAttachState*>(GetWindowLongPtrW(dlg, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        st = reinterpret_cast<SurfaceAttachState*>(lp);
        SetWindowLongPtrW(dlg, DWLP_USER, reinterpret_cast<LONG_PTR>(st));
        const MMDApp* app = st->app;
        SetWindowTextW(dlg, Local(app, L"表面吸附（射线拾取）", L"Attach bone to surface", L"ボーンを表面に貼り付け"));
        const HINSTANCE hInst = GetModuleHandleW(nullptr);
        CreateWindowExW(0, L"STATIC", Local(app, L"目标表面模型：", L"Target surface model:", L"対象モデル："),
                        WS_CHILD | WS_VISIBLE, 14, 14, 220, 18, dlg, nullptr, hInst, nullptr);
        HWND combo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                                     WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP,
                                     14, 34, 250, 180, dlg,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSurfaceComboTarget)), hInst, nullptr);
        for (int slot = 0; slot < kModelSlotCount; ++slot) {
            if (slot == st->childSlot || !app->ModelSlot(slot)) continue;
            st->targetSlots.push_back(slot);
            const auto name = ModelDisplayName(*app, slot);
            SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        }
        if (!st->targetSlots.empty()) SendMessageW(combo, CB_SETCURSEL, 0, 0);
        CreateWindowExW(0, L"STATIC", Local(app, L"法线偏移距离：", L"Normal offset:", L"面からの距離："),
                        WS_CHILD | WS_VISIBLE, 14, 68, 120, 18, dlg, nullptr, hInst, nullptr);
        CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"0.0",
                        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | WS_TABSTOP,
                        144, 65, 120, 22, dlg,
                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSurfaceEditOffset)), hInst, nullptr);
        CreateWindowExW(0, L"BUTTON", Local(app, L"沿 -Y 方向向下投射（取消则从相机投射）", L"Cast downward (-Y) instead of from camera", L"-Y 方向へ投影"),
                        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX | WS_TABSTOP,
                        14, 96, 260, 20, dlg,
                        reinterpret_cast<HMENU>(static_cast<INT_PTR>(kSurfaceCheckDownward)), hInst, nullptr);
        CreateWindowExW(0, L"BUTTON", Local(app, L"拾取并吸附", L"Pick & attach", L"貼り付け"),
                        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON | WS_TABSTOP,
                        96, 128, 84, 26, dlg, reinterpret_cast<HMENU>(IDOK), hInst, nullptr);
        CreateWindowExW(0, L"BUTTON", Local(app, L"取消", L"Cancel", L"キャンセル"),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                        186, 128, 78, 26, dlg, reinterpret_cast<HMENU>(IDCANCEL), hInst, nullptr);
        return TRUE;
    }
    if (msg == WM_COMMAND && st && st->app) {
        if (LOWORD(wp) == IDOK) {
            const int sel = static_cast<int>(SendDlgItemMessageW(dlg, kSurfaceComboTarget, CB_GETCURSEL, 0, 0));
            unsigned char* childRaw = (st->childSlot >= 0 && st->childSlot < kModelSlotCount) ? st->app->ModelSlot(st->childSlot) : nullptr;
            if (sel < 0 || static_cast<size_t>(sel) >= st->targetSlots.size() || !childRaw) {
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            unsigned char* targetRaw = st->app->ModelSlot(st->targetSlots[sel]);
            auto* child = mdl::Mdl(childRaw);
            const auto* target = targetRaw ? mdl::Mdl(targetRaw) : nullptr;
            if (!child || !target || !child->boneTable || child->selectedBone < 0 ||
                static_cast<uint32_t>(child->selectedBone) >= child->boneCount) {
                MessageBoxW(dlg, Local(st->app, L"请先选中子模型上的一个骨骼。", L"Select a bone on the child model first.", L"先にボーンを選択してください。"),
                            L"MikuMikuStudio", MB_OK | MB_ICONWARNING);
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            std::vector<surface_pick::Vec3> verts;
            std::vector<uint32_t> indices;
            if (!ExtractTargetMesh(targetRaw, st->targetSlots[sel], verts, indices)) {
                MessageBoxW(dlg, Local(st->app, L"目标模型没有可读的 CPU 网格/索引缓冲。", L"Target model has no readable mesh/index buffer.", L"対象メッシュを読み取れません。"),
                            L"MikuMikuStudio", MB_OK | MB_ICONWARNING);
                EndDialog(dlg, IDCANCEL);
                return TRUE;
            }
            auto& bone = child->boneTable[child->selectedBone];
            const auto bonePos = BonePosition(bone);
            const bool downward = (SendDlgItemMessageW(dlg, kSurfaceCheckDownward, BM_GETCHECK, 0, 0) == BST_CHECKED);
            surface_pick::Ray ray{};
            if (downward) {
                ray.origin = {bonePos.x, bonePos.y + 5.0f, bonePos.z};
                ray.direction = {0.0f, -1.0f, 0.0f};
            } else {
                const surface_pick::Vec3 camPos{
                    st->app->CameraPositionX(),
                    st->app->CameraPositionY(),
                    st->app->CameraPositionZ(),
                };
                ray.origin = camPos;
                ray.direction = surface_pick::Sub(bonePos, camPos);
            }
            const auto hit = surface_pick::PickIndexedMesh(ray, verts.data(), verts.size(), indices.data(), indices.size(), true);
            wchar_t msgBuf[220]{};
            if (!hit.hit) {
                MessageBoxW(dlg, Local(st->app, L"射线未命中目标模型表面。", L"Ray did not hit target model surface.", L"対象表面にヒットしませんでした。"),
                            L"MikuMikuStudio", MB_OK | MB_ICONINFORMATION);
            } else {
                const float offset = ReadFloatDlg(dlg, kSurfaceEditOffset);
                const auto attached = surface_pick::ComputeSurfaceAttachPoint(hit, offset);
                if (st->app->SelectedModelSlot() != st->childSlot || !AttachSelectedBone(st->app, attached)) {
                    EndDialog(dlg, IDCANCEL);
                    return TRUE;
                }
                swprintf_s(msgBuf,
                    Local(st->app,
                          L"已吸附到表面（三角面 #%u，距离 %.3f）：(%.3f, %.3f, %.3f)",
                          L"Attached (tri #%u, dist %.3f): (%.3f, %.3f, %.3f)",
                          L"貼り付け完了（#%u, 距離 %.3f）：(%.3f, %.3f, %.3f)"),
                    hit.triangleIndex, hit.distance, attached.x, attached.y, attached.z);
                MessageBoxW(dlg, msgBuf, L"MikuMikuStudio", MB_OK | MB_ICONINFORMATION);
            }
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        if (LOWORD(wp) == IDCANCEL) { EndDialog(dlg, IDCANCEL); return TRUE; }
    }
    return FALSE;
}

}  // namespace

void ShowSurfaceAttachDialog(MMDApp* app) noexcept {
    if (!app || app->PlaybackActive() || app->CameraMode() || !app->SelectedModel()) return;
    struct DialogTemplate {
        DLGTEMPLATE header{};
        WORD menu = 0, cls = 0, title = 0;
        WORD fontSize = 9;
        wchar_t fontName[16]{};
    } tmpl{};
    tmpl.header.style = DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP | WS_CAPTION | WS_SYSMENU;
    tmpl.header.cx = 188;
    tmpl.header.cy = 108;
    tmpl.fontSize = 9;
    wcscpy_s(tmpl.fontName, L"Segoe UI");
    SurfaceAttachState st{app, app->SelectedModelSlot(), {}};
    DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &tmpl.header,
        app->FloatingWindow() ? app->FloatingWindow() : app->MainWindow(),
        SurfaceAttachProc, reinterpret_cast<LPARAM>(&st));
}

#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
namespace {
struct PickCamera {
    MMDApp* app{};
    IDirect3DDevice9* device{};
    HWND window{};
    uint64_t generation{};
    RECT viewport{};
    D3DMATRIX world{}, view{}, projection{};
};
thread_local PickCamera pickCamera;
}

// Effects and overlay batches may have replaced the device transforms by the
// time a click arrives. Keep the camera from the last completed editor frame.
void RememberViewportCamera(MMDApp* app, const D3DMATRIX& world, const D3DMATRIX& view,
                            const D3DMATRIX& projection) noexcept {
    pickCamera = {app, app->Renderer()->device, app->MainWindow(), app->SceneGeneration(),
                  app->ViewportRect(), world, view, projection};
}
#endif

namespace {
bool BuildViewportPickRay(MMDApp* app, HWND hwnd, int clientX, int clientY,
                          surface_pick::Ray& outRay, d3dx::D3DXMATRIXF& wvp) noexcept {
    if (!app || !hwnd || !app->Renderer() || !app->Renderer()->device) return false;
    const RECT vp = app->ViewportRect();
    if (!PtInRect(&vp, {clientX, clientY})) return false;
    auto* device = app->Renderer()->device;
    D3DMATRIX world{}, view{}, projection{};
    auto& math = d3dx::Get();
    if (!math.Load()) return false;
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    if (pickCamera.app == app && pickCamera.device == device && pickCamera.window == hwnd &&
        !app->FloatingWindow() && !app->PlaybackActive() && pickCamera.generation == app->SceneGeneration() &&
        EqualRect(&pickCamera.viewport, &vp)) {
        world = pickCamera.world;
        view = pickCamera.view;
        projection = pickCamera.projection;
    } else
#endif
    if (FAILED(device->GetTransform(D3DTS_WORLD, &world)) ||
        FAILED(device->GetTransform(D3DTS_VIEW, &view)) ||
        FAILED(device->GetTransform(D3DTS_PROJECTION, &projection))) return false;

    // The camera pivot, orbit and attachment live in WORLD. Both windows
    // present the scene in ViewportRect, excluding toolbars and letterboxing.
    using Matrix = d3dx::D3DXMATRIXF;
    Matrix worldView{}, inverse{};
    math.multiply(&worldView, reinterpret_cast<const Matrix*>(&world), reinterpret_cast<const Matrix*>(&view));
    math.multiply(&wvp, &worldView, reinterpret_cast<const Matrix*>(&projection));
    if (!math.inverse(&inverse, nullptr, &wvp)) return false;

    const float x = 2.0f * (clientX - vp.left) / (vp.right - vp.left) - 1.0f;
    const float y = 1.0f - 2.0f * (clientY - vp.top) / (vp.bottom - vp.top);
    const auto unproject = [&](float depth, surface_pick::Vec3& out) {
        const float clip[3]{x, y, depth};
        float point[4]{};
        math.vec3Transform(point, clip, &inverse);
        if (!std::isfinite(point[3]) || std::fabs(point[3]) < 1e-8f) return false;
        out = {point[0] / point[3], point[1] / point[3], point[2] / point[3]};
        return surface_pick::Finite(out);
    };
    // Two points suffice. At z=1 a distant far plane can round w to zero.
    surface_pick::Vec3 mid{};
    return unproject(0.0f, outRay.origin) && unproject(0.5f, mid) &&
        surface_pick::Normalize(surface_pick::Sub(mid, outRay.origin), outRay.direction);
}

struct ViewportHit {
    int slot = -1;
    const unsigned char* model = nullptr;
    surface_pick::SurfaceHit surface{};
};

template<class Visitor>
void VisitViewportHits(MMDApp* app, HWND hwnd, int x, int y, int exclude, Visitor visit) {
    surface_pick::Ray ray{};
    d3dx::D3DXMATRIXF wvp{};
    if (!BuildViewportPickRay(app, hwnd, x, y, ray, wvp)) return;
    display_preview::Frame preview(*app, !app->PlaybackActive() && !app->RecordingWindow());
    std::vector<surface_pick::Vec3> verts;
    std::vector<uint32_t> indices;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        auto* raw = app->ModelSlot(slot);
        if (!raw || slot == exclude || !display_preview::Visible(*mdl::Mdl(raw)) ||
            !ExtractTargetMesh(raw, slot, verts, indices)) continue;
        const auto hit = PickVisibleMesh(ray, *mdl::Mdl(raw), verts, indices);
        if (!hit.hit) continue;
        // A ray is unbounded, whereas the rendered D3D depth range is [0,w].
        const float point[]{hit.position.x, hit.position.y, hit.position.z};
        float clip[4]{};
        d3dx::Get().vec3Transform(clip, point, &wvp);
        if (clip[3] > 0 && clip[2] >= 0 && clip[2] <= clip[3])
            visit(ViewportHit{slot, raw, hit}, verts, indices, wvp);
    }
}

std::vector<ViewportHit> ViewportHits(MMDApp* app, HWND hwnd, int x, int y, int exclude = -1) {
    std::vector<ViewportHit> hits;
    VisitViewportHits(app, hwnd, x, y, exclude, [&](const auto& hit, const auto&, const auto&, const auto&) {
        hits.push_back(hit);
    });
    std::sort(hits.begin(), hits.end(), [](const ViewportHit& a, const ViewportHit& b) {
        return a.surface.distance < b.surface.distance;
    });
    return hits;
}

const ViewportHit* ChooseViewportHit(MMDApp* app, HWND hwnd, int x, int y,
                                     const std::vector<ViewportHit>& hits) {
    if (hits.empty()) return nullptr;
    if (hits.size() == 1) return &hits.front();
    const HMENU popup = CreatePopupMenu();
    if (!popup) return nullptr;
    for (size_t i = 0; i < hits.size(); ++i) {
        const auto name = ModelDisplayName(*app, hits[i].slot);
        AppendMenuW(popup, MF_STRING | MF_ENABLED, static_cast<UINT_PTR>(i + 1), name.c_str());
    }
    POINT pt{x, y};
    ClientToScreen(hwnd, &pt);
    const auto revision = app->SceneRevision();
    const UINT picked = TrackPopupMenuEx(popup,
        TPM_LEFTALIGN | TPM_TOPALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
        pt.x, pt.y, hwnd, nullptr);
    DestroyMenu(popup);
    if (!picked || picked > hits.size() || revision != app->SceneRevision()) return nullptr;
    const auto& hit = hits[picked - 1];
    return app->ModelSlot(hit.slot) == hit.model ? &hit : nullptr;
}
}  // namespace

bool HandleViewportSurfacePick(MMDApp* app, void* hwndPtr, int clientX, int clientY) noexcept {
    if (!app || app->PlaybackActive() || app->CameraMode() ||
        app->SelectedModelSlot() >= kModelSlotCount || !app->SelectedModel() ||
        app->ViewportLockedByPlugin() || !hwndPtr) return false;
    const auto* child = mdl::Mdl(app->SelectedModel());
    const int bone = child->selectedBone;
    if (bone < 0 || static_cast<uint32_t>(bone) >= child->boneCount) return false;
    const auto hwnd = static_cast<HWND>(hwndPtr);
    const auto hits = ViewportHits(app, hwnd, clientX, clientY, app->SelectedModelSlot());
    const auto* hit = ChooseViewportHit(app, hwnd, clientX, clientY, hits);
    if (!hit || app->PlaybackActive() || app->CameraMode() || app->SelectedModelSlot() >= kModelSlotCount ||
        mdl::Mdl(app->SelectedModel()) != child || child->selectedBone != bone) return false;
    return AttachSelectedBone(app, hit->surface.position);
}

namespace {
constexpr UINT_PTR kModelComboPickSubclassId = 0x4D504B43u;
constexpr UINT_PTR kModelComboPickParentSubclassId = 0x4D504B50u;
constexpr LPARAM kViewportPickItemData = static_cast<LPARAM>(-0x5049434B);

struct ComboPickState {
    MMDApp* app = nullptr;
    HWND combo = nullptr;
    HWND parent = nullptr;
    int prevSel = -1;
    int injectedIndex = -1;
    bool confirmed = false;
    bool listChange = false;
};

struct PendingViewportPick {
    MMDApp* app = nullptr;
    HWND combo = nullptr;
    HWND parent = nullptr;
};

std::unordered_map<HWND, ComboPickState>& ComboPickMap() {
    static std::unordered_map<HWND, ComboPickState> map;
    return map;
}

PendingViewportPick& PendingPick() {
    static PendingViewportPick pending;
    return pending;
}

void RemovePickRow(ComboPickState& st) noexcept {
    if (!st.combo || !IsWindow(st.combo)) {
        st.injectedIndex = -1;
        return;
    }
    if (st.injectedIndex >= 0) {
        const LRESULT count = SendMessageW(st.combo, CB_GETCOUNT, 0, 0);
        if (st.injectedIndex < count &&
            SendMessageW(st.combo, CB_GETITEMDATA, st.injectedIndex, 0) == kViewportPickItemData) {
            SendMessageW(st.combo, CB_DELETESTRING, st.injectedIndex, 0);
            st.injectedIndex = -1;
            return;
        }
        // Fallback scan in case items changed while open.
        for (LRESULT i = count - 1; i >= 0; --i) {
            if (SendMessageW(st.combo, CB_GETITEMDATA, i, 0) == kViewportPickItemData) {
                SendMessageW(st.combo, CB_DELETESTRING, i, 0);
            }
        }
        st.injectedIndex = -1;
    }
}

void InjectPickRow(ComboPickState& st) noexcept {
    if (!st.app || !st.combo || !IsWindow(st.combo)) return;
    if (!viewport_corner_settings::ModelComboViewportPickEnabled()) {
        RemovePickRow(st);
        return;
    }
    if (st.injectedIndex >= 0) return;
    const int count = static_cast<int>(SendMessageW(st.combo, CB_GETCOUNT, 0, 0));
    if (count < 0) return;
    const int prevSel = static_cast<int>(SendMessageW(st.combo, CB_GETCURSEL, 0, 0));
    const int insertAt = (prevSel >= 0) ? std::min(prevSel + 1, count) : count;
    const wchar_t* label = Local(st.app, L"[视口吸取]", L"[Viewport Pick]", L"[ビューポート吸取]");
    const LRESULT row = SendMessageW(st.combo, CB_INSERTSTRING, insertAt,
                                     reinterpret_cast<LPARAM>(label));
    if (row >= 0) {
        if (SendMessageW(st.combo, CB_SETITEMDATA, row, kViewportPickItemData) == CB_ERR) {
            SendMessageW(st.combo, CB_DELETESTRING, row, 0);
            return;
        }
        st.prevSel = prevSel;
        st.confirmed = false;
        st.injectedIndex = static_cast<int>(row);
    }
}

int FindComboRowForModelSlot(MMDApp* app, HWND combo, HWND parent, int targetSlot) noexcept {
    if (!app || !combo || !IsWindow(combo) || targetSlot < 0 || targetSlot >= kModelSlotCount)
        return -1;
    const int id = GetDlgCtrlID(combo);
    if (id == panel::kMainComboModel || id == panel::kMainComboGround || id == panel::kMainComboNormal) {
        const auto order = model_order::Project<kModelSlotCount>([&](std::size_t slot) noexcept {
            unsigned char* m = app->ModelSlot(static_cast<int>(slot));
            return m ? int(mdl::Mdl(m)->comboSelIndex) : -1;
        });
        const LRESULT count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
        return model_order::FindRow(order, static_cast<unsigned>(targetSlot), static_cast<int>(count),
            [&](std::size_t row) noexcept { return SendMessageW(combo, CB_GETITEMDATA, row, 0); });
    }
    if (id == panel::kMorphNameCombo && parent && parent != app->MainWindow()) {
        // SelectNavDlg combo 673: rows 0=non, 1=ground, 2..=AccessoryOrderArray()
        int* order = static_cast<int*>(app->AccessoryOrderArray());
        const LRESULT count = SendMessageW(combo, CB_GETCOUNT, 0, 0);
        if (order && count > 2) {
            const int modelCount = static_cast<int>(count) - 2;
            for (int i = 0; i < modelCount; ++i) {
                if (order[i] == targetSlot) return i + 2;
            }
        }
    }
    return -1;
}

void ApplyPickedModelSlot(MMDApp* app, HWND combo, HWND parent, int slot) noexcept {
    if (!app || !combo || !parent || !IsWindow(combo) || !IsWindow(parent)) return;
    const int row = FindComboRowForModelSlot(app, combo, parent, slot);
    if (row < 0) return;
    const int ctrlId = GetDlgCtrlID(combo);
    const bool wasModelMode = !app->CameraMode();
    const ViewportEditMode savedEditMode = app->EditMode();
    if (SendMessageW(combo, CB_SETCURSEL, row, 0) != row) return;
    SendMessageW(parent, WM_COMMAND, MAKEWPARAM(ctrlId, CBN_SELCHANGE),
                 reinterpret_cast<LPARAM>(combo));
    // Viewport picking switches only the active object without forcing Select mode.
    if (ctrlId == panel::kMainComboModel && !app->CameraMode()) {
        const ViewportEditMode targetMode =
            wasModelMode && savedEditMode != ViewportEditMode::Camera &&
                    savedEditMode != ViewportEditMode::Light
                ? savedEditMode
                : ViewportEditMode::None;
        if (app->EditMode() != targetMode) {
            app->EditMode() = targetMode;
            RefreshBoneModePanel(app);
        }
    }
}

void BeginViewportModelPick(MMDApp* app, HWND combo, HWND parent) noexcept {
    if (!app || !combo || !parent) return;
    PendingPick() = {};
    int loadedCount = 0;
    int onlySlot = -1;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        if (app->ModelSlot(slot)) {
            ++loadedCount;
            onlySlot = slot;
        }
    }
    if (loadedCount == 0) return;
    if (loadedCount == 1) {
        if (display_preview::Visible(*mdl::Mdl(app->ModelSlot(onlySlot))))
            ApplyPickedModelSlot(app, combo, parent, onlySlot);
        return;
    }
    PendingPick() = {app, combo, parent};
    if (GetFocus() == combo) SetFocus(parent);
    SetCursor(LoadCursorA(nullptr, IDC_CROSS));
}

LRESULT CALLBACK ModelComboPickSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                            UINT_PTR id, DWORD_PTR /*data*/) {
    if (msg == WM_NCDESTROY) {
        auto& pending = PendingPick();
        if (pending.combo == hwnd) pending = {};
        ComboPickMap().erase(hwnd);
        RemoveWindowSubclass(hwnd, ModelComboPickSubclassProc, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    auto it = ComboPickMap().find(hwnd);
    if (it != ComboPickMap().end()) {
        auto& st = it->second;
        if (msg == WM_COMMAND && HIWORD(wp) == LBN_SELCHANGE && st.injectedIndex >= 0) {
            // A mouse selection sends SELCHANGE after CLOSEUP, within this
            // same list notification. Limit suppression to that call stack.
            st.listChange = true;
            const auto result = DefSubclassProc(hwnd, msg, wp, lp);
            auto current = ComboPickMap().find(hwnd);
            if (current != ComboPickMap().end()) current->second.listChange = false;
            return result;
        }
        if (msg == WM_KEYDOWN && wp == VK_ESCAPE && PendingPick().combo == hwnd) {
            CancelViewportModelPick();
            return 0;
        }
        if (msg == CB_RESETCONTENT) {
            if (PendingPick().combo == hwnd) CancelViewportModelPick();
            st.injectedIndex = -1;
            st.confirmed = false;
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK ModelComboPickParentSubclassProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                                  UINT_PTR id, DWORD_PTR /*data*/) {
    if (msg == WM_KEYDOWN && wp == VK_ESCAPE && PendingPick().parent == hwnd) {
        CancelViewportModelPick();
        return 0;
    }
    if (msg == WM_NCDESTROY) {
        auto& pending = PendingPick();
        if (pending.parent == hwnd) pending = {};
        auto& map = ComboPickMap();
        for (auto it = map.begin(); it != map.end();) {
            if (it->second.parent == hwnd) it = map.erase(it);
            else ++it;
        }
        RemoveWindowSubclass(hwnd, ModelComboPickParentSubclassProc, id);
        return DefSubclassProc(hwnd, msg, wp, lp);
    }
    if (msg == WM_COMMAND && lp != 0) {
        HWND ctrl = reinterpret_cast<HWND>(lp);
        auto it = ComboPickMap().find(ctrl);
        if (it != ComboPickMap().end()) {
            auto& st = it->second;
            const UINT notify = HIWORD(wp);
            if (notify == CBN_DROPDOWN) {
                CancelViewportModelPick();
                InjectPickRow(st);
            } else if (notify == CBN_SELCHANGE && (st.injectedIndex >= 0 || st.listChange)) {
                // Keyboard navigation previews rows while the temporary
                // command still shifts the host's model indices.
                return 0;
            } else if (st.injectedIndex >= 0) {
                if (notify == CBN_SELENDOK || notify == CBN_SELENDCANCEL) {
                    st.confirmed = notify == CBN_SELENDOK;
                } else if (notify == CBN_CLOSEUP) {
                    const int cur = static_cast<int>(SendMessageW(ctrl, CB_GETCURSEL, 0, 0));
                    const bool pick = st.confirmed && cur >= 0 &&
                        SendMessageW(ctrl, CB_GETITEMDATA, cur, 0) == kViewportPickItemData;
                    const int row = !st.confirmed || pick || cur < 0
                        ? st.prevSel : cur - (cur > st.injectedIndex);
                    RemovePickRow(st);
                    SendMessageW(ctrl, CB_SETCURSEL, row, 0);
                    // Emit one ordinary selection only after restoring the row
                    // mapping. The host also needs CLOSEUP to return focus.
                    const bool listChange = st.listChange;
                    st.listChange = false;
                    if (pick) BeginViewportModelPick(st.app, ctrl, hwnd);
                    else if (st.confirmed && row >= 0 && row != st.prevSel)
                        SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(ctrl), CBN_SELCHANGE), lp);
                    auto current = ComboPickMap().find(ctrl);
                    if (current != ComboPickMap().end()) current->second.listChange = listChange;
                }
            }
        }
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}
}  // namespace

void InstallModelComboViewportPickHook(MMDApp* app, void* comboHwnd) noexcept {
    if (!app || !comboHwnd) return;
    HWND combo = static_cast<HWND>(comboHwnd);
    if (!IsWindow(combo)) return;
    HWND parent = GetParent(combo);
    if (!parent || !IsWindow(parent)) return;
    auto& map = ComboPickMap();
    if (map.find(combo) != map.end()) {
        map[combo].app = app;
        map[combo].parent = parent;
        return;
    }
    ComboPickState st{};
    st.app = app;
    st.combo = combo;
    st.parent = parent;
    if (!SetWindowSubclass(combo, ModelComboPickSubclassProc, kModelComboPickSubclassId, 0)) return;
    DWORD_PTR existing = 0;
    if (!GetWindowSubclass(parent, ModelComboPickParentSubclassProc, kModelComboPickParentSubclassId, &existing) &&
        !SetWindowSubclass(parent, ModelComboPickParentSubclassProc, kModelComboPickParentSubclassId, 0)) {
        RemoveWindowSubclass(combo, ModelComboPickSubclassProc, kModelComboPickSubclassId);
        return;
    }
    map.emplace(combo, st);
}

bool IsViewportModelPickPending() noexcept {
    const auto& p = PendingPick();
    return p.app != nullptr && p.combo != nullptr && IsWindow(p.combo);
}

void CancelViewportModelPick() noexcept {
    if (PendingPick().combo && GetCursor() == LoadCursorA(nullptr, IDC_CROSS))
        SetCursor(LoadCursorA(nullptr, IDC_ARROW));
    PendingPick() = {};
}

bool HandleViewportModelPickClick(MMDApp* app, void* hwndPtr, int clientX, int clientY) noexcept {
    auto pending = PendingPick();
    if (!pending.app || !pending.combo || !IsWindow(pending.combo) || !IsWindow(pending.parent)) {
        PendingPick() = {};
        return false;
    }
    if (pending.app != app || !hwndPtr) return false;
    if (app->ViewportLockedByPlugin()) return true;
    const auto hwnd = static_cast<HWND>(hwndPtr);
    const auto hits = ViewportHits(app, hwnd, clientX, clientY);
    // A miss leaves the picker armed for another click or Escape.
    if (hits.empty()) return true;
    CancelViewportModelPick();
    if (const auto* hit = ChooseViewportHit(app, hwnd, clientX, clientY, hits))
        ApplyPickedModelSlot(app, pending.combo, pending.parent, hit->slot);
    return true;
}

bool HandleViewportShortcutModelPick(MMDApp* app, void* hwndPtr, int clientX, int clientY) noexcept {
    if (!app || app->PlaybackActive() || app->ViewportLockedByPlugin() || !hwndPtr) return false;
    const HWND main = app->MainWindow();
    const HWND combo = main ? GetDlgItem(main, panel::kMainComboModel) : nullptr;
    if (!main || !combo || !IsWindow(combo)) return false;
    const auto hwnd = static_cast<HWND>(hwndPtr);
    const auto hits = ViewportHits(app, hwnd, clientX, clientY);
    if (hits.empty()) return false;
    const auto* hit = ChooseViewportHit(app, hwnd, clientX, clientY, hits);
    if (!hit || app->PlaybackActive()) return false;
    ApplyPickedModelSlot(app, combo, main, hit->slot);
    return true;
}

bool HandleCommand(MMDApp* app, unsigned command) noexcept {
    if (command == kDuplicateUnlinkedCommand) {
        if (app && !app->CameraMode() && app->SelectedModel())
            DuplicateModelSlot(app, app->SelectedModelSlot(), DuplicateMode::KeepAll, 0);
        return true;
    }
    if (command == kDuplicateLinkedCommand) {
        if (app && !app->CameraMode() && app->SelectedModel())
            DuplicateModelSlot(app, app->SelectedModelSlot(), DuplicateMode::KeepMotion, 0);
        return true;
    }
    if (command == kDuplicateDetachedCommand) {
        if (app && !app->CameraMode() && app->SelectedModel())
            DuplicateModelSlot(app, app->SelectedModelSlot(), DuplicateMode::Detached, 0);
        return true;
    }
    if (command == kReplaceModelCommand) {
        if (app && !app->CameraMode() && app->SelectedModel())
            PromptAndReplaceModelSlot(app, app->SelectedModelSlot());
        return true;
    }
    if (command == kBatchAdjustKeysCommand) {
        ShowBatchAdjustDialog(app);
        return true;
    }
    if (command == kTransferExternalParentCommand) {
        ShowTransferExternalParentDialog(app);
        return true;
    }
    if (command == kSurfacePickAttachCommand) {
        ShowSurfaceAttachDialog(app);
        return true;
    }
    if (command == kLinkPanelCommand) {
        ShowLinkManagerDialog(app);
        return true;
    }
    return false;
}

}  // namespace mikumikustudio::model_duplicate

#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
namespace mikumikustudio {
void model_duplicate::SelectViewportModel(MMDApp* app, int slot) noexcept {
    const auto window = app->MainWindow();
    const auto combo = GetDlgItem(window, panel::kMainComboModel);
    if (!app->FrameRangeDialog() && IsWindowEnabled(combo) &&
        (app->CameraMode() || app->SelectedModelSlot() != slot))
        ApplyPickedModelSlot(app, combo, window, slot);
}

int PickViewportModel(MMDApp* app, int x, int y, MmsUiHudHitV1* out) noexcept try {
    if (!app || app->FloatingWindow() || app->RecordingWindow() ||
        app->sceneRecoveryPending || app->SceneMutationInProgress()) return -1;
    // Copy only the winning triangle before the mesh scratch space is reused.
    // This is the same skinned, material-filtered ray test used by Alt-click.
    model_duplicate::ViewportHit best;
    uint32_t corners[3]{};
    surface_pick::Vec3 points[3]{};
    d3dx::D3DXMATRIXF camera{};
    model_duplicate::VisitViewportHits(app, app->MainWindow(), x, y, -1,
        [&](const auto& hit, const auto& vertices, const auto& indices, const auto& wvp) {
            if (hit.surface.distance >= best.surface.distance) return;
            best = hit;
            if (!out) return;
            camera = wvp;
            for (uint32_t i = 0; i < 3; ++i) {
                corners[i] = indices[3 * size_t(hit.surface.triangleIndex) + i];
                points[i] = vertices[corners[i]];
            }
        });
    if (best.slot < 0 || !out) return best.slot;
    const auto& hit = best.surface;
    *out = {};
    out->h = {sizeof(*out), 1, 0};
    out->triangle = hit.triangleIndex;
    out->distance = hit.distance;
    out->barycentric[0] = 1.f - hit.u - hit.v;
    out->barycentric[1] = hit.u;
    out->barycentric[2] = hit.v;
    out->position[0] = hit.position.x;
    out->position[1] = hit.position.y;
    out->position[2] = hit.position.z;
    out->normal[0] = hit.normal.x;
    out->normal[1] = hit.normal.y;
    out->normal[2] = hit.normal.z;
    const RECT rect = app->ViewportRect();
    for (uint32_t i = 0; i < 3; ++i) {
        out->vertex[i] = corners[i];
        const float point[]{points[i].x, points[i].y, points[i].z};
        float clip[4]{};
        d3dx::Get().vec3Transform(clip, point, &camera);
        if (!(clip[3] > 0) || !std::isfinite(clip[3]) ||
            !std::isfinite(clip[0]) || !std::isfinite(clip[1])) continue;
        const double invW = 1.0 / clip[3];
        out->projectedPx[i] = {rect.left + (1 + clip[0] * invW) * (rect.right - rect.left) * .5,
                               rect.top + (1 - clip[1] * invW) * (rect.bottom - rect.top) * .5};
        out->projectedMask |= 1u << i;
    }
    return best.slot;
} catch (...) {
    // A failed pose snapshot or allocation is a miss. Never unwind through
    // the window procedure or across a plugin callback.
    return -1;
}
}
#endif
#endif
