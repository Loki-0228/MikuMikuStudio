#include <Windows.h>
#include <mmsystem.h>
#include MMS_MMD_REFERENCE_HEADER
#include "legacy_scene_memory.hpp"
#include "legacy_display_key_projection.hpp"
#include "legacy_model_marks_fixture.hpp"
#include "../src/window/timeline_press.hpp"
#include "mikumikustudio/global_key_layout.hpp"
#include "mikumikustudio/accessory_layout.hpp"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <type_traits>
#include <vector>

using namespace mikumikustudio;
using Reference = mmp::MMDMainData;
#define MMS_LEGACY_ROOT_FIELD(reference, native, offset, type) \
    static_assert(offsetof(Reference, reference) == offset, #reference " offset"); \
    static_assert(std::is_same_v<decltype(Reference::reference), type>, #reference " type");
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
static_assert(offsetof(Reference, mouse_x) == 0x008 && offsetof(Reference, mouse_y) == 0x00C &&
              offsetof(Reference, pre_mouse_x) == 0x010 && offsetof(Reference, pre_mouse_y) == 0x014);
static_assert(std::is_same_v<decltype(Reference::mouse_x), int32_t> &&
              std::is_same_v<decltype(Reference::mouse_y), int32_t> &&
              std::is_same_v<decltype(Reference::pre_mouse_x), int32_t> &&
              std::is_same_v<decltype(Reference::pre_mouse_y), int32_t>);
static_assert(offsetof(Reference, camera_row_enabled) == 0xA1378 &&
              offsetof(Reference, light_row_enabled) == 0xA1379 &&
              offsetof(Reference, selfshadow_row_enabled) == 0xA137A &&
              offsetof(Reference, gravity_row_enabled) == 0xA137B);
static_assert(std::is_same_v<decltype(Reference::camera_row_enabled), bool> &&
              std::is_same_v<decltype(Reference::light_row_enabled), bool> &&
              std::is_same_v<decltype(Reference::selfshadow_row_enabled), bool> &&
              std::is_same_v<decltype(Reference::gravity_row_enabled), bool>);
static_assert(MMS_TIMELINE_GLOBAL_ROW_MASK == 0x0Fu && MMS_TIMELINE_CAMERA == 0 &&
              MMS_TIMELINE_LIGHT == 1 && MMS_TIMELINE_SHADOW == 2 && MMS_TIMELINE_GRAVITY == 3);
static_assert(offsetof(Reference, interp_curve_single) == 0x9E4D4 &&
              std::is_same_v<decltype(Reference::interp_curve_single), bool>);
static_assert(offsetof(Reference, interp_curve_drag_point) == 0x9E4D9 &&
              std::is_same_v<decltype(Reference::interp_curve_drag_point), uint8_t>);
static_assert(offsetof(Reference, edit_interpolation_curve) == 0x9E4D5);
static_assert(sizeof(Reference::edit_interpolation_curve) == 4);
static_assert(offsetof(Reference, interp_curve_edit) == 0x9E4DA);
static_assert(sizeof(Reference::interp_curve_edit) == 4 * 6);
static_assert(offsetof(Reference, light) == 0x9F04C);
static_assert(sizeof(mmp::MMDLight9) == sizeof(D3DLIGHT9));
#define LIGHT_FIELD(reference, native) \
    static_assert(offsetof(mmp::MMDLight9, reference) == offsetof(D3DLIGHT9, native)); \
    static_assert(sizeof(mmp::MMDLight9::reference) == sizeof(D3DLIGHT9::native));
LIGHT_FIELD(type, Type)
LIGHT_FIELD(diffuse, Diffuse)
LIGHT_FIELD(specular, Specular)
LIGHT_FIELD(ambient, Ambient)
LIGHT_FIELD(position, Position)
LIGHT_FIELD(direction, Direction)
LIGHT_FIELD(range, Range)
LIGHT_FIELD(falloff, Falloff)
LIGHT_FIELD(attenuation0, Attenuation0)
LIGHT_FIELD(attenuation1, Attenuation1)
LIGHT_FIELD(attenuation2, Attenuation2)
LIGHT_FIELD(theta, Theta)
LIGHT_FIELD(phi, Phi)
#undef LIGHT_FIELD
// Keep a regression guard for the alignment defect, rather than only testing
// same-offset scalars. A direct copy of host bytes must fail these tests.
static_assert(offsetof(Reference, camera_pos) != offsetof(MMDAppState, cameraPosX));
static_assert(offsetof(Reference, character_transparency) == offsetof(MMDAppState, characterTransparentMode));
static_assert(offsetof(Reference, ui_enabled_cache) == offsetof(MMDAppState, playbackEnabledSnapshot));
static_assert(offsetof(Reference, blink_interval_guard) == offsetof(MMDAppState, blinkPhase));
static_assert(offsetof(Reference, accessory_kf_index) == offsetof(MMDAppState, accessoryTrackCursor));
static_assert(offsetof(Reference, accessory_kf_flag) == offsetof(MMDAppState, accessoryTrackActive));
static_assert(sizeof(Reference::accessory_kf_index) == sizeof(MMDAppState::accessoryTrackCursor));
static_assert(sizeof(Reference::accessory_kf_flag) == sizeof(MMDAppState::accessoryTrackActive));

namespace {
constexpr size_t kScalarCount = []() constexpr {
    size_t count = 0;
#define MMS_LEGACY_ROOT_FIELD(reference, native, offset, type) ++count;
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
    return count;
}();
void Check(bool valid, const char* message) { if (!valid) throw std::runtime_error(message); }
const Reference& View(const plugins::LegacySceneMemory& snapshot) {
    const auto& info = snapshot.Descriptor();
    return **reinterpret_cast<Reference* const*>(info.rootPointerAddress);
}
void CheckValues(const plugins::LegacySceneMemory& snapshot, const std::vector<double>& expected,
                 const D3DLIGHT9& light) {
    const auto& view = View(snapshot);
    size_t field = 0;
#define MMS_LEGACY_ROOT_FIELD(reference, native, offset, type) \
    Check(static_cast<double>(view.reference) == expected.at(field++), #reference " readback");
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
    Check(field == kScalarCount, "all scalar readbacks exercised");
    Check(std::memcmp(&view.light, &light, sizeof(light)) == 0, "external light readback");
    Check(view.grid_vb == nullptr && view.grid_ib == nullptr && view.physics_manager == nullptr,
          "unsupported host pointers leaked");
}
static_assert(offsetof(Reference, kf_selection) == 0xA1380);
static_assert(offsetof(Reference, marquee_active) == offsetof(MMDAppState, selectionBoxDragging));
static_assert(offsetof(Reference, marquee_anchor_x) == offsetof(MMDAppState, pad205));
static_assert(offsetof(Reference, marquee_anchor_y) == offsetof(MMDAppState, pad205) + sizeof(int32_t));
static_assert(std::is_same_v<decltype(Reference::marquee_anchor_x), int32_t>);
static_assert(std::is_same_v<decltype(Reference::marquee_anchor_y), int32_t>);
static_assert(offsetof(Reference, keyframe_drag_mode) == 0xA137F);
static_assert(sizeof(Reference::kf_selection) == 8 * 16);
static_assert(sizeof(mmp::KeyframeSelection) == 16 && offsetof(mmp::KeyframeSelection, list) == 8);

#include "legacy_timeline_projection_checks.inc"

void ExerciseDragLists() {
    using namespace plugins;
    auto state = std::make_unique<MMDAppState>();
    std::memset(state->timelineSelectionSlots, 0xA7, sizeof(state->timelineSelectionSlots));
    state->optflag[0] = 1;
    mdl::CameraKey cameras[5]{};
    cameras[0].next = 3;
    cameras[3].selected = 1; cameras[3].frame = 14; cameras[3].next = 2;
    cameras[2].previous = 3; cameras[2].frame = 30;
    cameras[1].selected = 1; cameras[1].frame = 9; // retired slot
    mdl::LightKey light{}; light.selected = 1;
    mdl::SelfShadowKey shadow{}; shadow.selected = 1;
    mdl::GravityKey gravity{}; gravity.selected = 1;
    mdl::AccessoryKey a[2]{}, b[3]{};
    a[0].next = 1; a[1].selected = 1; a[1].frame = 31;
    b[0].next = 2; b[2].selected = 1; b[2].frame = 7;
    state->cameraKeyTrack = cameras; state->lightKeyTrack = &light;
    state->selfShadowKeyTrack = &shadow; state->gravityKeyTrack = &gravity;
    state->accKeyTracks[3] = a; state->accKeyTracks[251] = b;
    LegacyMemoryCapacities caps;
    caps.camera = 5; caps.light = caps.shadow = caps.gravity = 1;
    caps.accessories[3] = 2; caps.accessories[251] = 3;
    mdl::AccessoryRecord objects[std::size(TimelineFixture::slots)]{};
    mdl::AccessoryKey roots[std::size(TimelineFixture::slots)]{};
    for (unsigned i = 0; i < std::size(TimelineFixture::slots); ++i) {
        const auto slot = TimelineFixture::slots[i];
        state->objectSlots[slot] = &objects[i];
        if (!state->accKeyTracks[slot]) {
            state->accKeyTracks[slot] = &roots[i];
            caps.accessories[slot] = 1;
        }
    }
    // Deliberately stale source UI values must not override service rows.
    state->jointLineMap[0] = 42;
    state->displayObjectListMatchCount = 77;
    state->selectedObjectSlot = 11;
    const auto capture = [&](unsigned scene = 1) {
        return std::make_unique<LegacySceneMemory>(*state, legacy_test::ModelMarks{*state,7}.Bind(caps), scene, 7);
    };
    const auto empty = [](const Reference& r) {
        for (const auto& band : r.kf_selection)
            Check(!band.count && !band.reserved && !band.list, "inactive drag exposed a list");
    };
    const auto check = [](const auto& image, const Reference& r, unsigned band, int count, int index,
                          int slot, int frame, int accessory = -1) {
        const auto& group = r.kf_selection[band];
        Check(group.count == count && !group.reserved && group.list, "drag count, reserved or pointer");
        const auto& descriptor = image.Descriptor();
        const auto* ranges = reinterpret_cast<const MmsLegacyMemoryRangeV1*>(descriptor.ranges);
        bool owned = false;
        for (unsigned i = 0; i < descriptor.rangeCount; ++i)
            if (ranges[i].address == reinterpret_cast<uint64_t>(group.list))
                owned = ranges[i].byteSize == 16u * count;
        Check(owned, "drag list must have its own exact published range");
        const int expected[] = {accessory < 0 ? slot : 0, accessory < 0 ? 0 : slot,
                                accessory < 0 ? 0 : accessory, frame};
        Check(!std::memcmp(static_cast<unsigned char*>(group.list) + 16 * index, expected, 16),
              "selection record order or row encoding");
    };
    empty(View(*capture()));
    TimelineFixture timeline{*state, caps};
    auto& metadata = timeline.view;
    metadata = {{sizeof(metadata), 1, 0}, 18, 3, 40, UINT32_MAX,
                MMS_TIMELINE_MARQUEE | MMS_TIMELINE_DRAG_EXISTING, 0, 7, 0, 113, 64};
    timeline.rows = {
        {MMS_TIMELINE_CAMERA, UINT32_MAX, 3, 14, UINT32_MAX, MMS_TIMELINE_SELECTED},
        {MMS_TIMELINE_CAMERA, UINT32_MAX, 2, 30, 0, 0},
        {MMS_TIMELINE_LIGHT, UINT32_MAX, 0, 0, UINT32_MAX, MMS_TIMELINE_SELECTED},
        {MMS_TIMELINE_SHADOW, UINT32_MAX, 0, 0, UINT32_MAX, MMS_TIMELINE_SELECTED},
        {MMS_TIMELINE_GRAVITY, UINT32_MAX, 0, 0, UINT32_MAX, MMS_TIMELINE_SELECTED},
        {MMS_TIMELINE_ACCESSORY, 3, 1, 31, 2, MMS_TIMELINE_SELECTED},
        {MMS_TIMELINE_ACCESSORY, 251, 2, 7, UINT32_MAX, MMS_TIMELINE_SELECTED}};
    const auto projected = [&] { return timeline.Capture(); };
    const auto live = projected();
    const auto& window = View(*live);
    Check(window.view_left_frame == 18 && window.object_list_scroll == 7 &&
          window.marquee_active && window.keyframe_drag_mode, "timeline metadata overrides native gesture");
    Check(window.object_list_count == 12 && window.object_pool_index[0] == 16 &&
          window.object_pool_index[2] == 3 && window.object_pool_index[3] == 254 &&
          window.object_pool_index[4] == -1 && window.select_object == 254 &&
          window.accessory_kf_index[251] == 2 && window.accessory_kf_flag[251] == 1 &&
          static_cast<const mmp::MMDAccessoryData*>(window.object_list[254])->is_selected &&
          static_cast<const mmp::MMDAccessoryData*>(window.object_list[254])->draw_order == 10 &&
          state->jointLineMap[0] == 42 && !objects[10].rowSelected,
          "accessory list, high cursor and row marks come from the public service only");
    Check(window.marquee_anchor_x == 113 && window.marquee_anchor_y == 64, "original canvas coordinates");
    Check(window.hit_camera[12] == 2 && window.hit_camera[0] == -1 && window.hit_grid_object[16][2] == 1 &&
          window.hit_grid_object[13][2] == -1 && window.hit_grid_object[2][16] == -1,
          "scrolled unselected camera or accessory preview column");
    Check(window.camera_key_frame[3].frame_no == 17 && window.accessory_keyframe_lists[251][2].frame == 10 &&
          window.accessory_keyframe_lists[3][1].frame == 34 && cameras[3].frame == 14 &&
          a[1].frame == 31 && b[2].frame == 7, "hidden or visible preview escaped its private pool");
    check(*live, window, 4, 2, 0, 2, 7, 251);
    check(*live, window, 4, 2, 1, 1, 31, 3);
    {
        LegacySceneMemoryView isolated;
        isolated.Refresh(live->CloneDetached());
        auto* copy = static_cast<Reference*>(isolated.Root());
        Check(copy->marquee_anchor_x == 113 && copy->marquee_anchor_y == 64, "detached anchor");
        Check(copy->hit_grid_object[16][2] == 1 && isolated.CaptureEdits().Blocks().empty(),
              "reading a detached preview created edits");
        copy->camera_key_frame[3].frame_no = 18;
        Check(isolated.CaptureEdits().ContainsPreviewKeys() && window.camera_key_frame[3].frame_no == 17,
              "detached preview key edit lost its classification");
        isolated.DiscardChanges();
        copy->marquee_anchor_x = -25;
        Check(isolated.HasChanges() && !isolated.CaptureEdits().ContainsPreviewKeys() &&
              window.marquee_anchor_x == 113 && metadata.marqueeAnchorX == 113,
              "private anchor edit is isolated");
        bool rejected = false;
        try { isolated.Refresh(projected()->CloneDetached()); } catch (const std::runtime_error&) { rejected = true; }
        Check(rejected && copy->marquee_anchor_x == -25, "dirty anchor must be reconciled before refresh");
        isolated.DiscardChanges();
        Check(!isolated.HasChanges() && copy->marquee_anchor_x == 113, "discard restores the private anchor");
        metadata.flags = 0;
        metadata.previewDelta = 0;
        metadata.marqueeAnchorX = 191;
        metadata.marqueeAnchorY = 22;
        timeline.rows = {{MMS_TIMELINE_CAMERA, UINT32_MAX, 2, 30, 0, 0},
                         {MMS_TIMELINE_ACCESSORY, 3, 1, 31, 2, MMS_TIMELINE_SELECTED}};
        isolated.Refresh(projected()->CloneDetached());
        Check(copy == isolated.Root() && !copy->marquee_active && !copy->keyframe_drag_mode &&
              copy->marquee_anchor_x == 191 && copy->marquee_anchor_y == 22,
              "refresh keeps the address and reads the last anchor even after release");
        empty(*copy);
        Check(copy->hit_grid_object[13][2] == 1 && copy->hit_grid_object[16][2] == -1 &&
              copy->camera_key_frame[3].frame_no == 14 && !isolated.HasChanges(), "release retained preview");
        copy->camera_key_frame[3].frame_no = 18;
        Check(isolated.HasChanges() && !isolated.CaptureEdits().ContainsPreviewKeys(), "ordinary edit marked as preview");
        isolated.DiscardChanges();
        Check(window.marquee_anchor_x == 113 && window.marquee_anchor_y == 64, "earlier snapshot is immutable");
    }
    check(*live, window, 0, 1, 0, 3, 14);
    metadata.flags = MMS_TIMELINE_MARQUEE | MMS_TIMELINE_DRAG_NEW;
    empty(View(*projected()));
    metadata.modelSlot = 1;
    bool ownerRejected = false;
    try { projected(); } catch (const std::runtime_error&) { ownerRejected = true; }
    Check(ownerRejected, "inconsistent timeline owner rejected");
    timeline.CheckGlobalHits();
    // The 9.32 two-accessory sample returns the second owner first for
    // equal frames. Replay that ordering on sparse slots as well.
    a[1].frame = 7;
    metadata.flags = MMS_TIMELINE_MARQUEE | MMS_TIMELINE_DRAG_EXISTING;
    timeline.rows = {{MMS_TIMELINE_ACCESSORY, 3, 1, 7, 9, MMS_TIMELINE_SELECTED},
                     {MMS_TIMELINE_ACCESSORY, 251, 2, 7, 0, MMS_TIMELINE_SELECTED}};
    const auto sameFrame = projected();
    check(*sameFrame, View(*sameFrame), 4, 2, 0, 2, 7, 251);
    check(*sameFrame, View(*sameFrame), 4, 2, 1, 1, 7, 3);
    a[1].frame = 31;
    state->selectionBoxDragging = 1;
    auto marquee = capture();
    Check(View(*marquee).marquee_active && !View(*marquee).keyframe_drag_mode, "marquee is not a key drag");
    empty(View(*marquee));
    state->timelineSelectionChanged = timeline_press::newSelection;
    auto firstPress = capture();
    Check(View(*firstPress).marquee_active && !View(*firstPress).keyframe_drag_mode, "first press selects only");
    empty(View(*firstPress));
    state->timelineSelectionChanged = timeline_press::existingSelection;
    auto snapshot = capture();
    const auto& r = View(*snapshot);
    Check(r.marquee_active && r.keyframe_drag_mode, "active key drag flags");
    check(*snapshot, r, 0, 1, 0, 3, 14);
    for (int band : {1, 2, 3}) check(*snapshot, r, band, 1, 0, 0, 0);
    check(*snapshot, r, 4, 2, 0, 2, 7, 251);
    check(*snapshot, r, 4, 2, 1, 1, 31, 3);
    for (int band : {5, 6, 7}) Check(!r.kf_selection[band].list, "inactive model selection");
    auto detached = snapshot->CloneDetached();
    Check(View(*detached).kf_selection[0].list != r.kf_selection[0].list, "detached list alias");
    check(*detached, View(*detached), 0, 1, 0, 3, 14);
    LegacySceneMemoryView worker;
    worker.Refresh(detached->CloneDetached());
    auto* view = static_cast<Reference*>(worker.Root());
    const auto* stable = view->kf_selection[0].list;
    Check(stable != View(*detached).kf_selection[0].list, "worker list alias");
    snapshot.reset();
    worker.Refresh(capture());
    Check(view->kf_selection[0].list == stable, "same band moved on refresh");
    static_cast<int*>(view->kf_selection[0].list)[3] = 88;
    view->kf_selection[7].list = reinterpret_cast<void*>(1);
    const auto edits = worker.CaptureEdits();
    Check(edits.Blocks().size() == 2 && edits.Blocks()[0].changedPointers.size() == 1 &&
          edits.Blocks()[0].changedPointers[0] == 0xA1380 + 7 * 16 + 8 && cameras[3].frame == 14,
          "private payload or null list pointer edit escaped classification");
    worker.DiscardChanges();
    check(worker, *view, 0, 1, 0, 3, 14);
    cameras[2].selected = 1;
    worker.Refresh(capture());
    check(worker, *view, 0, 2, 0, 3, 14);
    check(worker, *view, 0, 2, 1, 2, 30);
    cameras[3].selected = 0;
    worker.Refresh(capture());
    check(worker, *view, 0, 1, 0, 2, 30);

    auto model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bones[2]{};
    mdl::BoneKey boneKeys[4]{};
    mdl::MorphKey morphKeys[2]{};
    mdl::DisplayKey display[2]{};
    boneKeys[1].next = 3; boneKeys[3].previous = 1;
    boneKeys[3].frame = 4; boneKeys[3].allocated = 1; boneKeys[0].allocated = 1;
    morphKeys[0].next = 1; morphKeys[1].frame = 5; morphKeys[1].allocated = 1;
    display[0].next = 1; display[1].frame = 6; display[1].allocated = 1;
    mdl::IkChain chain{};
    mdl::BoneOrderEntry order{};
    unsigned char ik = 1;
    mdl::BoneReference parent{-1,0};
    model->ikChains = &chain; model->ikChainCount = 1;
    model->boneOrderTable = &order; model->boneOrderCount = 1;
    display[1].ikStates = &ik; display[1].selectorStates = &parent;
    model->boneTable = bones; model->boneCount = 2; model->boneKeys = boneKeys;
    model->morphCount = 1; model->morphKeys = morphKeys; model->displayKeys = display;
    state->modelSlots[6] = model.get(); caps.models[6] = {4, 2, 2};
    state->slotIdx = 6; state->optflag[0] = 0;
    timeline.CheckModelHits();
    worker.Refresh(capture(2));
    Check(worker.Root() == view, "scene replacement moved root");
    for (int band : {0, 1, 2, 3, 4}) Check(!view->kf_selection[band].list, "inactive global selection");
    check(worker, *view, 5, 2, 0, 0, 0);
    check(worker, *view, 5, 2, 1, 3, 4);
    check(worker, *view, 6, 1, 0, 1, 5);
    check(worker, *view, 7, 1, 0, 1, 6);
    state->slotIdx = 255;
    worker.Refresh(capture(3));
    empty(*view);
    state->slotIdx = 6;
    state->selectionBoxDragging = state->timelineSelectionChanged = 0;
    worker.Refresh(capture(3));
    empty(*view);
    Check(!view->marquee_active && !view->keyframe_drag_mode, "release retained gesture flags");
    check(*detached, View(*detached), 0, 1, 0, 3, 14);
}

void ExerciseEditorRefresh() {
    auto state = std::make_unique<MMDAppState>();
    state->mouseX = -13; state->mouseY = 34;
    state->previousMouseX = 90; state->previousMouseY = -11;
    state->globalTrackSelected[0] = 1;
    state->globalTrackSelected[2] = 2;
    // Conflicting host bytes must never be a second source for these fields.
    state->pendingTimelineSelectionRow = 1;
    state->interpCurveControlCache[1] = 24;
    MmsUiCurveRateStateV1 rate{{sizeof(rate), 1, 0}, MMS_UI_RATE_UNIFORM | MMS_UI_RATE_HAS_COPY,
                               MMS_UI_CURVE_SECOND, {14, 35, 97, 116}};
    plugins::LegacyMemoryCapacities caps{};
    struct Sources {
        MmsUiCurveRateStateV1& rate;
        MmsUiPointerStateV1 sample;
        MmsResult result = MMS_OK;
    } sources{rate, {{sizeof(MmsUiPointerStateV1), 1, 0}, -70001, 40002, 80003, -90004}};
    caps.marksContext = &sources;
    caps.readPointerState = [](void* data, MmsUiPointerStateV1* out) {
        const auto& source = *static_cast<const Sources*>(data);
        *out = source.sample;
        return source.result;
    };
    caps.readRateState = [](void* data, MmsUiCurveRateStateV1* out) {
        *out = static_cast<const Sources*>(data)->rate;
        return MMS_OK;
    };
    state->optflag[0] = 1;
    TimelineFixture timeline{*state, caps};
    timeline.view = {{sizeof(timeline.view), 1, 0}, 0, 0, 40, UINT32_MAX};
    const MmsTimelineApiV1 reader{{sizeof(reader), 1, 0}, &timeline, TimelineFixture::Read,
        [](void*, MmsAccessoryTracksV1* out, MmsAccessoryTrackV1*, uint32_t) -> MmsResult {
            *out = {{sizeof(*out), 1, 0}, 0, UINT32_MAX};
            return MMS_OK;
        }, TimelineFixture::ModelTracks, TimelineFixture::Labels};
    const auto capture = [&](uint64_t generation) {
        return plugins::LegacySceneMemory(*state, caps, generation, 1, false, nullptr, false, nullptr, {}, reader);
    };
    const unsigned char controls[] = {14, 92, 97, 11};
    uint8_t rows[4][6]{};
    for (uint8_t i = 0; i < 6; ++i)
        rate.clipboard[i] = {rows[0][i] = 1+i, rows[1][i] = 7+i, rows[2][i] = 13+i, rows[3][i] = 19+i};
    // Selection slots contain host bookkeeping, not legacy row flags.
    std::memset(state->timelineSelectionSlots, 0x77, sizeof(state->timelineSelectionSlots));
    timeline.view.globalRowMask = (1u << MMS_TIMELINE_CAMERA) | (1u << MMS_TIMELINE_SHADOW);
    const auto frozen = capture(2);
    plugins::LegacySceneMemoryView worker;
    worker.Refresh(frozen.CloneDetached());
    auto* view = static_cast<Reference*>(worker.Root());
    Check(view->camera_row_enabled && !view->light_row_enabled &&
          view->selfshadow_row_enabled && !view->gravity_row_enabled, "independent global row flags");
    Check(view->interp_curve_single && view->interp_curve_drag_point == 2 &&
          !std::memcmp(view->edit_interpolation_curve, controls, sizeof(controls)), "curve canvas coordinates");
    for (unsigned i = 0; i < 4; ++i)
        Check(!std::memcmp(view->interp_curve_edit[i], rows[i], 6), "curve buffer channel order");
    Check(view->mouse_x == -70001 && view->mouse_y == 40002 && view->pre_mouse_x == 80003 &&
          view->pre_mouse_y == -90004, "full signed pointer history comes from the public reader");
    const unsigned char empty[sizeof(Reference::kf_selection)]{};
    Check(!std::memcmp(view->kf_selection, empty, sizeof(empty)), "selection slot data leaked");
    view->camera_row_enabled = false;
    Check(worker.HasChanges() && timeline.view.globalRowMask == 5 && state->globalTrackSelected[0] == 1 &&
          View(frozen).camera_row_enabled, "a private row edit must not change the source or reader");
    view->edit_interpolation_curve[1] = 17;
    view->mouse_x = 0;
    Check(worker.HasChanges() && state->mouseX == -13 && sources.sample.xPx == -70001 &&
          View(frozen).mouse_x == -70001 && state->interpCurveControlCache[1] == 24 && rate.controls.y1 == 35 &&
          View(frozen).camera_row_enabled && View(frozen).edit_interpolation_curve[1] == 92,
          "editor writes changed shared state");
    worker.DiscardChanges();
    Check(!worker.HasChanges() && view->mouse_x == -70001 && view->camera_row_enabled && view->edit_interpolation_curve[1] == 92,
          "discard restores cached editor values");

    // Empty columns and no selected keys still carry every combination of
    // name-column marks. Change only the row mask at the same scene revision.
    for (uint32_t mask = 0; mask <= MMS_TIMELINE_GLOBAL_ROW_MASK; ++mask) {
        timeline.view.globalRowMask = mask;
        unsigned char expected[4]{}, conflicting[4]{};
        for (unsigned bit = 0; bit < 4; ++bit) {
            expected[bit] = (mask >> bit) & 1u;
            conflicting[bit] = expected[bit] ? 0 : 0xFF;
        }
        std::memcpy(state->globalTrackSelected, conflicting, sizeof(conflicting));
        const auto before = timeline.reads;
        auto sample = capture(2).CloneDetached();
        Check(timeline.reads == before + 1 && sample->TimelineView().globalRowMask == mask,
              "row flags must share the timeline capture and survive detaching");
        worker.Refresh(std::move(sample));
        const auto* bytes = reinterpret_cast<const unsigned char*>(view) + offsetof(Reference, camera_row_enabled);
        Check(worker.Root() == view && !worker.HasChanges() && !std::memcmp(bytes, expected, sizeof(expected)) &&
              !std::memcmp(state->globalTrackSelected, conflicting, sizeof(conflicting)) &&
              !std::memcmp(view->kf_selection, empty, sizeof(empty)) && !view->keyframe_drag_mode,
              "canonical row flags must match only the service and leave adjacent selection data intact");
    }
    for (uint32_t invalid : {0x10u, 0x80000005u}) {
        timeline.view.globalRowMask = invalid;
        bool rejected = false;
        try { worker.Refresh(capture(2).CloneDetached()); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected && worker.Root() == view && view->camera_row_enabled && view->light_row_enabled &&
              view->selfshadow_row_enabled && view->gravity_row_enabled && !View(frozen).light_row_enabled &&
              !View(frozen).gravity_row_enabled, "invalid mask replaced previously published rows");
    }
    timeline.view.globalRowMask = (1u << MMS_TIMELINE_LIGHT) | (1u << MMS_TIMELINE_GRAVITY);
    sources.sample = {{sizeof(sources.sample), 1, 0}, 5, -4, 3, -2};
    for (int failure = 0; failure < 3; ++failure) {
        sources.result = failure == 0 ? MMS_E_NOT_READY : MMS_OK;
        sources.sample.h = {uint32_t(sizeof(sources.sample) - (failure == 1)), 1, uint16_t(failure == 2)};
        bool rejected = false;
        try { capture(3); }
        catch (const std::runtime_error&) { rejected = true; }
        Check(rejected && worker.Root() == view && view->mouse_x == -70001 && view->pre_mouse_y == -90004,
              "unavailable or malformed pointer service preserves the previous image");
    }
    sources.sample.h.minor = 0;
    rate.flags = 0;
    rate.dragHandle = MMS_UI_CURVE_NONE;
    rate.clipboard[0].x1 = 255;
    state->interpCurveUniformFound = 1;
    const auto reset = capture(3);
    worker.Refresh(reset.CloneDetached());
    Check(view->mouse_x == 5 && view->mouse_y == -4 && view->pre_mouse_x == 3 && view->pre_mouse_y == -2 &&
          View(frozen).mouse_x == -70001, "refresh updates both pairs without changing the frozen sample");
    Check(worker.Root() == view && !worker.HasChanges() && !view->camera_row_enabled &&
          view->light_row_enabled && !view->selfshadow_row_enabled && view->gravity_row_enabled &&
          !view->interp_curve_single && !view->interp_curve_drag_point && view->interp_curve_edit[0][0] == 255 &&
          !std::memcmp(view->edit_interpolation_curve, controls, sizeof(controls)),
          "refresh preserves cached controls independently of editability");
    for (bool invalid : {false, true}) {
        if (invalid) rate.dragHandle = 3;
        else rate.h.minor = 1;
        bool rejected = false;
        try { capture(4); }
        catch (const std::exception&) { rejected = true; }
        Check(rejected && worker.Root() == view && view->interp_curve_edit[0][0] == 255,
              "malformed curve state cannot publish raw editor values over a valid worker image");
        rate.h.minor = 0;
    }
    std::cout << "PASS 16 global row masks, detached refresh, private rollback and invalid mask rejection\n";
}
void Exercise(unsigned boolPattern) {
    auto state = std::make_unique<MMDAppState>();
    std::vector<double> expected;
    unsigned ordinal = 0;
#define MMS_LEGACY_ROOT_FIELD(reference, native, offset, type) \
    { \
        using Native = std::remove_reference_t<decltype(state->native)>; \
        const auto value = std::is_same_v<type, bool> ? static_cast<double>(boolPattern) \
            : (std::is_floating_point_v<type> ? -static_cast<double>(++ordinal) - .25 \
                                              : static_cast<double>(++ordinal + 31)); \
        state->native = static_cast<Native>(value); \
        expected.push_back(static_cast<double>(static_cast<type>(state->native))); \
    }
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
    state->groundGridVertices = reinterpret_cast<void*>(0x12345678);
    state->groundGridIndices = reinterpret_cast<void*>(0x23456789);
    state->physicsScene = reinterpret_cast<void*>(0x34567890);
    // The stale in-blob light must never override the separate x64 object.
    std::memset(&state->pad118, 0xA5, sizeof(state->pad118));
    state->lightColor[0] = 99.f;
    D3DLIGHT9 light{};
    light.Type = D3DLIGHT_DIRECTIONAL;
    light.Diffuse = {.1f, .2f, .3f, .4f};
    light.Specular = {.5f, .6f, .7f, .8f};
    light.Ambient = {.9f, 1.f, .25f, .75f};
    light.Position = {3.f, 4.f, 5.f};
    light.Direction = {-.5f, -1.f, .5f};
    light.Range = 80.f; light.Falloff = .1f;
    light.Attenuation0 = .2f; light.Attenuation1 = .3f; light.Attenuation2 = .4f;
    light.Theta = .6f; light.Phi = .7f;
    const D3DLIGHT9 saved = light;
    plugins::LegacySceneMemory snapshot(*state, {}, 5, 12, false, &light);
    CheckValues(snapshot, expected, saved);
    // This second layout is pinned against the original x64 images, not
    // against the offset translation used by the production projector.
    const plugins::LegacyMmdLayout v926{plugins::LegacyMmdVersion::V926};
    plugins::LegacySceneMemory older(*state, {}, 5, 12, false, &light, false, nullptr, v926);
    const auto check926 = [&](const plugins::LegacySceneMemory& image) {
        const auto* data = reinterpret_cast<const unsigned char*>(&image.Root());
        const auto checkField = [&](size_t offset, const auto& value) {
            Check(std::memcmp(data + offset, &value, sizeof(value)) == 0, "9.26 scalar offset");
        };
        checkField(0xA16E0, state->sidebarWidth);
        checkField(0xA18F0, state->renderW);
        checkField(0xA18F4, state->renderH);
        checkField(0xA18F8, state->cameraDistance);
        checkField(0xA18FC, state->fpsLimit);
        checkField(0xA1900, state->modelOffsetX);
        checkField(0xA1B88, state->englishUI != 0);
        checkField(0xA1D60, state->gravityNoiseEnabled != 0);
        checkField(0xA1DC0, state->selfShadowCompositionEnabled != 0);
        checkField(0xA1DC4, state->physicsInterval);
        checkField(0xA1DC8, state->selfShadowMode);
        checkField(0xA54C8, state->frameNormalization);
        checkField(0xA1B90, uint64_t{0});
        checkField(0xA1DCC, uint64_t{0});
    };
    check926(older);
    check926(*older.CloneDetached());
    plugins::LegacySceneMemoryView view;
    view.Refresh(older.CloneDetached());
    bool rejected = false;
    try { view.Refresh(snapshot.CloneDetached()); } catch (const std::runtime_error&) { rejected = true; }
    Check(rejected && view.Layout().version == v926.version, "changing layout invalidates cached pointers");
    // Canonicalize byte-backed host flags before exposing C++ bool fields.
#define MMS_LEGACY_ROOT_FIELD(reference, native, offset, type) \
    if constexpr (std::is_same_v<type, bool>) \
        Check(*(reinterpret_cast<const unsigned char*>(&snapshot.Root()) + offset) == (boolPattern != 0), \
              #reference " canonical bool");
#include "legacy_root_fields.inc"
#undef MMS_LEGACY_ROOT_FIELD
    Check(state->lightColor[0] == 99.f && state->optflag[0] == boolPattern, "capture changed source");
    auto& mutableView = const_cast<Reference&>(View(snapshot));
    const float oldX = mutableView.camera_pos.x;
    mutableView.camera_pos.x = 12345.f;
    Check(state->cameraPosX == oldX, "snapshot write escaped into source");
    mutableView.camera_pos.x = oldX;
    std::memset(state.get(), 0, sizeof(*state));
    state.reset();
    light = {};
    CheckValues(snapshot, expected, saved);
    Check(snapshot.Descriptor().sceneGeneration == 5 && snapshot.Descriptor().sceneRevision == 12,
          "snapshot provenance changed");
}
void ExerciseMirrorsAndDirectArrays() {
    auto state = std::make_unique<MMDAppState>();
    state->playbackClockAnchorLow = 0x12345678u;
    state->playbackClockAnchorHigh = 0x00000010u;
    for (int i = 0; i < 7; ++i) state->playbackEnabledSnapshot[i] = static_cast<unsigned char>(i % 2 ? 255 : 0);
    std::strcpy(reinterpret_cast<char*>(state->recentFile0), "recent0.pmm");
    std::strcpy(reinterpret_cast<char*>(state->recentFile1), "recent1.pmm");
    std::strcpy(reinterpret_cast<char*>(state->recentFile2), "recent2.pmm");
    for (size_t i = 0; i < sizeof(state->customColorTable); ++i)
        state->customColorTable[i] = static_cast<unsigned char>(0x10 + i);
    std::strcpy(reinterpret_cast<char*>(state->sjisOut), "export.vmd");
    std::strcpy(state->statusText, "ready");
    state->scrollCbSize = sizeof(SCROLLINFO);
    state->scrollFMask = SIF_ALL;
    state->scrollNMin = 0; state->scrollNMax = 120; state->scrollNPage = 16; state->scrollNPos = 4;
    state->timelineScrollNPage = 32; state->timelineScrollNPos = 90;
    state->projectedShadowDiffuseAlpha = 0.5f;
    state->projectedShadowAmbientIntensity = 0.25f;
    state->projectedShadowAmbientG = 0.35f;
    state->projectedShadowAmbientB = 0.45f;
    state->projectedShadowAmbientA = 0.85f;
    state->projectedShadowSpecularAlpha = 0.65f;
    state->hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x00010100));
    state->recordingWindow = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x00010200));
    state->floatingWindow = reinterpret_cast<HWND>(static_cast<uintptr_t>(0x00010300));
    state->accessoryRenderSplitOrder = 7;
    state->windowLayoutReady = 1;

    wchar_t aviOut[256] = L"C:\\out\\clip.avi";
    wchar_t imgOut[256] = L"C:\\out\\still.png";
    PathResolutionWorkspace ws{};
    std::wcscpy(ws.projectDirectory, L"C:\\mmd");
    std::wcscpy(ws.executableDirectory, L"C:\\mmd\\work");
    std::wcscpy(reinterpret_cast<wchar_t*>(ws.scratch), L"C:\\mmd\\last.avi");
    std::wcscpy(ws.resolvedPath, L"C:\\mmd\\bg.avi");
    D3DMATRIX lightVp{}, worldVp{}, rotMat{};
    lightVp._11 = 1.5f; lightVp._44 = 2.0f;
    worldVp._22 = 3.5f; worldVp._43 = -4.0f;
    rotMat._33 = 0.75f; rotMat._12 = 0.25f;
    WINDOWPLACEMENT placement{};
    placement.length = sizeof(WINDOWPLACEMENT);
    placement.showCmd = SW_SHOWMAXIMIZED;
    placement.rcNormalPosition = {10, 20, 1290, 740};

    plugins::LegacyMemoryCapacities caps{};
    caps.mirrors.aviOutputPath = aviOut;
    caps.mirrors.captureSavePath = imgOut;
    caps.mirrors.pathWorkspace = &ws;
    caps.mirrors.lightViewProjection = &lightVp;
    caps.mirrors.worldViewProjection = &worldVp;
    caps.mirrors.savedPlacement = &placement;
    caps.mirrors.viewRotationTransform = &rotMat;
    caps.mirrors.timelineRange[0] = 10; caps.mirrors.timelineRange[1] = 2;
    caps.mirrors.timelineRange[2] = 50; caps.mirrors.timelineRange[3] = 8;
    caps.mirrors.accessoryApplyGate = 1;
    caps.mirrors.frameRangeStartFrame = 15;
    caps.mirrors.morphFrameShift = 3;
    caps.mirrors.blinkStartFrame = 20;
    caps.mirrors.blinkEndFrame = 60;
    for (int i = 0; i < 7; ++i) caps.mirrors.rotationDialogTemp[i] = static_cast<float>(i) + 0.5f;
    caps.mirrors.modelEdgeComboCursor[0] = 4;
    caps.mirrors.modelEdgeComboCursor[1] = 9;
    caps.mirrors.modelEdgeComboCursor[2] = 2;
    caps.mirrors.aviCodecSelection = 5;

    plugins::LegacySceneMemory snap932(*state, caps, 7, 19);
    const auto& v = View(snap932);
    Check(v.record_time_base_ms == 0x0000001012345678LL, "record_time_base_ms");
    for (int i = 0; i < 7; ++i) Check(v.ui_enabled_cache[i] == ((i % 2) != 0), "ui_enabled_cache");
    Check(std::strcmp(v.ansi_buf_0, "recent0.pmm") == 0 &&
          std::strcmp(v.ansi_buf_1, "recent1.pmm") == 0 &&
          std::strcmp(v.ansi_buf_2, "recent2.pmm") == 0, "ansi_buf_0..2");
    Check(std::memcmp(v.custom_colors, state->customColorTable, sizeof(state->customColorTable)) == 0, "custom_colors");
    Check(std::strcmp(v.ansi_filename_buffer, "export.vmd") == 0, "ansi_filename_buffer");
    Check(std::strcmp(v.message_text, "ready") == 0, "message_text");
    Check(v.scrollinfo_list.cbSize == sizeof(SCROLLINFO) && v.scrollinfo_list.nMax == 120 && v.scrollinfo_list.nPos == 4, "scrollinfo_list");
    Check(v.scrollinfo_frames.cbSize == sizeof(SCROLLINFO) && v.scrollinfo_frames.nPage == 32 && v.scrollinfo_frames.nPos == 90, "scrollinfo_frames");
    Check(v.ui_material.Diffuse.a == 0.5f && v.ui_material.Ambient.r == 0.25f &&
          v.ui_material.Ambient.g == 0.35f && v.ui_material.Ambient.b == 0.45f &&
          v.ui_material.Ambient.a == 0.85f && v.ui_material.Specular.a == 0.65f, "ui_material");
    Check(v.hwnd_main == state->hwnd && v.rec_window_hwnd == state->recordingWindow &&
          v.separate_window_hwnd == state->floatingWindow, "window handles");
    Check(std::wcscmp(v.avi_output_path, aviOut) == 0 &&
          std::wcscmp(v.image_output_path, imgOut) == 0 &&
          std::wcscmp(v.root_dir, ws.projectDirectory) == 0 &&
          std::wcscmp(v.work_dir, ws.executableDirectory) == 0 &&
          std::wcscmp(v.last_output_path, reinterpret_cast<const wchar_t*>(ws.scratch)) == 0 &&
          std::wcscmp(v.avi_bg_filename, ws.resolvedPath) == 0, "mirror paths");
    Check(std::memcmp(&v.mat_light_view_proj, &lightVp, sizeof(lightVp)) == 0 &&
          std::memcmp(&v.mat_world_view_proj, &worldVp, sizeof(worldVp)) == 0 &&
          std::memcmp(&v.mat_rotate, &rotMat, sizeof(rotMat)) == 0, "mirror matrices");
    Check(std::memcmp(&v.saved_placement, &placement, sizeof(placement)) == 0, "saved_placement");
    Check(v.marquee_rect[0] == 10 && v.marquee_rect[1] == 2 &&
          v.marquee_rect[2] == 50 && v.marquee_rect[3] == 8 && v.op_dirty, "marquee_rect & op_dirty");
    Check(v.motion_range_start == 15 && v.blink_dialog_value == 3 &&
          v.blink_start_frame == 20 && v.blink_end_frame == 60, "range & blink");
    for (int i = 0; i < 7; ++i) Check(v.dialog_value_cache[i] == static_cast<float>(i) + 0.5f, "dialog_value_cache");
    Check(v.bone_combo_index == 4 && v.morph_combo_index == 9 &&
          v.category_combo_index == 2 && v.codec_combo_sel == 5, "combo & codec");

    const plugins::LegacyMmdLayout v926{plugins::LegacyMmdVersion::V926};
    plugins::LegacySceneMemory snap926(*state, caps, 7, 19, false, nullptr, false, nullptr, v926);
    const auto* raw926 = reinterpret_cast<const unsigned char*>(&snap926.Root());
    const auto check926 = [&](size_t off, const auto& expect) {
        Check(std::memcmp(raw926 + off, &expect, sizeof(expect)) == 0, "9.26 mirror/direct offset");
    };
    check926(0xA190C, caps.mirrors.frameRangeStartFrame);
    check926(0xA1910, caps.mirrors.morphFrameShift);
    check926(0xA1914, caps.mirrors.blinkStartFrame);
    check926(0xA1918, caps.mirrors.blinkEndFrame);
    check926(0xA1B48, state->accessoryRenderSplitOrder);
    check926(0xA1B58, caps.mirrors.rotationDialogTemp);
    check926(0xA1BA0, caps.mirrors.modelEdgeComboCursor);
    check926(0xA1D64, caps.mirrors.aviCodecSelection);
    check926(0xA1DB8, state->recordingWindow);
    check926(0xA1DD8, state->floatingWindow);
    const bool allowPaint = true;
    check926(0xA54D0, allowPaint);
    Check(std::strcmp(reinterpret_cast<const char*>(raw926 + 0xA54D1), "ready") == 0, "9.26 message_text");
    std::cout << "PASS 17 direct arrays, handles, x64 mirrors and 9.26 shifted offsets\n";
}
}
int main() {
    try {
        ExerciseEditorRefresh();
        ExerciseDragLists();
        ExerciseMirrorsAndDirectArrays();
        for (const unsigned pattern : {0u, 1u, 2u, 255u}) Exercise(pattern);
        auto source = std::make_unique<MMDAppState>();
        source->lightColor[0] = .8f;
        plugins::LegacySceneMemory omitted(*source, {}, 1, 2);
        const mmp::MMDLight9 zero{};
        Check(std::memcmp(&View(omitted).light, &zero, sizeof(zero)) == 0,
              "missing light synthesized from unrelated padding");
        std::cout << kScalarCount << " scalar mappings and complete light: reference readback, bool normalization, "
                     "source lifetime and write isolation passed (4 flag patterns)\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
