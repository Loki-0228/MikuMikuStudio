#include "scene_edit_source_fixture.hpp"
#include <mms/cpp/ui.hpp>
#include <memory>
#include <new>
#include <string>

using mms::sdk::Header;
using mms::sdk::Text;
namespace fixture = scene_edit_source_fixture;
namespace {
struct Probe {
    MmsHostV1 host{};
    MmsUiApiV1 ui{};
    MmsSceneEditApiV1 edit{};
    std::string id, commandId;
    MmsHandle command = 0, task = 0;
    const MmsAccessoryAttachmentBatchEditV1* request = nullptr;
    fixture::SetterHook hook = nullptr;
    void* hookContext = nullptr;
    bool stateWrite = false, nestedState = false, pending = false;
};
Probe* current = nullptr;
fixture::Evidence evidence;

template<class F> MmsResult Guard(F&& call) noexcept {
    try { return call(); }
    catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
}
MmsResult Set(Probe& p) noexcept {
    if (!p.edit.setAccessoryAttachments) return MMS_E_UNSUPPORTED;
    if (p.hook) p.hook(p.hookContext, 1);
    const auto result = p.edit.setAccessoryAttachments(p.edit.context, p.request);
    if (p.hook) p.hook(p.hookContext, 0);
    evidence.setter = result;
    return result;
}
MmsResult MMS_CALL State(void* context, MmsObjectRef, MmsCommandStateV1* out) noexcept {
    if (!context || !out) return MMS_E_ARGUMENT;
    auto& p = *static_cast<Probe*>(context);
    if (p.stateWrite) { ++evidence.stateWrites; Set(p); }
    *out = {Header<MmsCommandStateV1>(), 1, 0, 1, 0, {}};
    return MMS_OK;
}
MmsResult ReadState(Probe& p) noexcept {
    p.stateWrite = true;
    MmsCommandStateV1 state{Header<MmsCommandStateV1>()};
    MmsHandle lease = 0;
    const auto result = p.ui.getCommandState(p.ui.context, Text(p.commandId), {}, &state, &lease);
    p.stateWrite = false;
    if (lease) p.ui.releaseValue(p.ui.context, lease);
    return result == MMS_OK ? evidence.setter : result;
}
MmsResult MMS_CALL Invoke(void* context, MmsObjectRef, MmsSpan, MmsHandle) noexcept {
    if (!context) return MMS_E_ARGUMENT;
    auto& p = *static_cast<Probe*>(context);
    ++evidence.commands;
    return p.nestedState ? ReadState(p) : Set(p);
}
void MMS_CALL Run(void* context) noexcept {
    auto& p = *static_cast<Probe*>(context);
    ++evidence.tasks;
    evidence.taskResult = Set(p);
    p.pending = false; p.task = 0; evidence.pending = 0;
}
void MMS_CALL Cancel(void* context) noexcept {
    auto& p = *static_cast<Probe*>(context);
    ++evidence.cancelled;
    evidence.taskResult = MMS_E_CANCELLED;
    p.pending = false; p.task = 0; evidence.pending = 0;
}
MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) noexcept {
    return Guard([&]() -> MmsResult {
        if (!out) return MMS_E_ARGUMENT;
        *out = nullptr;
        if (current) return MMS_E_CONFLICT;
        if (!host || !info || !host->queryService || !host->enqueueUi || !host->cancelUi ||
            !info->pluginId.data || !info->pluginId.bytes) return MMS_E_ARGUMENT;
        auto p = std::make_unique<Probe>();
        p->host = *host;
        p->id.assign(info->pluginId.data, static_cast<size_t>(info->pluginId.bytes));
        p->commandId = p->id + ".scene-edit-source";
        if (const auto r = host->queryService(host->context, Text("mms.ui"), 1, 0, sizeof(p->ui), &p->ui)) return r;
        if (const auto r = host->queryService(host->context, Text(MMS_SCENE_EDIT_SERVICE),
                1, 0, sizeof(p->edit), &p->edit)) return r;
        if (p->edit.h.size != sizeof(p->edit) || p->edit.h.major != 1 || p->edit.h.minor ||
            !p->edit.readEditSource) return MMS_E_FAILED;
        evidence = {}; evidence.created = 1;
        current = p.release(); *out = current;
        return MMS_OK;
    });
}
MmsResult MMS_CALL Start(void* context) noexcept {
    return Guard([&]() -> MmsResult {
        auto& p = *static_cast<Probe*>(context);
        MmsCommandDescV1 desc{};
        desc.info.h = Header<MmsCommandDescV1>();
        desc.info.id = Text(p.commandId); desc.info.ownerPlugin = Text(p.id);
        desc.info.label = Text("Scene edit source fixture");
        desc.context = &p; desc.getState = State; desc.invoke = Invoke;
        const auto result = p.ui.registerCommand(p.ui.context, &desc, &p.command);
        if (result == MMS_OK) ++evidence.started;
        return result;
    });
}
void MMS_CALL Event(void* context, const MmsEventV1* event) noexcept {
    if (event && event->kind == MMS_EVENT_UI_CLOSING) {
        auto& p = *static_cast<Probe*>(context);
        ++evidence.closing;
        MmsSceneEditSourceV1 out{Header<MmsSceneEditSourceV1>()};
        evidence.closingRead = p.edit.readEditSource(p.edit.context, &out);
    }
}
MmsResult MMS_CALL Stop(void* context) noexcept {
    auto& p = *static_cast<Probe*>(context);
    ++evidence.stopped;
    MmsSceneEditSourceV1 out{Header<MmsSceneEditSourceV1>()};
    evidence.stoppingRead = p.edit.readEditSource(p.edit.context, &out);
    return p.command ? p.ui.unregisterItem(p.ui.context, p.command) : MMS_OK;
}
void MMS_CALL Destroy(void* context) noexcept {
    if (current == context) current = nullptr;
    ++evidence.destroyed;
    delete static_cast<Probe*>(context);
}
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor) return MMS_E_VERSION;
    if (!out || bytes < sizeof(*out)) return MMS_E_ARGUMENT;
    *out = {Header<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy};
    return MMS_OK;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MMSSceneEditSourceProbeStage(uint32_t stage,
    const MmsAccessoryAttachmentBatchEditV1* request, MmsSceneEditSourceV1* sourceOut) noexcept {
    return Guard([&]() -> MmsResult {
        if (!current) return MMS_E_NOT_READY;
        auto& p = *current;
        if (stage == fixture::ReadSource) return p.edit.readEditSource(p.edit.context, sourceOut);
        if (stage == fixture::PollTask) return p.pending ? MMS_E_NOT_READY : evidence.taskResult;
        if (p.pending) return MMS_E_BUSY;
        if (stage == fixture::DirectBatch)
            return p.edit.setAccessoryAttachments ? p.edit.setAccessoryAttachments(p.edit.context, request) : MMS_E_UNSUPPORTED;
        p.request = request;
        if (stage == fixture::StateBatch) return ReadState(p);
        if (stage == fixture::CommandBatch || stage == fixture::NestedStateBatch) {
            p.nestedState = stage == fixture::NestedStateBatch;
            const auto result = p.ui.invoke(p.ui.context, Text(p.commandId), {}, {});
            p.nestedState = false;
            return result;
        }
        if (stage == fixture::QueueBatch) {
            p.pending = true; evidence.pending = 1; evidence.taskResult = MMS_E_NOT_READY;
            const auto result = p.host.enqueueUi(p.host.context, Run, Cancel, &p, &p.task);
            if (result) { p.pending = false; evidence.pending = 0; p.task = 0; }
            return result;
        }
        return MMS_E_ARGUMENT;
    });
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MMSSceneEditSourceProbeQuery(
    uint32_t major, uint32_t minor, uint32_t bytes, void* out) noexcept {
    return current ? current->host.queryService(current->host.context, Text(MMS_SCENE_EDIT_SERVICE),
        major, minor, bytes, out) : MMS_E_NOT_READY;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MMSSceneEditSourceProbeEvidence(fixture::Evidence* out) noexcept {
    if (!out || out->size != sizeof(*out)) return MMS_E_ARGUMENT;
    *out = evidence;
    return MMS_OK;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MMSSceneEditSourceProbeHook(fixture::SetterHook hook, void* context) noexcept {
    if (!current || current->pending) return MMS_E_NOT_READY;
    current->hook = hook; current->hookContext = context;
    return MMS_OK;
}
