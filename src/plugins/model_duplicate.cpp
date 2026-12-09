#include "mikumikustudio/model_duplicate.hpp"
#if !MMD_ORIGINAL_PROFILE
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include "mikumikustudio/pmm_extension.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "native_object_commands.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace mikumikustudio {
int SeekModelFrame(unsigned char* model, int frameArg, int physicsMode);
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

template <typename KeyT>
void CopyKeyPool(KeyT*& dstPool, const KeyT* srcPool) noexcept {
    if (!srcPool || !dstPool) return;
    const std::size_t srcCap = mdl::KeyPoolCapacity(srcPool);
    if (!srcCap) return;
    if (mdl::KeyPoolCapacity(dstPool) < srcCap) {
        if (KeyT* grown = mdl::KeyPoolCreate<KeyT>(srcCap)) {
            mdl::KeyPoolCommitGrowth(dstPool, grown);
        }
    }
    const std::size_t copyCount = (std::min)(srcCap, mdl::KeyPoolCapacity(dstPool));
    std::memcpy(dstPool, srcPool, copyCount * sizeof(KeyT));
}

void CopyBoneKeyPool(mdl::ModelRecord& dst, const mdl::ModelRecord& src) noexcept {
    if (!src.boneKeys || !dst.boneKeys) return;
    const std::size_t srcCap = mdl::BoneKeyCapacity(src);
    if (!srcCap) return;
    if (mdl::BoneKeyCapacity(dst) < srcCap) {
        (void)mdl::BoneKeyPoolEnsure(dst, srcCap);
    }
    const std::size_t copyCount = (std::min)(srcCap, mdl::BoneKeyCapacity(dst));
    std::memcpy(dst.boneKeys, src.boneKeys, copyCount * sizeof(mdl::BoneKey));
}

void CopyMorphKeyPool(mdl::ModelRecord& dst, const mdl::ModelRecord& src) noexcept {
    if (!src.morphKeys || !dst.morphKeys) return;
    const std::size_t srcCap = mdl::MorphKeyCapacity(src);
    if (!srcCap) return;
    if (mdl::MorphKeyCapacity(dst) < srcCap) {
        std::unique_ptr<mdl::MorphKeyPoolGrowth> growth;
        if (mdl::MorphKeyPoolGrowth::Prepare(dst, srcCap, growth) && growth && growth->Publish()) {
            growth->Accept();
        }
    }
    const std::size_t copyCount = (std::min)(srcCap, mdl::MorphKeyCapacity(dst));
    std::memcpy(dst.morphKeys, src.morphKeys, copyCount * sizeof(mdl::MorphKey));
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

void CopyAllKeyPools(unsigned char* sourceRaw, unsigned char* copyRaw) noexcept {
    auto& src = *mdl::Mdl(sourceRaw);
    auto& dst = *mdl::Mdl(copyRaw);
    CopyBoneKeyPool(dst, src);
    CopyMorphKeyPool(dst, src);
    CopyKeyPool(dst.displayKeys, src.displayKeys);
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

}  // namespace

void CloneModelAnimationAndAppearance(unsigned char* sourceRaw, unsigned char* copyRaw) noexcept {
    if (!sourceRaw || !copyRaw || sourceRaw == copyRaw) return;
    auto& src = *mdl::Mdl(sourceRaw);
    auto& dst = *mdl::Mdl(copyRaw);

    CopyAllKeyPools(sourceRaw, copyRaw);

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

bool DuplicateModelSlot(MMDApp* app, unsigned sourceSlot, bool linked,
                        std::int32_t frameOffset, unsigned* outCopySlot) noexcept {
    if (outCopySlot) *outCopySlot = kModelSlotCount;
    if (!app || app->PlaybackActive() || sourceSlot >= unsigned(kModelSlotCount)) return false;
    unsigned char* sourceRaw = app->ModelSlot(static_cast<int>(sourceSlot));
    if (!sourceRaw) return false;
    const auto& src = *mdl::Mdl(sourceRaw);
    if (!src.path[0]) return false;

    bool occupiedBefore[kModelSlotCount]{};
    for (int i = 0; i < kModelSlotCount; ++i) occupiedBefore[i] = app->ModelSlot(i) != nullptr;

    MmsResult importResult = MMS_E_FAILED;
    if (!plugins::TryImportModelWithHistory(app, src.path, false, importResult) || importResult != MMS_OK)
        return false;

    int copySlot = -1;
    for (int i = 0; i < kModelSlotCount; ++i) {
        if (!occupiedBefore[i] && app->ModelSlot(i) != nullptr) {
            copySlot = i;
            break;
        }
    }
    if (copySlot < 0) return false;
    unsigned char* copyRaw = app->ModelSlot(copySlot);
    if (!copyRaw) return false;

    CloneModelAnimationAndAppearance(sourceRaw, copyRaw);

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
    SyncLinkedModels(app, static_cast<double>(app->CurrentFrame()));
    updates::RequestViewport(app, false);
    if (outCopySlot) *outCopySlot = static_cast<unsigned>(copySlot);
    return true;
}

void SyncLinkedModels(MMDApp* app, double timelineFrame) noexcept {
    if (!app || app->modelLinks.empty()) return;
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
        unsigned char* srcRaw = app->ModelSlot(srcSlot);
        unsigned char* copyRaw = app->ModelSlot(copySlot);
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

        if (it->frameOffset == 0) {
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
            if (it->syncedSceneRevision != app->SceneRevision()) {
                CopyAllKeyPools(srcRaw, copyRaw);
                it->syncedSceneRevision = app->SceneRevision();
            }
            const int sampleFrame = static_cast<int>(std::lround(timelineFrame + static_cast<double>(it->frameOffset)));
            SeekModelFrame(copyRaw, sampleFrame, app->PlaybackPhysicsMode());
        }

        if (hasMother) {
            std::memcpy(dst.boneTable[motherIdx].trans, savedTrans, sizeof(savedTrans));
            std::memcpy(dst.boneTable[motherIdx].rotQuat, savedRot, sizeof(savedRot));
        }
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
    const wchar_t* labelUnlinked = Local(app, L"复制模型（无关联）", L"Duplicate model (unlinked)", L"モデルを複製（非連動）");
    const wchar_t* labelLinked = Local(app, L"关联复制模型（自动同步）", L"Duplicate model (linked)", L"モデルを連動複製（自動同期）");
    const wchar_t* labelPanel = Local(app, L"模型关联管理…", L"Model link manager…", L"モデル連動管理…");
    AppendMenuW(popup, modelFlags, kDuplicateUnlinkedCommand, labelUnlinked);
    AppendMenuW(popup, modelFlags, kDuplicateLinkedCommand, labelLinked);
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

bool HandleCommand(MMDApp* app, unsigned command) noexcept {
    if (command == kDuplicateUnlinkedCommand) {
        if (app && !app->CameraMode() && app->SelectedModel())
            DuplicateModelSlot(app, app->SelectedModelSlot(), false, 0);
        return true;
    }
    if (command == kDuplicateLinkedCommand) {
        if (app && !app->CameraMode() && app->SelectedModel())
            DuplicateModelSlot(app, app->SelectedModelSlot(), true, 0);
        return true;
    }
    if (command == kLinkPanelCommand) {
        ShowLinkManagerDialog(app);
        return true;
    }
    return false;
}

}  // namespace mikumikustudio::model_duplicate
#endif
