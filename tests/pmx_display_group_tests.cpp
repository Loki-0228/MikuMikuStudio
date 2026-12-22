// MAINTENANCE: regression-keep; custom PMX display groups share the original
// morph tracks while keeping independent expand/collapse and group selection.
// Runs the production window and mouse handlers hidden, using a generated PMX.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>

#include "mikumikustudio/display_capacity.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/isolated_test_desktop.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "../src/window/timeline_rows.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../src/plugins/scene_store.hpp"
#include "../src/plugins/ui_selection.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/timeline_scroll.hpp"
#endif

#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <fcntl.h>
#include <initializer_list>
#include <io.h>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <utility>
#include <vector>

using namespace mikumikustudio;

#if !MMD_ORIGINAL_PROFILE
namespace mikumikustudio {
void SyncModelEditControls(unsigned char* model);
void MorphPanelRefresh(unsigned char* model);
}
#endif

namespace {
int checks = 0, failures = 0, dialogs = 0, compatibilityDialogs = 0;

void Check(bool condition, const char* label) {
    ++checks;
    if (!condition) {
        ++failures;
        std::printf("FAIL: %s\n", label);
    }
}

using Bytes = std::vector<unsigned char>;
template<class T> void Put(Bytes& bytes, T value) {
    const auto* first = reinterpret_cast<const unsigned char*>(&value);
    bytes.insert(bytes.end(), first, first + sizeof value);
}
void Text(Bytes& bytes, const wchar_t* value) {
    const auto size = static_cast<unsigned>(wcslen(value) * sizeof(wchar_t));
    Put(bytes, size);
    const auto* first = reinterpret_cast<const unsigned char*>(value);
    bytes.insert(bytes.end(), first, first + size);
}
void Byte(Bytes& bytes, unsigned char value) { Put(bytes, value); }

Bytes PmxFixture() {
    Bytes bytes{'P', 'M', 'X', ' '};
    Put(bytes, 2.0f);
    for (unsigned char value : {8, 0, 0, 1, 1, 1, 1, 1, 1}) Byte(bytes, value);
    Text(bytes, L"Display groups"); Text(bytes, L"Display groups");
    Text(bytes, L""); Text(bytes, L"");
    Put(bytes, 3u);
    for (int vertex = 0; vertex < 3; ++vertex) {
        Put(bytes, vertex == 1 ? 1.0f : 0.0f);
        Put(bytes, vertex == 2 ? 1.0f : 0.0f); Put(bytes, 0.0f);
        Put(bytes, 0.0f); Put(bytes, 0.0f); Put(bytes, 1.0f);
        Put(bytes, 0.0f); Put(bytes, 0.0f);
        Byte(bytes, 0); Byte(bytes, 0); Put(bytes, 1.0f); // BDEF1, root, edge
    }
    Put(bytes, 3u); Byte(bytes, 0); Byte(bytes, 1); Byte(bytes, 2);
    Put(bytes, 0u); // textures
    Put(bytes, 1u); Text(bytes, L"Material"); Text(bytes, L"Material");
    for (int i = 0; i < 4; ++i) Put(bytes, 1.0f); // diffuse
    for (int i = 0; i < 4; ++i) Put(bytes, 0.0f); // specular and power
    for (int i = 0; i < 3; ++i) Put(bytes, 0.5f); // ambient
    Byte(bytes, 0);
    for (int i = 0; i < 5; ++i) Put(bytes, 0.0f); // edge colour and size
    Byte(bytes, 255); Byte(bytes, 255); Byte(bytes, 0);
    Byte(bytes, 1); Byte(bytes, 0); // shared toon 0
    Text(bytes, L""); Put(bytes, 3u);
    Put(bytes, 1u); Text(bytes, L"Root"); Text(bytes, L"Root");
    for (int i = 0; i < 3; ++i) Put(bytes, 0.0f);
    Byte(bytes, 255); Put(bytes, 0u); Put(bytes, static_cast<unsigned short>(0x1e));
    Put(bytes, 0.0f); Put(bytes, 1.0f); Put(bytes, 0.0f);
    Put(bytes, 3u);
    for (const auto* name : {L"Default", L"Shared", L"Mixed"}) {
        Text(bytes, name); Text(bytes, name);
        Byte(bytes, 1); Byte(bytes, 1); Put(bytes, 1u); // brow, vertex morph
        Byte(bytes, 0); Put(bytes, 0.0f); Put(bytes, 0.1f); Put(bytes, 0.0f);
    }
    Put(bytes, 4u);
    const auto frame = [&](const wchar_t* native, const wchar_t* english,
                           unsigned char special,
                           std::initializer_list<std::pair<unsigned char, unsigned char>> entries) {
        Text(bytes, native); Text(bytes, english); Byte(bytes, special);
        Put(bytes, static_cast<unsigned>(entries.size()));
        for (const auto& entry : entries) {
            Byte(bytes, entry.first); Byte(bytes, entry.second);
        }
    };
    frame(L"Root", L"Root", 1, {{0, 0}});
    frame(L"表情", L"Facial", 1, {{1, 0}, {1, 1}});
    frame(L"眉毛_自定义", L"Custom brows", 0, {{1, 1}});
#if MMD_ORIGINAL_PROFILE
    frame(L"混合_自定义", L"Mixed group", 0, {{0, 0}, {1, 2}});
#else
    // Two references within the same group, in addition to the pinned root.
    frame(L"混合_自定义", L"Mixed group", 0, {{0, 0}, {1, 2}, {0, 0}});
#endif
    Put(bytes, 0u); Put(bytes, 0u); // rigid bodies and joints
    return bytes;
}

struct TemporaryModel {
    std::wstring path;
    bool Write() {
        wchar_t directory[MAX_PATH]{}, temporary[MAX_PATH]{};
        if (!GetTempPathW(MAX_PATH, directory) ||
            !GetTempFileNameW(directory, L"dsp", 0, temporary)) return false;
        path = std::wstring(temporary) + L".pmx";
        DeleteFileW(temporary);
        const auto bytes = PmxFixture();
        const int descriptor = _wopen(path.c_str(), _O_BINARY | _O_WRONLY | _O_CREAT | _O_EXCL,
                                      _S_IREAD | _S_IWRITE);
        if (descriptor < 0) return false;
        const bool written = _write(descriptor, bytes.data(), static_cast<unsigned>(bytes.size())) == bytes.size();
        _close(descriptor);
        return written;
    }
    ~TemporaryModel() { if (!path.empty()) DeleteFileW(path.c_str()); }
};

LRESULT CALLBACK HideHook(int code, WPARAM wp, LPARAM lp) {
    if (code == HCBT_CREATEWND) {
        auto* create = reinterpret_cast<CBT_CREATEWNDW*>(lp)->lpcs;
        if (!(create->style & WS_CHILD)) create->style &= ~WS_VISIBLE;
    }
    if (code == HCBT_ACTIVATE) return 1;
    return CallNextHookEx(nullptr, code, wp, lp);
}
LRESULT CALLBACK DialogHook(int code, WPARAM wp, LPARAM lp) {
    if (code >= 0) {
        const auto& message = *reinterpret_cast<CWPRETSTRUCT*>(lp);
        if (message.message == WM_INITDIALOG) {
            wchar_t name[32]{};
            GetClassNameW(message.hwnd, name, 32);
            if (wcscmp(name, L"#32770") == 0) {
                ++dialogs;
                wchar_t text[2048]{};
                GetDlgItemTextW(message.hwnd, 65535, text, 2048);
                if (wcsstr(text, L"The model was loaded. Some original MMD output formats"))
                    ++compatibilityDialogs;
                EndDialog(message.hwnd, IDCANCEL);
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

int Header(const mdl::ModelRecord& model, unsigned group) {
    for (int row = 1; row < 200; ++row)
        if (mdl::DisplayRowType(model, row) == group) return row;
    return -1;
}
int Child(const mdl::ModelRecord& model, unsigned group, int record) {
    const int header = Header(model, group);
    if (header < 0) return -1;
    for (int row = header + 1; row < 200; ++row) {
        if (mdl::DisplayRowType(model, row) != 0) break;
        if (model.boneListRowRecord[row] == record) return row;
    }
    return -1;
}
int MorphRow(const mdl::ModelRecord& model, unsigned group, unsigned morph) {
    return Child(model, group, -1 - static_cast<int>(morph));
}
int RowY(int row) { return 0xa0 + 14 * row + 7; }
constexpr WPARAM toggleModifier = MMD_ORIGINAL_PROFILE ? MK_SHIFT : MK_CONTROL;
void Click(MMDApp* app, int x, int row, WPARAM modifiers = 0) {
    Check(row >= 0 && row < 200, "click target has a visible timeline row");
    if (row < 0 || row >= 200) return;
    RECT client{}; GetClientRect(app->MainWindow(), &client);
    Check(RowY(row) < client.bottom - 0xf8, "click target passes the production row gate");
    const auto previousShift = app->ShiftModifierState();
    const auto previousCtrl = app->CtrlModifierState();
    SendMessageW(app->MainWindow(), WM_LBUTTONDOWN, MK_LBUTTON | modifiers,
                 MAKELPARAM(x, RowY(row)));
    SendMessageW(app->MainWindow(), WM_LBUTTONUP, modifiers, MAKELPARAM(x, RowY(row)));
    app->ShiftModifierState() = previousShift;
    app->CtrlModifierState() = previousCtrl;
}
void SetExpanded(MMDApp* app, mdl::ModelRecord& model, unsigned group, bool expanded) {
    auto* groups = mdl::DisplayGroups(reinterpret_cast<unsigned char*>(&model));
    if ((groups[group].flags != 0) != expanded) Click(app, 12, Header(model, group));
    Check((groups[group].flags != 0) == expanded, "margin click changes the addressed group's expansion");
}
bool Selected(const mdl::ModelRecord& model, unsigned morph) {
    bool found = false;
    for (unsigned row = 0; row < mdl::FacialFrameCount(model); ++row) {
        if (mdl::FrameTargetIndex(model.displayFrames[row]) != morph) continue;
        found = true;
        if (!model.displayFrames[row].selected) return false;
    }
    return found;
}
bool Unselected(const mdl::ModelRecord& model, unsigned morph) {
    for (unsigned row = 0; row < mdl::FacialFrameCount(model); ++row)
        if (mdl::FrameTargetIndex(model.displayFrames[row]) == morph &&
            model.displayFrames[row].selected) return false;
    return true;
}

namespace rows = timeline_rows;

bool PublishedRow(const rows::View& view, int row, rows::Row expected) {
    return row >= 0 && static_cast<unsigned>(row) < view.rows.size() && view.rows[row] == expected;
}

void CheckExpandedRows(MMDApp* app, const mdl::ModelRecord& model, std::uint64_t collapsedRevision) {
    const auto* current = rows::Current(app);
    Check(current && current->revision && current->revision != collapsedRevision,
          "expansion changes the published row revision without scrolling");
    if (!current) return;
    // Copy before sending messages. The publication is replaced in place.
    const auto expanded = *current;
    const auto slot = expanded.modelSlot;
    Check(slot == 0 && expanded.listScroll == 0 &&
              PublishedRow(expanded, 0, {rows::Bone, slot, model.displayRootBone}) &&
              PublishedRow(expanded, Header(model, 1), {rows::Display, slot}),
          "the fixed root bone and display/IK track have distinct model identities");
    for (unsigned group : {2u, 3u, 4u})
        Check(PublishedRow(expanded, Header(model, group), {rows::Group, slot, group}),
              "an expanded group still has a separate header without the collapsed flag");
    const int original = MorphRow(model, 2, 1), repeated = MorphRow(model, 3, 1);
    Check(original != repeated &&
              PublishedRow(expanded, original, {rows::Morph, slot, 1}) &&
              PublishedRow(expanded, repeated, {rows::Morph, slot, 1}),
          "separate visible rows identify one shared morph track");
    Check(PublishedRow(expanded, MorphRow(model, 4, 2), {rows::Morph, slot, 2}) &&
              PublishedRow(expanded, Child(model, 4, 0), {rows::Bone, slot, 0}),
          "a mixed group preserves its morph and bone identities");

    PostLanguageSweep(app);
    current = rows::Current(app);
    Check(current && current->revision == expanded.revision && current->rows == expanded.rows,
          "an unchanged native redraw retains the row mapping and revision");
    const auto scroll = GetDlgItem(app->MainWindow(), panel::kTimelineVScroll);
    Check(scroll != nullptr, "the native model list has a scrollbar");
    if (!scroll) return;
    SendMessageW(app->MainWindow(), WM_VSCROLL, SB_LINEDOWN, reinterpret_cast<LPARAM>(scroll));
    current = rows::Current(app);
    const auto scrolledRevision = current ? current->revision : 0;
    Check(current && scrolledRevision && scrolledRevision != expanded.revision &&
              current->listScroll == 1 && current->rows[0] == expanded.rows[0] &&
              PublishedRow(*current, 1, {rows::Group, slot, 2}) &&
              PublishedRow(*current, repeated - 1, {rows::Morph, slot, 1}),
          "scrolling keeps the root fixed and shifts the repeated morph by one row");
#if !MMD_ORIGINAL_PROFILE
    auto store = plugins::CreateSceneStore(app);
    plugins::SceneClient client;
    MmsTimelineApiV1 api{};
    MmsModelTracksV1 page{{sizeof(page), 1, 0}};
    MmsModelTrackV1 tracks[16]{};
    MmsModelTimelineKeyV1 keys[32]{};
    Check(store->TimelineApi(client, api) == MMS_OK && api.readModelTracks &&
              api.readModelTracks(api.context, &page, tracks, 16, keys, 32) == MMS_OK &&
              page.rowsRevision == scrolledRevision && page.view.listScroll == 1 && page.count == 11 &&
              tracks[0].row == 0 && tracks[1].kind == MMS_TIMELINE_DISPLAY &&
              tracks[1].index == UINT32_MAX && tracks[1].row == UINT32_MAX &&
              tracks[2].row == 1 && tracks[2].flags == MMS_TIMELINE_TRACK_FACIAL &&
              page.view.keyCount <= 32 && std::count_if(keys, keys + page.view.keyCount, [](const auto& k) {
                  return k.kind == MMS_TIMELINE_DISPLAY && k.index == UINT32_MAX && !k.frame && !k.slot;
              }) == 1, "a scrolled-out display row still contributes its unselected root to the model service");
    MmsModelTrackLabelsV1 names{{sizeof(names),1,0},page.object,page.rowsRevision,MMS_TIMELINE_TEXT_UTF8};
    MmsModelTrackLabelV1 labels[16]{};
    char text[2048]{};
    const auto read = [&] {
        return api.readModelTrackLabels(api.context, &names, labels, 16, text, sizeof(text));
    };
    const auto name = [&](unsigned index, bool english) {
        const auto& item = labels[index];
        const auto length = english ? item.alternateBytes : item.primaryBytes;
        if (!length || item.offset + item.primaryBytes + item.alternateBytes > sizeof(text)) return std::wstring{};
        wchar_t result[128]{};
        int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text + item.offset +
                                      (english ? item.primaryBytes : 0), int(length), result, 128);
        return std::wstring(result, count);
    };
    Check(read() == MMS_OK && names.count == page.count && names.groupCount == 5 &&
          name(3,false) == L"眉毛_自定义" && name(3,true) == L"Custom brows" &&
          name(1,false) == L"表示･IK･外親" && name(1,true) == L"Disp/IK/OP" &&
          !labels[5].fallbackOrdinal && !labels[6].fallbackOrdinal,
          "full Unicode group slots and explicitly equal authored member names");
    auto& changed = static_cast<mdl::DisplayGroup*>(model.groupNames)[3];
    const auto originalName = changed;
    strcpy_s(changed.nameEn, "Edited");
    PostLanguageSweep(app);
    Check(read() == MMS_OK && name(3,false) == L"眉毛_自定义" && name(3,true) == L"Edited",
          "a same-revision update invalidates only the edited language mirror");
    changed = originalName;
    PostLanguageSweep(app);
    Check(read() == MMS_OK && name(3,true) == L"Custom brows",
          "restored group text keeps its original extended Unicode metadata");
#endif
    SendMessageW(app->MainWindow(), WM_VSCROLL, SB_LINEUP, reinterpret_cast<LPARAM>(scroll));
    current = rows::Current(app);
    Check(current && current->revision && current->revision != scrolledRevision &&
              current->revision != expanded.revision && current->listScroll == 0 &&
              current->rows == expanded.rows,
          "returning to the original model rows does not revive the old revision");
}

#if !MMD_ORIGINAL_PROFILE
#include "pmx_member_selection_checks.inc"

void CheckModelLabelGuards(MMDApp* app, mdl::ModelRecord& model) {
    const auto anchor = app->selectionAnchor;
    const auto active = model.selectedBone;
    const auto panel = model.selectedMorphs[0];
    const int empty = model.boneListRows;
    const int header = Header(model, 4), repeated = MorphRow(model, 3, 1);
    auto* groups = mdl::DisplayGroups(app->SelectedModel());
    const auto unchanged = [&](int expectedRow) {
        const auto& current = app->selectionAnchor;
        return Selected(model, 1) && Unselected(model, 0) && Unselected(model, 2) &&
               !model.displayKeyframesPresent && !model.boneSelection[0] &&
               model.selectedBone == active && model.selectedMorphs[0] == panel &&
               current.mode == 0 && current.model == app->SelectedModel() && current.nameRow == expectedRow &&
               current.timelineRow == anchor.timelineRow && current.timelineCol == anchor.timelineCol &&
               current.timelineFirstFrame == anchor.timelineFirstFrame;
    };
    Check(unchanged(Header(model, 3)) && header > repeated && repeated > 0 && groups[4].flags,
          "the shared expression is selected and anchored before testing stale rows");
    if (header <= repeated || repeated <= 0) return;
    for (WPARAM modifiers : {WPARAM(0), WPARAM(MK_CONTROL), WPARAM(MK_SHIFT), WPARAM(MK_CONTROL | MK_SHIFT)}) {
        Click(app, 40, empty, modifiers);
        Check(unchanged(anchor.nameRow), "an empty model label cannot clear, toggle or extend a selection");
    }
    app->selectionAnchor.nameRow = empty;
    Click(app, 40, 0, MK_SHIFT);
    Check(unchanged(empty), "a Shift range with an empty model anchor is rejected as a whole");
    app->selectionAnchor = anchor;

    // Keep the endpoints valid, but substitute another in-bounds member in
    // the middle. A range must not apply even its first selection change.
    const int stored = model.boneListRowRecord[repeated];
    model.boneListRowRecord[repeated] = -1;
    Click(app, 40, header, MK_SHIFT);
    Click(app, 40, repeated);
    Check(unchanged(anchor.nameRow), "a mismatched row record rejects the whole range and a direct click");
    model.boneListRowRecord[repeated] = stored;

    mdl::SetDisplayRowType(model, header, 2);
    Click(app, 12, header);
    Check(groups[2].flags && groups[4].flags && unchanged(anchor.nameRow),
          "a stale group number cannot fold a different visible group");
    mdl::SetDisplayRowType(model, header, 4);

    auto& member = model.displayFrames[0];
    const auto target = member.targetIndex;
    member.targetIndex = target == 0 ? 2 : 0;
    Click(app, 12, header);
    Click(app, 40, header);
    member.targetIndex = target;
    Check(groups[4].flags && unchanged(anchor.nameRow),
          "an unpublished member replacement retires both group hit paths even with the same row count");
    const auto wasExpanded = groups[2].flags;
    groups[2].flags = 0;
    Click(app, 12, header);
    Click(app, 40, 0, MK_SHIFT);
    groups[2].flags = wasExpanded;
    Check(groups[4].flags && unchanged(anchor.nameRow),
          "an unpublished fold cannot retarget a later group or extend a stale selection");
    PostLanguageSweep(app);
}

template<class Key>
void CheckModelRow(MMDApp* app, int row, Key*& keys, std::size_t capacity,
                   Key* (*create)(std::size_t), void (*destroy)(Key*&)) {
    // The model fixture uses track zero of each family. The root is a
    // selection sentinel outside the interval, with two keys inside it.
    const unsigned first = keys[0].next;
    const unsigned last = first && first < capacity ? keys[first].next : 0;
    const bool valid = row >= 0 && row < 200 && last && last < capacity &&
                       keys[first].frame == 4 && keys[last].frame == 6;
    Check(valid, "model hit fixture has an expanded track with keys at four and six");
    if (!valid) return;
    const auto x = [](int column) { return 106 + 13 * column; };
    const auto window = app->MainWindow();
    const auto start = MAKELPARAM(x(2), RowY(row)), end = MAKELPARAM(x(6), RowY(row));
    auto* original = keys;
    auto* spare = create(capacity);
    // Display records borrow the fixture's per-slot IK and parent arrays.
    // Only the replacement key pool is released below.
    ClearTimelineKeySelection(app);
    std::copy_n(keys, capacity, spare);
    const auto publish = [&] {
        for (auto* pool : {keys, spare}) {
            pool[0].allocated = 1;
            pool[first].frame = 4;
            pool[first].allocated = pool[last].allocated = 0;
        }
        PanelPaint(app);
    };
    const auto unchanged = [&] {
        return keys[0].allocated && !keys[first].allocated && !keys[last].allocated;
    };
    for (bool replace : {true, false}) {
        const auto retire = [&] {
            if (replace) std::swap(keys, spare);
            else keys[first].frame = 5;
        };
        for (WPARAM modifier : {WPARAM(0), WPARAM(MK_CONTROL), WPARAM(MK_SHIFT)}) {
            publish();
            // The stale key is strictly inside the Shift range. Checking
            // only the anchor and endpoint would incorrectly accept it.
            if (modifier == MK_SHIFT) Click(app, x(2), row, MK_CONTROL);
            retire();
            Click(app, x(modifier == MK_SHIFT ? 6 : 4), row, modifier);
            Check(unchanged() && !app->SelectionBoxDragging() && !GetCapture(),
                  replace ? "a stale model click cannot select an identical replacement pool"
                          : "a stale model click cannot follow the slot to another frame");
        }

        publish();
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON | MK_CONTROL, start);
        Check(app->SelectionBoxDragging() && !app->TimelineSelectionChanged() && unchanged(),
              "model marquee begins at an empty cell with the root still marked");
        retire();
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, end);
        Check(unchanged(), "a stale model hit rejects the complete marquee before clearing other marks");
        SendMessageW(window, WM_LBUTTONUP, 0, end);
        Check(unchanged() && !app->SelectionBoxDragging() && !GetCapture(),
              "release cannot apply a retired model marquee");

        publish();
        retire();
        PanelPaint(app);
        Click(app, x(replace ? 4 : 5), row);
        Check(!keys[0].allocated && keys[first].allocated && !keys[last].allocated,
              "a model key repaint admits the new pool and frame");
        Click(app, x(6), row, MK_SHIFT);
        Check(!keys[0].allocated && keys[first].allocated && keys[last].allocated,
              "Shift selects the republished model keys");
        Click(app, x(0), row);
        Check(unchanged(), "a fresh root click replaces both model marks");
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, start);
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, end);
        SendMessageW(window, WM_LBUTTONUP, 0, end);
        Check(!keys[0].allocated && keys[first].allocated && keys[last].allocated,
              "a valid model marquee applies both hits after repaint");
    }
    if (keys != original) std::swap(keys, spare);
    keys[first].frame = 4;
    destroy(spare);
    ClearTimelineKeySelection(app);
    PanelPaint(app);
}

void CheckFoldedMove(MMDApp* app, mdl::ModelRecord& model, int mixed) {
    auto& bone = model.boneKeys[model.boneKeys[0].next];
    auto& morph = model.morphKeys[model.morphKeys[2].next];
    auto& display = model.displayKeys[0].allocated;
    auto service = plugins::CreateTimelineSelectionProvider(*app, [] { return MMS_OK; });
    using Keys = std::vector<MmsSelectionKeyV1>;
    const auto read = [&] {
        MmsTimelineSelectionV1 view{{sizeof(view), 1, 0}, 1};
        const Keys* selected = nullptr;
        Check(service->Read(view, selected) == MMS_OK && selected, "read mixed selection source");
        return view;
    };
    auto source = read();
    MmsUiTimelineCellV1 anchor{{sizeof(anchor), 1, 0}};
    anchor.kind = MMS_UI_TIMELINE_GROUP;
    anchor.flags = MMS_UI_TIMELINE_COLLAPSED;
    anchor.row = mixed;
    anchor.ownerSlot = source.modelSlot;
    anchor.index = 4;
    const Keys pair{{MMS_TIMELINE_BONE, 0, 0, 4, 0}, {MMS_TIMELINE_MORPH, 0, 2, 4, 0}};
    std::unique_ptr<plugins::TimelineSelectionChange> choice;
    const auto prepare = [&](int frame, const Keys& keys, unsigned op = MMS_SELECTION_REPLACE) {
        anchor.frame = frame;
        anchor.column = frame;
        return service->Prepare(source, op, keys, &anchor, choice);
    };
    const auto publish = [&] {
        SetCapture(app->MainWindow());
        const auto result = choice ? choice->Publish() : MMS_E_FAILED;
        Check(ReleaseCapture() && !GetCapture(), "release mixed gesture capture");
        return result;
    };
    Check(prepare(0, pair) == MMS_E_CONFLICT && !choice, "a folded root remains fixed");
    Check(prepare(5, pair) == MMS_E_NOT_FOUND && !choice, "an empty group cell is not a move anchor");
    for (auto key : pair)
        Check(prepare(4, {key}) == MMS_E_CONFLICT && !choice,
              "neither family may be silently dropped from a mixed anchor");
    Check(prepare(6, {{MMS_TIMELINE_BONE, 0, 0, 6, 0}}) == MMS_OK && choice,
          "a repeated bone at a frame without a morph contributes one movable key");
    morph.frame = 6;
    Check(publish() == MMS_E_STALE && display && !bone.allocated && !morph.allocated,
          "an unselected key entering the pressed cell retires the complete publication");
    morph.frame = 4;
    choice.reset();
    Check(prepare(4, pair) == MMS_OK && choice, "prepare both members under a collapsed header");
    SetExpanded(app, model, 4, true);
    Check(publish() == MMS_E_STALE && display && !bone.allocated && !morph.allocated,
          "expansion before capture invalidates the aggregate anchor");
    choice.reset();
    anchor.flags = 0;
    Check(prepare(4, pair) == MMS_E_UNSUPPORTED && !choice, "an expanded header has no movable marker");
    SetExpanded(app, model, 4, false);
    anchor.flags = MMS_UI_TIMELINE_COLLAPSED;
    bone.allocated = 0x41;
    const auto partial = read();
    Check(prepare(4, pair) == MMS_E_STALE && !choice, "a stale selection cannot start a folded move");
    source = partial;
    Check(prepare(4, {pair[1]}, MMS_SELECTION_ADD) == MMS_OK && choice && publish() == MMS_OK &&
          display && bone.allocated == 0x41 && morph.allocated,
          "ADD may complete a mixed anchor while retaining other selected tracks");
    SetExpanded(app, model, 4, true);
    choice.reset();
    Check(display && bone.allocated == 0x41 && !morph.allocated,
          "cancellation after expansion restores the exact marks without looking up the folded row");
    bone.allocated = 0;
    SetExpanded(app, model, 4, false);
    PanelPaint(app);
}

void CheckModelHits(MMDApp* app, unsigned char* raw) {
    auto& model = *mdl::Mdl(raw);
    timeline_scroll::Set(*app, 0);
    SetExpanded(app, model, 2, true);
    std::fill_n(model.boneSelection, model.boneCount, 0);
    model.boneSelection[0] = 1;
    for (int frame : {4, 6}) {
        RegisterSelectedBoneKeys(raw, frame, 0);
        RegisterMorphKeyCurrent(raw, 0, frame);
        RegisterDisplayKeyCurrent(raw, frame);
    }
    PostLanguageSweep(app);
    CheckModelRow(app, 0, model.boneKeys, mdl::BoneKeyCapacity(model),
                  mdl::BoneKeyPoolCreate, mdl::BoneKeyPoolDestroy);
    CheckModelRow(app, MorphRow(model, 2, 0), model.morphKeys, mdl::MorphKeyCapacity(model),
                  mdl::MorphKeyPoolCreate, mdl::MorphKeyPoolDestroy);
    CheckModelRow(app, Header(model, 1), model.displayKeys, mdl::KeyPoolCapacity(model.displayKeys),
                  mdl::KeyPoolCreate<mdl::DisplayKey>, mdl::KeyPoolDestroy<mdl::DisplayKey>);
    RegisterMorphKeyCurrent(raw, 2, 4);
    ClearTimelineKeySelection(app);
    SetExpanded(app, model, 4, false);
    const int mixed = Header(model, 4);
    auto& bone = model.boneKeys[model.boneKeys[0].next];
    auto& morph = model.morphKeys[model.morphKeys[2].next];
    Check(mixed > 0 && bone.frame == 4 && morph.frame == 4, "mixed group shares a non-root frame");
    if (mixed <= 0 || bone.frame != 4 || morph.frame != 4) return;
    model.displayKeys[0].allocated = 1;
    PanelPaint(app);
    CheckFoldedMove(app, model, mixed);
    for (auto* frame : {&bone.frame, &morph.frame}) {
        *frame = 5;
        Click(app, 106 + 13 * 4, mixed);
        Check(model.displayKeys[0].allocated && !bone.allocated && !morph.allocated,
              "a single retired member rejects the entire folded hit before clearing other tracks");
        *frame = 4;
        PanelPaint(app);
    }
    Click(app, 106 + 13 * 4, mixed);
    Check(!model.displayKeys[0].allocated && bone.allocated && morph.allocated,
          "the republished mixed marker selects both families");
    SetExpanded(app, model, 4, true);
    ClearTimelineKeySelection(app);
}

template<class Key>
void CheckFixedRow(MMDApp* app, int row, Key*& keys, const std::int32_t (&hits)[200]) {
    const auto x = [](int column) { return 106 + 13 * column; };
    const auto window = app->MainWindow();
    auto* original = keys;
    keys = mdl::KeyPoolCreate<Key>(3);
    auto* spare = mdl::KeyPoolCreate<Key>(3);
    if (original) std::fill_n(keys, 3, original[0]);
    keys[0].frame = keys[0].previous = 0;
    keys[0].next = 1;
    keys[1].previous = 0;
    keys[1].next = 2;
    keys[2].previous = 1;
    keys[2].next = 0;
    keys[2].frame = 6;
    const auto publish = [&] {
        keys[0].selected = 1;
        keys[1].selected = keys[2].selected = 0;
        keys[1].frame = 4;
        PanelPaint(app);
        Check(hits[0] == 0 && hits[2] == -1 && hits[4] == 1 && hits[6] == 2,
              "fixed row publishes a root, a blank anchor and two direct hits");
    };
    const auto unchanged = [&] {
        return keys[0].selected && !keys[1].selected && !keys[2].selected;
    };
    publish();
    Check(mdl::KeyPoolEnsure(keys, 8), "grow a published fixed track");
    Click(app, x(4), row, MK_CONTROL);
    Check(keys[0].selected && keys[1].selected && !keys[2].selected,
          "growth preserves the fixed track identity and its current hit");

    for (bool replace : {true, false}) {
        // Both changes leave a valid slot at index one. The stale hit must
        // be rejected before even the first mark in a range is changed.
        const auto retire = [&] {
            if (replace) {
                std::copy_n(keys, 3, spare);
                std::swap(keys, spare);
            } else {
                keys[1].frame = 5;
            }
        };
        for (WPARAM modifier : {WPARAM(0), WPARAM(MK_CONTROL), WPARAM(MK_SHIFT)}) {
            publish();
            // Both ends of the Shift range remain in place. The retired
            // hit lies strictly inside the range from column two to six.
            if (modifier == MK_SHIFT) Click(app, x(2), row, MK_CONTROL);
            retire();
            Click(app, x(modifier == MK_SHIFT ? 6 : 4), row, modifier);
            Check(unchanged() && !app->SelectionBoxDragging() && !GetCapture(),
                  replace ? "click cannot select a replacement fixed pool or clear prior marks"
                          : "click cannot select a moved fixed key or clear prior marks");
        }

        publish();
        const auto end = MAKELPARAM(x(6), RowY(row));
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON | MK_CONTROL, MAKELPARAM(x(2), RowY(row)));
        Check(app->SelectionBoxDragging() && !app->TimelineSelectionChanged() && unchanged(),
              "the blank Ctrl press starts a marquee without clearing the root");
        retire();
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, end);
        Check(unchanged(), "a stale fixed hit prevents partial marquee replacement");
        SendMessageW(window, WM_LBUTTONUP, 0, end);
        Check(unchanged() && !app->SelectionBoxDragging() && !GetCapture(),
              "releasing a stale marquee cannot retarget it");

        // Isolate recovery from the release repaint. Only a normal panel
        // paint separates this replacement from the next press.
        publish();
        retire();
        PanelPaint(app);
        const int column = replace ? 4 : 5;
        Check(hits[column] == 1 && (replace || hits[4] == -1), "repaint publishes the current fixed hit");
        Click(app, x(column), row);
        Check(!keys[0].selected && keys[1].selected && !keys[2].selected,
              "a fresh fixed hit replaces the root selection normally");
        Click(app, x(6), row, MK_SHIFT);
        Check(!keys[0].selected && keys[1].selected && keys[2].selected,
              "a valid Shift range includes both refreshed hits");
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x(2), RowY(row)));
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, end);
        SendMessageW(window, WM_LBUTTONUP, 0, end);
        Check(!keys[0].selected && keys[1].selected && keys[2].selected && !GetCapture(),
              "a valid marquee selects both refreshed hits");
    }
    mdl::KeyPoolDestroy(spare);
    mdl::KeyPoolDestroy(keys);
    keys = original;
    PanelPaint(app);
}

void CheckAccessoryRows(MMDApp* app) {
    constexpr int slot = 7;
    Check(!app->AccessorySlot(slot), "accessory test slot is free");
    if (app->AccessorySlot(slot)) return;
    auto first = std::make_unique<mdl::AccessoryRecord>();
    auto other = std::make_unique<mdl::AccessoryRecord>();
    auto& keys = app->AccessoryKeys(slot);
    auto* vacant = keys;
    const auto makeTrack = [] {
        auto* pool = mdl::KeyPoolCreate<mdl::AccessoryKey>(3);
        pool[0].next = 1;
        pool[1].frame = 4;
        pool[1].next = 2;
        pool[2].frame = 6;
        pool[2].previous = 1;
        pool[1].reservedSelection[0] = 0x57;
        return pool;
    };
    app->CameraMode() = 1;
    app->AccessorySlot(slot) = first.get();
    keys = makeTrack();
    app->DisplayObjectListScrollPosition() = 0;
    timeline_scroll::Set(*app, 0);
    PostLanguageSweep(app);
    auto store = plugins::CreateSceneStore(app);
    plugins::SceneClient client;
    MmsTimelineApiV1 api{};
    Check(store->TimelineApi(client, api) == MMS_OK && api.readView, "open accessory timeline");
    const auto read = [&](bool stale) {
        MmsTimelineViewV1 view{{sizeof(view), 1, 0}};
        view.keyCount = 77;
        MmsTimelineKeyV1 rows[32]{};
        rows[0].frame = 777;
        const auto result = api.readView(api.context, &view, rows, 32);
        if (stale) {
            Check(result == MMS_E_STALE && view.keyCount == 77 && rows[0].frame == 777,
                  "a reused accessory row rejects sparse reads without publishing a replacement");
            return;
        }
        unsigned hits = 0;
        if (result == MMS_OK) for (unsigned i = 0; i < view.keyCount; ++i) {
            const auto& key = rows[i];
            if (key.kind == MMS_TIMELINE_ACCESSORY && key.ownerSlot == slot && key.row == 0 &&
                key.slot < 3 && key.frame == keys[key.slot].frame) ++hits;
        }
        Check(result == MMS_OK && hits == 3, "three keys belong to the published accessory row");
    };
    read(false);
    Check(mdl::KeyPoolEnsure(keys, 8), "grow accessory pool without replacing its identity");
    read(false);
    Click(app, 106 + 13 * 4, 4, MK_CONTROL);
    Check(keys[1].selected && keys[1].reservedSelection[0] == 0x57, "Ctrl selects the typed accessory key");
    Click(app, 106 + 13 * 6, 4, MK_SHIFT);
    Check(keys[1].selected && keys[2].selected && !keys[0].selected, "Shift follows the same published row");
    app->AccessorySlot(slot) = other.get();
    read(true);
    app->AccessorySlot(slot) = first.get();
    auto* old = keys;
    keys = makeTrack();
    read(true);
    Click(app, 106 + 13 * 4, 4, MK_CONTROL);
    Check(!keys[1].selected, "a click on the retired row cannot select the replacement key");
    PostLanguageSweep(app);
    read(false);
    keys[1].selected = 0;
    Click(app, 106 + 13 * 4, 4, MK_CONTROL);
    Check(keys[1].selected, "a fresh publication admits the new accessory");
    mdl::KeyPoolDestroy(old);
    mdl::KeyPoolDestroy(keys);
    keys = vacant;
    app->AccessorySlot(slot) = nullptr;
    PostLanguageSweep(app);
}

void CheckAccessoryOrderAndScroll(MMDApp* app) {
    // Deliberately unrelated slot and display orders. All three keys share
    // the same frame and pool index, so neither identifies a row's owner.
    constexpr unsigned slots[]{19, 7, 254};
    for (const auto slot : slots) {
        Check(!app->AccessorySlot(slot), "multi-accessory fixture slot is free");
        if (app->AccessorySlot(slot)) return;
    }
    auto store = plugins::CreateSceneStore(app);
    plugins::SceneClient client;
    MmsTimelineApiV1 api{};
    Check(store->TimelineApi(client, api) == MMS_OK && api.readView, "open multi-accessory timeline");
    const auto scroll = GetDlgItem(app->MainWindow(), panel::kTimelineVScroll);
    Check(scroll != nullptr, "multi-accessory test uses the native timeline scrollbar");
    if (!api.readView || !scroll) return;
    const auto scrollBy = [&](WPARAM code) {
        SendMessageW(app->MainWindow(), WM_VSCROLL, code, reinterpret_cast<LPARAM>(scroll));
    };
    const auto oldSelection = app->state.selectedObjectSlot;
    mdl::AccessoryRecord objects[3]{};
    mdl::AccessoryKey* vacant[3]{};
    app->CameraMode() = 1;
    app->DisplayObjectListScrollPosition() = 0;
    timeline_scroll::Set(*app, 0);
    for (unsigned i = 0; i < 3; ++i) {
        objects[i].order = static_cast<std::uint8_t>(i);
        objects[i].parentModel = -1;
        objects[i].name[0] = static_cast<char>('A' + i);
        app->AccessorySlot(slots[i]) = &objects[i];
        auto& keys = app->AccessoryKeys(slots[i]);
        vacant[i] = keys;
        keys = mdl::KeyPoolCreate<mdl::AccessoryKey>(2);
        keys[0].next = 1;
        keys[1].frame = 4;
    }
    const auto onlyKey = [&](unsigned index) {
        for (unsigned i = 0; i < 3; ++i) {
            const auto* keys = app->AccessoryKeys(slots[i]);
            if (keys[0].selected || bool(keys[1].selected) != (i == index)) return false;
        }
        return true;
    };
    const auto checkRows = [&](int offset, std::initializer_list<unsigned> owners) {
        const auto* published = rows::Current(app);
        MmsTimelineViewV1 view{{sizeof(view), 1, 0}};
        MmsTimelineKeyV1 keys[32]{};
        const auto result = api.readView(api.context, &view, keys, 32);
        Check(published && published->listScroll == offset && result == MMS_OK &&
                  view.listScroll == offset && view.keyCount <= 32,
              "published and sparse accessory views agree on the clamped scroll position");
        if (!published || result != MMS_OK || view.keyCount > 32) return;
        unsigned count = 0;
        for (unsigned i = 0; i < view.keyCount; ++i) {
            const auto& key = keys[i];
            if (key.kind != MMS_TIMELINE_ACCESSORY) continue;
            ++count;
            Check(key.row < owners.size() && key.ownerSlot == owners.begin()[key.row] &&
                      key.slot < 2 && key.frame == 4 * key.slot,
                  "sparse accessory keys use the current visible line and stable slot");
        }
        Check(count == 2 * owners.size(), "only current visible accessory tracks contribute keys");
        unsigned line = 0;
        for (const auto owner : owners) {
            Check(PublishedRow(*published, 4 + line, {rows::Accessory, owner}) &&
                      app->state.jointLineMap[line] == int(owner) && app->state.rowHitAcc[4 * 200 + line] == 1,
                  "native and plugin accessory rows share the published display order");
            ++line;
        }
        Check(PublishedRow(*published, 4 + line, {}) && app->state.jointLineMap[line] == -1,
              "no obsolete accessory remains below the visible rows");
    };

    constexpr int x = 106 + 13 * 4;
    app->AccessoryKeys(slots[2])[1].selected = 1;
    PostLanguageSweep(app);
    checkRows(0, {slots[0], slots[1], slots[2]});
    const auto cursor = app->AccessoryTrackCursor(254);
    const auto active = app->AccessoryTrackActive(254);
    const auto enabled = app->state.playbackEnabledSnapshot[0];
    app->state.playbackEnabledSnapshot[0] = 0x63;
    app->AccessoryTrackCursor(254) = 1;
    app->AccessoryTrackActive(254) = 1;
    MmsAccessoryTracksV1 list{{sizeof(list), 1, 0}};
    MmsAccessoryTrackV1 tracks[3]{};
    Check(api.readAccessoryTracks && api.readAccessoryTracks(api.context, &list, tracks, 3) == MMS_OK &&
              list.count == 3 && list.listScroll == 0 && tracks[2].ownerSlot == 254 &&
              tracks[2].cursor == 1 && tracks[2].flags == MMS_TIMELINE_ACCESSORY_ACTIVE &&
              app->state.playbackEnabledSnapshot[0] == 0x63, "highest playback slot is independent of UI state");
    const auto firstOwner = tracks[0].object;
    app->AccessoryTrackCursor(254) = cursor;
    app->AccessoryTrackActive(254) = active;
    app->state.playbackEnabledSnapshot[0] = enabled;
    std::swap(objects[0].order, objects[1].order);
    MmsTimelineViewV1 stale{{sizeof(stale), 1, 0}};
    MmsTimelineKeyV1 untouched[32]{};
    stale.keyCount = 77;
    untouched[0].frame = 777;
    Check(api.readView(api.context, &stale, untouched, 32) == MMS_E_STALE &&
              stale.keyCount == 77 && untouched[0].frame == 777,
          "an order-only change retires sparse accessory rows before repaint");
    Click(app, x, 4);
    Check(onlyKey(2) && !app->SelectionBoxDragging() && !GetCapture(),
          "an old accessory hit cannot change selection or start a drag after reorder");
    PostLanguageSweep(app);
    checkRows(0, {slots[1], slots[0], slots[2]});
    Check(api.readAccessoryTracks && api.readAccessoryTracks(api.context, &list, tracks, 3) == MMS_OK &&
              tracks[1].ownerSlot == slots[0] && tracks[1].order == 1 && firstOwner.generation &&
              !std::memcmp(&tracks[1].object, &firstOwner, sizeof(firstOwner)),
          "accessory row reordering retains the public stable identity");
    Click(app, x, 4);
    Check(onlyKey(1), "a refreshed accessory hit addresses B in its new position");

    std::swap(objects[0].order, objects[1].order);
    PostLanguageSweep(app);
    Click(app, x, 5);
    scrollBy(SB_LINEDOWN);
    checkRows(1, {slots[1], slots[2]});
    Click(app, x, 4, MK_SHIFT);
    Check(onlyKey(1), "Shift on B after scrolling cannot include C at the old anchor row");
    timeline_scroll::Set(*app, 1);
    PanelPaint(app);
    Click(app, x - 13, 5, MK_SHIFT);
    Check(!app->AccessoryKeys(slots[0])[1].selected && app->AccessoryKeys(slots[1])[1].selected &&
              app->AccessoryKeys(slots[2])[1].selected,
          "a second Shift range still starts at the original frame and remapped owner");
    timeline_scroll::Set(*app, 0);
    PanelPaint(app);
    scrollBy(SB_LINEUP);
    Click(app, 40, 5);
    const auto globals = [&] {
        unsigned mask = 0;
        for (unsigned i = 0; i < rows::FixedRows; ++i)
            if (app->GlobalTrackSelected(static_cast<GlobalTimelineTrack>(i))) mask |= 1u << i;
        return mask;
    };
    const auto anchor = app->selectionAnchor;
    const auto stillB = [&](int nameRow) {
        const auto& current = app->selectionAnchor;
        return !globals() && !objects[0].rowSelected && objects[1].rowSelected &&
               !objects[2].rowSelected && app->PanelRowFlags()[5] && app->SelectedAccessorySlot() == slots[1] &&
               current.mode == 1 && !current.model && current.nameRow == nameRow &&
               current.timelineRow == anchor.timelineRow && current.timelineCol == anchor.timelineCol &&
               current.timelineFirstFrame == anchor.timelineFirstFrame;
    };
    Check(stillB(5), "name click anchors B");
    for (WPARAM modifiers : {WPARAM(0), WPARAM(MK_CONTROL), WPARAM(MK_SHIFT), WPARAM(MK_CONTROL | MK_SHIFT)}) {
        Click(app, 40, 7, modifiers);
        Check(stillB(5), "empty accessory labels cannot clear, toggle or extend the selection");
    }
    app->selectionAnchor.nameRow = 7;
    Click(app, 40, 1, MK_SHIFT);
    Check(stillB(7), "a Shift range with an empty anchor leaves every mark and anchor intact");
    app->selectionAnchor = anchor;
    std::swap(objects[0].order, objects[1].order);
    Click(app, 40, 4);
    Click(app, 40, 1, MK_SHIFT);
    Check(stillB(5), "an unpublished reorder invalidates both label hits and the accessory end of a Shift range");
    std::swap(objects[0].order, objects[1].order);
    scrollBy(SB_LINEDOWN);
    Check(app->selectionAnchor.nameRow == 4 && app->PanelRowFlags()[4] && !app->PanelRowFlags()[5],
          "scrolling remaps the name anchor and highlight to B's current row");
    Click(app, 40, 4, MK_SHIFT);
    Check(!objects[0].rowSelected && objects[1].rowSelected && !objects[2].rowSelected,
          "Shift on the scrolled B label does not select the replacement label C");
    Check(api.readAccessoryTracks && api.readAccessoryTracks(api.context, &list, tracks, 3) == MMS_OK &&
              list.count == 3 && list.selectedSlot == slots[1] && list.listScroll == 1 &&
              tracks[1].flags == MMS_TIMELINE_ACCESSORY_SELECTED,
          "the active accessory slot and selected row survive scrolling independently of key marks");

    Click(app, 40, 1, MK_CONTROL);
    Click(app, 40, 3, MK_CONTROL | MK_SHIFT);
    Check(globals() == 0x0e && !objects[0].rowSelected && objects[1].rowSelected &&
              !objects[2].rowSelected && app->selectionAnchor.nameRow == 1,
          "Ctrl+Shift adds a fixed range without clearing the accessory or moving the anchor");
    Click(app, 40, 5, MK_SHIFT);
    Check(globals() == 0x0e && !objects[0].rowSelected && objects[1].rowSelected &&
              objects[2].rowSelected && app->SelectedAccessorySlot() == slots[1] &&
              app->selectionAnchor.nameRow == 1,
          "Shift selects the visible range through C without activating it or including offscreen A");
    Click(app, 40, 4);
    scrollBy(SB_LINEDOWN);
    checkRows(2, {slots[2]});
    Check(app->selectionAnchor.nameRow == -1 && objects[1].rowSelected && !app->PanelRowFlags()[4],
          "B keeps its mark when it scrolls out but C does not inherit its anchor or highlight");
    Click(app, 40, 1, MK_SHIFT);
    Check(globals() == 2 && !objects[1].rowSelected && !objects[2].rowSelected &&
              app->selectionAnchor.nameRow == 1 && app->SelectedAccessorySlot() == slots[1],
          "Shift with no visible anchor starts a new selection and preserves the active accessory");

    // The first click in a new mode can be in either column.
    app->selectionAnchor.mode = 0;
    app->selectionAnchor.model = app->SelectedModel();
    Click(app, x, 4);
    Check(app->selectionAnchor.timelineRow == 4 && app->selectionAnchor.nameRow == -1,
          "a global grid click drops a name anchor from model mode");
    Click(app, 40, 4, MK_SHIFT);
    Check(!globals() && !objects[1].rowSelected && objects[2].rowSelected &&
              app->selectionAnchor.nameRow == 4 && app->SelectedAccessorySlot() == slots[2],
          "the next Shift click targets C alone without reviving the model range");
    app->selectionAnchor.mode = 0;
    app->selectionAnchor.model = app->SelectedModel();
    Click(app, 40, 4);
    Check(app->selectionAnchor.nameRow == 4 && app->selectionAnchor.timelineRow == -1 &&
              app->selectionAnchor.timelineCol == -1,
          "a global name click drops a grid anchor from model mode");
    app->state.selectedObjectSlot = oldSelection;
    for (int i = 2; i >= 0; --i) {
        app->AccessorySlot(slots[i]) = nullptr;
        auto& keys = app->AccessoryKeys(slots[i]);
        mdl::KeyPoolDestroy(keys);
        keys = vacant[i];
        PostLanguageSweep(app);
        if (i == 2) checkRows(1, {slots[1]});
        if (i == 1) checkRows(0, {slots[0]});
        if (!i) checkRows(0, {});
    }
    scrollBy(SB_LINEDOWN);
    Check(app->DisplayObjectListScrollPosition() == 0, "scrolling an empty accessory list stays at zero");
    checkRows(0, {});
    Check(api.readAccessoryTracks && api.readAccessoryTracks(api.context, &list, nullptr, 0) == MMS_OK &&
              !list.count && !list.listScroll && list.selectedSlot == UINT32_MAX,
          "an empty list has no selected accessory");
    app->DisplayObjectListScrollPosition() = 0;
    PostLanguageSweep(app);
}

void CheckRepeatedBone(MMDApp* app, unsigned char* raw) {
    auto& model = *mdl::Mdl(raw);
    timeline_scroll::Set(*app, 0);
    SetExpanded(app, model, 4, true);
    ClearTimelineKeySelection(app);
    PostLanguageSweep(app);
    const int child = Child(model, 4, 0);
    const auto* published = rows::Current(app);
    Check(model.displayRootBone == 0 && child > 0 && published &&
              PublishedRow(*published, child + 1, {rows::Bone, 0, 0}),
          "the pinned root and two mixed group rows represent bone zero");
    if (child <= 0 || child + 1 >= 200) return;
    auto store = plugins::CreateSceneStore(app);
    plugins::SceneClient client;
    MmsTimelineApiV1 api{};
    Check(store->TimelineApi(client, api) == MMS_OK && api.readView && api.readModelTracks,
          "open both the sparse and logical timeline readers");
    if (!api.readView || !api.readModelTracks) return;
    {
        // Damage a link only while making synchronous reader calls. Metadata
        // and structure must not depend on validation of the key chains.
        MmsModelTracksV1 info{{sizeof(info), 1, 0}};
        MmsModelTrackV1 tracks[16]{};
        MmsModelTimelineKeyV1 key{1, 2, 3, 4, 5};
        const auto ready = app->WindowLayoutReady();
        app->WindowLayoutReady() = 0;
        const auto detached = api.readModelTracks(api.context, &info, tracks, 16, nullptr, 0);
        app->WindowLayoutReady() = ready;
        Check(detached == MMS_OK && !info.rowsRevision && info.count == 11 &&
                  tracks[4].kind == MMS_TIMELINE_GROUP && tracks[4].group == 4,
              "model structure remains readable without granting an unpublished UI binding");
        const auto next = model.boneKeys[0].next;
        model.boneKeys[0].next = UINT32_MAX;
        const auto metadata = api.readModelTracks(api.context, &info, nullptr, 0, nullptr, 0);
        const auto meta = info;
        const auto structure = api.readModelTracks(api.context, &info, tracks, 16, nullptr, 0);
        const auto snapshot = info;
        const auto complete = api.readModelTracks(api.context, &info, nullptr, 0, &key, 1);
        model.boneKeys[0].next = next;
        Check(metadata == MMS_OK && meta.count == 11 && !meta.view.keyCount &&
                  structure == MMS_OK && snapshot.count == 11 && !snapshot.view.keyCount &&
                  tracks[10].kind == MMS_TIMELINE_BONE && tracks[10].index == 0 &&
                  complete == MMS_E_FAILED && info.count == snapshot.count && info.view.keyCount == 0 &&
                  key.kind == 1 && key.index == 2 && key.slot == 3 && key.frame == 4 && key.flags == 5,
              "model metadata and links skip invalid key pools, a full read rejects them atomically");
    }
    const auto checkRows = [&](int second, bool collapsed, bool selected) {
        Check(second > 0 && app->state.rowHitBone[0] == -10 &&
              app->state.rowHitBone[second] == (collapsed ? (selected ? -1 : -2) : -10) &&
              (collapsed || app->state.rowHitBone[second + 1] == -10) &&
              bool(model.boneKeys[0].allocated) == selected,
              "all native hits reflect the shared root key and the mixed group's expansion");
        MmsTimelineViewV1 view{{sizeof(view), 1, 0}};
        MmsTimelineKeyV1 keys[32]{};
        const auto status = api.readView(api.context, &view, keys, 32);
        Check(status == MMS_OK && view.modelSlot == 0 && view.keyCount <= 32, "read the current PMX timeline");
        if (status != MMS_OK || view.keyCount > 32) return;
        unsigned fixedHits = 0, mixedHits = 0, duplicateHits = 0;
        for (unsigned i = 0; i < view.keyCount; ++i) {
            const auto& k = keys[i];
            if (k.kind != MMS_TIMELINE_BONE || k.slot != 0) continue;
            const auto flags = (fixedHits + mixedHits ? MMS_TIMELINE_REPEAT : 0u) |
                (collapsed && k.row == unsigned(second) ? MMS_TIMELINE_COLLAPSED : 0u) |
                (selected ? MMS_TIMELINE_SELECTED : 0u);
            Check(k.frame == 0 && k.ownerSlot == 0 && k.flags == flags &&
                  (k.row == 0 || k.row == unsigned(second) || (!collapsed && k.row == unsigned(second + 1))),
                  "sparse bone occurrence has the right flags and owner");
            fixedHits += k.row == 0;
            mixedHits += k.row == unsigned(second);
            duplicateHits += k.row == unsigned(second + 1);
        }
        Check(fixedHits == 1 && mixedHits == 1 && duplicateHits == (collapsed ? 0u : 1u),
              "two expanded references share a slot and contribute only one hit when folded");
        MmsModelTracksV1 sample{{sizeof(sample), 1, 0}};
        MmsModelTrackV1 tracks[16]{};
        MmsModelTimelineKeyV1 logical[32]{};
        const auto result = api.readModelTracks(api.context, &sample, tracks, 16, logical, 32);
        const auto* grid = rows::Current(app);
        Check(result == MMS_OK && grid && sample.rowsRevision == grid->revision &&
                  sample.groupCount == 5 && sample.count == 11 && sample.view.keyCount <= 32,
              "capture all mixed display groups and their current row revision");
        if (result != MMS_OK || sample.view.keyCount > 32) return;
        const unsigned folded = collapsed ? MMS_TIMELINE_COLLAPSED : 0;
        const unsigned header = unsigned(Header(model, 4));
        const auto link = [&](unsigned pos, unsigned kind, unsigned index, unsigned group, unsigned row, unsigned flags) {
            const auto& t = tracks[pos];
            return t.kind == kind && t.index == index && t.group == group && t.row == row && t.flags == flags;
        };
        Check(link(0, MMS_TIMELINE_BONE, 0, 0, 0, 0) &&
                  link(4, MMS_TIMELINE_GROUP, 4, 4, header, folded) &&
                  link(8, MMS_TIMELINE_MORPH, 2, 4, collapsed ? header : unsigned(second - 1), folded) &&
                  link(9, MMS_TIMELINE_BONE, 0, 4, unsigned(second), folded) &&
                  link(10, MMS_TIMELINE_BONE, 0, 4, collapsed ? header : unsigned(second + 1), folded),
              "a mixed PMX group exposes the morph and both bone references even when folded");
        Check(tracks[6].kind == MMS_TIMELINE_MORPH && tracks[6].index == 1 && tracks[6].group == 2 &&
                  tracks[7].kind == MMS_TIMELINE_MORPH && tracks[7].index == 1 && tracks[7].group == 3,
              "the same expression retains both source groups");
        for (const auto kind : {MMS_TIMELINE_BONE, MMS_TIMELINE_MORPH}) {
            const auto index = kind == MMS_TIMELINE_BONE ? 0u : 1u;
            const auto first = std::find_if(logical, logical + sample.view.keyCount, [&](const auto& k) {
                return k.kind == kind && k.index == index && k.frame == 0;
            });
            Check(first != logical + sample.view.keyCount && first->slot == index &&
                      (kind != MMS_TIMELINE_BONE || first->flags == (selected ? MMS_TIMELINE_SELECTED : 0u)) &&
                      std::none_of(first + 1, logical + sample.view.keyCount, [&](const auto& k) {
                          return k.kind == kind && k.index == index && k.frame == 0;
                      }), "every repeated business track has one logical root key");
        }
    };
    checkRows(child, false, false);
    Click(app, 106, 0);
    checkRows(child, false, true);
    Click(app, 106, child, MK_CONTROL);
    checkRows(child, false, false);
    // Start on the empty next frame. Drag back across column zero in a
    // single row so a second occurrence outside the box cannot clear it.
    const auto marquee = [&](int row) {
        const auto window = app->MainWindow();
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(119, RowY(row)));
        SendMessageW(window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(101, RowY(row)));
        Check(app->SelectionBoxDragging() && model.boneKeys[0].allocated,
              "a one-row native marquee selects the shared bone before release");
        SendMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(101, RowY(row)));
    };
    marquee(child);
    SetExpanded(app, model, 4, false);
    const int mixed = Header(model, 4);
    checkRows(mixed, true, true);
    if (mixed <= 0) return;
    {
        // A member change can leave all 200 displayed row descriptors equal.
        MmsModelTracksV1 info{{sizeof(info), 1, 0}};
        MmsModelTrackV1 tracks[16]{};
        Check(api.readModelTracks(api.context, &info, tracks, 16, nullptr, 0) == MMS_OK &&
                  info.rowsRevision && tracks[8].index == 2 && tracks[8].row == unsigned(mixed),
              "record the first folded structure");
        const auto before = info.rowsRevision;
        auto& member = model.displayFrames[3];
        const auto original = member.targetIndex;
        member.targetIndex = 0;
        Check(api.readModelTracks(api.context, &info, tracks, 16, nullptr, 0) == MMS_E_STALE &&
                  info.rowsRevision == before && tracks[8].index == 2,
              "rows cannot mix the old publication and a replacement folded member");
        PostLanguageSweep(app);
        Check(api.readModelTracks(api.context, &info, tracks, 16, nullptr, 0) == MMS_OK &&
                  info.rowsRevision != before && tracks[8].row == unsigned(mixed) && tracks[8].index == 0,
              "publishing a different member retires a same-size folded mapping");
        const auto changed = info.rowsRevision;
        member.targetIndex = original;
        PostLanguageSweep(app);
        Check(api.readModelTracks(api.context, &info, tracks, 16, nullptr, 0) == MMS_OK &&
                  info.rowsRevision != before && info.rowsRevision != changed && tracks[8].index == 2,
              "restoring the member never revives the old binding");
    }
    const auto pressMixed = [&](unsigned drag, bool bone, bool morph, const char* label) {
        const auto window = app->MainWindow();
        const auto point = MAKELPARAM(106, RowY(mixed));
        SendMessageW(window, WM_LBUTTONDOWN, MK_LBUTTON, point);
        MmsTimelineViewV1 view{{sizeof(view), 1, 0}};
        Check(api.readView(api.context, &view, nullptr, 0) == MMS_OK &&
              view.flags == (MMS_TIMELINE_MARQUEE | drag) &&
              bool(model.boneKeys[0].allocated) == bone && bool(model.morphKeys[2].allocated) == morph &&
              app->state.rowHitBone[mixed] == (bone ? -1 : -2) &&
              app->state.rowHitMorph[mixed] == (morph ? -1 : -2), label);
        SendMessageW(window, WM_LBUTTONUP, 0, point);
    };
    pressMixed(MMS_TIMELINE_DRAG_EXISTING, true, false, "a selected bone keeps a mixed press on the existing set");
    Click(app, 106, 0, MK_CONTROL);
    checkRows(mixed, true, false);
    ClearTimelineKeySelection(app);
    PostLanguageSweep(app);
    Check(app->state.rowHitMorph[mixed] == -2, "neither track in the folded cell is selected");
    pressMixed(MMS_TIMELINE_DRAG_NEW, true, true, "first mixed press remains new through the selection repaint");
    pressMixed(MMS_TIMELINE_DRAG_EXISTING, true, true, "a second mixed press uses the existing set");
    Click(app, 106, 0, MK_CONTROL);
    pressMixed(MMS_TIMELINE_DRAG_EXISTING, false, true, "a selected morph keeps a mixed press on the existing set");
    Click(app, 106, mixed, MK_CONTROL);
    Check(!model.boneKeys[0].allocated && !model.morphKeys[2].allocated,
          "Ctrl removes the partially selected aggregate once");
    marquee(mixed);
    checkRows(mixed, true, true);
    SetExpanded(app, model, 4, true);
    checkRows(child, false, true);
    Check(negative_frames::RegisterBone(raw, 0, -6), "register one shared negative bone key");
    negative_frames::SelectBox(app, -6, -5, child, child + 1, true, false);
    Check(negative_frames::CellSelected(app, -6, 0) && negative_frames::CellSelected(app, -6, child),
          "a negative key selected in the mixed row is also selected in the fixed row");
    SetExpanded(app, model, 4, false);
    Check(negative_frames::CellSelected(app, -6, mixed) &&
          negative_frames::SelectCell(app, -6, mixed, true) && !negative_frames::CellSelected(app, -6, 0),
          "the collapsed group toggles the shared negative key once");
    negative_frames::SelectBox(app, -6, -5, 0, 1, true, false);
    Check(negative_frames::CellSelected(app, -6, mixed), "the fixed row selects the same collapsed negative key");
    timeline_scroll::Set(*app, -6);
    MmsModelTracksV1 signedView{{sizeof(signedView), 1, 0}};
    MmsModelTimelineKeyV1 signedKeys[32]{};
    Check(api.readModelTracks(api.context, &signedView, nullptr, 0, signedKeys, 32) == MMS_OK &&
              signedView.view.firstFrame == -6 && signedView.count == 11 && signedView.view.keyCount <= 32 &&
              std::count_if(signedKeys, signedKeys + signedView.view.keyCount, [](const auto& k) {
                  return k.kind == MMS_TIMELINE_BONE && !k.index && k.frame == -6 &&
                         k.slot == UINT32_MAX && k.flags == MMS_TIMELINE_SELECTED;
              }) == 1 && std::count_if(signedKeys, signedKeys + signedView.view.keyCount, [](const auto& k) {
                  return k.kind == MMS_TIMELINE_MORPH && k.index == 1 && k.frame == -4 && k.slot == UINT32_MAX;
              }) == 1, "the keys-only projection includes each repeated negative bone and morph exactly once");
    timeline_scroll::Set(*app, 0);
    SetExpanded(app, model, 4, true);
}
#endif

void Exercise(MMDApp* app, unsigned char* raw) {
    auto& model = *mdl::Mdl(raw);
    auto* groups = mdl::DisplayGroups(raw);
    Check(mdl::DisplayGroupCount(model) == 5 && mdl::FacialFrameCount(model) == 4,
          "loader retains standard and custom display groups and repeated references");
    Check(text_encoding::DisplayGroupName(groups[3], false) == L"眉毛_自定义" &&
              text_encoding::DisplayGroupName(groups[4], true) == L"Mixed group",
          "custom group captions retain native Unicode and English names");
    model.boneListPos = 0;
    PostLanguageSweep(app);
    Check(Header(model, 2) >= 0 && Header(model, 3) >= 0 && Header(model, 4) >= 0,
          "all standard and custom group headers appear in the production row table");
    for (unsigned group : {2u, 3u, 4u}) SetExpanded(app, model, group, false);
    const auto* closed = rows::Current(app);
    const auto closedRevision = closed ? closed->revision : 0;
    Check(closedRevision != 0, "the collapsed model row map is published");
    for (unsigned group : {2u, 3u, 4u})
        Check(closed && PublishedRow(*closed, Header(model, group), {rows::Group, 0, group, rows::Collapsed}),
              "a collapsed aggregate identifies its own group and no child track");
    Check(MorphRow(model, 2, 0) < 0 && MorphRow(model, 3, 1) < 0 && MorphRow(model, 4, 2) < 0,
          "collapsed groups hide their child labels");
    SetExpanded(app, model, 3, true);
    Check(MorphRow(model, 3, 1) >= 0 && MorphRow(model, 3, 0) < 0 && MorphRow(model, 3, 2) < 0,
          "custom morph-only group expands only its own expression");
    SetExpanded(app, model, 2, true);
    SetExpanded(app, model, 4, true);
    Check(MorphRow(model, 2, 0) >= 0 && MorphRow(model, 2, 1) >= 0 && MorphRow(model, 2, 2) < 0,
          "fixed Facial group lists only expressions assigned to it");
    Check(MorphRow(model, 4, 2) >= 0 && Child(model, 4, 0) >= 0,
          "mixed custom group expands both its bone and its expression");
    CheckExpandedRows(app, model, closedRevision);

    Click(app, 40, Header(model, 3));
    Check(Selected(model, 1) && Unselected(model, 0) && Unselected(model, 2) && !model.boneSelection[0],
          "custom group selection affects only its referenced expression");
#if !MMD_ORIGINAL_PROFILE
    CheckModelLabelGuards(app, model);
#endif
    Click(app, 40, Header(model, 4));
    Check(Selected(model, 2) && Unselected(model, 0) && Unselected(model, 1) && model.boneSelection[0],
          "mixed group selection selects its bone and expression together");
#if !MMD_ORIGINAL_PROFILE
    Click(app, 40, Header(model, 4), MK_CONTROL);
    Check(!model.boneSelection[0] && Unselected(model, 2), "Ctrl clears a repeated group target only once");
    Click(app, 40, Header(model, 4), MK_CONTROL);
    Check(model.boneSelection[0] && Selected(model, 2), "Ctrl restores a repeated group target only once");
#endif
    Click(app, 40, Header(model, 2));
    Check(Selected(model, 0) && Selected(model, 1) && Unselected(model, 2) && !model.boneSelection[0],
          "fixed Facial header selection excludes expressions in other groups");

    const HWND combo = GetDlgItem(app->MainWindow(), panel::kMorphCombo0);
#if !MMD_ORIGINAL_PROFILE
    const HWND slider = GetDlgItem(app->MainWindow(), panel::kMorphSlider0);
    const HWND edit = GetDlgItem(app->MainWindow(), panel::kMorphEdit0);
    const auto checkWeight = [&](int tick, const wchar_t* expected, const char* label) {
        wchar_t text[32]{};
        GetWindowTextW(edit, text, 32);
        Check(model.selectedMorphs[0] == 1 && !std::wcscmp(text, expected) &&
                  SendMessageW(slider, TBM_GETPOS, 0, 0) == tick, label);
    };
    model.morphs[1].value = 0.53f;
    Click(app, 40, MorphRow(model, 3, 1));
    checkWeight(53, L"0.5300", "repeated morph row recovers the authored hundredth");
    const LRESULT shared = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    Click(app, 40, MorphRow(model, 2, 0));
    SendMessageW(combo, CB_SETCURSEL, shared, 0);
    SendMessageW(app->MainWindow(), WM_COMMAND, MAKEWPARAM(panel::kMorphCombo0, CBN_SELCHANGE),
                 reinterpret_cast<LPARAM>(combo));
    checkWeight(53, L"0.5300", "combo selection agrees with the shared morph row");
    SendMessageW(app->MainWindow(), WM_COMMAND, MAKEWPARAM(507, BN_CLICKED), 0);
    Check(model.selectedMorphs[0] == 0, "previous morph changes the active target");
    SendMessageW(app->MainWindow(), WM_COMMAND, MAKEWPARAM(508, BN_CLICKED), 0);
    checkWeight(53, L"0.5300", "next morph restores the same thumb and readout");
    model.morphs[1].value = 0.29f;
    SyncModelEditControls(raw);
    checkWeight(29, L"0.2900", "frame refresh preserves authored ticks");
    model.morphs[1].value = 0.57f;
    MorphPanelRefresh(raw);
    checkWeight(57, L"0.5700", "panel refresh preserves authored ticks");
    model.morphs[1].value = 0.539f;
    SyncModelEditControls(raw);
    checkWeight(53, L"0.5390", "frame refresh never rounds an in-between weight up");
#endif
    model.morphs[1].value = 0.37f;
    Click(app, 40, MorphRow(model, 3, 1));
    const LRESULT selection = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    Check(model.selectedMorphs[0] == 1 && selection != CB_ERR &&
              SendMessageW(combo, CB_GETITEMDATA, selection, 0) == 1,
          "custom expression click synchronizes the ordinary facial selector");
    Check(SendMessageW(GetDlgItem(app->MainWindow(), panel::kMorphSlider0), TBM_GETPOS, 0, 0) == 37,
          "custom expression click synchronizes the ordinary weight slider");
    Check(Selected(model, 1), "selecting a repeated expression updates every displayed reference");
#if !MMD_ORIGINAL_PROFILE
    const auto scrollList = [&](unsigned code) {
        const HWND bar = GetDlgItem(app->MainWindow(), panel::kTimelineVScroll);
        SendMessageW(app->MainWindow(), WM_VSCROLL, code, reinterpret_cast<LPARAM>(bar));
    };
    const int savedRow = MorphRow(model, 3, 1);
    const int rangeEnd = MorphRow(model, 2, 0);
    scrollList(SB_LINEDOWN);
    scrollList(SB_LINEDOWN);
    Check(model.boneListPos == 2 && app->selectionAnchor.nameRow == savedRow - 2 &&
              app->selectionAnchor.nameRow == MorphRow(model, 3, 1),
          "vertical scroll keeps Shift on the chosen occurrence of a repeated morph");
    // The first expression is still visible even though its header has
    // scrolled off the top. Child() requires a visible header.
    const auto* scrolled = rows::Current(app);
    Check(scrolled && PublishedRow(*scrolled, rangeEnd - 2, {rows::Morph, scrolled->modelSlot, 0}),
          "the Shift endpoint remains visible without its group header");
    Click(app, 40, rangeEnd - 2, MK_SHIFT);
    Check(Selected(model, 0) && Selected(model, 1) && Unselected(model, 2) && !model.boneSelection[0],
          "Shift extends the row range across both references to the shared morph");
    scrollList(SB_LINEUP);
    scrollList(SB_LINEUP);
    Check(app->selectionAnchor.nameRow == savedRow, "the same anchor survives the return scroll");
#endif
    Click(app, 40, MorphRow(model, 2, 1), toggleModifier);
    Check(Unselected(model, 1), "the toggle modifier deselects the same expression through another group");
#if !MMD_ORIGINAL_PROFILE
    Check(Selected(model, 0), "Ctrl toggles only the addressed expression in the range");
#endif

    constexpr unsigned keyFrame = 8;
    RegisterMorphKeyCurrent(raw, 1, keyFrame);
    const unsigned key = model.morphKeys[1].next;
    Check(key != 0 && model.morphKeys[key].frame == keyFrame,
          "custom expression uses the model's original registered morph track");
    if (key == 0 || model.morphKeys[key].frame != keyFrame) return;
    for (std::size_t i = 0; i < mdl::MorphKeyCapacity(model); ++i) model.morphKeys[i].allocated = 0;
    app->state.timelineStartFrame = 0;
    PostLanguageSweep(app);
    const int original = MorphRow(model, 2, 1), repeated = MorphRow(model, 3, 1);
    Check(original >= 0 && repeated >= 0 &&
              app->state.rowHitMorph[200 * keyFrame + original] == static_cast<int>(key) &&
              app->state.rowHitMorph[200 * keyFrame + repeated] == static_cast<int>(key),
          "both expanded references map to the same original keyframe record");
    Click(app, 100 + 13 * keyFrame + 6, repeated);
    Check(model.morphKeys[key].allocated != 0, "custom-group keyframe click selects the original record");
#if !MMD_ORIGINAL_PROFILE
    timeline_scroll::Set(*app, 2);
    PostLanguageSweep(app);
    Click(app, 100 + 13 * (keyFrame - 1) + 6, repeated, MK_SHIFT);
    Check(model.morphKeys[key].allocated && !model.morphKeys[1].allocated,
          "after a horizontal scroll the model Shift range still starts at frame eight");
    timeline_scroll::Set(*app, 0);
    PostLanguageSweep(app);
    Click(app, 100 + 6, original, MK_SHIFT);
    Check(model.morphKeys[1].allocated && model.morphKeys[key].allocated,
          "Shift extends the shared key selection from the repeated row to frame zero");
#endif
    Click(app, 100 + 13 * keyFrame + 6, original, toggleModifier);
    Check(model.morphKeys[key].allocated == 0, "another reference toggles the same keyframe selection");
#if !MMD_ORIGINAL_PROFILE
    Check(model.morphKeys[1].allocated != 0, "Ctrl preserves the other frame of the selected range");
#endif
    SetExpanded(app, model, 3, false);
    const int collapsed = Header(model, 3);
    Check(collapsed >= 0 && app->state.rowHitMorph[200 * keyFrame + collapsed] == -2,
          "collapsed custom group retains a selectable aggregate keyframe cell");
#if !MMD_ORIGINAL_PROFILE
    Click(app, 100 + 13 * keyFrame + 6, collapsed, MK_CONTROL);
    Check(model.morphKeys[key].allocated && model.morphKeys[1].allocated,
          "Ctrl adds a collapsed cell without clearing the other frame");
    Click(app, 100 + 13 * keyFrame + 6, collapsed, MK_CONTROL);
    Check(!model.morphKeys[key].allocated && model.morphKeys[1].allocated,
          "Ctrl removes a collapsed cell without clearing the other frame");
#endif
    Click(app, 100 + 13 * keyFrame + 6, collapsed);
    Check(model.morphKeys[key].allocated != 0,
          "collapsed custom-group cell resolves selection to the original expression key");
    SetExpanded(app, model, 3, true);
    Check(MorphRow(model, 3, 1) >= 0 &&
              app->state.rowHitMorph[200 * keyFrame + MorphRow(model, 3, 1)] == static_cast<int>(key),
          "re-expanding preserves the original keyframe and its selection");

    const int firstRow = MorphRow(model, 2, 1), secondRow = MorphRow(model, 3, 1);
    Check(negative_frames::RegisterMorph(raw, 1, -4, 0.37f),
          "repeated expression retains one negative-frame track");
    Check(negative_frames::SelectCell(app, -4, secondRow, false) &&
              negative_frames::CellSelected(app, -4, firstRow),
          "negative key selection is shared by both expanded references");
    Check(negative_frames::SelectCell(app, -4, firstRow, true) &&
              !negative_frames::CellSelected(app, -4, secondRow),
          "another negative-frame reference toggles the same key once");
    negative_frames::SelectBox(app, -4, -3, secondRow, secondRow + 1, true, false);
    Check(negative_frames::CellSelected(app, -4, firstRow),
          "range selection in one group is not cleared by another reference outside the range");
#if !MMD_ORIGINAL_PROFILE
    auto service = plugins::CreateTimelineSelectionProvider(*app, [] { return MMS_OK; });
    using View = MmsTimelineSelectionV1;
    using Keys = std::vector<MmsSelectionKeyV1>;
    const auto marks = [&](unsigned expected) {
        View view{{sizeof(View), 1, 0}, 1};
        const Keys* selected = nullptr;
        const auto rc = service->Read(view, selected);
        unsigned neg = 0, pos = 0;
        if (rc == MMS_OK && selected) for (const auto& k : *selected) {
            if (k.kind != MMS_TIMELINE_MORPH || k.ownerSlot != 0 || k.index != 1) continue;
            neg += k.frame == -4;
            pos += k.frame == int(keyFrame);
        }
        Check(rc == MMS_OK && view.modelSlot == 0 && neg == expected && pos == expected,
              "semantic selection reports each signed expression once regardless of visible references");
        return view;
    };
    const auto expandedSelection = marks(1);
    using RangeIndex = std::unique_ptr<plugins::TimelineRangeSnapshot>;
    const auto previousFrame = app->TimelineStartFrame();
    timeline_scroll::Set(*app, -5);
    const auto stillSelected = [&] {
        return model.morphKeys[key].allocated && negative_frames::CellSelected(app, -4, firstRow) &&
               !app->SelectionBoxDragging() && !GetCapture();
    };
    Click(app, 106 + 13, model.boneListRows);
    Check(stillSelected(), "negative frames below the model list do not clear signed key selection");
    const int record = model.boneListRowRecord[secondRow];
    model.boneListRowRecord[secondRow] = -1;
    Click(app, 106 + 13, secondRow);
    model.boneListRowRecord[secondRow] = record;
    Check(stillSelected(), "negative frames reject a stale occurrence before clearing other keys");
    const auto expanded = groups[2].flags;
    groups[2].flags = 0;
    Click(app, 106 + 13, 0);
    groups[2].flags = expanded;
    Check(stillSelected(), "a stale fold cannot redirect a negative click or start a drag");
    Click(app, 106 + 13, secondRow, MK_CONTROL);
    Check(!negative_frames::CellSelected(app, -4, firstRow) && model.morphKeys[key].allocated,
          "a valid negative click still toggles the shared track without touching its positive key");
    Click(app, 106 + 13, secondRow, MK_CONTROL);
    Check(stillSelected(), "a second negative click restores both original marks");
    const auto capture = [&]() {
        RangeIndex snapshot;
        const auto* current = rows::Current(app);
        MmsUiTimelineViewV1 grid{{sizeof(grid), 1, 0}};
        grid.target.projectEpoch = expandedSelection.projectEpoch;
        grid.part = MMS_UI_TIMELINE_GRID;
        grid.firstFrame = app->TimelineStartFrame();
        grid.columnCount = 16;
        grid.rowCount = 16;
        grid.rowsRevision = current ? current->revision : 0;
        grid.scrollRevision = timeline_scroll::Revision(*app);
        grid.modelSlot = expandedSelection.modelSlot;
        grid.listScroll = model.boneListPos;
        const auto result = service->CaptureGrid(expandedSelection, grid, snapshot);
        if (result) std::printf("Group range capture status=%d rows=%llu\n", result, grid.rowsRevision);
        Check(result == MMS_OK && snapshot, "capture visible signed keys from published PMX rows");
        return snapshot;
    };
    const auto query = [&](const RangeIndex& snapshot, int a, int b, int from, int to) {
        const Keys* records = nullptr;
        const MmsTimelineRangeV1 box{from, to, unsigned(a), unsigned(b)};
        Check(snapshot && snapshot->Match(box, records) == MMS_OK && records,
              "resolve a range against the same frozen tracks");
        return records ? *records : Keys{};
    };
    const auto checkBoth = [&](const RangeIndex& index, int top, int bottom) {
        const auto records = query(index, top, bottom, -4, int(keyFrame));
        for (int at : {-4, 0, int(keyFrame)})
            Check(std::count_if(records.begin(), records.end(), [&](const auto& k) {
                return k.kind == MMS_TIMELINE_MORPH && k.ownerSlot == 0 && k.index == 1 && k.frame == at && !k.flags;
            }) == 1, "each repeated morph is emitted once, including its unselected fixed root");
    };
    const auto expandedIndex = capture();
    const auto repeatedBones = query(expandedIndex, 0, Child(model, 4, 0) + 1, 0, 0);
    Check(std::count_if(repeatedBones.begin(), repeatedBones.end(), [](const auto& k) {
              return k.kind == MMS_TIMELINE_BONE && k.ownerSlot == 0 && k.index == 0 && k.frame == 0;
          }) == 1, "a range spanning all three bone rows returns one logical root key");
    checkBoth(expandedIndex, firstRow, secondRow);
    for (int r : {firstRow, secondRow}) checkBoth(expandedIndex, r, r);
    Check(query(expandedIndex, Header(model, 3), Header(model, 3), -4, int(keyFrame)).empty(),
          "an expanded group header has no child markers of its own");
#endif
    SetExpanded(app, model, 3, false);
    Check(negative_frames::CellSelected(app, -4, Header(model, 3)),
          "negative key remains selected in a collapsed custom group");
#if !MMD_ORIGINAL_PROFILE
    SetExpanded(app, model, 2, false);
    Check(MorphRow(model, 2, 1) < 0 && MorphRow(model, 3, 1) < 0 &&
              marks(1).selectionRevision == expandedSelection.selectionRevision,
          "collapsing both references keeps the same selection snapshot");
    SetExpanded(app, model, 4, false);
    const auto collapsedIndex = capture();
    const int top = Header(model, 2), bottom = Header(model, 3), mixed = Header(model, 4);
    checkBoth(collapsedIndex, top, bottom);
    checkBoth(collapsedIndex, bottom, bottom);
    const auto children = query(collapsedIndex, mixed, mixed, 0, 0);
    Check(children.size() == 2 && children[0].kind == MMS_TIMELINE_BONE && children[0].index == 0 &&
              children[1].kind == MMS_TIMELINE_MORPH && children[1].index == 2,
          "the collapsed mixed header contributes its bone and expression tracks");
    std::unique_ptr<plugins::TimelineSelectionChange> obsolete;
    Check(expandedIndex && expandedIndex->Prepare({-4, int(keyFrame), unsigned(firstRow), unsigned(secondRow)},
              MMS_SELECTION_REMOVE, obsolete) == MMS_E_STALE && !obsolete,
          "a visible-row change retires an old marquee even when the selected keys did not change");
    SetExpanded(app, model, 4, true);
    timeline_scroll::Set(*app, previousFrame);
    const Keys pair{{MMS_TIMELINE_MORPH, 0, 1, -4, 0}, {MMS_TIMELINE_MORPH, 0, 1, int(keyFrame), 0}};
    std::unique_ptr<plugins::TimelineSelectionChange> choice;
    Check(service->Prepare(expandedSelection, MMS_SELECTION_REMOVE, pair, nullptr, choice) == MMS_OK &&
              choice && choice->Publish() == MMS_OK, "remove two hidden keys using their original track identities");
    marks(0);
    choice.reset();
    marks(1);
    SetExpanded(app, model, 2, true);
#endif
    Check(negative_frames::SelectCell(app, -4, Header(model, 3), true) &&
              !negative_frames::CellSelected(app, -4, MorphRow(model, 2, 1)),
          "collapsed group toggles the shared negative key once");
#if !MMD_ORIGINAL_PROFILE
    auto& bone = model.boneKeys[0];
    auto& display = model.displayKeys[0];
    auto& morph = model.morphKeys[key];
    bone.allocated = display.allocated = morph.allocated = 0;
    bone.physicsDisabled = 1;
    bone.reserved[1] = 0x45;
    display.reserved1[0] = 0x9c;
    morph.reserved[2] = 0x72;
    const auto revision = app->SceneRevision();
    const auto dirty = app->SceneModified();
    const auto head = app->CurrentFrame();
    SelectFrameGroup(app, 0);
    Check(bone.allocated && bone.physicsDisabled == 1 && bone.reserved[1] == 0x45,
          "select all bone frames preserves disabled physics and unrelated key bytes");
    Check(!display.allocated && !morph.allocated, "bone selection stays in its own family");
    SelectFrameGroup(app, 1);
    Check(display.allocated && display.reserved1[0] == 0x9c && !morph.allocated,
          "select all display frames changes only their marks");
    SelectFrameGroup(app, 2);
    Check(morph.allocated && morph.reserved[2] == 0x72,
          "select all morph frames preserves key payload");
    Check(negative_frames::CellSelected(app, -4, MorphRow(model, 2, 1)),
          "selecting a whole family includes shared signed keys irrespective of group state");
    Check(app->SceneRevision() == revision && app->SceneModified() == dirty && app->CurrentFrame() == head,
          "selecting key families does not publish an edit or seek");
    CheckModelMembers(app, model);
    CheckRepeatedBone(app, raw);
    CheckModelHits(app, raw);
    CheckAccessoryRows(app);
    CheckAccessoryOrderAndScroll(app);
    CheckFixedRow(app, rows::Camera, app->CameraKeys(), app->state.rowHitBand0);
    CheckFixedRow(app, rows::Light, app->LightKeys(), app->state.rowHitBand1);
    CheckFixedRow(app, rows::Shadow, app->ShadowKeys(), app->state.rowHitBand2);
    CheckFixedRow(app, rows::Gravity, app->GravityKeys(), app->state.rowHitBand3);
#endif
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    constexpr auto prefix = _countof(isolated_test_desktop::childOption) - 1;
    if (argc == 1) return static_cast<int>(isolated_test_desktop::Start(nullptr, argc, argv).exitCode);
    if ((argc != 2 && !(argc == 3 && !std::wcscmp(argv[1], L"--test-ui=isolated"))) ||
        std::wcsncmp(argv[argc - 1], isolated_test_desktop::childOption, prefix)) return 2;
    const auto desktop = isolated_test_desktop::Start(argv[argc - 1] + prefix, 0, nullptr);
    if (!desktop.runHere) return static_cast<int>(desktop.exitCode);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    INITCOMMONCONTROLSEX controls{sizeof controls, ICC_WIN95_CLASSES};
    InitCommonControlsEx(&controls);
    TemporaryModel fixture;
    Check(fixture.Write(), "write isolated synthetic PMX fixture");
    if (failures) return 1;
    const auto hide = SetWindowsHookExW(WH_CBT, HideHook, nullptr, GetCurrentThreadId());
    const auto dialog = SetWindowsHookExW(WH_CALLWNDPROCRET, DialogHook, nullptr, GetCurrentThreadId());
    Check(hide && dialog, "install hidden-window and modal-dialog guards");
    if (!hide || !dialog) return 2;
    auto app = std::make_unique<MMDApp>();
    app->state = MMDAppState{}; app->InitDefaults(); g_Block = app.get();
    if (!InitMainWindowAndD3D(app.get(), GetModuleHandleW(nullptr), SW_HIDE)) {
        std::puts("FAIL: production startup failed");
        g_Block = nullptr;
        return 2;
    }
    ShowWindow(app->MainWindow(), SW_HIDE);
    Check(dialogs == 0, "production startup needs no modal dialogs");
    app->EnglishUI() = 1;
    SetWindowPos(app->MainWindow(), nullptr, 0, 0, 1280, 960,
                 SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    LoadModelFile(app.get(), fixture.path.c_str(), false);
    app->SetSelectedModelSlot(0);
    auto* raw = app->ModelSlot(0);
    Check(dialogs == compatibilityDialogs && compatibilityDialogs == (MMD_ORIGINAL_PROFILE ? 1 : 0),
          "model loading reports only the expected original-format Unicode compatibility warning");
    Check(raw && mdl::Mdl(raw)->vertexCount == 3 && mdl::Mdl(raw)->morphCount == 3,
          "production loader opens the generated triangle and three expressions");
    SetFocus(app->MainWindow());
    if (raw && mdl::Mdl(raw)->vertexCount == 3 && mdl::Mdl(raw)->morphCount == 3) Exercise(app.get(), raw);
    ShutdownCleanup(app.get()); g_Block = nullptr;
    UnhookWindowsHookEx(dialog); UnhookWindowsHookEx(hide);
    std::printf("pmx_display_groups checks=%d failures=%d\n", checks, failures);
    return failures ? 1 : 0;
}
