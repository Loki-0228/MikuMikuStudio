#include "native_scene.hpp"
#include "native_attachment.hpp"
#include "../../sdk/mms/include/mms/ui.h"
#include <Windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <type_traits>
#include <variant>

namespace mikumikustudio::facade_native {
namespace {
enum class Phase { Created, Starting, Started, Reading, Naming, Capturing, Writing, Stopped };
struct PendingWrite {
    MmsHandle source = 0, parentToken = 0;
    // Own one header before entering any callbacks. Its arrays are borrowed
    // only through synchronous dispatch, and source is bound at invocation.
    std::variant<MmsAccessoryAttachmentBatchEditV1, MmsPoseBatchV1, MmsBoneKeyBatchV1,
                 MmsMorphKeyBatchV1, MmsDisplayKeyBatchV1> batch;
    bool claimed = false, setterCalled = false;
    MmsResult setterResult = MMS_E_NOT_READY;
};
struct Instance {
    MmsHostV1 host{};
    MmsSceneApiV1 scene{};
    MmsUiCurveApiV1 curve{};
    MmsUiPointerApiV1 pointer{};
    MmsUiGeometryApiV1 geometry{};
    MmsUiTimelineApiV1 timelineUi{};
    MmsUiCanvasGeometryApiV1 canvasGeometry{};
    MmsTimelineApiV1 timeline{};
    MmsSelectionApiV1 selection{};
    MmsPoseApiV1 pose{};
    Phase phase = Phase::Created;
    bool closing = false;
    AttachmentProjection attachments;
    ParentProjectionStore parents;
    MmsSceneEditApiV1 edit{};
    MmsUiApiV1 ui{};
    std::string pluginId, writeCommandId;
    MmsHandle writeCommand = 0;
    PendingWrite* pending = nullptr;
    bool writerReady = false;
};

// Only the owner thread accesses current. Foreign callers inspect the atomic
// thread ID first and therefore never dereference an instance being destroyed.
std::atomic<DWORD> ownerThread{0};
Instance* current = nullptr;

template<class T> bool Valid(const T* value) noexcept {
    return value && value->h.size >= sizeof(T) && value->h.major == 1 && value->h.minor == 0;
}
MmsResult Owner() noexcept {
    const auto thread = ownerThread.load(std::memory_order_acquire);
    return !thread ? MMS_E_NOT_READY : thread != GetCurrentThreadId() ? MMS_E_THREAD : MMS_OK;
}
MmsResult Resolve(void* value, Instance*& out) noexcept {
    if (const auto result = Owner()) return result;
    if (!current || value != current) return MMS_E_ARGUMENT;
    out = current;
    return MMS_OK;
}
bool InService(const Instance& value) noexcept {
    return value.phase == Phase::Starting || value.phase == Phase::Reading || value.phase == Phase::Naming ||
        value.phase == Phase::Capturing || value.phase == Phase::Writing;
}
template<class Callback> MmsResult Boundary(Callback&& callback) noexcept {
    try { return callback(); }
    catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
}
struct RestorePhase {
    Instance& instance;
    Phase phase;
    ~RestorePhase() { instance.phase = phase; }
};
template<class T> constexpr MmsHeader Header() noexcept { return {sizeof(T), 1, 0}; }
MmsString Text(const std::string& value) noexcept { return {value.data(), value.size()}; }
MmsString Text(const char* value) noexcept { return {value, std::char_traits<char>::length(value)}; }
MmsResult Source(Instance& instance, MmsHandle expected, bool writable, MmsHandle& out) {
    if (!instance.edit.readEditSource) return MMS_E_UNSUPPORTED;
    MmsSceneEditSourceV1 source{Header<MmsSceneEditSourceV1>()};
    if (auto r = instance.edit.readEditSource(instance.edit.context, &source)) return r;
    if (source.h.size != sizeof(source) || source.h.major != 1 || source.h.minor != 0 ||
        source.kind != MMS_SCENE_EDIT_SOURCE_HOST_COMMAND ||
        (source.flags & ~(MMS_SCENE_EDIT_SOURCE_READABLE | MMS_SCENE_EDIT_SOURCE_WRITABLE)) ||
        ((source.flags & MMS_SCENE_EDIT_SOURCE_WRITABLE) && !(source.flags & MMS_SCENE_EDIT_SOURCE_READABLE)))
        return MMS_E_FAILED;
    if (!source.source || !(source.flags & MMS_SCENE_EDIT_SOURCE_READABLE) ||
        (writable && !(source.flags & MMS_SCENE_EDIT_SOURCE_WRITABLE))) return MMS_E_NOT_READY;
    if (expected && source.source != expected) return MMS_E_STALE;
    if (instance.closing) return MMS_E_NOT_READY;
    out = source.source; return MMS_OK;
}
MmsResult MMS_CALL WriteCommandState(void* value, MmsObjectRef target, MmsCommandStateV1* out) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!out || target.id.lo || target.id.hi || target.generation) return MMS_E_ARGUMENT;
        Instance* instance = nullptr; if (auto r = Resolve(value, instance)) return r;
        const auto* pending = instance->pending;
        const bool enabled = instance->phase == Phase::Writing && !instance->closing && pending &&
            !pending->claimed && (!pending->parentToken || !instance->parents.Cancelled(pending->parentToken));
        *out = {Header<MmsCommandStateV1>(), enabled ? 1u : 0u, 0, 1, 0, {}};
        return MMS_OK;
    });
}
MmsResult MMS_CALL WriteCommandInvoke(void* value, MmsObjectRef target, MmsSpan args, MmsHandle transaction) noexcept {
    return Boundary([&]() -> MmsResult {
        Instance* instance = nullptr; if (auto r = Resolve(value, instance)) return r;
        if (args.count || transaction || target.id.lo || target.id.hi || target.generation) return MMS_E_ARGUMENT;
        auto* pending = instance->pending;
        if (instance->phase != Phase::Writing || !pending || pending->claimed) return MMS_E_BUSY;
        if (instance->closing || (pending->parentToken && instance->parents.Cancelled(pending->parentToken)))
            return MMS_E_NOT_READY;
        pending->claimed = true;
        MmsHandle source = 0;
        if (auto r = Source(*instance, pending->source, true, source)) return r;
        if (pending->parentToken && instance->parents.Cancelled(pending->parentToken)) return MMS_E_CANCELLED;
        pending->setterCalled = true;
        pending->setterResult = Boundary([&]() -> MmsResult {
            return std::visit([&](auto& batch) -> MmsResult {
                batch.source = source;
                using Batch = std::decay_t<decltype(batch)>;
                if constexpr (std::is_same_v<Batch, MmsPoseBatchV1>)
                    return instance->pose.applyPoseBatch(instance->pose.context, &batch);
                else if constexpr (std::is_same_v<Batch, MmsBoneKeyBatchV1>)
                    return instance->pose.applyBoneKeys(instance->pose.context, &batch);
                else if constexpr (std::is_same_v<Batch, MmsMorphKeyBatchV1>)
                    return instance->pose.applyMorphKeys(instance->pose.context, &batch);
                else if constexpr (std::is_same_v<Batch, MmsDisplayKeyBatchV1>)
                    return instance->pose.applyDisplayKeys(instance->pose.context, &batch);
                else
                    return instance->edit.setAccessoryAttachments(instance->edit.context, &batch);
            }, pending->batch);
        });
        // Nothing fallible follows a successful publication. The outer bridge
        // records this receipt even if UI dispatch completion later fails.
        return pending->setterResult;
    });
}
MmsResult DispatchWrite(Instance& instance, PendingWrite& pending) {
    if (instance.pending) return MMS_E_BUSY;
    if (!pending.source) return MMS_E_ARGUMENT;
    instance.pending = &pending;
    struct Pending { Instance& value; ~Pending() { value.pending = nullptr; } } clear{instance};
    const auto invoked = Boundary([&] {
        return instance.ui.invoke(instance.ui.context, Text(instance.writeCommandId), {}, {});
    });
    // UI notifications can fail after the setter has already published.
    if (pending.setterCalled) return pending.setterResult;
    return invoked != MMS_OK ? invoked : MMS_E_FAILED;
}
MmsResult EnsureWriter(Instance& instance) {
    if (instance.writerReady) return MMS_OK;
    if (instance.pluginId.empty()) return MMS_E_UNSUPPORTED;
    if (instance.writeCommand) return MMS_E_BUSY;
    MmsSceneEditApiV1 edit{}; MmsUiApiV1 ui{};
    if (auto r = instance.host.queryService(instance.host.context, Text("mms.scene.edit"), 1, 0, sizeof(edit), &edit)) return r;
    if (instance.closing) return MMS_E_NOT_READY;
    if (!Valid(&edit) || edit.h.size != sizeof(edit)) return MMS_E_VERSION;
    if (!edit.readEditSource) return MMS_E_UNSUPPORTED;
    if (auto r = instance.host.queryService(instance.host.context, Text("mms.ui"), 1, 0, sizeof(ui), &ui)) return r;
    if (instance.closing) return MMS_E_NOT_READY;
    if (!Valid(&ui) || ui.h.size != sizeof(ui)) return MMS_E_VERSION;
    if (!ui.registerCommand || !ui.unregisterItem || !ui.invoke) return MMS_E_UNSUPPORTED;
    instance.writeCommandId = instance.pluginId + ".apply-scene-edits";
    MmsCommandDescV1 command{};
    command.info.h = Header<MmsCommandDescV1>();
    command.info.id = Text(instance.writeCommandId); command.info.ownerPlugin = Text(instance.pluginId);
    command.info.label = Text("Apply legacy scene edits");
    command.info.flags = MMS_COMMAND_INVOKE_ONLY;
    command.context = &instance; command.getState = WriteCommandState; command.invoke = WriteCommandInvoke;
    instance.edit = edit; instance.ui = ui;
    MmsHandle handle = 0;
    const auto result = ui.registerCommand(ui.context, &command, &handle);
    instance.writeCommand = handle;
    if (result || !handle || instance.closing) {
        if (handle && ui.unregisterItem(ui.context, handle) == MMS_OK) instance.writeCommand = 0;
        return result ? result : instance.closing ? MMS_E_NOT_READY : MMS_E_FAILED;
    }
    instance.writerReady = true; return MMS_OK;
}

MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!host || !info || !out || host->h.size < sizeof(*host) || info->h.size < sizeof(*info))
            return MMS_E_ARGUMENT;
        if (!Valid(host) || !Valid(info)) return MMS_E_VERSION;
        if (!host->queryService || (info->pluginId.bytes && !info->pluginId.data) || info->pluginId.bytes > 4096)
            return MMS_E_ARGUMENT;
        DWORD vacant = 0;
        if (!ownerThread.compare_exchange_strong(vacant, GetCurrentThreadId(), std::memory_order_acq_rel))
            return MMS_E_CONFLICT;
        try {
            auto owned = std::make_unique<Instance>();
            auto* instance = owned.get();
            instance->host = *host;
            if (info->pluginId.bytes) instance->pluginId.assign(info->pluginId.data, std::size_t(info->pluginId.bytes));
            current = owned.release();
            *out = instance;
            return MMS_OK;
        } catch (...) {
            ownerThread.store(0, std::memory_order_release);
            throw;
        }
    });
}
MmsResult MMS_CALL Start(void* value) noexcept {
    return Boundary([&]() -> MmsResult {
        Instance* instance = nullptr;
        if (const auto result = Resolve(value, instance)) return result;
        if (InService(*instance)) return MMS_E_BUSY;
        if (instance->closing || instance->phase == Phase::Stopped) return MMS_E_NOT_READY;
        if (instance->phase == Phase::Started) return MMS_OK;
        RestorePhase restore{*instance, Phase::Created};
        instance->phase = Phase::Starting;
        MmsSceneApiV1 candidate{};
        constexpr char service[] = "mms.scene";
        const auto result = instance->host.queryService(instance->host.context,
            {service, sizeof(service) - 1}, 1, 0, sizeof(candidate), &candidate);
        if (result != MMS_OK) return result;
        if (instance->closing) return MMS_E_NOT_READY;
        if (!Valid(&candidate)) return MMS_E_VERSION;
        if (!candidate.readEditorFlags) return MMS_E_UNSUPPORTED;
        instance->scene = candidate;
        restore.phase = Phase::Started;
        return MMS_OK;
    });
}
void MMS_CALL Event(void* value, const MmsEventV1* event) noexcept {
    try {
        Instance* instance = nullptr;
        if (Resolve(value, instance) != MMS_OK || !Valid(event)) return;
        if (event->kind == MMS_EVENT_UI_CLOSING) {
            instance->closing = true; instance->parents.CancelAll();
        }
    } catch (...) {}
}
MmsResult MMS_CALL Stop(void* value) noexcept {
    return Boundary([&]() -> MmsResult {
        Instance* instance = nullptr;
        if (const auto result = Resolve(value, instance)) return result;
        if (InService(*instance)) return MMS_E_BUSY;
        instance->closing = true;
        instance->parents.CancelAll();
        if (instance->writeCommand) {
            const auto result = instance->ui.unregisterItem(instance->ui.context, instance->writeCommand);
            if (result != MMS_OK) return result;
            instance->writeCommand = 0;
        }
        instance->parents.Clear(); instance->pending = nullptr;
        instance->writerReady = false; instance->edit = {}; instance->ui = {};
        instance->curve = {}; instance->pointer = {};
        instance->geometry = {}; instance->timelineUi = {}; instance->canvasGeometry = {};
        instance->scene = {}; instance->timeline = {}; instance->selection = {}; instance->pose = {};
        instance->phase = Phase::Stopped;
        return MMS_OK;
    });
}
void MMS_CALL Destroy(void* value) noexcept {
    try {
        Instance* instance = nullptr;
        if (Resolve(value, instance) != MMS_OK || InService(*instance)) return;
        if (instance->phase != Phase::Stopped && Stop(value) != MMS_OK) return;
        current = nullptr;
        ownerThread.store(0, std::memory_order_release);
        delete instance;
    } catch (...) {}
}

MmsResult Project(void* destination, std::uint64_t bytes) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!destination || bytes < editorFlagExtent) return MMS_E_ARGUMENT;
        if (const auto result = Owner()) return result;
        if (!current) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.closing || instance.phase != Phase::Started) return MMS_E_NOT_READY;
        RestorePhase restore{instance, Phase::Started};
        instance.phase = Phase::Reading;
        MmsSceneEditorFlagsV1 flags{{sizeof(flags), 1, 0}, 0, 0};
        const auto result = instance.scene.readEditorFlags(instance.scene.context, &flags);
        if (result != MMS_OK) return result;
        if (instance.closing) return MMS_E_NOT_READY;
        if (!Valid(&flags)) return MMS_E_VERSION;
        if ((flags.known & editorFlagMask) != editorFlagMask) return MMS_E_UNSUPPORTED;
        // No fallible operation follows this point. Write exactly the audited
        // bool bytes; padding and every unrelated legacy field stay untouched.
        auto* target = static_cast<unsigned char*>(destination);
        for (const auto& field : editorFlags) target[field.offset] = (flags.enabled & field.bit) ? 1 : 0;
        return MMS_OK;
    });
}
MmsResult ReadModelRow(std::uint32_t* out) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!out) return MMS_E_ARGUMENT;
        if (const auto result = Owner()) return result;
        if (!current) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.closing || instance.phase != Phase::Started) return MMS_E_NOT_READY;
        RestorePhase restore{instance, Phase::Started};
        instance.phase = Phase::Reading;
        auto& ui = instance.ui;
        if (!ui.readProperty || !ui.releaseValue) {
            MmsUiApiV1 api{};
            if (auto r = instance.host.queryService(instance.host.context, Text("mms.ui"), 1, 0, sizeof(api), &api))
                return r;
            if (instance.closing) return MMS_E_NOT_READY;
            if (!Valid(&api) || api.h.size != sizeof(api)) return MMS_E_VERSION;
            if (!api.readProperty || !api.releaseValue) return MMS_E_UNSUPPORTED;
            ui = api;
        }
        MmsValue value{};
        MmsHandle lease = 0;
        if (auto r = ui.readProperty(ui.context, Text("mms.property.model.remembered_row"), {}, &value, &lease))
            return r;
        if (lease) ui.releaseValue(ui.context, lease);
        if (instance.closing) return MMS_E_NOT_READY;
        if (value.type != MMS_VALUE_UINT || value.components || value.value.unsignedValue > 255) return MMS_E_FAILED;
        *out = static_cast<std::uint32_t>(value.value.unsignedValue);
        return MMS_OK;
    });
}
bool CompleteReader(const MmsUiCurveApiV1& api) noexcept {
    return api.readView && api.hitTest && api.locate && api.bindPointer && api.readRateState;
}
bool CompleteReader(const MmsUiPointerApiV1& api) noexcept {
    return api.readState != nullptr && api.acquireViewportLock != nullptr && api.releaseViewportLock != nullptr;
}
bool CompleteReader(const MmsUiGeometryApiV1& api) noexcept {
    return api.resolve && api.acquire && api.mapPoints && api.releaseSnapshot;
}
bool CompleteReader(const MmsUiTimelineApiV1& api) noexcept {
    return api.readView && api.hitTest && api.locate && api.bindPointer;
}
bool CompleteReader(const MmsUiCanvasGeometryApiV1& api) noexcept {
    return api.readMap && api.locate && api.hitTest;
}
bool CompleteReader(const MmsTimelineApiV1& api) noexcept {
    return api.readView && api.readAccessoryTracks && api.readModelTracks && api.readModelTrackLabels;
}
bool CompleteReader(const MmsSelectionApiV1& api) noexcept {
    return api.readTimeline && api.applyTimeline && api.beginTimelineMove && api.readTimelineRange &&
        api.beginMarquee && api.readMarquee && api.commitMarquee && api.cancelMarquee && api.readMarqueeResult &&
        api.readModelMembers && api.applyModelMembers && api.readModelMarks && api.readBoneEdits &&
        api.beginPanelMove && api.readPanelRange && api.beginPanelMarquee && api.updatePanelMarquee &&
        api.readRows && api.applyRows && api.applyModelGroups;
}
bool CompleteReader(const MmsPoseApiV1& api) noexcept {
    return api.readLocalBones && api.applyLocalBones && api.readBoneKeys && api.readLocalMorphs &&
        api.applyPoseBatch && api.applyBoneKeys && api.readMorphKeys && api.applyMorphKeys &&
        api.readTrackStates && api.readDisplayKeys && api.applyDisplayKeys && api.previewDisplayKeys;
}
template<class Api> MmsResult LoadReader(Instance& instance, const char* service, Api& reader) {
    Api api{};
    if (auto r = instance.host.queryService(instance.host.context, Text(service), 1, 0, sizeof(api), &api))
        return r;
    if (instance.closing) return MMS_E_NOT_READY;
    if (!Valid(&api) || api.h.size != sizeof(api)) return MMS_E_VERSION;
    if (!CompleteReader(api)) return MMS_E_UNSUPPORTED;
    reader = api;
    return MMS_OK;
}
template<class Api, class State, class Read>
MmsResult ReadUiState(Api Instance::* cache, const char* service, State* out, Read Api::* member) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!Valid(out) || out->h.size != sizeof(*out)) return MMS_E_ARGUMENT;
        if (const auto result = Owner()) return result;
        if (!current) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.closing || instance.phase != Phase::Started) return MMS_E_NOT_READY;
        RestorePhase restore{instance, Phase::Started};
        instance.phase = Phase::Reading;
        auto& api = instance.*cache;
        if (!(api.*member)) {
            if (auto r = LoadReader(instance, service, api)) return r;
        }
        // Cache the table only. Samples may change between two reads without
        // an intervening draw, and a failed read must leave the caller intact.
        State state{Header<State>()};
        const auto result = (api.*member)(api.context, &state);
        if (instance.closing) return MMS_E_NOT_READY;
        if (result) return result;
        if (!Valid(&state) || state.h.size != sizeof(state)) return MMS_E_VERSION;
        if constexpr (std::is_same_v<State, MmsUiCurveRateStateV1>) {
            if (state.reserved || (state.flags & ~(MMS_UI_RATE_UNIFORM | MMS_UI_RATE_HAS_COPY)) ||
                state.dragHandle > MMS_UI_CURVE_SECOND) return MMS_E_FAILED;
        }
        *out = state;
        return MMS_OK;
    });
}
template<class Api, class View, class Record, class Read, class... Extra>
MmsResult ReadProjection(Api Instance::* cache, const char* service, View* out, Record* rows,
    std::uint32_t capacity, Read Api::* member, Extra... extra) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!Valid(out) || out->h.size != sizeof(*out) || (!rows && capacity)) return MMS_E_ARGUMENT;
        if (const auto result = Owner()) return result;
        if (!current) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.closing || instance.phase != Phase::Started) return MMS_E_NOT_READY;
        RestorePhase restore{instance, Phase::Started};
        instance.phase = Phase::Reading;
        auto& reader = instance.*cache;
        if (!(reader.*member)) if (auto r = LoadReader(instance, service, reader)) return r;
        // The caller stages all outputs in an unpublished owner-thread capture.
        const auto result = (reader.*member)(reader.context, out, rows, capacity, extra...);
        return instance.closing ? MMS_E_NOT_READY : result;
    });
}
template<class View, class Record, class Read, class... Extra>
MmsResult ReadTimeline(View* out, Record* rows, std::uint32_t capacity, Read member, Extra... extra) noexcept {
    return ReadProjection(&Instance::timeline, MMS_TIMELINE_SERVICE, out, rows, capacity, member, extra...);
}
MmsResult AliasTable(LegacyObjectAliases& out) noexcept {
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCWSTR>(&MMSFacadeReadAccessoryAttachment), &module)) return MMS_E_NOT_READY;
    LegacyObjectAliases aliases;
    aliases.modelCount = reinterpret_cast<decltype(aliases.modelCount)>(GetProcAddress(module, "ExpGetPmdNum"));
    aliases.accessoryCount = reinterpret_cast<decltype(aliases.accessoryCount)>(GetProcAddress(module, "ExpGetAcsNum"));
    aliases.modelId = reinterpret_cast<decltype(aliases.modelId)>(GetProcAddress(module, "ExpGetPmdID"));
    aliases.accessoryId = reinterpret_cast<decltype(aliases.accessoryId)>(GetProcAddress(module, "ExpGetAcsID"));
    if (!aliases.modelCount || !aliases.accessoryCount || !aliases.modelId || !aliases.accessoryId)
        return MMS_E_UNSUPPORTED;
    out = aliases; return MMS_OK;
}
MmsResult DiagnoseSourcePath(MmsResult result, std::uint32_t alias, std::uint32_t kind,
    std::uint32_t index, bool point) noexcept {
    static thread_local bool logging=false;
    if (!result || logging || Owner()!=MMS_OK || !current || !current->host.log) return result;
    const auto error=GetLastError();
    if (GetEnvironmentVariableW(L"MMS_TEST_FILENAME_DIAGNOSTIC",nullptr,0)) {
        logging=true;
        try {
            char line[180]{};
            const auto count=std::snprintf(line,sizeof(line),
                "facade-source-path result=%d alias=%u kind=%u index=%u point=%u",result,alias,kind,index,unsigned(point));
            if (count>0) current->host.log(current->host.context,1,{line,std::size_t(count)});
        } catch (...) { }
        logging=false;
    }
    SetLastError(error); return result;
}
MmsResult ReadName(std::uint32_t alias, std::uint32_t kind, std::uint32_t index,
    std::uint32_t language, std::uint32_t form, std::wstring& text) noexcept {
    return Boundary([&]() -> MmsResult {
        if (const auto result = Owner()) return result;
        if (!current || current->closing || current->phase == Phase::Stopped) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.phase != Phase::Started) return MMS_E_NOT_READY;
        if (!instance.scene.readName) return MMS_E_UNSUPPORTED;
        RestorePhase restore{instance, Phase::Started}; instance.phase = Phase::Naming;
        LegacyObjectAliases aliases;
        if (const auto result = AliasTable(aliases)) return result;
        for (unsigned attempt = 0; attempt != 2; ++attempt) {
            MmsObjectRef object{}; std::uint32_t objectKind = 0;
            if (const auto result = instance.attachments.Resolve(instance.scene, aliases, alias, object, objectKind)) return result;
            MmsSceneNameQueryV1 query{Header<MmsSceneNameQueryV1>(), object, {}, kind, index, language, form};
            MmsSceneNameInfoV1 info{Header<MmsSceneNameInfoV1>()};
            if (const auto result = instance.scene.readName(instance.scene.context, &query, &info, nullptr, 0)) return result;
            if (instance.closing) return MMS_E_NOT_READY;
            if (!Valid(&info) || info.h.size != sizeof(info) || info.utf8Bytes > MMS_SCENE_NAME_MAX_UTF8_BYTES)
                return MMS_E_FAILED;
            if (kind == MMS_SCENE_NAME_RENDER_MATERIAL ? (info.element.lo || info.element.hi) :
                    (!info.element.lo && !info.element.hi)) return MMS_E_FAILED;
            if (kind == MMS_SCENE_NAME_OBJECT &&
                (info.element.lo != object.id.lo || info.element.hi != object.id.hi)) return MMS_E_FAILED;
            query.expectedElement = info.element;
            std::string utf8(std::size_t(info.utf8Bytes) + 1, '\0');
            MmsSceneNameInfoV1 copied{Header<MmsSceneNameInfoV1>()};
            const auto result = instance.scene.readName(instance.scene.context, &query, &copied, utf8.data(), utf8.size());
            if (result == MMS_E_MEMORY || result == MMS_E_STALE) continue;
            if (result != MMS_OK) return result;
            if (instance.closing) return MMS_E_NOT_READY;
            if (!Valid(&copied) || copied.h.size != sizeof(copied) || copied.utf8Bytes != info.utf8Bytes ||
                copied.element.lo != info.element.lo || copied.element.hi != info.element.hi || utf8.back()) return MMS_E_FAILED;
            if (copied.utf8Bytes && std::memchr(utf8.data(), 0, std::size_t(copied.utf8Bytes))) return MMS_E_FAILED;
            std::wstring owned;
            if (copied.utf8Bytes) {
                const auto bytes = int(copied.utf8Bytes);
                const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), bytes, nullptr, 0);
                if (!count) return MMS_E_FAILED;
                owned.resize(std::size_t(count));
                if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), bytes, owned.data(), count) != count)
                    return MMS_E_FAILED;
            }
            MmsObjectRef checked{}; std::uint32_t checkedKind = 0;
            if (const auto status = instance.attachments.Resolve(instance.scene, aliases, alias, checked, checkedKind)) return status;
            if (checked.id.lo != object.id.lo || checked.id.hi != object.id.hi ||
                checked.generation != object.generation || checkedKind != objectKind) continue;
            if (instance.closing) return MMS_E_NOT_READY;
            text.swap(owned); return MMS_OK;
        }
        return MMS_E_STALE;
    });
}
MmsResult ReadNativeSourcePathValue(Instance& instance, MmsObjectRef object, std::wstring& text, bool& retry) {
    retry=false;
    MmsSceneSourcePathInfoV1 info{Header<MmsSceneSourcePathInfoV1>()};
    if (const auto result=instance.scene.readSourcePath(instance.scene.context, object, &info, nullptr, 0)) return result;
    if (instance.closing) return MMS_E_NOT_READY;
    if (!Valid(&info) || info.h.size!=sizeof(info) || info.utf8Bytes>MMS_SCENE_SOURCE_PATH_MAX_UTF8_BYTES) return MMS_E_FAILED;
    std::string utf8(std::size_t(info.utf8Bytes)+1, '\0');
    MmsSceneSourcePathInfoV1 copied{Header<MmsSceneSourcePathInfoV1>()};
    const auto result=instance.scene.readSourcePath(instance.scene.context, object, &copied, utf8.data(), utf8.size());
    if (result!=MMS_OK) { retry=result==MMS_E_MEMORY || result==MMS_E_STALE; return result; }
    if (instance.closing) return MMS_E_NOT_READY;
    if (!Valid(&copied) || copied.h.size!=sizeof(copied) || copied.utf8Bytes!=info.utf8Bytes || utf8.back()) return MMS_E_FAILED;
    if (copied.utf8Bytes && std::memchr(utf8.data(), 0, std::size_t(copied.utf8Bytes))) return MMS_E_FAILED;
    std::wstring owned;
    if (copied.utf8Bytes) {
        const int bytes=int(copied.utf8Bytes);
        const int count=MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), bytes, nullptr, 0);
        if (!count) return MMS_E_FAILED;
        owned.resize(std::size_t(count));
        if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8.data(), bytes, owned.data(), count)!=count) return MMS_E_FAILED;
    }
    text.swap(owned); return MMS_OK;
}
MmsResult ReadSourcePath(std::uint32_t alias, std::wstring& text) noexcept {
    return Boundary([&]() -> MmsResult {
        if (const auto result = Owner()) return result;
        if (!current || current->closing || current->phase == Phase::Stopped) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.phase != Phase::Started) return MMS_E_NOT_READY;
        if (!instance.scene.readSourcePath) return MMS_E_UNSUPPORTED;
        RestorePhase restore{instance, Phase::Started}; instance.phase = Phase::Naming;
        LegacyObjectAliases aliases;
        if (const auto result = AliasTable(aliases)) return result;
        for (unsigned attempt=0; attempt!=2; ++attempt) {
            MmsObjectRef object{}; std::uint32_t kind=0;
            if (const auto result=instance.attachments.Resolve(instance.scene, aliases, alias, object, kind)) return result;
            std::wstring owned;
            bool retry=false;
            const auto result=ReadNativeSourcePathValue(instance, object, owned, retry);
            if (retry) continue;
            if (result!=MMS_OK) return result;
            MmsObjectRef checked{}; std::uint32_t checkedKind=0;
            if (const auto status=instance.attachments.Resolve(instance.scene, aliases, alias, checked, checkedKind)) return status;
            if (checked.id.lo!=object.id.lo || checked.id.hi!=object.id.hi || checked.generation!=object.generation || checkedKind!=kind) continue;
            if (instance.closing) return MMS_E_NOT_READY;
            text.swap(owned); return MMS_OK;
        }
        return MMS_E_STALE;
    });
}
namespace {
struct SourcePathPoint {
    MmsSceneObjectListV1 list{};
    MmsSceneLiveObjectV1 row{};
};
MmsResult ObserveSourcePathPoint(Instance& instance, const LegacyObjectAliases& aliases,
    std::uint32_t kind, std::uint32_t index, std::uint32_t expectedAlias, SourcePathPoint& out) {
    SourcePathPoint point;
    point.list.h=Header<MmsSceneObjectListV1>();
    if (const auto result=instance.scene.describeLiveObjects(instance.scene.context, &point.list)) return result;
    if (instance.closing) return MMS_E_NOT_READY;
    if (!Valid(&point.list) || point.list.h.size!=sizeof(point.list) || !point.list.revision) return MMS_E_FAILED;
    if (std::uint64_t(point.list.models)+point.list.accessories>65536) return MMS_E_MEMORY;
    if (aliases.modelCount()!=std::int64_t(point.list.models) || aliases.accessoryCount()!=std::int64_t(point.list.accessories))
        return MMS_E_STALE;
    const bool model=kind==MMS_OBJECT_MODEL;
    if (index>=(model ? point.list.models : point.list.accessories)) return MMS_E_NOT_FOUND;
    if ((model ? aliases.modelId(int(index)) : aliases.accessoryId(int(index)))!=expectedAlias) return MMS_E_STALE;
    if (instance.closing) return MMS_E_NOT_READY;
    if (const auto result=instance.scene.readLiveObjects(instance.scene.context, point.list.revision, kind, index, 1, &point.row)) return result;
    if (instance.closing) return MMS_E_NOT_READY;
    if (!Valid(&point.row) || point.row.h.size!=sizeof(point.row) || point.row.kind!=kind ||
        (!point.row.object.id.lo && !point.row.object.id.hi) || !point.row.object.generation ||
        (!model && point.row.boneCount)) return MMS_E_FAILED;
    if (aliases.modelCount()!=std::int64_t(point.list.models) || aliases.accessoryCount()!=std::int64_t(point.list.accessories) ||
        (model ? aliases.modelId(int(index)) : aliases.accessoryId(int(index)))!=expectedAlias) return MMS_E_STALE;
    if (instance.closing) return MMS_E_NOT_READY;
    out=point; return MMS_OK;
}
bool SameSourcePathPoint(const SourcePathPoint& a, const SourcePathPoint& b) noexcept {
    return a.list.revision==b.list.revision && a.list.models==b.list.models && a.list.accessories==b.list.accessories &&
        a.row.kind==b.row.kind && a.row.boneCount==b.row.boneCount && a.row.object.id.lo==b.row.object.id.lo &&
        a.row.object.id.hi==b.row.object.id.hi && a.row.object.generation==b.row.object.generation;
}
}
MmsResult ReadSourcePathAt(std::uint32_t kind, std::uint32_t index, std::uint32_t expectedAlias, std::wstring& text) noexcept {
    return Boundary([&]() -> MmsResult {
        if (const auto result=Owner()) return result;
        if (!expectedAlias || (kind!=MMS_OBJECT_MODEL && kind!=MMS_OBJECT_ACCESSORY)) return MMS_E_ARGUMENT;
        if (!current || current->closing || current->phase==Phase::Stopped) return MMS_E_NOT_READY;
        auto& instance=*current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.phase!=Phase::Started) return MMS_E_NOT_READY;
        if (!instance.scene.readSourcePath || !instance.scene.describeLiveObjects || !instance.scene.readLiveObjects)
            return MMS_E_UNSUPPORTED;
        RestorePhase restore{instance, Phase::Started}; instance.phase=Phase::Naming;
        LegacyObjectAliases aliases;
        if (const auto result=AliasTable(aliases)) return result;
        for (unsigned attempt=0; attempt!=2; ++attempt) {
            if (instance.closing) return MMS_E_NOT_READY;
            SourcePathPoint before;
            const auto observed=ObserveSourcePathPoint(instance, aliases, kind, index, expectedAlias, before);
            if (instance.closing) return MMS_E_NOT_READY;
            if (observed==MMS_E_STALE) continue;
            if (observed!=MMS_OK) return observed;
            std::wstring owned;
            bool retry=false;
            const auto result=ReadNativeSourcePathValue(instance, before.row.object, owned, retry);
            if (instance.closing) return MMS_E_NOT_READY;
            if (retry || result==MMS_E_STALE) continue;
            if (result!=MMS_OK) return result;
            SourcePathPoint after;
            const auto verified=ObserveSourcePathPoint(instance, aliases, kind, index, expectedAlias, after);
            if (instance.closing) return MMS_E_NOT_READY;
            if (verified==MMS_E_STALE || verified==MMS_E_NOT_FOUND) continue;
            if (verified!=MMS_OK) return verified;
            if (!SameSourcePathPoint(before, after)) continue;
            if (instance.closing) return MMS_E_NOT_READY;
            text.swap(owned); return MMS_OK;
        }
        return MMS_E_STALE;
    });
}
MmsResult ReadAttachment(std::uint64_t accessory, std::uint64_t* parent, std::int32_t* bone) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!parent || !bone) return MMS_E_ARGUMENT;
        if (const auto result = Owner()) return result;
        if (!current || current->closing || current->phase == Phase::Stopped) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.phase != Phase::Started) return MMS_E_NOT_READY;
        RestorePhase restore{instance, Phase::Started}; instance.phase = Phase::Reading;
        // Resolve the existing public legacy aliases from this exact module.
        // They are translated here; no pointer-derived ID enters native APIs.
        LegacyObjectAliases aliases;
        if (const auto result = AliasTable(aliases)) return result;
        std::uint64_t model = 0; std::int32_t index = -1;
        if (const auto result = instance.attachments.Read(instance.scene, aliases, accessory, model, index)) return result;
        if (instance.closing) return MMS_E_NOT_READY;
        *parent = model; *bone = index; return MMS_OK;
    });
}
template<class Batch> MmsResult ApplyPoseBatch(const Batch* request) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!Valid(request) || request->h.size != sizeof(*request) || request->source ||
            !request->modelCount || request->modelCount > 255 || !request->models) return MMS_E_ARGUMENT;
        if constexpr (std::is_same_v<Batch, MmsBoneKeyBatchV1> || std::is_same_v<Batch, MmsMorphKeyBatchV1> ||
                      std::is_same_v<Batch, MmsDisplayKeyBatchV1>)
            if (request->reserved) return MMS_E_ARGUMENT;
        if (auto r = Owner()) return r;
        if (!current) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.closing || instance.phase != Phase::Started) return MMS_E_NOT_READY;
        PendingWrite pending{0, 0, *request};
        RestorePhase restore{instance, Phase::Started}; instance.phase = Phase::Writing;
        if (auto r = EnsureWriter(instance)) return r;
        if (!CompleteReader(instance.pose))
            if (auto r = LoadReader(instance, MMS_POSE_SERVICE, instance.pose)) return r;
        if (auto r = Source(instance, 0, true, pending.source)) return r;
        return DispatchWrite(instance, pending);
    });
}
MmsResult CaptureParents(const ParentProjectionInput* input, MmsHandle* out) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!input || !out || input->h.size != sizeof(*input) || input->h.major != 1 || input->h.minor != 0)
            return MMS_E_ARGUMENT;
        if (auto r = Owner()) return r;
        if (!current) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.closing || instance.phase != Phase::Started) return MMS_E_NOT_READY;
        RestorePhase restore{instance, Phase::Started}; instance.phase = Phase::Capturing;
        if (auto r = EnsureWriter(instance)) return r;
        if (!instance.edit.setAccessoryAttachments) return MMS_E_UNSUPPORTED;
        MmsHandle source = 0;
        if (auto r = Source(instance, 0, false, source)) return r;
        MmsHandle token = 0;
        if (auto r = instance.parents.Capture(instance.scene, source, input, &token)) return r;
        struct Token {
            ParentProjectionStore& store; MmsHandle token; bool keep = false;
            ~Token() { if (!keep) store.Release(token); }
        } captured{instance.parents, token};
        MmsHandle checked = 0;
        const auto result = Source(instance, source, false, checked);
        if (result != MMS_OK) return result;
        if (instance.parents.Cancelled(token)) return MMS_E_CANCELLED;
        captured.keep = true; *out = token; return MMS_OK;
    });
}
MmsResult ApplyParents(MmsHandle token, const ParentProjectionBlock* blocks,
                       std::uint32_t count, std::uint32_t* changed) noexcept {
    return Boundary([&]() -> MmsResult {
        if (!changed || (count && !blocks)) return MMS_E_ARGUMENT;
        if (auto r = Owner()) return r;
        if (!current) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.closing || instance.phase != Phase::Started || !instance.writerReady) return MMS_E_NOT_READY;
        RestorePhase restore{instance, Phase::Started}; instance.phase = Phase::Writing;
        if (auto r = instance.parents.Begin(token)) return r;
        struct Active {
            ParentProjectionStore& store; MmsHandle token;
            ~Active() { store.End(token); }
        } active{instance.parents, token};
        MmsHandle captured = 0, source = 0;
        if (auto r = instance.parents.Source(token, captured)) return r;
        if (auto r = Source(instance, captured, true, source)) return r;
        std::vector<MmsAccessoryAttachmentEditV1> edits;
        bool different = false;
        if (auto r = instance.parents.Prepare(instance.scene, token, blocks, count, edits, different)) return r;
        if (auto r = Source(instance, captured, true, source)) return r;
        if (instance.parents.Cancelled(token)) return MMS_E_CANCELLED;
        if (edits.empty()) {
            instance.parents.Consume(token); *changed = 0; return MMS_OK;
        }
        PendingWrite pending{source, token, MmsAccessoryAttachmentBatchEditV1{Header<MmsAccessoryAttachmentBatchEditV1>(),
            static_cast<std::uint32_t>(edits.size()), 0, edits.data(), 0}};
        if (auto r = DispatchWrite(instance, pending)) return r;
        instance.parents.Consume(token);
        *changed = different ? 1u : 0u;
        return MMS_OK;
    });
}
MmsResult CancelParents(MmsHandle token) noexcept {
    return Boundary([&]() -> MmsResult {
        if (auto r = Owner()) return r;
        return current ? current->parents.Cancel(token) : MMS_E_NOT_READY;
    });
}
MmsResult ReleaseParents(MmsHandle token) noexcept {
    return Boundary([&]() -> MmsResult {
        if (auto r = Owner()) return r;
        return current ? current->parents.Release(token) : MMS_E_NOT_READY;
    });
}
}
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    std::uint32_t major, std::uint32_t minor, std::uint32_t bytes, MmsPluginApiV1* out) {
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    using namespace mikumikustudio::facade_native;
    *out = {{sizeof(*out), 1, 0}, Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}

extern "C" MmsResult MMS_CALL MMSFacadeProjectEditorFlags(
    void* destination, std::uint64_t bytes) {
    return mikumikustudio::facade_native::Project(destination, bytes);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadModelRow(std::uint32_t* out) {
    return mikumikustudio::facade_native::ReadModelRow(out);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadCurveRateState(MmsUiCurveRateStateV1* out) {
    using namespace mikumikustudio::facade_native;
    return ReadUiState(&Instance::curve, MMS_UI_CURVE_SERVICE, out, &MmsUiCurveApiV1::readRateState);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadPointerState(MmsUiPointerStateV1* out) {
    using namespace mikumikustudio::facade_native;
    return ReadUiState(&Instance::pointer, MMS_UI_POINTER_SERVICE, out, &MmsUiPointerApiV1::readState);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadUiCoordApis(
    MmsUiGeometryApiV1* outGeo, MmsUiTimelineApiV1* outTl,
    MmsUiCurveApiV1* outCurve, MmsUiCanvasGeometryApiV1* outCanvas) {
    using namespace mikumikustudio::facade_native;
    return Boundary([&]() -> MmsResult {
        if (const auto result = Owner()) return result;
        if (!current) return MMS_E_NOT_READY;
        auto& instance = *current;
        if (InService(instance)) return MMS_E_BUSY;
        if (instance.closing || instance.phase != Phase::Started) return MMS_E_NOT_READY;
        RestorePhase restore{instance, Phase::Started};
        instance.phase = Phase::Reading;
        if (outGeo) {
            if (!instance.geometry.resolve) {
                if (auto r = LoadReader(instance, MMS_UI_GEOMETRY_SERVICE, instance.geometry)) return r;
            }
            *outGeo = instance.geometry;
        }
        if (outTl) {
            if (!instance.timelineUi.readView) {
                if (auto r = LoadReader(instance, MMS_UI_TIMELINE_SERVICE, instance.timelineUi)) return r;
            }
            *outTl = instance.timelineUi;
        }
        if (outCurve) {
            if (!instance.curve.readView) {
                if (auto r = LoadReader(instance, MMS_UI_CURVE_SERVICE, instance.curve)) return r;
            }
            *outCurve = instance.curve;
        }
        if (outCanvas) {
            if (!instance.canvasGeometry.readMap) {
                if (auto r = LoadReader(instance, MMS_UI_CANVAS_GEOMETRY_SERVICE, instance.canvasGeometry)) return r;
            }
            *outCanvas = instance.canvasGeometry;
        }
        return MMS_OK;
    });
}
extern "C" MmsResult MMS_CALL MMSFacadeReadTimeline(
    MmsTimelineViewV1* out, MmsTimelineKeyV1* keys, std::uint32_t capacity) {
    return mikumikustudio::facade_native::ReadTimeline(out, keys, capacity, &MmsTimelineApiV1::readView);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadAccessoryTracks(
    MmsAccessoryTracksV1* out, MmsAccessoryTrackV1* tracks, std::uint32_t capacity) {
    return mikumikustudio::facade_native::ReadTimeline(out, tracks, capacity, &MmsTimelineApiV1::readAccessoryTracks);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadModelTracks(
    MmsModelTracksV1* out, MmsModelTrackV1* tracks, std::uint32_t capacity,
    MmsModelTimelineKeyV1* keys, std::uint32_t keyCapacity) {
    if (!keys && keyCapacity) return MMS_E_ARGUMENT;
    return mikumikustudio::facade_native::ReadTimeline(out, tracks, capacity,
        &MmsTimelineApiV1::readModelTracks, keys, keyCapacity);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadModelTrackLabels(
    MmsModelTrackLabelsV1* inout, MmsModelTrackLabelV1* labels, std::uint32_t capacity,
    char* text, std::uint32_t textCapacity) {
    if ((labels == nullptr) != (text == nullptr) || (!text && textCapacity)) return MMS_E_ARGUMENT;
    return mikumikustudio::facade_native::ReadTimeline(inout, labels, capacity,
        &MmsTimelineApiV1::readModelTrackLabels, text, textCapacity);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadModelMarks(
    MmsModelMarksV1* inout, std::uint8_t* marks, std::uint32_t capacity) {
    using namespace mikumikustudio::facade_native;
    return ReadProjection(&Instance::selection, MMS_SELECTION_SERVICE, inout, marks, capacity,
        &MmsSelectionApiV1::readModelMarks);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadBoneEdits(
    MmsBoneEditsV1* inout, std::uint8_t* flags, std::uint32_t capacity) {
    using namespace mikumikustudio::facade_native;
    return ReadProjection(&Instance::selection, MMS_SELECTION_SERVICE, inout, flags, capacity,
        &MmsSelectionApiV1::readBoneEdits);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadLocalBoneSamples(
    MmsLocalPoseViewV1* inout, MmsLocalBonePoseV1* poses, std::uint32_t count, MmsId* ids) {
    using namespace mikumikustudio::facade_native;
    if (!count && ids) return MMS_E_ARGUMENT;
    return ReadProjection(&Instance::pose, MMS_POSE_SERVICE, inout, poses, count,
        &MmsPoseApiV1::readLocalBones, 0u, ids);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadBoneKeys(
    MmsBoneKeySetV1* inout, MmsRegisteredBoneKeyV1* rows, std::uint32_t capacity) {
    using namespace mikumikustudio::facade_native;
    return ReadProjection(&Instance::pose, MMS_POSE_SERVICE, inout, rows, capacity, &MmsPoseApiV1::readBoneKeys);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadLocalMorphs(
    MmsLocalMorphViewV1* inout, float* weights, std::uint32_t capacity) {
    using namespace mikumikustudio::facade_native;
    return ReadProjection(&Instance::pose, MMS_POSE_SERVICE, inout, weights, capacity, &MmsPoseApiV1::readLocalMorphs);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadMorphKeys(
    MmsMorphKeySetV1* inout, MmsRegisteredMorphKeyV1* rows, std::uint32_t capacity) {
    using namespace mikumikustudio::facade_native;
    return ReadProjection(&Instance::pose, MMS_POSE_SERVICE, inout, rows, capacity, &MmsPoseApiV1::readMorphKeys);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadTrackStates(
    MmsPoseTrackViewV1* inout, MmsPoseTrackStateV1* rows, std::uint32_t capacity) {
    using namespace mikumikustudio::facade_native;
    return ReadProjection(&Instance::pose, MMS_POSE_SERVICE, inout, rows, capacity, &MmsPoseApiV1::readTrackStates);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadDisplayKeys(MmsDisplayKeySetV1* inout,
    MmsRegisteredDisplayKeyV1* rows, std::uint32_t capacity, std::uint8_t* ik, std::uint32_t ikCapacity,
    MmsDisplayParentV1* parents, std::uint32_t parentCapacity) {
    using namespace mikumikustudio::facade_native;
    if ((rows == nullptr) != !capacity || (ik == nullptr) != !ikCapacity || (parents == nullptr) != !parentCapacity ||
        (!rows && (ik || parents))) return MMS_E_ARGUMENT;
    return ReadProjection(&Instance::pose, MMS_POSE_SERVICE, inout, rows, capacity,
        &MmsPoseApiV1::readDisplayKeys, ik, ikCapacity, parents, parentCapacity);
}
extern "C" MmsResult MMS_CALL MMSFacadeApplyPoseBatch(const MmsPoseBatchV1* request) {
    return mikumikustudio::facade_native::ApplyPoseBatch(request);
}
extern "C" MmsResult MMS_CALL MMSFacadeApplyBoneKeys(const MmsBoneKeyBatchV1* request) {
    return mikumikustudio::facade_native::ApplyPoseBatch(request);
}
extern "C" MmsResult MMS_CALL MMSFacadeApplyMorphKeys(const MmsMorphKeyBatchV1* request) {
    return mikumikustudio::facade_native::ApplyPoseBatch(request);
}
extern "C" MmsResult MMS_CALL MMSFacadeApplyDisplayKeys(const MmsDisplayKeyBatchV1* request) {
    return mikumikustudio::facade_native::ApplyPoseBatch(request);
}
extern "C" MmsResult MMS_CALL MMSFacadeReadAccessoryAttachment(
    std::uint64_t accessory, std::uint64_t* parent, std::int32_t* bone) {
    return mikumikustudio::facade_native::ReadAttachment(accessory, parent, bone);
}
extern "C" std::uint32_t MMS_CALL MMSFacadeReadObjectNameW(std::uint32_t alias, std::uint32_t kind,
    std::uint32_t index, std::uint32_t language, std::uint32_t form, wchar_t* output, std::uint32_t capacity) {
    if (output && capacity) output[0] = 0;
    std::wstring text;
    if (mikumikustudio::facade_native::ReadName(alias, kind, index, language, form, text) != MMS_OK) return 0;
    const auto required = std::uint32_t(text.size() + 1);
    if (output && capacity >= required) std::memcpy(output, text.c_str(), required * sizeof(wchar_t));
    return required;
}
extern "C" MmsResult MMS_CALL MMSFacadeReadObjectSourcePathW(std::uint32_t alias,
    wchar_t* output, std::uint32_t capacity, std::uint32_t* required) {
    const auto report=[&](MmsResult result) { return mikumikustudio::facade_native::DiagnoseSourcePath(result,alias,0,UINT32_MAX,false); };
    if (!required || (!output && capacity)) return report(MMS_E_ARGUMENT);
    const auto metadata=reinterpret_cast<std::uintptr_t>(required);
    if (metadata>UINTPTR_MAX-sizeof(*required)) return report(MMS_E_ARGUMENT);
    std::wstring text;
    if (const auto result=mikumikustudio::facade_native::ReadSourcePath(alias, text)) return report(result);
    const auto count=std::uint32_t(text.size()+1);
    if (output && capacity<count) return report(MMS_E_MEMORY);
    if (output) {
        const auto start=reinterpret_cast<std::uintptr_t>(output);
        const auto bytes=std::size_t(count)*sizeof(wchar_t);
        if (start>UINTPTR_MAX-bytes || (start<metadata+sizeof(*required) && metadata<start+bytes)) return report(MMS_E_ARGUMENT);
    }
    if (output) std::memcpy(output,text.c_str(),std::size_t(count)*sizeof(wchar_t));
    *required=count; return MMS_OK;
}
extern "C" MmsResult MMS_CALL MMSFacadeReadObjectSourcePathAtW(std::uint32_t kind, std::uint32_t index,
    std::uint32_t expectedAlias, wchar_t* output, std::uint32_t capacity, std::uint32_t* required) {
    const auto report=[&](MmsResult result) { return mikumikustudio::facade_native::DiagnoseSourcePath(result,expectedAlias,kind,index,true); };
    if (!required || (!output && capacity)) return report(MMS_E_ARGUMENT);
    const auto metadata=reinterpret_cast<std::uintptr_t>(required);
    if (metadata>UINTPTR_MAX-sizeof(*required)) return report(MMS_E_ARGUMENT);
    std::wstring text;
    if (const auto result=mikumikustudio::facade_native::ReadSourcePathAt(kind, index, expectedAlias, text)) return report(result);
    const auto count=std::uint32_t(text.size()+1);
    if (output && capacity<count) return report(MMS_E_MEMORY);
    if (output) {
        const auto start=reinterpret_cast<std::uintptr_t>(output);
        const auto bytes=std::size_t(count)*sizeof(wchar_t);
        if (start>UINTPTR_MAX-bytes || (start<metadata+sizeof(*required) && metadata<start+bytes)) return report(MMS_E_ARGUMENT);
    }
    if (output) std::memcpy(output,text.c_str(),std::size_t(count)*sizeof(wchar_t));
    *required=count; return MMS_OK;
}
extern "C" MmsResult MMS_CALL MMSFacadeCaptureAccessoryParents(
    const mikumikustudio::facade_native::ParentProjectionInput* input, MmsHandle* out) {
    return mikumikustudio::facade_native::CaptureParents(input, out);
}
extern "C" MmsResult MMS_CALL MMSFacadeApplyAccessoryParents(MmsHandle token,
    const mikumikustudio::facade_native::ParentProjectionBlock* blocks, std::uint32_t count, std::uint32_t* changed) {
    return mikumikustudio::facade_native::ApplyParents(token, blocks, count, changed);
}
extern "C" MmsResult MMS_CALL MMSFacadeCancelAccessoryParents(MmsHandle token) {
    return mikumikustudio::facade_native::CancelParents(token);
}
extern "C" MmsResult MMS_CALL MMSFacadeReleaseAccessoryParents(MmsHandle token) {
    return mikumikustudio::facade_native::ReleaseParents(token);
}
