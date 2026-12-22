// Exercise the Facade through the public plugin lifecycle and a native scene
// service. The expected byte locations come from refs/mmd_plugin.h, independent
// of the production projection table.
#include "../../src/legacy_adapter/native_scene.hpp"
#include "../../sdk/mms/include/mms/ui.h"
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
struct ExpectedFlag { std::uint64_t bit; std::size_t offset; };
constexpr std::array<ExpectedFlag, 11> expected{{
    {MMS_SCENE_EDITOR_GROUND_SHADOW, 0x13E8},
    {MMS_SCENE_EDITOR_CHARACTER_TRANSPARENCY, 0x9FA72},
    {MMS_SCENE_EDITOR_CAMERA_LIGHT_TRACKING, 0x9FCA0},
    {MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME, 0x9FCA1},
    {MMS_SCENE_EDITOR_GROUND_SHADOW_TRANSPARENCY, 0x9FCA2},
    {MMS_SCENE_EDITOR_SELF_SHADOW, 0xA10F8},
    {MMS_SCENE_EDITOR_BLACK_BACKGROUND, 0xA1104},
    {MMS_SCENE_EDITOR_CHARACTER_HIDDEN, 0xA1105},
    {MMS_SCENE_EDITOR_WAV_ON_FRAME_MOVE, 0xA1106},
    {MMS_SCENE_EDITOR_FLOOR_VISIBLE, 0xA1107},
    {MMS_SCENE_EDITOR_WIREFRAME, 0xA1154},
}};
constexpr std::uint64_t allFlags = (UINT64_C(1) << 11) - 1;
constexpr std::size_t extent = 0xA1155, guard = 16;
constexpr std::uint8_t sentinel = 0xA5;

struct Image {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(extent + 2 * guard, sentinel);
    void* Data() { return bytes.data() + guard; }
    void CheckProjection(std::uint64_t enabled) const {
        auto wanted = std::vector<std::uint8_t>(bytes.size(), sentinel);
        for (const auto& flag : expected) wanted[guard + flag.offset] = (enabled & flag.bit) ? 1 : 0;
        // Comparing the entire allocation checks neighboring bools, padding,
        // unrelated legacy fields, and guards on both sides of the passed span.
        CHECK(bytes == wanted);
    }
};

struct Host {
    MmsHostV1 api{};
    MmsSceneApiV1 scene{};
    MmsUiCurveApiV1 curve{};
    MmsUiCurveRateStateV1 rate{Header<MmsUiCurveRateStateV1>()};
    MmsUiPointerApiV1 pointer{};
    MmsUiPointerStateV1 sample{Header<MmsUiPointerStateV1>()};
    MmsTimelineApiV1 timeline{};
    MmsSelectionApiV1 selection{};
    MmsPoseApiV1 pose{};
    MmsSceneEditApiV1 edit{};
    std::array<float, 3> weights{-0.125f, 0.0f, 1.25f};
    std::array<MmsPoseTrackStateV1, 5> tracks{{
        {0, 0x81}, {UINT32_MAX, 0}, {7, 1}, {1, 0x42}, {2, 0}
    }};
    std::array<MmsRegisteredMorphKeyV1, 6> morphKeys{{
        {0, 0, 0, 0, 6, -0.0f}, {0, 6, 3, 0, 7, -0.25f},
        {0, 7, 12, 6, 8, 0.625f, 0x81}, {0, 8, 27, 7, 0, 1.5f},
        {1, 1, 0, 0, 0, 0.5f}, {2, 2, 0, 0, 0, 0.125f}
    }};
    std::array<MmsLocalBonePoseV1, 2> local{{
        {{-0.0f, 0, 0}, {0, 0, 0, 1}, 0, 1, 1, 0, {3,4,-7}, {0,0,0,-1}, MMS_POSE_READOUT_PHYSICS},
        {{7.5f, 1.25f, -1}, {0.5f, -0.5f, 0, 0.75f}, 0x81, 0, 1, 0}
    }};
    std::array<MmsId, 2> boneIds{{{UINT64_C(0x100000003), 55}, {79, UINT64_C(0x200000005)}}};
    std::array<MmsRegisteredBoneKeyV1, 3> boneKeys{{
        {0, 0, 0, 0, 5, {-0.0f, 0, 0}, {0, 0, 0, 1}},
        {0, 5, 13, 0, 0, {1.25f, -7.5f, 3}, {0, .6f, 0, -.8f},
         {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 127}, 0x81, 0x42},
        {1, 1, 0, 0, 0, {}, {0, 0, 0, -1}}
    }};
    std::array<std::uint8_t, 3> boneMarks{0x41, 0, 0x80};
    MmsSceneEditorFlagsV1 flags{};
    MmsUiApiV1 ui{};
    MmsValue row{};
    unsigned releases = 0;
    MmsResult queryResult = MMS_OK, readResult = MMS_OK;
    unsigned queries = 0, reads = 0;
    bool validQuery = true, validReadHeader = true;
    std::function<void()> duringQuery, duringRead;

    template<class... Args> static MmsResult MMS_CALL Denied(Args...) { return MMS_E_UNSUPPORTED; }
    Host() {
        api.h = Header<MmsHostV1>(); api.context = this; api.queryService = Query;
        scene.h = Header<MmsSceneApiV1>(); scene.context = this;
        scene.acquire = Acquire; scene.release = Release; scene.objects = Objects;
        scene.readChannel = ReadChannel; scene.acquireTextureImage = Texture;
        scene.readEditorFlags = Read;
        curve = {Header<MmsUiCurveApiV1>(), this, Denied, Denied, Denied, Denied, ReadRateState};
        pointer = {Header<MmsUiPointerApiV1>(), this, ReadPointerState, Denied, Denied};
        timeline = {Header<MmsTimelineApiV1>(), this, ReadView, ReadAccessories, ReadModel, ReadLabels};
        selection.h = Header<MmsSelectionApiV1>(); selection.context = this;
        selection.readTimeline = Denied;
        selection.applyTimeline = Denied;
        selection.beginTimelineMove = Denied;
        selection.readTimelineRange = Denied;
        selection.beginMarquee = Denied;
        selection.readMarquee = Denied;
        selection.commitMarquee = Denied;
        selection.cancelMarquee = Denied;
        selection.readMarqueeResult = Denied;
        selection.readModelMembers = Denied;
        selection.applyModelMembers = Denied;
        selection.readModelMarks = ReadMarks;
        selection.readBoneEdits = Denied;
        selection.beginPanelMove = Denied;
        selection.readPanelRange = Denied;
        selection.beginPanelMarquee = Denied;
        selection.updatePanelMarquee = Denied;
        selection.readRows = Denied;
        selection.applyRows = Denied;
        selection.applyModelGroups = Denied;
        pose = {Header<MmsPoseApiV1>(), this, ReadLocalBones, Denied, ReadBoneKeys, ReadLocalMorphs,
                Denied, Denied, ReadMorphKeys, Denied, ReadTrackStates, ReadDisplayKeys, Denied, Denied};
        flags.h = Header<MmsSceneEditorFlagsV1>(); flags.known = allFlags;
    }
    static MmsResult MMS_CALL Query(void* context, MmsString id, std::uint32_t major,
        std::uint32_t minor, std::uint32_t bytes, void* out) {
        auto& self = *static_cast<Host*>(context);
        ++self.queries;
        constexpr char pointerId[] = MMS_UI_POINTER_SERVICE;
        if (id.data && id.bytes == sizeof(pointerId) - 1 && !std::memcmp(id.data, pointerId, id.bytes)) {
            if (major != 1 || minor || bytes != sizeof(self.pointer) || !out) return MMS_E_VERSION;
            if (self.duringQuery) self.duringQuery();
            if (self.queryResult) return self.queryResult;
            *static_cast<MmsUiPointerApiV1*>(out) = self.pointer;
            return MMS_OK;
        }
        constexpr char curveId[] = MMS_UI_CURVE_SERVICE;
        if (id.data && id.bytes == sizeof(curveId) - 1 && !std::memcmp(id.data, curveId, id.bytes)) {
            if (major != 1 || minor || bytes != sizeof(self.curve) || !out) return MMS_E_VERSION;
            if (self.duringQuery) self.duringQuery();
            if (self.queryResult) return self.queryResult;
            *static_cast<MmsUiCurveApiV1*>(out) = self.curve;
            return MMS_OK;
        }
        constexpr char poseId[] = MMS_POSE_SERVICE;
        if (id.data && id.bytes == sizeof(poseId) - 1 && !std::memcmp(id.data, poseId, id.bytes)) {
            if (major != 1 || minor || bytes != sizeof(self.pose) || !out) return MMS_E_VERSION;
            if (self.duringQuery) self.duringQuery();
            if (self.queryResult) return self.queryResult;
            *static_cast<MmsPoseApiV1*>(out) = self.pose;
            return MMS_OK;
        }
        constexpr char selectionId[] = MMS_SELECTION_SERVICE;
        if (id.data && id.bytes == sizeof(selectionId) - 1 && !std::memcmp(id.data, selectionId, id.bytes)) {
            if (major != 1 || minor || bytes != sizeof(self.selection) || !out) return MMS_E_VERSION;
            if (self.duringQuery) self.duringQuery();
            if (self.queryResult) return self.queryResult;
            *static_cast<MmsSelectionApiV1*>(out) = self.selection;
            return MMS_OK;
        }
        constexpr char service[] = MMS_TIMELINE_SERVICE;
        if (id.data && id.bytes == sizeof(service) - 1 && !std::memcmp(id.data, service, id.bytes)) {
            if (major != 1 || minor || bytes != sizeof(self.timeline) || !out) return MMS_E_VERSION;
            if (self.duringQuery) self.duringQuery();
            if (self.queryResult) return self.queryResult;
            *static_cast<MmsTimelineApiV1*>(out) = self.timeline;
            return MMS_OK;
        }
        if (id.data && id.bytes == 14 && !std::memcmp(id.data, "mms.scene.edit", 14)) {
            if (major != 1 || minor || bytes != sizeof(self.edit) || !out) return MMS_E_VERSION;
            *static_cast<MmsSceneEditApiV1*>(out) = self.edit;
            return MMS_OK;
        }
        if (id.data && id.bytes == 6 && !std::memcmp(id.data, "mms.ui", 6)) {
            if (major != 1 || minor || bytes != sizeof(self.ui) || !out) return MMS_E_VERSION;
            *static_cast<MmsUiApiV1*>(out) = self.ui;
            return MMS_OK;
        }
        self.validQuery = self.validQuery && id.data && id.bytes == 9 &&
            std::memcmp(id.data, "mms.scene", 9) == 0 && major == 1 && minor == 0 &&
            bytes == sizeof(MmsSceneApiV1) && out;
        if (self.duringQuery) self.duringQuery();
        if (self.queryResult != MMS_OK) return self.queryResult;
        if (!self.validQuery) return MMS_E_ARGUMENT;
        *static_cast<MmsSceneApiV1*>(out) = self.scene;
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadPointerState(void* context, MmsUiPointerStateV1* out) {
        auto& self = *static_cast<Host*>(context);
        ++self.reads;
        if (!out || out->h.size != sizeof(*out) || out->h.major != 1 || out->h.minor) return MMS_E_ARGUMENT;
        *out = self.sample;
        if (self.duringRead) self.duringRead();
        return self.readResult;
    }
    static MmsResult MMS_CALL ReadRateState(void* context, MmsUiCurveRateStateV1* out) {
        auto& self = *static_cast<Host*>(context);
        ++self.reads;
        if (!out || out->h.size != sizeof(*out) || out->h.major != 1 || out->h.minor) return MMS_E_ARGUMENT;
        *out = self.rate;
        if (self.duringRead) self.duringRead();
        return self.readResult;
    }
    static MmsResult MMS_CALL ReadView(void*, MmsTimelineViewV1* view, MmsTimelineKeyV1*, std::uint32_t) {
        *view = {Header<MmsTimelineViewV1>(), -6, 0, 5, 7};
        view->globalRowMask = (1u << MMS_TIMELINE_CAMERA) | (1u << MMS_TIMELINE_SHADOW);
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadAccessories(void*, MmsAccessoryTracksV1* out, MmsAccessoryTrackV1*, std::uint32_t) {
        *out = {Header<MmsAccessoryTracksV1>(), 0, UINT32_MAX};
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadModel(void* context, MmsModelTracksV1* out, MmsModelTrackV1* tracks,
        std::uint32_t capacity, MmsModelTimelineKeyV1* keys, std::uint32_t keyCapacity) {
        auto& self = *static_cast<Host*>(context);
        ++self.reads;
        if (self.duringRead) self.duringRead();
        if (self.readResult) return self.readResult;
        if (!out || out->h.size != sizeof(*out) || out->h.major != 1 || out->h.minor ||
            (!tracks && capacity) || (!keys && keyCapacity)) return MMS_E_ARGUMENT;
        if ((tracks && capacity < 4) || (keys && keyCapacity < 2)) {
            out->count = 4; out->view.keyCount = keys ? 2u : 0u;
            return MMS_E_MEMORY;
        }
        *out = {Header<MmsModelTracksV1>(), {{12, 34}, 56}, 78, {}, 4, 1, 1, 3};
        ReadView(context, &out->view, nullptr, 0);
        if (tracks) {
            tracks[0] = {MMS_TIMELINE_BONE, 0, 0, 0, 0};
            tracks[1] = {MMS_TIMELINE_DISPLAY, UINT32_MAX, 1, 1, 0};
            tracks[2] = {MMS_TIMELINE_GROUP, 2, 2, 2, MMS_TIMELINE_TRACK_FACIAL | MMS_TIMELINE_COLLAPSED};
            tracks[3] = {MMS_TIMELINE_MORPH, 0, 2, 2, MMS_TIMELINE_COLLAPSED};
        }
        if (keys) {
            out->view.keyCount = 2;
            keys[0] = {MMS_TIMELINE_MORPH, 0, UINT32_MAX, -5, MMS_TIMELINE_SELECTED};
            keys[1] = {MMS_TIMELINE_DISPLAY, UINT32_MAX, UINT32_MAX, -2, MMS_TIMELINE_KEY_PARTIAL};
        }
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadLabels(void* context, MmsModelTrackLabelsV1* inout, MmsModelTrackLabelV1* labels,
        std::uint32_t capacity, char* text, std::uint32_t textCapacity) {
        auto& self = *static_cast<Host*>(context);
        ++self.reads;
        if (self.duringRead) self.duringRead();
        if (self.readResult) return self.readResult;
        if (inout->object.id.lo != 12 || inout->object.id.hi != 34 || inout->object.generation != 56 ||
            inout->rowsRevision != 78) return MMS_E_STALE;
        const bool stored = inout->format == MMS_TIMELINE_TEXT_STORED;
        if (!stored && inout->format != MMS_TIMELINE_TEXT_UTF8) return MMS_E_ARGUMENT;
        const std::uint32_t width = stored ? 2u : 3u;
        inout->count = 4;
        inout->byteCount = 4 + width;
        if (labels && (capacity < inout->count || textCapacity < inout->byteCount)) return MMS_E_MEMORY;
        inout->groupCount = 3;
        if (labels) {
            labels[0] = {MMS_TIMELINE_BONE, 0, 0, MMS_TIMELINE_LABEL_EXPANDED, 0, 1, 0};
            labels[1] = {MMS_TIMELINE_DISPLAY, UINT32_MAX, 1, MMS_TIMELINE_LABEL_EXPANDED, 1, 1, 0};
            labels[2] = {MMS_TIMELINE_GROUP, 2, 2, 0, 2, width, 0};
            labels[3] = {MMS_TIMELINE_MORPH, 0, 2, MMS_TIMELINE_LABEL_MARKED, 2 + width, 1, 1};
            std::memcpy(text, stored ? "RD\x95\x5cME" : "RD\xe8\xa1\xa8ME", inout->byteCount);
        }
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadMarks(void* context, MmsModelMarksV1* inout, std::uint8_t* marks,
        std::uint32_t capacity) {
        auto& self = *static_cast<Host*>(context);
        ++self.reads;
        if (self.duringRead) self.duringRead();
        if (self.readResult) return self.readResult;
        if (!inout || inout->h.size != sizeof(*inout) || inout->h.major != 1 || inout->h.minor ||
            (!marks && capacity)) return MMS_E_ARGUMENT;
        // Slot 5 is not the active timeline model (slot 7).
        if (inout->object.id.lo != 12 || inout->object.id.hi != 34 || inout->object.generation != 56 ||
            (inout->modelSlot != UINT32_MAX && inout->modelSlot != 5)) return MMS_E_STALE;
        inout->boneCount = static_cast<std::uint32_t>(self.boneMarks.size());
        if (marks && capacity < inout->boneCount) return MMS_E_MEMORY;
        *inout = {Header<MmsModelMarksV1>(), {{12, 34}, 56}, 123, 456, 5, 3, 1, 0x42, {7, -1, 5, 0}, 1, 8};
        if (marks) std::memcpy(marks, self.boneMarks.data(), self.boneMarks.size());
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadLocalBones(void* context, MmsLocalPoseViewV1* view, MmsLocalBonePoseV1* rows,
                                           std::uint32_t count, std::uint32_t first, MmsId* ids) {
        auto& self = *static_cast<Host*>(context);
        ++self.reads;
        if (self.duringRead) self.duringRead();
        if (self.readResult) return self.readResult;
        if (!view || view->h.size != sizeof(*view) || view->h.major != 1 || view->h.minor ||
            first || (!count && ids) || (rows == nullptr) != (count == 0) || count > self.local.size()) return MMS_E_ARGUMENT;
        if (view->object.id.lo != 12 || view->object.id.hi != 34 || view->object.generation != 56 ||
            (view->modelSlot != UINT32_MAX && view->modelSlot != 5)) return MMS_E_STALE;
        *view = {Header<MmsLocalPoseViewV1>(), {{12, 34}, 56}, 123, 456, 5, 2, -7, MMS_POSE_HAS_EDITS, 3, 0};
        if (count) std::memcpy(rows, self.local.data(), count * sizeof(*rows));
        if (ids) std::memcpy(ids, self.boneIds.data(), count * sizeof(*ids));
        return MMS_OK;
    }
    template<class View, class Row, std::size_t N>
    static MmsResult PoseRows(Host& self, View* view, Row* rows, std::uint32_t capacity,
                              const std::array<Row, N>& source, const View& header) {
        ++self.reads;
        if (self.duringRead) self.duringRead();
        if (self.readResult) return self.readResult;
        if (!view || view->h.size != sizeof(*view) || view->h.major != 1 || view->h.minor ||
            (rows == nullptr) != (capacity == 0)) return MMS_E_ARGUMENT;
        if (view->object.id.lo != 12 || view->object.id.hi != 34 || view->object.generation != 56 ||
            (view->modelSlot != UINT32_MAX && view->modelSlot != 5)) return MMS_E_STALE;
        if (rows && capacity < source.size()) return MMS_E_MEMORY;
        *view = header;
        if (rows) std::memcpy(rows, source.data(), source.size() * sizeof(*rows));
        return MMS_OK;
    }
    static MmsResult MMS_CALL ReadBoneKeys(void* context, MmsBoneKeySetV1* view, MmsRegisteredBoneKeyV1* rows,
                                          std::uint32_t capacity) {
        auto& self = *static_cast<Host*>(context);
        return PoseRows(self, view, rows, capacity, self.boneKeys,
            MmsBoneKeySetV1{Header<MmsBoneKeySetV1>(), {{12, 34}, 56}, 123, 456, UINT64_C(0x100000002), 5, 2, 12, 3, 6, -7});
    }
    static MmsResult MMS_CALL ReadMorphKeys(void* context, MmsMorphKeySetV1* view, MmsRegisteredMorphKeyV1* rows,
                                           std::uint32_t capacity) {
        auto& self = *static_cast<Host*>(context);
        return PoseRows(self, view, rows, capacity, self.morphKeys,
            MmsMorphKeySetV1{Header<MmsMorphKeySetV1>(), {{12, 34}, 56}, 123, 456, UINT64_C(0x100000003), 5, 3, 12, 6, 9, -7});
    }
    static MmsResult MMS_CALL ReadTrackStates(void* context, MmsPoseTrackViewV1* view, MmsPoseTrackStateV1* rows,
                                             std::uint32_t capacity) {
        auto& self = *static_cast<Host*>(context);
        if (!view || view->reserved) return MMS_E_ARGUMENT;
        return PoseRows(self, view, rows, capacity, self.tracks,
            MmsPoseTrackViewV1{Header<MmsPoseTrackViewV1>(), {{12, 34}, 56}, 123, 456,
                UINT64_C(0x100000002), UINT64_C(0x100000003), 5, 2, 3, -7,
                MMS_POSE_HAS_BONE_CURSORS | MMS_POSE_HAS_BONE_ACTIVE |
                MMS_POSE_HAS_MORPH_CURSORS | MMS_POSE_HAS_MORPH_ACTIVE, 0, {UINT32_MAX, 0x81, {}}});
    }
    static MmsResult MMS_CALL ReadDisplayKeys(void* context, MmsDisplayKeySetV1* view,
            MmsRegisteredDisplayKeyV1* rows, std::uint32_t capacity, std::uint8_t* ik, std::uint32_t ikCapacity,
            MmsDisplayParentV1* parents, std::uint32_t parentCapacity) {
        auto& self = *static_cast<Host*>(context);
        if (rows && (ikCapacity < 2 || !parentCapacity)) return MMS_E_MEMORY;
        const std::array<MmsRegisteredDisplayKeyV1,1> keys{{{0,0,0,0,0xfe,0x80,3,0}}};
        const auto r = PoseRows(self,view,rows,capacity,keys,MmsDisplayKeySetV1{
            Header<MmsDisplayKeySetV1>(), {{12,34},56},123,456,UINT64_C(0x100000004),5,4,1,1,2,1,-7,0});
        if (r == MMS_OK && rows) {
            ik[0] = 0x81;
            ik[1] = 1;
            parents[0] = {-1,-1};
        }
        return r;
    }
    static MmsResult MMS_CALL ReadLocalMorphs(void* context, MmsLocalMorphViewV1* view, float* rows,
                                              std::uint32_t capacity) {
        auto& self = *static_cast<Host*>(context);
        ++self.reads;
        if (self.duringRead) self.duringRead();
        if (self.readResult) return self.readResult;
        if (!view || view->h.size != sizeof(*view) || view->h.major != 1 || view->h.minor ||
            view->reserved || (rows == nullptr) != (capacity == 0)) return MMS_E_ARGUMENT;
        if (view->object.id.lo != 12 || view->object.id.hi != 34 || view->object.generation != 56 ||
            (view->modelSlot != UINT32_MAX && view->modelSlot != 5)) return MMS_E_STALE;
        if (rows && capacity < self.weights.size()) return MMS_E_MEMORY;
        *view = {Header<MmsLocalMorphViewV1>(), {{12, 34}, 56}, 123, 456, UINT64_C(0x100000003), 5, 3, -7, 0};
        if (rows) std::memcpy(rows, self.weights.data(), self.weights.size() * sizeof(*rows));
        return MMS_OK;
    }
    static MmsResult MMS_CALL Read(void* context, MmsSceneEditorFlagsV1* out) {
        auto& self = *static_cast<Host*>(context);
        ++self.reads;
        self.validReadHeader = self.validReadHeader && out &&
            out->h.size == sizeof(*out) && out->h.major == 1 && out->h.minor == 0;
        if (self.duringRead) self.duringRead();
        if (out) *out = self.flags;
        // Deliberately write the response even on error: callers must stage it
        // before touching a legacy destination, rather than rely on our fake.
        return self.readResult;
    }
    static MmsResult MMS_CALL Acquire(void*, const MmsSceneQueryV1*, MmsSnapshotV1*) { return MMS_E_UNSUPPORTED; }
    static void MMS_CALL Release(void*, MmsHandle) {}
    static MmsResult MMS_CALL Objects(void*, MmsHandle, MmsSpan*) { return MMS_E_UNSUPPORTED; }
    static MmsResult MMS_CALL ReadChannel(void*, MmsHandle, MmsObjectRef, std::uint32_t, MmsSpan*) { return MMS_E_UNSUPPORTED; }
    static MmsResult MMS_CALL Texture(void*, MmsHandle, MmsObjectRef, MmsId, MmsHandle*) { return MMS_E_UNSUPPORTED; }
};

MmsPluginApiV1 Plugin() {
    MmsPluginApiV1 api{};
    CHECK(MMSPluginGetApi(1, 0, sizeof(api), &api) == MMS_OK);
    CHECK(api.h.size == sizeof(api) && api.h.major == 1 && api.h.minor == 0);
    CHECK(api.create && api.start && api.onEvent && api.stop && api.destroy);
    return api;
}
struct Session {
    Host host;
    MmsPluginApiV1 api = Plugin();
    MmsCreateInfoV1 info{};
    void* instance = nullptr;
    Session() { info.h = Header<MmsCreateInfoV1>(); }
    void Create() { CHECK(api.create(&host.api, &info, &instance) == MMS_OK && instance); }
    void Start() { CHECK(api.start(instance) == MMS_OK); }
    void Destroy() {
        if (instance) { api.destroy(instance); instance = nullptr; }
    }
    ~Session() {
        if (instance) { api.stop(instance); api.destroy(instance); }
    }
};

void RememberedModelRow() {
    Session session;
    auto& host = session.host;
    auto& ui = host.ui;
    ui.h = Header<MmsUiApiV1>(); ui.context = &host;
    ui.readProperty = [](void* context, MmsString id, MmsObjectRef object, MmsValue* out, MmsHandle* lease) -> MmsResult {
        auto& h = *static_cast<Host*>(context);
        if (std::string(id.data, id.bytes) != "mms.property.model.remembered_row" ||
            object.id.lo || object.id.hi || object.generation) return MMS_E_ARGUMENT;
        if (h.duringRead) h.duringRead();
        if (h.readResult) return h.readResult;
        *out = h.row; *lease = 78; return MMS_OK;
    };
    ui.releaseValue = [](void* context, MmsHandle lease) {
        if (lease == 78) ++static_cast<Host*>(context)->releases;
    };
    session.Create();
    std::uint32_t out = 999;
    CHECK(MMSFacadeReadModelRow(&out) == MMS_E_NOT_READY && out == 999);
    session.Start();
    host.row.type = MMS_VALUE_UINT;
    for (auto row : {0u, 2u, 1u, 255u}) {
        host.row.value.unsignedValue = row;
        CHECK(MMSFacadeReadModelRow(&out) == MMS_OK && out == row);
    }
    CHECK(host.queries == 2 && host.releases == 4);
    host.row.value.unsignedValue = 256;
    CHECK(MMSFacadeReadModelRow(&out) == MMS_E_FAILED && out == 255);
    host.row.type = MMS_VALUE_INT;
    CHECK(MMSFacadeReadModelRow(&out) == MMS_E_FAILED && out == 255 && host.releases == 6);
    host.duringRead = [&] { CHECK(MMSFacadeReadModelRow(&out) == MMS_E_BUSY); };
    host.readResult = MMS_E_STALE;
    CHECK(MMSFacadeReadModelRow(&out) == MMS_E_STALE && out == 255 && host.releases == 6);
    MmsResult worker = MMS_OK;
    std::thread other([&] { worker = MMSFacadeReadModelRow(&out); });
    other.join();
    CHECK(worker == MMS_E_THREAD && out == 255);
}

void CurveRateState() {
    MmsUiCurveRateStateV1 out{Header<MmsUiCurveRateStateV1>(), UINT32_MAX, UINT32_MAX};
    const auto read = [&] { return MMSFacadeReadCurveRateState(&out); };
    const auto reject = [&](MmsResult result) {
        const auto before = out;
        CHECK(read() == result && !std::memcmp(&before, &out, sizeof(out)));
    };
    MmsEventV1 closing{Header<MmsEventV1>()};
    closing.kind = MMS_EVENT_UI_CLOSING;
    {
        Session s;
        auto& host = s.host;
        auto& rate = host.rate;
        s.Create();
        reject(MMS_E_NOT_READY);
        s.Start();
        CHECK(MMSFacadeReadCurveRateState(nullptr) == MMS_E_ARGUMENT);
        --out.h.size;
        reject(MMS_E_ARGUMENT);
        out.h = Header<MmsUiCurveRateStateV1>();
        out.h.minor = 1;
        reject(MMS_E_ARGUMENT);
        out.h.minor = 0;
        CHECK(host.queries == 1);
        host.queryResult = MMS_E_NOT_FOUND;
        reject(MMS_E_NOT_FOUND);
        host.queryResult = MMS_OK;
        const auto complete = host.curve;
        host.curve.h.size = 48;
        reject(MMS_E_VERSION);
        host.curve.h = complete.h;
        host.curve.h.minor = 1;
        reject(MMS_E_VERSION);
        host.curve = complete;
        host.curve.readRateState = nullptr;
        reject(MMS_E_UNSUPPORTED);
        host.curve = complete;
        host.curve.hitTest = nullptr;
        reject(MMS_E_UNSUPPORTED);
        host.curve = complete;
        CHECK(!host.reads);

        rate.flags = MMS_UI_RATE_UNIFORM | MMS_UI_RATE_HAS_COPY;
        rate.dragHandle = MMS_UI_CURVE_SECOND;
        rate.controls = {14, 35, 97, 116};
        rate.clipboard[0] = {3, 4, 91, 125};
        rate.clipboard[5] = {0x80, 0xfe, 12, 0xff};
        host.duringQuery = [&] { reject(MMS_E_BUSY); };
        host.duringRead = [&] { reject(MMS_E_BUSY); CHECK(s.api.stop(s.instance) == MMS_E_BUSY); };
        CHECK(read() == MMS_OK && !std::memcmp(&out, &rate, sizeof(out)) && host.reads == 1);
        const auto queries = host.queries;
        host.duringQuery = host.duringRead = {};
        rate.flags = 0;
        rate.dragHandle = MMS_UI_CURVE_NONE;
        rate.clipboard[0].x1 = 0xff;
        CHECK(read() == MMS_OK && !std::memcmp(&out, &rate, sizeof(out)) && host.reads == 2);
        const auto before = out;
        MmsResult worker = MMS_OK;
        std::thread t([&] { worker = read(); });
        t.join();
        CHECK(worker == MMS_E_THREAD && !std::memcmp(&before, &out, sizeof(out)) && host.reads == 2);
        rate.controls.x1 = 23;
        host.readResult = MMS_E_STALE;
        reject(MMS_E_STALE);
        host.readResult = MMS_OK;
        ++rate.h.size;
        reject(MMS_E_VERSION);
        rate.h = Header<MmsUiCurveRateStateV1>();
        rate.flags = 0x80;
        reject(MMS_E_FAILED);
        rate.flags = 0;
        rate.dragHandle = 3;
        reject(MMS_E_FAILED);
        rate.dragHandle = MMS_UI_CURVE_NONE;
        rate.reserved = 1;
        reject(MMS_E_FAILED);
        rate.reserved = 0;
        host.duringRead = [&] { s.api.onEvent(s.instance, &closing); };
        reject(MMS_E_NOT_READY);
        const auto reads = host.reads;
        reject(MMS_E_NOT_READY);
        CHECK(host.queries == queries && host.reads == reads);
    }
    reject(MMS_E_NOT_READY);
    {
        Session s;
        s.Create();
        s.Start();
        s.host.duringQuery = [&] { s.api.onEvent(s.instance, &closing); };
        reject(MMS_E_NOT_READY);
        CHECK(s.host.queries == 2 && !s.host.reads);
    }
}

void PointerState() {
    MmsUiPointerStateV1 out{Header<MmsUiPointerStateV1>(), 11, 22, 33, 44};
    const auto read = [&] { return MMSFacadeReadPointerState(&out); };
    const auto reject = [&](MmsResult result) {
        const auto before = out;
        CHECK(read() == result && !std::memcmp(&before, &out, sizeof(out)));
    };
    MmsEventV1 closing{Header<MmsEventV1>()};
    closing.kind = MMS_EVENT_UI_CLOSING;
    {
        Session s;
        auto& host = s.host;
        s.Create();
        reject(MMS_E_NOT_READY);
        s.Start();
        CHECK(MMSFacadeReadPointerState(nullptr) == MMS_E_ARGUMENT);
        --out.h.size;
        reject(MMS_E_ARGUMENT);
        out.h = Header<MmsUiPointerStateV1>();
        out.h.minor = 1;
        reject(MMS_E_ARGUMENT);
        out.h.minor = 0;
        CHECK(host.queries == 1);
        host.queryResult = MMS_E_NOT_FOUND;
        reject(MMS_E_NOT_FOUND);
        host.queryResult = MMS_OK;
        const auto complete = host.pointer;
        --host.pointer.h.size;
        reject(MMS_E_VERSION);
        host.pointer = complete;
        host.pointer.h.minor = 1;
        reject(MMS_E_VERSION);
        host.pointer = complete;
        host.pointer.readState = nullptr;
        reject(MMS_E_UNSUPPORTED);
        host.pointer = complete;
        host.pointer.acquireViewportLock = nullptr;
        reject(MMS_E_UNSUPPORTED);
        host.pointer = complete;
        host.pointer.releaseViewportLock = nullptr;
        reject(MMS_E_UNSUPPORTED);
        host.pointer = complete;
        CHECK(!host.reads);

        host.sample = {Header<MmsUiPointerStateV1>(), -70000, 131071, INT32_MIN, INT32_MAX};
        host.duringQuery = [&] { reject(MMS_E_BUSY); };
        host.duringRead = [&] {
            reject(MMS_E_BUSY);
            MmsUiCurveRateStateV1 rate{Header<MmsUiCurveRateStateV1>()};
            CHECK(MMSFacadeReadCurveRateState(&rate) == MMS_E_BUSY && s.api.stop(s.instance) == MMS_E_BUSY);
        };
        CHECK(read() == MMS_OK && !std::memcmp(&out, &host.sample, sizeof(out)) && host.reads == 1);
        const auto queries = host.queries;
        host.duringQuery = host.duringRead = {};
        host.sample = {Header<MmsUiPointerStateV1>(), 0, -19, 251, -1};
        CHECK(read() == MMS_OK && !std::memcmp(&out, &host.sample, sizeof(out)) && host.reads == 2);
        const auto before = out;
        MmsResult worker = MMS_OK;
        std::thread t([&] { worker = read(); });
        t.join();
        CHECK(worker == MMS_E_THREAD && !std::memcmp(&before, &out, sizeof(out)) && host.reads == 2);
        host.sample.xPx = 123;
        host.readResult = MMS_E_STALE;
        reject(MMS_E_STALE);
        host.readResult = MMS_OK;
        ++host.sample.h.size;
        reject(MMS_E_VERSION);
        host.sample.h = Header<MmsUiPointerStateV1>();
        host.sample.h.major = 2;
        reject(MMS_E_VERSION);
        host.sample.h.major = 1;
        host.duringRead = [&] { s.api.onEvent(s.instance, &closing); };
        reject(MMS_E_NOT_READY);
        const auto reads = host.reads;
        reject(MMS_E_NOT_READY);
        CHECK(host.queries == queries && host.reads == reads);
    }
    reject(MMS_E_NOT_READY);
    {
        Session s;
        s.Create();
        s.Start();
        s.host.duringQuery = [&] { s.api.onEvent(s.instance, &closing); };
        reject(MMS_E_NOT_READY);
        CHECK(s.host.queries == 2 && !s.host.reads);
    }
}

void ModelTracks() {
    Session session;
    auto& host = session.host;
    session.Create();
    MmsModelTracksV1 out{Header<MmsModelTracksV1>()};
    const auto read = [&] { return MMSFacadeReadModelTracks(&out, nullptr, 0, nullptr, 0); };
    CHECK(read() == MMS_E_NOT_READY);
    session.Start();
    CHECK(MMSFacadeReadModelTracks(&out, nullptr, 1, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadModelTracks(&out, nullptr, 0, nullptr, 1) == MMS_E_ARGUMENT);
    --out.h.size;
    CHECK(read() == MMS_E_ARGUMENT && host.queries == 1);
    out.h = Header<MmsModelTracksV1>();

    const auto complete = host.timeline;
    host.timeline.h.size = 32;
    host.timeline.readModelTracks = nullptr;
    CHECK(read() == MMS_E_VERSION);
    host.timeline.h = complete.h;
    CHECK(read() == MMS_E_UNSUPPORTED);
    MmsTimelineViewV1 view{Header<MmsTimelineViewV1>()};
    CHECK(MMSFacadeReadTimeline(&view, nullptr, 0) == MMS_E_UNSUPPORTED);
    host.timeline = complete;
    host.timeline.h.minor = 1;
    CHECK(read() == MMS_E_VERSION && !host.reads && !out.count);
    host.timeline = complete;
    MmsResult nested = MMS_OK;
    host.duringQuery = [&] { nested = read(); };
    CHECK(read() == MMS_OK && nested == MMS_E_BUSY && host.reads == 1);
    host.duringQuery = {};
    CHECK(out.object.id.lo == 12 && out.object.generation == 56 && out.rowsRevision == 78 &&
          out.count == 4 && out.view.modelSlot == 7 && out.view.firstFrame == -6 && !out.view.keyCount);
    const auto queries = host.queries;
    MmsModelTrackV1 tracks[4]{};
    MmsModelTimelineKeyV1 keys[2]{};
    out.rowsRevision = 91;
    CHECK(MMSFacadeReadModelTracks(&out, tracks, 3, keys, 2) == MMS_E_MEMORY &&
          out.count == 4 && out.view.keyCount == 2 && out.rowsRevision == 91 && !keys[0].flags);
    CHECK(MMSFacadeReadModelTracks(&out, tracks, 4, keys, 1) == MMS_E_MEMORY && !tracks[3].flags);
    CHECK(MMSFacadeReadModelTracks(&out, tracks, 4, nullptr, 0) == MMS_OK &&
          !out.view.keyCount && tracks[3].flags == MMS_TIMELINE_COLLAPSED);
    CHECK(MMSFacadeReadModelTracks(&out, nullptr, 0, keys, 2) == MMS_OK &&
          out.view.keyCount == 2 && keys[1].flags == MMS_TIMELINE_KEY_PARTIAL);
    CHECK(MMSFacadeReadModelTracks(&out, tracks, 4, keys, 2) == MMS_OK && tracks[3].row == 2 &&
          tracks[3].kind == keys[0].kind && keys[0].frame == -5 && keys[0].slot == UINT32_MAX);
    CHECK(MMSFacadeReadTimeline(&view, nullptr, 0) == MMS_OK && view.modelSlot == out.view.modelSlot &&
          view.globalRowMask == 5 && out.view.globalRowMask == view.globalRowMask);
    MmsAccessoryTracksV1 list{Header<MmsAccessoryTracksV1>()};
    CHECK(MMSFacadeReadAccessoryTracks(&list, nullptr, 0) == MMS_OK && list.selectedSlot == UINT32_MAX);
    CHECK(host.queries == queries);

    host.readResult = MMS_E_STALE;
    nested = MMS_OK;
    host.duringRead = [&] { nested = read(); };
    CHECK(read() == MMS_E_STALE && nested == MMS_E_BUSY && out.view.keyCount == 2);
    host.duringRead = {};
    const auto reads = host.reads;
    MmsResult worker = MMS_OK;
    std::thread other([&] { worker = read(); });
    other.join();
    CHECK(worker == MMS_E_THREAD && host.reads == reads);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    CHECK(read() == MMS_E_NOT_READY && host.reads == reads && host.queries == queries);
}

void ModelTrackLabels() {
    Session session;
    auto& host = session.host;
    session.Create();
    MmsModelTrackLabelsV1 request{Header<MmsModelTrackLabelsV1>(), {{12, 34}, 56}, 78, MMS_TIMELINE_TEXT_STORED};
    const auto size = [&] { return MMSFacadeReadModelTrackLabels(&request, nullptr, 0, nullptr, 0); };
    CHECK(size() == MMS_E_NOT_READY);
    session.Start();
    MmsModelTrackLabelV1 labels[4]{};
    char text[8]{};
    const auto read = [&] { return MMSFacadeReadModelTrackLabels(&request, labels, 4, text, 7); };
    CHECK(MMSFacadeReadModelTrackLabels(&request, labels, 4, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadModelTrackLabels(&request, nullptr, 0, text, 7) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadModelTrackLabels(&request, nullptr, 0, nullptr, 1) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadModelTrackLabels(&request, nullptr, 1, nullptr, 0) == MMS_E_ARGUMENT);
    --request.h.size;
    CHECK(read() == MMS_E_ARGUMENT && host.queries == 1);
    request.h = Header<MmsModelTrackLabelsV1>();
    const auto complete = host.timeline;
    host.timeline.h.size = 40;
    CHECK(size() == MMS_E_VERSION);
    host.timeline = complete;
    host.timeline.readModelTrackLabels = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    MmsModelTracksV1 tracks{Header<MmsModelTracksV1>()};
    CHECK(MMSFacadeReadModelTracks(&tracks, nullptr, 0, nullptr, 0) == MMS_E_UNSUPPORTED && !host.reads);
    host.timeline = complete;
    CHECK(size() == MMS_OK && request.count == 4 && request.groupCount == 3 && request.byteCount == 6);
    const auto queries = host.queries;
    request.groupCount = 95;
    request.count = request.byteCount = 0;
    CHECK(MMSFacadeReadModelTrackLabels(&request, labels, 3, text, 7) == MMS_E_MEMORY &&
          request.count == 4 && request.byteCount == 6 && request.groupCount == 95 && !text[0] && !labels[3].kind);
    CHECK(MMSFacadeReadModelTrackLabels(&request, labels, 4, text, 5) == MMS_E_MEMORY &&
          request.groupCount == 95 && !text[0] && !labels[2].primaryBytes);
    CHECK(read() == MMS_OK && request.groupCount == 3 && labels[2].primaryBytes == 2 &&
          !labels[2].alternateBytes && labels[3].offset == 4 && labels[3].flags == MMS_TIMELINE_LABEL_MARKED &&
          !std::memcmp(text, "RD\x95\x5cME", 6));
    request.format = MMS_TIMELINE_TEXT_UTF8;
    CHECK(read() == MMS_OK && request.byteCount == 7 && labels[2].primaryBytes == 3 &&
          labels[3].offset == 5 && labels[3].alternateBytes == 1 && !std::memcmp(text, "RD\xe8\xa1\xa8ME", 7));
    ++request.object.generation;
    CHECK(read() == MMS_E_STALE && request.byteCount == 7 && text[6] == 'E');
    --request.object.generation;
    ++request.rowsRevision;
    MmsResult nested = MMS_OK;
    host.duringRead = [&] { nested = size(); };
    CHECK(read() == MMS_E_STALE && nested == MMS_E_BUSY && labels[3].offset == 5);
    host.duringRead = {};
    --request.rowsRevision;
    const auto reads = host.reads;
    MmsResult worker = MMS_OK;
    std::thread other([&] { worker = read(); });
    other.join();
    CHECK(worker == MMS_E_THREAD && host.reads == reads);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    CHECK(read() == MMS_E_NOT_READY && host.reads == reads && host.queries == queries);
}

void ModelMarks() {
    Session session;
    auto& host = session.host;
    session.Create();
    MmsModelMarksV1 view{Header<MmsModelMarksV1>(), {{12, 34}, 56}};
    view.modelSlot = UINT32_MAX;
    std::array<std::uint8_t, 4> marks{sentinel, sentinel, sentinel, sentinel};
    const auto size = [&] { return MMSFacadeReadModelMarks(&view, nullptr, 0); };
    const auto read = [&] { return MMSFacadeReadModelMarks(&view, marks.data(), 3); };
    CHECK(read() == MMS_E_NOT_READY);
    session.Start();
    CHECK(MMSFacadeReadModelMarks(nullptr, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadModelMarks(&view, nullptr, 1) == MMS_E_ARGUMENT);
    --view.h.size;
    CHECK(read() == MMS_E_ARGUMENT && host.queries == 1);
    view.h = Header<MmsModelMarksV1>();
    const auto complete = host.selection;
    host.selection.h.size = 120;
    CHECK(read() == MMS_E_VERSION);
    host.selection.h.size = 112;
    CHECK(read() == MMS_E_VERSION);
    host.selection.h.size = 104;
    CHECK(read() == MMS_E_VERSION);
    host.selection = complete;
    host.selection.h.minor = 1;
    CHECK(read() == MMS_E_VERSION);
    host.selection = complete;
    host.selection.readModelMarks = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.selection.readBoneEdits = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.selection.beginPanelMove = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.selection.readPanelRange = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.selection.beginPanelMarquee = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.selection.updatePanelMarquee = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.selection.h.size = offsetof(MmsSelectionApiV1, readRows);
    CHECK(read() == MMS_E_VERSION);
    host.selection = complete;
    host.selection.h.size = offsetof(MmsSelectionApiV1, applyModelGroups);
    CHECK(read() == MMS_E_VERSION);
    host.selection = complete;
    host.selection.applyModelGroups = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.selection.readRows = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.selection.applyRows = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.selection.readModelMembers = nullptr;
    CHECK(read() == MMS_E_UNSUPPORTED);
    host.selection = complete;
    host.queryResult = MMS_E_NOT_FOUND;
    CHECK(read() == MMS_E_NOT_FOUND && !host.reads && !view.boneCount && marks[0] == sentinel);
    host.queryResult = MMS_OK;
    MmsResult nested = MMS_OK;
    host.duringQuery = [&] { nested = read(); };
    CHECK(size() == MMS_OK && nested == MMS_E_BUSY && host.reads == 1);
    host.duringQuery = {};
    CHECK(view.object.id.lo == 12 && view.object.id.hi == 34 && view.object.generation == 56 &&
          view.modelSlot == 5 && view.projectEpoch == 123 && view.sceneRevision == 456 && view.boneCount == 3 &&
          view.activeBone == 1 && view.displayMark == 0x42 && view.morphPanel[0] == 7 &&
          view.morphPanel[1] == -1 && view.morphPanel[2] == 5 && !view.morphPanel[3]);
    const auto queries = host.queries;
    view.boneCount = 0;
    view.activeBone = -1;
    const auto untouched = marks;
    CHECK(MMSFacadeReadModelMarks(&view, marks.data(), 2) == MMS_E_MEMORY &&
          view.boneCount == 3 && view.activeBone == -1 && marks == untouched);
    CHECK(read() == MMS_OK && view.activeBone == 1 && marks[0] == 0x41 && !marks[1] &&
          marks[2] == 0x80 && marks[3] == sentinel);
    host.boneMarks[2] = 0xff;
    CHECK(read() == MMS_OK && marks[2] == 0xff && view.sceneRevision == 456 && host.queries == queries);
    ++view.object.generation;
    CHECK(read() == MMS_E_STALE && marks[2] == 0xff);
    --view.object.generation;
    view.modelSlot = 7;
    CHECK(read() == MMS_E_STALE && view.modelSlot == 7);
    view.modelSlot = 5;
    MmsResult stop = MMS_OK;
    MmsTimelineViewV1 timeline{Header<MmsTimelineViewV1>()};
    host.duringRead = [&] {
        stop = session.api.stop(session.instance);
        nested = MMSFacadeReadTimeline(&timeline, nullptr, 0);
    };
    host.readResult = MMS_E_CANCELLED;
    CHECK(read() == MMS_E_CANCELLED && nested == MMS_E_BUSY && stop == MMS_E_BUSY && host.queries == queries);
    host.duringRead = {};
    host.readResult = MMS_OK;
    CHECK(read() == MMS_OK);
    const auto reads = host.reads;
    MmsResult worker = MMS_OK;
    std::thread other([&] { worker = read(); });
    other.join();
    CHECK(worker == MMS_E_THREAD && host.reads == reads);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    CHECK(read() == MMS_E_NOT_READY && host.reads == reads && host.queries == queries);
    session.Destroy();
    CHECK(read() == MMS_E_NOT_READY);

    // Retiring a client during query or read must prevent a successful
    // projection. A fresh instance negotiates its own independent table.
    for (const bool duringQuery : {true, false}) {
        Session next; next.Create(); next.Start();
        MmsEventV1 closing{};
        closing.h = Header<MmsEventV1>();
        closing.kind = MMS_EVENT_UI_CLOSING;
        auto close = [&] { next.api.onEvent(next.instance, &closing); };
        if (duringQuery) next.host.duringQuery = close;
        else next.host.duringRead = close;
        CHECK(read() == MMS_E_NOT_READY && next.host.queries == 2 && next.host.reads == (duringQuery ? 0u : 1u));
        CHECK(read() == MMS_E_NOT_READY && next.host.queries == 2 && next.host.reads == (duringQuery ? 0u : 1u));
    }
}

void LocalBones() {
    Session session;
    auto& host = session.host;
    session.Create();
    MmsLocalPoseViewV1 view{Header<MmsLocalPoseViewV1>(), {{12, 34}, 56}};
    view.modelSlot = UINT32_MAX;
    std::array<MmsLocalBonePoseV1, 3> rows{};
    rows.back().edited = sentinel;
    std::array<MmsId, 3> ids{};
    ids.back() = {sentinel, sentinel};
    const auto read = [&] { return MMSFacadeReadLocalBoneSamples(&view, rows.data(), 2, nullptr); };
    const auto readIds = [&] { return MMSFacadeReadLocalBoneSamples(&view, rows.data(), 2, ids.data()); };
    const auto rejected = [&](MmsResult status) {
        const auto before = view;
        const auto saved = rows;
        const auto originalIds = ids;
        CHECK(readIds() == status && !std::memcmp(&view, &before, sizeof(view)) &&
              !std::memcmp(ids.data(), originalIds.data(), ids.size() * sizeof(ids[0])) &&
              !std::memcmp(rows.data(), saved.data(), rows.size() * sizeof(rows[0])));
    };
    rejected(MMS_E_NOT_READY);
    session.Start();
    CHECK(MMSFacadeReadLocalBoneSamples(nullptr, nullptr, 0, nullptr) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadLocalBoneSamples(&view, nullptr, 1, nullptr) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadLocalBoneSamples(&view, nullptr, 1, ids.data()) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadLocalBoneSamples(&view, nullptr, 0, ids.data()) == MMS_E_ARGUMENT);
    --view.h.size;
    rejected(MMS_E_ARGUMENT);
    view.h = Header<MmsLocalPoseViewV1>();
    CHECK(host.queries == 1);
    const auto complete = host.pose;
    host.pose.h.size = offsetof(MmsPoseApiV1, applyLocalBones);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    ++host.pose.h.minor;
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.readLocalBones = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.applyLocalBones = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.readLocalMorphs = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.applyPoseBatch = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.h.size = offsetof(MmsPoseApiV1, applyBoneKeys);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.applyBoneKeys = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.h.size = offsetof(MmsPoseApiV1, readMorphKeys);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.readMorphKeys = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.h.size = offsetof(MmsPoseApiV1, applyMorphKeys);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.applyMorphKeys = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.h.size = offsetof(MmsPoseApiV1, readTrackStates);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.readTrackStates = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.h.size = offsetof(MmsPoseApiV1,readDisplayKeys);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.readDisplayKeys = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.h.size = offsetof(MmsPoseApiV1, applyDisplayKeys);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.applyDisplayKeys = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.h.size = offsetof(MmsPoseApiV1, previewDisplayKeys);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.previewDisplayKeys = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.readBoneKeys = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.queryResult = MMS_E_NOT_FOUND;
    rejected(MMS_E_NOT_FOUND);
    CHECK(!host.reads);
    host.queryResult = MMS_OK;
    MmsResult nested = MMS_OK;
    host.duringQuery = [&] { nested = read(); };
    CHECK(MMSFacadeReadLocalBoneSamples(&view, nullptr, 0, nullptr) == MMS_OK && nested == MMS_E_BUSY);
    host.duringQuery = {};
    CHECK(host.reads == 1 && view.modelSlot == 5 && view.frame == -7 && view.boneCount == 2 &&
          view.projectEpoch == 123 && view.sceneRevision == 456 && view.flags == MMS_POSE_HAS_EDITS &&
          view.physicsMode == 3 && !view.reserved);
    const auto queries = host.queries;
    CHECK(read() == MMS_OK && !std::memcmp(rows.data(), host.local.data(), sizeof(rows[0]) * 2) &&
          rows.back().edited == sentinel);
    const auto beforeIdRead = host.reads;
    CHECK(readIds() == MMS_OK && host.reads == beforeIdRead + 1 && host.queries == queries &&
          !std::memcmp(ids.data(), host.boneIds.data(), 2 * sizeof(ids[0])) &&
          ids.back().lo == sentinel && ids.back().hi == sentinel);
    host.local[1].translation[0] = -2.25f;
    host.local[1].edited = 0;
    host.local[1].flags = MMS_POSE_READOUT_PHYSICS;
    host.local[1].backupTranslation[0] = 11.5f;
    ++host.boneIds[1].hi;
    CHECK(readIds() == MMS_OK && ids[1].hi == host.boneIds[1].hi &&
          rows[1].translation[0] == -2.25f && !rows[1].edited && host.queries == queries &&
          rows[1].flags == MMS_POSE_READOUT_PHYSICS && rows[1].backupTranslation[0] == 11.5f);
    ++view.object.generation;
    rejected(MMS_E_STALE);
    --view.object.generation;
    view.modelSlot = 7;
    rejected(MMS_E_STALE);
    view.modelSlot = 5;
    MmsResult stop = MMS_OK;
    nested = MMS_OK;
    host.duringRead = [&] {
        stop = session.api.stop(session.instance);
        nested = read();
    };
    host.readResult = MMS_E_CANCELLED;
    rejected(MMS_E_CANCELLED);
    CHECK(nested == MMS_E_BUSY && stop == MMS_E_BUSY);
    host.duringRead = {};
    host.readResult = MMS_OK;
    CHECK(read() == MMS_OK);
    const auto reads = host.reads;
    MmsResult worker = MMS_OK;
    std::thread other([&] { worker = read(); });
    other.join();
    CHECK(worker == MMS_E_THREAD && host.reads == reads);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    rejected(MMS_E_NOT_READY);
    session.Destroy();
    rejected(MMS_E_NOT_READY);
    CHECK(host.reads == reads && host.queries == queries);
    for (const bool duringQuery : {true, false}) {
        Session next; next.Create(); next.Start();
        MmsEventV1 closing{Header<MmsEventV1>()};
        closing.kind = MMS_EVENT_UI_CLOSING;
        auto close = [&] { next.api.onEvent(next.instance, &closing); };
        if (duringQuery) next.host.duringQuery = close;
        else next.host.duringRead = close;
        CHECK(read() == MMS_E_NOT_READY);
        rejected(MMS_E_NOT_READY);
        CHECK(next.host.queries == 2 && next.host.reads == (duringQuery ? 0u : 1u));
    }
}

void LocalMorphs() {
    Session session;
    auto& host = session.host;
    session.Create();
    MmsLocalMorphViewV1 view{Header<MmsLocalMorphViewV1>(), {{12, 34}, 56}};
    view.modelSlot = UINT32_MAX;
    std::array<float, 4> rows{9, 8, 7, 6};
    const auto read = [&] { return MMSFacadeReadLocalMorphs(&view, rows.data(), 4); };
    CHECK(read() == MMS_E_NOT_READY);
    session.Start();
    CHECK(MMSFacadeReadLocalMorphs(&view, nullptr, 1) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadLocalMorphs(&view, nullptr, 0) == MMS_OK && view.modelSlot == 5 &&
          view.morphCount == 3 && view.poolGeneration == UINT64_C(0x100000003) && view.frame == -7);
    const auto queries = host.queries;
    view.morphCount = 0;
    const auto before = rows;
    CHECK(MMSFacadeReadLocalMorphs(&view, rows.data(), 2) == MMS_E_MEMORY && !view.morphCount && rows == before);
    ++view.object.generation;
    CHECK(read() == MMS_E_STALE && !view.morphCount && rows == before);
    --view.object.generation;
    MmsResult nested = MMS_OK;
    host.duringRead = [&] { nested = read(); };
    CHECK(read() == MMS_OK && nested == MMS_E_BUSY && view.morphCount == 3 && rows.back() == 6 &&
          !std::memcmp(rows.data(), host.weights.data(), 3 * sizeof(float)) && host.queries == queries);
    host.duringRead = {};
    host.weights[2] = .625f;
    CHECK(rows[2] == 1.25f && read() == MMS_OK && rows[2] == .625f);
    std::thread worker([&] { nested = read(); });
    worker.join();
    CHECK(nested == MMS_E_THREAD);
}
void PoseBatch() {
    struct Writer {
        MmsCommandDescV1 command{};
        MmsSceneEditSourceV1 source{Header<MmsSceneEditSourceV1>(), UINT64_C(0x100000009),
            MMS_SCENE_EDIT_SOURCE_HOST_COMMAND, MMS_SCENE_EDIT_SOURCE_READABLE};
        MmsPoseBatchV1 last{};
        MmsMorphWeightEditV1 weight{};
        MmsBoneKeySetV1 expected{};
        std::array<MmsBoneKeyDeltaV1, 2> changes{};
        MmsMorphKeySetV1 morphExpected{};
        MmsMorphKeyDeltaV1 morphChange{};
        MmsDisplayKeySetV1 displayExpected{};
        std::array<MmsDisplayKeyDeltaV1, 3> displayChanges{};
        unsigned morphWrites = 0, displayWrites = 0;
        unsigned registrations = 0, writes = 0, keyWrites = 0, releases = 0;
        MmsResult result = MMS_OK, repeated = MMS_OK;
        std::function<void()> beforeInvoke;
        bool dispatching = false, failCompletion = false;
    } writer;
    Session session;
    session.info.pluginId = {"test.pose", 9};
    auto& host = session.host;
    host.edit.h = Header<MmsSceneEditApiV1>();
    host.edit.context = &writer;
    // Deliberately no attachment provider or captured parent projection.
    host.edit.readEditSource = [](void* context, MmsSceneEditSourceV1* out) -> MmsResult {
        *out = static_cast<Writer*>(context)->source;
        return MMS_OK;
    };
    host.ui.h = Header<MmsUiApiV1>();
    host.ui.context = &writer;
    host.ui.registerCommand = [](void* context, const MmsCommandDescV1* desc, MmsHandle* handle) -> MmsResult {
        auto& w = *static_cast<Writer*>(context);
        if (desc->info.flags != MMS_COMMAND_INVOKE_ONLY || !desc->getState || !desc->invoke) return MMS_E_ARGUMENT;
        w.command = *desc;
        ++w.registrations;
        *handle = 42;
        return MMS_OK;
    };
    host.ui.unregisterItem = [](void* context, MmsHandle handle) -> MmsResult {
        if (handle != 42) return MMS_E_ARGUMENT;
        ++static_cast<Writer*>(context)->releases;
        return MMS_OK;
    };
    host.ui.invoke = [](void* context, MmsString id, MmsObjectRef target, MmsSpan args) -> MmsResult {
        auto& w = *static_cast<Writer*>(context);
        const auto& desc = w.command;
        if (id.bytes != desc.info.id.bytes || std::memcmp(id.data, desc.info.id.data, id.bytes)) return MMS_E_NOT_FOUND;
        MmsCommandStateV1 state{};
        if (auto r = desc.getState(desc.context, target, &state)) return r;
        if (!state.enabled) return MMS_E_NOT_READY;
        if (w.beforeInvoke) w.beforeInvoke();
        w.dispatching = true;
        const auto r = desc.invoke(desc.context, target, args, 0);
        w.repeated = desc.invoke(desc.context, target, args, 0);
        w.dispatching = false;
        if (w.failCompletion) throw std::runtime_error("UI completion failed");
        return r;
    };
    host.pose.context = &writer;
    host.pose.applyPoseBatch = [](void* context, const MmsPoseBatchV1* request) -> MmsResult {
        auto& w = *static_cast<Writer*>(context);
        if (!w.dispatching || !request->source || request->source != w.source.source ||
            request->modelCount != 1 || !request->models) return MMS_E_FAILED;
        const auto& model = request->models[0];
        if (model.morphEditCount != 1 || !model.morphs) return MMS_E_FAILED;
        w.weight = model.morphs[0];
        if (request->morphKeyCount) {
            const auto* keys = model.morphKeys;
            if (!keys || keys->count != 1 || !keys->changes ||
                keys->expected.poolGeneration != model.morphPoolGeneration) return MMS_E_FAILED;
            w.morphExpected = keys->expected;
            w.morphChange = keys->changes[0];
        }
        w.last = *request;
        w.last.models = nullptr;
        ++w.writes;
        return w.result;
    };
    host.pose.applyBoneKeys = [](void* context, const MmsBoneKeyBatchV1* request) -> MmsResult {
        auto& w = *static_cast<Writer*>(context);
        ++w.keyWrites;
        if (!w.dispatching || !request->source || request->source != w.source.source ||
            request->modelCount != 1 || request->reserved || !request->models) return MMS_E_FAILED;
        const auto& edit = request->models[0];
        if (edit.count != w.changes.size() || !edit.changes || edit.reserved) return MMS_E_FAILED;
        w.expected = edit.expected;
        std::memcpy(w.changes.data(), edit.changes, sizeof(w.changes));
        return w.result;
    };
    host.pose.applyMorphKeys = [](void* context, const MmsMorphKeyBatchV1* request) -> MmsResult {
        auto& w = *static_cast<Writer*>(context);
        ++w.morphWrites;
        if (!w.dispatching || !request->source || request->source != w.source.source ||
            request->modelCount != 1 || request->reserved || !request->models) return MMS_E_FAILED;
        const auto& edit = request->models[0];
        if (edit.count != 1 || !edit.changes || edit.reserved) return MMS_E_FAILED;
        w.morphExpected = edit.expected;
        w.morphChange = edit.changes[0];
        return w.result;
    };
    host.pose.applyDisplayKeys = [](void* context, const MmsDisplayKeyBatchV1* request) -> MmsResult {
        auto& w = *static_cast<Writer*>(context);
        ++w.displayWrites;
        if (!w.dispatching || !request->source || request->source != w.source.source ||
            request->modelCount != 1 || request->reserved || !request->models) return MMS_E_FAILED;
        const auto& edit = request->models[0];
        if (edit.count != w.displayChanges.size() || !edit.changes || edit.reserved) return MMS_E_FAILED;
        w.displayExpected = edit.expected;
        std::memcpy(w.displayChanges.data(), edit.changes, sizeof(w.displayChanges));
        return w.result;
    };
    const MmsMorphWeightEditV1 morph{1, .25f, .75f};
    const MmsPoseModelEditV1 model{{{12, 34}, 56}, 0, 57, 5, 0, 1, 0, nullptr, &morph};
    MmsPoseBatchV1 batch{Header<MmsPoseBatchV1>(), 123, 456, 0, -7, 1, &model};
    const auto apply = [&] { return MMSFacadeApplyPoseBatch(&batch); };
    // Remove a tail and patch its predecessor in the same command.
    MmsBoneKeyDeltaV1 changes[]{{host.boneKeys[0], host.boneKeys[0]}, {host.boneKeys[1], {}}};
    changes[0].after.next = 0;
    changes[1].after.slot = UINT32_MAX;
    const MmsBoneKeyModelEditV1 keys{
        {Header<MmsBoneKeySetV1>(), model.object, 123, 456, UINT64_C(0x100000002), 5, 2, 12, 3, 6, -7},
        2, 0, changes};
    MmsBoneKeyBatchV1 keyBatch{Header<MmsBoneKeyBatchV1>(), 0, 1, 0, &keys};
    const auto applyKeys = [&] { return MMSFacadeApplyBoneKeys(&keyBatch); };
    MmsMorphKeyDeltaV1 leaf{host.morphKeys[2], host.morphKeys[2]};
    leaf.after.weight = -.375f;
    leaf.after.selected = 1;
    const MmsMorphKeyModelEditV1 morphModel{
        {Header<MmsMorphKeySetV1>(), model.object, 123, 456, UINT64_C(0x100000003), 5, 3, 12, 6, 9, -7},
        1, 0, &leaf};
    const MmsMorphKeyBatchV1 validMorph{Header<MmsMorphKeyBatchV1>(), 0, 1, 0, &morphModel};
    auto morphBatch = validMorph;
    const auto applyMorph = [&] { return MMSFacadeApplyMorphKeys(&morphBatch); };
    const MmsRegisteredDisplayKeyV1 displayKey{0, 0, 0, 0, 0xfe, 0x80,
        MMS_DISPLAY_KEY_HAS_IK | MMS_DISPLAY_KEY_HAS_PARENTS, 0};
    const MmsDisplayKeyDeltaV1 displayChanges[]{
        {displayKey, MMS_DISPLAY_EDIT_VISIBLE, 0, 0xfe, 1},
        {displayKey, MMS_DISPLAY_EDIT_IK, 1, 1, 0},
        {displayKey, MMS_DISPLAY_EDIT_PARENT, 0, 0, 0, 0, {-1, -1}, {2, 3}, {}, {{61, 62}, 63}, {}, {64, 65}}
    };
    const MmsDisplayKeyModelEditV1 displayModel{
        {Header<MmsDisplayKeySetV1>(), model.object, 123, 456, UINT64_C(0x100000004), 5, 4, 1, 1, 2, 1, -7, 0},
        3, 0, displayChanges};
    const MmsDisplayKeyBatchV1 validDisplay{Header<MmsDisplayKeyBatchV1>(), 0, 1, 0, &displayModel};
    auto displayBatch = validDisplay;
    const auto applyDisplay = [&] { return MMSFacadeApplyDisplayKeys(&displayBatch); };
    session.Create();
    CHECK(apply() == MMS_E_NOT_READY && applyKeys() == MMS_E_NOT_READY && applyMorph() == MMS_E_NOT_READY);
    CHECK(applyDisplay() == MMS_E_NOT_READY);
    session.Start();
    CHECK(MMSFacadeApplyBoneKeys(nullptr) == MMS_E_ARGUMENT);
    const auto valid = keyBatch;
    const auto reject = [&] {
        CHECK(applyKeys() == MMS_E_ARGUMENT && !writer.registrations && !writer.keyWrites);
        keyBatch = valid;
    };
    keyBatch.source = writer.source.source; reject();
    --keyBatch.h.size; reject();
    ++keyBatch.h.minor; reject();
    ++keyBatch.reserved; reject();
    keyBatch.modelCount = 0; reject();
    keyBatch.modelCount = 256; reject();
    keyBatch.models = nullptr; reject();
    CHECK(MMSFacadeApplyMorphKeys(nullptr) == MMS_E_ARGUMENT);
    const auto rejectMorph = [&] {
        CHECK(applyMorph() == MMS_E_ARGUMENT && !writer.registrations && !writer.morphWrites);
        morphBatch = validMorph;
    };
    morphBatch.source = writer.source.source; rejectMorph();
    --morphBatch.h.size; rejectMorph();
    ++morphBatch.h.minor; rejectMorph();
    ++morphBatch.reserved; rejectMorph();
    morphBatch.modelCount = 0; rejectMorph();
    morphBatch.modelCount = 256; rejectMorph();
    morphBatch.models = nullptr; rejectMorph();
    CHECK(MMSFacadeApplyDisplayKeys(nullptr) == MMS_E_ARGUMENT);
    const auto rejectDisplay = [&] {
        CHECK(applyDisplay() == MMS_E_ARGUMENT && !writer.registrations && !writer.displayWrites);
        displayBatch = validDisplay;
    };
    displayBatch.source = writer.source.source; rejectDisplay();
    --displayBatch.h.size; rejectDisplay();
    ++displayBatch.h.size; rejectDisplay();
    ++displayBatch.h.major; rejectDisplay();
    ++displayBatch.h.minor; rejectDisplay();
    ++displayBatch.reserved; rejectDisplay();
    displayBatch.modelCount = 0; rejectDisplay();
    displayBatch.modelCount = 256; rejectDisplay();
    displayBatch.models = nullptr; rejectDisplay();
    batch.source = writer.source.source;
    CHECK(apply() == MMS_E_ARGUMENT && !writer.registrations);
    batch.source = 0;
    batch.h.size = offsetof(MmsPoseBatchV1, morphKeyCount);
    CHECK(apply() == MMS_E_ARGUMENT && !writer.registrations);
    batch.h = Header<MmsPoseBatchV1>();
    const auto completePose = host.pose;
    host.pose.h.size = offsetof(MmsPoseApiV1, applyDisplayKeys);
    CHECK(applyDisplay() == MMS_E_VERSION && writer.registrations == 1 && !writer.displayWrites);
    host.pose = completePose;
    host.pose.applyDisplayKeys = nullptr;
    CHECK(applyDisplay() == MMS_E_UNSUPPORTED && writer.registrations == 1 && !writer.displayWrites);
    host.pose = completePose;
    host.pose.h.size = offsetof(MmsPoseApiV1, previewDisplayKeys);
    CHECK(applyDisplay() == MMS_E_VERSION && writer.registrations == 1 && !writer.displayWrites);
    host.pose = completePose;
    host.pose.previewDisplayKeys = nullptr;
    CHECK(applyDisplay() == MMS_E_UNSUPPORTED && writer.registrations == 1 && !writer.displayWrites);
    host.pose = completePose;
    CHECK(applyDisplay() == MMS_E_NOT_READY && writer.registrations == 1 && !writer.displayWrites);
    CHECK(applyKeys() == MMS_E_NOT_READY && writer.registrations == 1 && !writer.keyWrites);
    CHECK(apply() == MMS_E_NOT_READY && writer.registrations == 1 && !writer.writes);
    CHECK(applyMorph() == MMS_E_NOT_READY && writer.registrations == 1 && !writer.morphWrites);
    writer.source.flags |= MMS_SCENE_EDIT_SOURCE_WRITABLE;
    CHECK(writer.command.invoke(writer.command.context, {}, {}, 0) == MMS_E_BUSY);
    MmsResult nested = MMS_OK;
    std::thread worker([&] { nested = apply(); });
    worker.join();
    CHECK(nested == MMS_E_THREAD && !writer.writes);
    std::thread keyWorker([&] { nested = applyKeys(); });
    keyWorker.join();
    CHECK(nested == MMS_E_THREAD && !writer.keyWrites);
    std::thread morphWorker([&] { nested = applyMorph(); });
    morphWorker.join();
    CHECK(nested == MMS_E_THREAD && !writer.morphWrites);
    std::thread displayWorker([&] { nested = applyDisplay(); });
    displayWorker.join();
    CHECK(nested == MMS_E_THREAD && !writer.displayWrites);
    writer.beforeInvoke = [&] { ++writer.source.source; };
    CHECK(apply() == MMS_E_STALE && !writer.writes);
    CHECK(applyKeys() == MMS_E_STALE && !writer.keyWrites);
    CHECK(applyMorph() == MMS_E_STALE && !writer.morphWrites);
    CHECK(applyDisplay() == MMS_E_STALE && !writer.displayWrites);
    writer.beforeInvoke = [&] { writer.source.flags = MMS_SCENE_EDIT_SOURCE_READABLE; };
    CHECK(apply() == MMS_E_NOT_READY && !writer.writes);
    writer.source.flags |= MMS_SCENE_EDIT_SOURCE_WRITABLE;
    CHECK(applyKeys() == MMS_E_NOT_READY && !writer.keyWrites);
    writer.source.flags |= MMS_SCENE_EDIT_SOURCE_WRITABLE;
    CHECK(applyMorph() == MMS_E_NOT_READY && !writer.morphWrites);
    writer.source.flags |= MMS_SCENE_EDIT_SOURCE_WRITABLE;
    CHECK(applyDisplay() == MMS_E_NOT_READY && !writer.displayWrites);
    writer.source.flags |= MMS_SCENE_EDIT_SOURCE_WRITABLE;
    writer.beforeInvoke = [&] { nested = applyDisplay(); };
    writer.result = MMS_E_CONFLICT;
    writer.failCompletion = true;
    CHECK(applyDisplay() == MMS_E_CONFLICT && nested == MMS_E_BUSY && writer.displayWrites == 1);
    writer.beforeInvoke = [&] {
        nested = applyMorph();
        displayBatch.models = nullptr;
    };
    writer.result = MMS_OK;
    CHECK(applyDisplay() == MMS_OK && nested == MMS_E_BUSY && writer.displayWrites == 2 &&
          !writer.writes && !writer.morphWrites && !writer.keyWrites && writer.repeated == MMS_E_BUSY &&
          !displayBatch.source && writer.registrations == 1 &&
          !std::memcmp(&writer.displayExpected, &displayModel.expected, sizeof(displayModel.expected)) &&
          !std::memcmp(writer.displayChanges.data(), displayChanges, sizeof(displayChanges)));
    displayBatch = validDisplay;
    writer.beforeInvoke = [&] { nested = applyMorph(); };
    writer.result = MMS_E_CONFLICT;
    writer.failCompletion = true;
    CHECK(applyMorph() == MMS_E_CONFLICT && nested == MMS_E_BUSY && writer.morphWrites == 1);
    writer.beforeInvoke = [&] {
        nested = applyKeys();
        morphBatch.models = nullptr;
    };
    writer.result = MMS_OK;
    CHECK(applyMorph() == MMS_OK && nested == MMS_E_BUSY && writer.morphWrites == 2 && !writer.keyWrites &&
          !writer.writes && writer.repeated == MMS_E_BUSY && !morphBatch.source && writer.registrations == 1 &&
          !std::memcmp(&writer.morphExpected, &morphModel.expected, sizeof(morphModel.expected)) &&
          !std::memcmp(&writer.morphChange, &leaf, sizeof(leaf)));
    morphBatch = validMorph;
    writer.beforeInvoke = [&] { nested = applyKeys(); };
    writer.result = MMS_E_STALE;
    writer.failCompletion = true;
    CHECK(applyKeys() == MMS_E_STALE && nested == MMS_E_BUSY && writer.keyWrites == 1);
    writer.result = MMS_OK;
    writer.beforeInvoke = [&] {
        nested = apply();
        keyBatch.models = nullptr; // dispatch already owns the header
    };
    CHECK(applyKeys() == MMS_OK && nested == MMS_E_BUSY && writer.keyWrites == 2 && !writer.writes &&
          writer.repeated == MMS_E_BUSY && !keyBatch.source && writer.registrations == 1 &&
          !std::memcmp(&writer.expected, &keys.expected, sizeof(keys.expected)) &&
          !std::memcmp(writer.changes.data(), changes, sizeof(changes)));
    keyBatch = valid;
    MmsCommandStateV1 idle{};
    CHECK(writer.command.getState(writer.command.context, {}, &idle) == MMS_OK && !idle.enabled);
    CHECK(writer.command.invoke(writer.command.context, {}, {}, 0) == MMS_E_BUSY && writer.keyWrites == 2);
    writer.failCompletion = false;
    writer.beforeInvoke = [&] { nested = apply(); };
    writer.result = MMS_E_STALE;
    CHECK(apply() == MMS_E_STALE && nested == MMS_E_BUSY && writer.writes == 1);
    writer.result = MMS_OK;
    writer.failCompletion = true;
    CHECK(apply() == MMS_OK && writer.writes == 2 && writer.repeated == MMS_E_BUSY && !batch.source &&
          writer.last.source == writer.source.source && writer.last.frame == batch.frame &&
          writer.last.sceneRevision == batch.sceneRevision && writer.last.projectEpoch == batch.projectEpoch &&
          writer.last.modelCount == 1 && !writer.last.morphKeyCount && writer.weight.after == morph.after);
    writer.failCompletion = false;
    auto combinedModel = model;
    combinedModel.morphPoolGeneration = morphModel.expected.poolGeneration;
    combinedModel.morphKeys = &morphModel;
    auto combined = batch;
    combined.models = &combinedModel;
    combined.morphKeyCount = 1;
    writer.beforeInvoke = [&] { ++writer.source.source; };
    CHECK(MMSFacadeApplyPoseBatch(&combined) == MMS_E_STALE && writer.writes == 2);
    writer.beforeInvoke = [&] {
        nested = applyMorph();
        combined.models = nullptr;
        combined.morphKeyCount = 0;
    };
    writer.morphExpected = {};
    writer.morphChange = {};
    writer.weight = {};
    CHECK(MMSFacadeApplyPoseBatch(&combined) == MMS_OK && nested == MMS_E_BUSY && writer.writes == 3 &&
          writer.morphWrites == 2 && writer.keyWrites == 2 && writer.repeated == MMS_E_BUSY &&
          writer.last.source == writer.source.source && writer.last.morphKeyCount == 1 &&
          !std::memcmp(&writer.morphExpected, &morphModel.expected, sizeof(morphModel.expected)) &&
          !std::memcmp(&writer.morphChange, &leaf, sizeof(leaf)) && writer.weight.after == morph.after);
    writer.beforeInvoke = [&] {
        MmsEventV1 event{};
        event.h = Header<MmsEventV1>();
        event.kind = MMS_EVENT_UI_CLOSING;
        session.api.onEvent(session.instance, &event);
    };
    CHECK(applyMorph() == MMS_E_NOT_READY && writer.morphWrites == 2);
    CHECK(applyDisplay() == MMS_E_NOT_READY && writer.displayWrites == 2);
    CHECK(applyKeys() == MMS_E_NOT_READY && writer.keyWrites == 2);
    CHECK(apply() == MMS_E_NOT_READY && writer.writes == 3 && writer.registrations == 1);
    CHECK(session.api.stop(session.instance) == MMS_OK && writer.releases == 1 &&
          apply() == MMS_E_NOT_READY && applyKeys() == MMS_E_NOT_READY && applyDisplay() == MMS_E_NOT_READY);
    session.Destroy();
    CHECK(applyKeys() == MMS_E_NOT_READY && applyMorph() == MMS_E_NOT_READY && writer.releases == 1);
    CHECK(applyDisplay() == MMS_E_NOT_READY && writer.displayWrites == 2);
}
void RegisteredBoneKeys() {
    Session session;
    auto& host = session.host;
    session.Create();
    session.Start();
    MmsBoneKeySetV1 view{Header<MmsBoneKeySetV1>(), {{12, 34}, 56}};
    view.modelSlot = UINT32_MAX;
    std::array<MmsRegisteredBoneKeyV1, 4> rows{};
    rows.back().selected = sentinel;
    const auto read = [&] { return MMSFacadeReadBoneKeys(&view, rows.data(), 4); };
    const auto rejected = [&](MmsResult status, std::uint32_t capacity = 4) {
        const auto before = view;
        const auto saved = rows;
        CHECK(MMSFacadeReadBoneKeys(&view, rows.data(), capacity) == status &&
              !std::memcmp(&view, &before, sizeof(view)) &&
              !std::memcmp(rows.data(), saved.data(), rows.size() * sizeof(rows[0])));
    };
    CHECK(MMSFacadeReadBoneKeys(nullptr, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadBoneKeys(&view, nullptr, 1) == MMS_E_ARGUMENT);
    ++view.h.minor;
    rejected(MMS_E_ARGUMENT);
    view.h = Header<MmsBoneKeySetV1>();
    CHECK(host.queries == 1);
    const auto complete = host.pose;
    host.pose.h.size = offsetof(MmsPoseApiV1, readBoneKeys);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.readLocalBones = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    host.pose.readBoneKeys = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    CHECK(!host.reads);
    MmsResult nested = MMS_OK;
    host.duringQuery = [&] { nested = read(); };
    CHECK(MMSFacadeReadBoneKeys(&view, nullptr, 0) == MMS_OK && nested == MMS_E_BUSY);
    host.duringQuery = {};
    CHECK(view.modelSlot == 5 && view.frame == -7 && view.boneCount == 2 && view.projectEpoch == 123 &&
          view.sceneRevision == 456 && view.poolGeneration == UINT64_C(0x100000002) &&
          view.keyCount == 3 && view.slotCount == 6 && view.capacity == 12);
    const auto queries = host.queries;
    view.keyCount = 999;
    rejected(MMS_E_MEMORY, 2);
    MmsLocalPoseViewV1 pose{Header<MmsLocalPoseViewV1>(), view.object};
    pose.modelSlot = view.modelSlot;
    nested = MMS_OK;
    host.duringRead = [&] { nested = MMSFacadeReadLocalBoneSamples(&pose, nullptr, 0, nullptr); };
    CHECK(read() == MMS_OK && nested == MMS_E_BUSY && view.keyCount == 3 &&
          !std::memcmp(rows.data(), host.boneKeys.data(), 3 * sizeof(rows[0])) && rows.back().selected == sentinel);
    host.duringRead = {};
    CHECK(MMSFacadeReadLocalBoneSamples(&pose, nullptr, 0, nullptr) == MMS_OK && host.queries == queries);
    host.boneKeys[1].interpolation[15] = 31;
    CHECK(rows[1].interpolation[15] == 127 && read() == MMS_OK && rows[1].interpolation[15] == 31);
    ++view.object.generation;
    rejected(MMS_E_STALE);
    --view.object.generation;
    host.readResult = MMS_E_CANCELLED;
    rejected(MMS_E_CANCELLED);
    host.readResult = MMS_OK;
    const auto reads = host.reads;
    MmsResult worker = MMS_OK;
    std::thread other([&] { worker = read(); });
    other.join();
    CHECK(worker == MMS_E_THREAD && host.reads == reads);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    rejected(MMS_E_NOT_READY);
    session.Destroy();
    rejected(MMS_E_NOT_READY);
    CHECK(host.queries == queries && host.reads == reads);
}

void RegisteredMorphKeys() {
    Session session;
    auto& host = session.host;
    session.Create();
    MmsMorphKeySetV1 view{Header<MmsMorphKeySetV1>(), {{12, 34}, 56}};
    view.modelSlot = UINT32_MAX;
    std::array<MmsRegisteredMorphKeyV1, 7> rows{};
    rows.back().selected = sentinel;
    const auto read = [&] { return MMSFacadeReadMorphKeys(&view, rows.data(), 7); };
    const auto rejected = [&](MmsResult status, std::uint32_t capacity = 7) {
        const auto before = view;
        const auto saved = rows;
        CHECK(MMSFacadeReadMorphKeys(&view, rows.data(), capacity) == status &&
              !std::memcmp(&view, &before, sizeof(view)) &&
              !std::memcmp(rows.data(), saved.data(), rows.size() * sizeof(rows[0])));
    };
    rejected(MMS_E_NOT_READY);
    session.Start();
    CHECK(MMSFacadeReadMorphKeys(nullptr, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadMorphKeys(&view, nullptr, 1) == MMS_E_ARGUMENT);
    --view.h.size;
    rejected(MMS_E_ARGUMENT);
    view.h = Header<MmsMorphKeySetV1>();
    CHECK(host.queries == 1);
    const auto complete = host.pose;
    host.pose.readMorphKeys = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    CHECK(!host.reads);
    MmsResult nested = MMS_OK;
    host.duringQuery = [&] { nested = read(); };
    CHECK(MMSFacadeReadMorphKeys(&view, nullptr, 0) == MMS_OK && nested == MMS_E_BUSY);
    host.duringQuery = {};
    CHECK(view.modelSlot == 5 && view.frame == -7 && view.morphCount == 3 && view.projectEpoch == 123 &&
          view.sceneRevision == 456 && view.poolGeneration == UINT64_C(0x100000003) &&
          view.keyCount == 6 && view.slotCount == 9 && view.capacity == 12);
    const auto queries = host.queries;
    view.keyCount = 999;
    rejected(MMS_E_MEMORY, 5);
    MmsLocalMorphViewV1 local{Header<MmsLocalMorphViewV1>(), view.object};
    local.modelSlot = view.modelSlot;
    nested = MMS_OK;
    host.duringRead = [&] { nested = MMSFacadeReadLocalMorphs(&local, nullptr, 0); };
    CHECK(read() == MMS_OK && nested == MMS_E_BUSY && view.keyCount == 6 &&
          !std::memcmp(rows.data(), host.morphKeys.data(), host.morphKeys.size() * sizeof(rows[0])) &&
          rows.back().selected == sentinel);
    host.duringRead = {};
    CHECK(MMSFacadeReadLocalMorphs(&local, nullptr, 0) == MMS_OK && local.poolGeneration == view.poolGeneration &&
          local.morphCount == view.morphCount && local.frame == view.frame && host.queries == queries);
    host.morphKeys[2].weight = 1.125f;
    host.morphKeys[2].selected = 0;
    CHECK(rows[2].weight == .625f && rows[2].selected == 0x81 && read() == MMS_OK &&
          rows[2].weight == 1.125f && !rows[2].selected);
    ++view.object.generation;
    rejected(MMS_E_STALE);
    --view.object.generation;
    host.readResult = MMS_E_CANCELLED;
    rejected(MMS_E_CANCELLED);
    host.readResult = MMS_OK;
    const auto reads = host.reads;
    MmsResult worker = MMS_OK;
    std::thread other([&] { worker = read(); });
    other.join();
    CHECK(worker == MMS_E_THREAD && host.reads == reads);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    rejected(MMS_E_NOT_READY);
    session.Destroy();
    rejected(MMS_E_NOT_READY);
    CHECK(host.queries == queries && host.reads == reads);
}

void TrackStates() {
    Session session;
    auto& host = session.host;
    session.Create();
    MmsPoseTrackViewV1 view{Header<MmsPoseTrackViewV1>(), {{12, 34}, 56}};
    view.modelSlot = UINT32_MAX;
    std::array<MmsPoseTrackStateV1, 6> rows{};
    rows.back().active = sentinel;
    const auto read = [&] { return MMSFacadeReadTrackStates(&view, rows.data(), 6); };
    const auto rejected = [&](MmsResult status, std::uint32_t capacity = 6) {
        const auto before = view;
        const auto saved = rows;
        CHECK(MMSFacadeReadTrackStates(&view, rows.data(), capacity) == status &&
              !std::memcmp(&view, &before, sizeof(view)) &&
              !std::memcmp(rows.data(), saved.data(), rows.size() * sizeof(rows[0])));
    };
    rejected(MMS_E_NOT_READY);
    session.Start();
    CHECK(MMSFacadeReadTrackStates(nullptr, nullptr, 0) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadTrackStates(&view, nullptr, 1) == MMS_E_ARGUMENT);
    --view.h.size;
    rejected(MMS_E_ARGUMENT);
    view.h = Header<MmsPoseTrackViewV1>();
    CHECK(host.queries == 1);
    const auto complete = host.pose;
    host.pose.h.size = offsetof(MmsPoseApiV1, readTrackStates);
    rejected(MMS_E_VERSION);
    host.pose = complete;
    host.pose.readTrackStates = nullptr;
    rejected(MMS_E_UNSUPPORTED);
    host.pose = complete;
    CHECK(!host.reads);
    MmsResult nested = MMS_OK;
    host.duringQuery = [&] { nested = read(); };
    CHECK(MMSFacadeReadTrackStates(&view, nullptr, 0) == MMS_OK && nested == MMS_E_BUSY);
    host.duringQuery = {};
    CHECK(view.projectEpoch == 123 && view.sceneRevision == 456 && view.modelSlot == 5 && view.frame == -7 &&
          view.boneCount == 2 && view.morphCount == 3 && view.bonePoolGeneration == UINT64_C(0x100000002) &&
          view.morphPoolGeneration == UINT64_C(0x100000003) && view.flags == 15 && !view.reserved &&
          view.display.cursor == UINT32_MAX && view.display.active == 0x81);
    const auto queries = host.queries;
    view.frame = 1234;
    view.display = {};
    rejected(MMS_E_MEMORY, 4);
    ++view.object.generation;
    rejected(MMS_E_STALE);
    --view.object.generation;
    host.readResult = MMS_E_CANCELLED;
    rejected(MMS_E_CANCELLED);
    host.readResult = MMS_OK;
    MmsMorphKeySetV1 keys{Header<MmsMorphKeySetV1>(), view.object};
    keys.modelSlot = view.modelSlot;
    nested = MMS_OK;
    host.duringRead = [&] { nested = MMSFacadeReadMorphKeys(&keys, nullptr, 0); };
    CHECK(read() == MMS_OK && nested == MMS_E_BUSY && view.frame == -7 &&
          view.display.cursor == UINT32_MAX && view.display.active == 0x81 &&
          !std::memcmp(rows.data(), host.tracks.data(), host.tracks.size() * sizeof(rows[0])) &&
          rows.back().active == sentinel);
    host.duringRead = {};
    CHECK(MMSFacadeReadMorphKeys(&keys, nullptr, 0) == MMS_OK && keys.poolGeneration == view.morphPoolGeneration);
    host.tracks[2] = {8, 0};
    CHECK(rows[2].cursor == 7 && rows[2].active && read() == MMS_OK &&
          rows[2].cursor == 8 && !rows[2].active && view.sceneRevision == 456);
    MmsDisplayKeySetV1 display{Header<MmsDisplayKeySetV1>(),view.object};
    display.modelSlot = UINT32_MAX;
    CHECK(MMSFacadeReadDisplayKeys(&display,nullptr,0,nullptr,0,nullptr,0) == MMS_OK &&
          display.poolGeneration == UINT64_C(0x100000004) && display.ikCount == 2 && display.parentCount == 1);
    MmsRegisteredDisplayKeyV1 record{};
    std::uint8_t enabled[2]{};
    MmsDisplayParentV1 parent{};
    auto displayRead = [&]{return MMSFacadeReadDisplayKeys(&display,&record,1,enabled,2,&parent,1);};
    CHECK(MMSFacadeReadDisplayKeys(&display,&record,1,nullptr,2,&parent,1) == MMS_E_ARGUMENT);
    CHECK(MMSFacadeReadDisplayKeys(&display,&record,1,enabled,1,&parent,1) == MMS_E_MEMORY && !record.visible);
    CHECK(displayRead() == MMS_OK && record.visible == 0xfe && record.selected == 0x80 &&
          enabled[0] == 0x81 && enabled[1] == 1 && parent.modelIndex == -1 && parent.boneIndex == -1);
    std::thread displayWorker([&] { nested = displayRead(); });
    displayWorker.join();
    CHECK(nested == MMS_E_THREAD);
    const auto reads = host.reads;
    std::thread worker([&] { nested = read(); });
    worker.join();
    CHECK(nested == MMS_E_THREAD);
    MmsEventV1 closing{Header<MmsEventV1>()};
    closing.kind = MMS_EVENT_UI_CLOSING;
    session.api.onEvent(session.instance, &closing);
    rejected(MMS_E_NOT_READY);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    session.Destroy();
    rejected(MMS_E_NOT_READY);
    CHECK(host.queries == queries && host.reads == reads);
}

void Negotiation() {
    const auto verifyRejected = [](std::uint32_t major, std::uint32_t minor, std::uint32_t bytes) {
        MmsPluginApiV1 api;
        std::memset(&api, sentinel, sizeof(api));
        const auto before = api;
        CHECK(MMSPluginGetApi(major, minor, bytes, &api) != MMS_OK);
        CHECK(std::memcmp(&api, &before, sizeof(api)) == 0);
    };
    verifyRejected(0, 0, sizeof(MmsPluginApiV1));
    verifyRejected(2, 0, sizeof(MmsPluginApiV1));
    verifyRejected(1, 1, sizeof(MmsPluginApiV1));
    verifyRejected(1, 0, sizeof(MmsPluginApiV1) - 1);
    CHECK(MMSPluginGetApi(1, 0, sizeof(MmsPluginApiV1), nullptr) != MMS_OK);

    Session session;
    const auto rejectedCreate = [&] {
        void* out = reinterpret_cast<void*>(std::uintptr_t(0x1234));
        CHECK(session.api.create(&session.host.api, &session.info, &out) != MMS_OK);
        CHECK(out == reinterpret_cast<void*>(std::uintptr_t(0x1234)));
    };
    for (const auto header : {MmsHeader{sizeof(MmsHostV1) - 1, 1, 0},
             MmsHeader{sizeof(MmsHostV1), 2, 0}, MmsHeader{sizeof(MmsHostV1), 1, 1}}) {
        session.host.api.h = header; rejectedCreate();
    }
    session.host.api.h = Header<MmsHostV1>();
    session.host.api.queryService = nullptr; rejectedCreate();
    session.host.api.queryService = Host::Query;
    for (const auto header : {MmsHeader{sizeof(MmsCreateInfoV1) - 1, 1, 0},
             MmsHeader{sizeof(MmsCreateInfoV1), 2, 0}, MmsHeader{sizeof(MmsCreateInfoV1), 1, 1}}) {
        session.info.h = header; rejectedCreate();
    }
    session.info.h = Header<MmsCreateInfoV1>();
    void* untouched = reinterpret_cast<void*>(std::uintptr_t(0x1234));
    CHECK(session.api.create(nullptr, &session.info, &untouched) != MMS_OK);
    CHECK(session.api.create(&session.host.api, nullptr, &untouched) != MMS_OK);
    CHECK(untouched == reinterpret_cast<void*>(std::uintptr_t(0x1234)));
    CHECK(session.api.create(&session.host.api, &session.info, nullptr) != MMS_OK);
    session.Create();
    CHECK(session.host.queries == 0);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    Image image;
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
}

void Projection() {
    Session session; session.Create();
    void* duplicate = reinterpret_cast<void*>(std::uintptr_t(0x1234));
    CHECK(session.api.create(&session.host.api, &session.info, &duplicate) == MMS_E_CONFLICT);
    CHECK(duplicate == reinterpret_cast<void*>(std::uintptr_t(0x1234)));
    session.Start(); session.Start();
    CHECK(session.host.queries == 1 && session.host.validQuery);
    CHECK(session.api.create(&session.host.api, &session.info, &duplicate) == MMS_E_CONFLICT);
    const auto checkFlags = [&](std::uint64_t enabled) {
        session.host.flags.enabled = enabled;
        Image image;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
        image.CheckProjection(enabled);
    };
    checkFlags(0); checkFlags(allFlags);
    for (const auto& flag : expected) checkFlags(flag.bit);
    checkFlags(MMS_SCENE_EDITOR_FLOOR_VISIBLE | MMS_SCENE_EDITOR_SELF_SHADOW |
        MMS_SCENE_EDITOR_PLAY_FROM_CURRENT_FRAME | (UINT64_C(1) << 60));
    CHECK(session.host.validReadHeader);

    Image image;
    auto before = image.bytes;
    const auto reads = session.host.reads;
    CHECK(MMSFacadeProjectEditorFlags(nullptr, extent) != MMS_OK);
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent - 1) != MMS_OK);
    CHECK(image.bytes == before && session.host.reads == reads);
    for (const auto result : {MMS_E_STALE, MMS_E_BUSY, MMS_E_NOT_READY, MMS_E_FAILED}) {
        session.host.readResult = result;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == result);
        CHECK(image.bytes == before);
    }
    session.host.readResult = MMS_OK;
    for (const auto header : {MmsHeader{sizeof(MmsSceneEditorFlagsV1) - 1, 1, 0},
             MmsHeader{sizeof(MmsSceneEditorFlagsV1), 2, 0}, MmsHeader{sizeof(MmsSceneEditorFlagsV1), 1, 1}}) {
        session.host.flags.h = header;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) != MMS_OK);
        CHECK(image.bytes == before);
    }
    session.host.flags.h = Header<MmsSceneEditorFlagsV1>();
    for (const auto& flag : expected) {
        session.host.flags.known = allFlags & ~flag.bit;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) != MMS_OK);
        CHECK(image.bytes == before);
    }
    session.host.flags.known = allFlags;

    MmsResult workerStart = MMS_OK, workerStop = MMS_OK, workerProject = MMS_OK;
    const auto workerReads = session.host.reads, workerQueries = session.host.queries;
    std::thread worker([&] {
        workerStart = session.api.start(session.instance);
        workerStop = session.api.stop(session.instance);
        workerProject = MMSFacadeProjectEditorFlags(image.Data(), extent);
    });
    worker.join();
    CHECK(workerStart == MMS_E_THREAD && workerStop == MMS_E_THREAD && workerProject == MMS_E_THREAD);
    CHECK(image.bytes == before && session.host.reads == workerReads && session.host.queries == workerQueries);

    CHECK(session.api.stop(session.instance) == MMS_OK);
    CHECK(session.api.stop(session.instance) == MMS_OK);
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
    session.Destroy();
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
    session.Create(); session.Start();
    session.host.flags.enabled = MMS_SCENE_EDITOR_WIREFRAME;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
    image.CheckProjection(MMS_SCENE_EDITOR_WIREFRAME);
}

void FailedStarts() {
    const auto run = [](const std::function<void(Host&)>& damage) {
        Session session; session.Create();
        damage(session.host);
        CHECK(session.api.start(session.instance) != MMS_OK);
        CHECK(session.host.queries == 1 && session.host.reads == 0);
        Image image; const auto before = image.bytes;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
        CHECK(image.bytes == before);
        CHECK(session.api.stop(session.instance) == MMS_OK);
        CHECK(session.api.stop(session.instance) == MMS_OK);
        session.Destroy();
        // A failed start must not retain the global projection owner and block
        // a subsequent independent plugin instance.
        Host replacement;
        session.host.api = replacement.api;
        session.host.api.context = &replacement;
        session.Create(); session.Start();
        replacement.flags.enabled = MMS_SCENE_EDITOR_GROUND_SHADOW;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
        image.CheckProjection(MMS_SCENE_EDITOR_GROUND_SHADOW);
        CHECK(session.api.stop(session.instance) == MMS_OK);
        session.Destroy();
    };
    for (const auto result : {MMS_E_NOT_FOUND, MMS_E_UNSUPPORTED, MMS_E_FAILED})
        run([=](Host& host) { host.queryResult = result; });
    run([](Host& host) { host.scene.readEditorFlags = nullptr; });
    run([](Host& host) { host.scene.h.size = sizeof(MmsSceneApiV1) - 1; });
    run([](Host& host) { host.scene.h.major = 2; });
    run([](Host& host) { host.scene.h.minor = 1; });

    Session retry;
    retry.Create();
    retry.host.queryResult = MMS_E_NOT_FOUND;
    CHECK(retry.api.start(retry.instance) == MMS_E_NOT_FOUND);
    retry.host.queryResult = MMS_OK;
    retry.Start();
    CHECK(retry.host.queries == 2);
    Image image;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
    image.CheckProjection(0);
    CHECK(retry.api.stop(retry.instance) == MMS_OK);
    CHECK(retry.api.start(retry.instance) == MMS_E_NOT_READY);
    const auto before = image.bytes;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
    CHECK(image.bytes == before);
}

void ReentrantLifecycle() {
    Session session; session.Create();
    MmsResult duringStart = MMS_OK;
    session.host.duringQuery = [&] { duringStart = session.api.stop(session.instance); };
    session.Start();
    CHECK(duringStart == MMS_E_BUSY);
    session.host.duringQuery = {};
    Image image;
    MmsResult nestedStop = MMS_OK, nestedProject = MMS_OK;
    Image nested;
    const auto nestedBefore = nested.bytes;
    session.host.duringRead = [&] {
        nestedStop = session.api.stop(session.instance);
        nestedProject = MMSFacadeProjectEditorFlags(nested.Data(), extent);
        session.api.destroy(session.instance);
    };
    session.host.flags.enabled = allFlags;
    CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_OK);
    CHECK(nestedStop == MMS_E_BUSY && nestedProject == MMS_E_BUSY);
    CHECK(nested.bytes == nestedBefore);
    image.CheckProjection(allFlags);
    session.host.duringRead = {};
    Image next;
    CHECK(MMSFacadeProjectEditorFlags(next.Data(), extent) == MMS_OK);
    next.CheckProjection(allFlags);
    CHECK(session.api.stop(session.instance) == MMS_OK);
}

void ClosingEvents() {
    MmsEventV1 closing{};
    closing.h = Header<MmsEventV1>();
    closing.kind = MMS_EVENT_UI_CLOSING;
    {
        Session session; session.Create();
        auto invalid = closing; invalid.h.minor = 1;
        session.api.onEvent(session.instance, &invalid);
        session.Start();
        Image image;
        const auto before = image.bytes;
        session.host.duringRead = [&] { session.api.onEvent(session.instance, &closing); };
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
        CHECK(image.bytes == before && session.host.reads == 1);
        session.host.duringRead = {};
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
        CHECK(image.bytes == before && session.host.reads == 1);
    }
    {
        Session session; session.Create();
        session.host.duringQuery = [&] { session.api.onEvent(session.instance, &closing); };
        CHECK(session.api.start(session.instance) == MMS_E_NOT_READY);
        Image image;
        const auto before = image.bytes;
        CHECK(MMSFacadeProjectEditorFlags(image.Data(), extent) == MMS_E_NOT_READY);
        CHECK(image.bytes == before && session.host.reads == 0);
    }
}
}

int main() {
    try {
        Negotiation();
        ModelTracks();
        ModelTrackLabels();
        ModelMarks();
        LocalBones();
        RegisteredBoneKeys();
        LocalMorphs();
        RegisteredMorphKeys();
        TrackStates();
        PoseBatch();
        RememberedModelRow();
        CurveRateState();
        PointerState();
        Projection();
        FailedStarts();
        ReentrantLifecycle();
        ClosingEvents();
        std::printf("Facade native scene lifecycle and byte projection PASS checks=%u\n", checks);
        return 0;
    } catch (const std::exception& error) {
        std::fprintf(stderr, "FAIL %s\n", error.what());
        return 1;
    }
}
