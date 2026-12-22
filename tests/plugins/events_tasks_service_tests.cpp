#include "../../src/plugins/manager.hpp"
#include "../../src/plugins/ui_input.hpp"
#include <mms/events.h>
#include <mms/recovery.h>
#include <mms/selection.h>
#include <mms/tasks.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace plugins = mikumikustudio::plugins;
namespace fs = std::filesystem;

namespace mikumikustudio { bool D3D12NativeAvailable() { return false; } }

namespace {
unsigned checks = 0;
#define CHECK(value) do { ++checks; if (!(value)) throw std::runtime_error( \
    std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #value); } while (false)

MmsString S(const char* text) { return {text, std::strlen(text)}; }

struct ProbePlugin {
    MmsHostV1 host{};
    MmsEventSubscriptionApiV1 events{};
    MmsTaskApiV1 tasks{};
    MmsRecoveryApiV1 recovery{};
    plugins::Manager* manager = nullptr;
    unsigned recoveryCalls = 0;
    bool guarded = false, throwOnCheck = false;
    MmsResult recoveryResult = MMS_OK;
    std::atomic<int> eventHits{0};
    std::atomic<uint32_t> lastEventKind{0};
    unsigned selectionBroadcasts = 0, memberBroadcasts = 0, rowBroadcasts = 0, languageBroadcasts = 0;
    unsigned losses = 0, restores = 0;
    MmsHandle rowSubscription = 0;
    unsigned rowHits = 0, memberHits = 0;
    uint32_t globalRowMask = 0;
    uint64_t rowSequence = 0;
    bool validRows = true;
    std::atomic<int> uiRan{0};
    std::atomic<int> uiCancelled{0};
    std::atomic<int> uiDestroyed{0};
    std::atomic<int> workerRan{0};
    std::atomic<int> workerDestroyed{0};
};

ProbePlugin* activeProbe = nullptr;
bool retiredRowSubscription = false;

MmsResult MMS_CALL RecoveryCheck(void* context) {
    auto& p = *static_cast<ProbePlugin*>(context);
    ++p.recoveryCalls;
    p.guarded = p.manager && p.manager->InCallback() &&
        p.recovery.setRefreshCheck(p.recovery.context, nullptr, nullptr) == MMS_E_BUSY;
    if (p.throwOnCheck) throw std::runtime_error("recovery check failed");
    return p.recoveryResult;
}

MmsResult MMS_CALL ProbeCreate(const MmsHostV1* host, const MmsCreateInfoV1*, void** out) {
    auto* p = new ProbePlugin();
    p->host = *host;
    activeProbe = p;
    *out = p;
    return MMS_OK;
}
MmsResult MMS_CALL ProbeStart(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (p->host.queryService(p->host.context, S("mms.events"), 1, 0, sizeof(p->events), &p->events) != MMS_OK) return MMS_E_FAILED;
    if (p->host.queryService(p->host.context, S("mms.tasks"), 1, 0, sizeof(p->tasks), &p->tasks) != MMS_OK) return MMS_E_FAILED;
    const auto service = S(MMS_RECOVERY_SERVICE);
    if (p->host.queryService(p->host.context, service, 1, 1, sizeof(p->recovery), &p->recovery) != MMS_E_VERSION ||
        p->host.queryService(p->host.context, service, 1, 0, sizeof(p->recovery), &p->recovery) != MMS_OK ||
        !plugins::Valid(&p->recovery) || !p->recovery.setRefreshCheck) return MMS_E_FAILED;
    if (p->recovery.setRefreshCheck(p->recovery.context, RecoveryCheck, p) != MMS_OK ||
        p->recovery.setRefreshCheck(p->recovery.context, RecoveryCheck, p) != MMS_E_CONFLICT) return MMS_E_FAILED;
    return MMS_OK;
}
void MMS_CALL ProbeOnEvent(void* instance, const MmsEventV1* event) {
    auto& p = *static_cast<ProbePlugin*>(instance);
    if (event->kind == MMS_EVENT_TIMELINE_SELECTION_CHANGED) ++p.selectionBroadcasts;
    if (event->kind == MMS_EVENT_MODEL_SELECTION_CHANGED) ++p.memberBroadcasts;
    if (event->kind == MMS_EVENT_ROW_SELECTION_CHANGED) ++p.rowBroadcasts;
    if (event->kind == MMS_EVENT_LANGUAGE_CHANGED) ++p.languageBroadcasts;
    if (event->kind == MMS_EVENT_DEVICE_LOST) ++p.losses;
    if (event->kind == MMS_EVENT_DEVICE_RESTORED) ++p.restores;
}
MmsResult MMS_CALL ProbeStop(void* instance) {
    auto& p = *static_cast<ProbePlugin*>(instance);
    if (p.rowSubscription) {
        MmsEventSubscriptionStateV1 state{plugins::Header<MmsEventSubscriptionStateV1>()};
        MmsEventSubscriptionDescV1 desc{plugins::Header<MmsEventSubscriptionDescV1>()};
        desc.eventMask = 1ull << MMS_EVENT_ROW_SELECTION_CHANGED;
        desc.context = instance;
        desc.onEvent = ProbeOnEvent;
        MmsHandle out = 0;
        retiredRowSubscription =
            p.events.query(p.events.context, p.rowSubscription, &state) == MMS_E_NOT_FOUND &&
            p.events.subscribe(p.events.context, &desc, &out) == MMS_E_NOT_READY && !out;
    }
    return MMS_OK;
}
void MMS_CALL ProbeDestroy(void* instance) {
    auto* p = static_cast<ProbePlugin*>(instance);
    if (activeProbe == p) activeProbe = nullptr;
    delete p;
}

void MMS_CALL OnSubscribedEvent(void* ctx, const MmsEventV1* ev) {
    auto* p = static_cast<ProbePlugin*>(ctx);
    p->eventHits.fetch_add(1);
    p->lastEventKind.store(ev->kind);
}

void CheckDeviceSubscriptions(plugins::Manager& manager, ProbePlugin& p) {
    auto& api = p.events;
    struct Listener {
        plugins::Manager& manager;
        MmsEventSubscriptionApiV1& api;
        MmsHandle handle = 0;
        unsigned losses = 0, restores = 0;
        uint64_t last = 0;
        bool interrupt = false, retire = false, valid = true;
    };
    Listener first{manager, api}, once{manager, api}, last{manager, api};
    first.interrupt = true;
    once.retire = true;
    MmsEventSubscriptionDescV1 desc{plugins::Header<MmsEventSubscriptionDescV1>()};
    desc.eventMask = (1ull << MMS_EVENT_DEVICE_LOST) | (1ull << MMS_EVENT_DEVICE_RESTORED);
    desc.onEvent = [](void* context, const MmsEventV1* event) {
        auto& s = *static_cast<Listener*>(context);
        const auto* payload = static_cast<const MmsDeviceEventV1*>(event->payload.data);
        const bool lost = event->kind == MMS_EVENT_DEVICE_LOST;
        s.valid &= s.manager.InCallback() && event->sequence > s.last && event->payloadVersion == 1 &&
                   event->payload.bytes == sizeof(*payload) && plugins::Valid(payload) &&
                   payload->deviceGeneration == (lost ? 11u : 12u);
        s.last = event->sequence;
        if (lost) ++s.losses;
        else ++s.restores;
        if (s.interrupt && lost) {
            s.manager.RecordDeviceRestored(12);
            s.valid &= !s.manager.FlushDeviceEvents();
        }
        if (s.retire) s.valid &= s.api.unsubscribe(s.api.context, s.handle) == MMS_OK;
    };
    for (auto* s : {&first, &once, &last}) {
        desc.context = s;
        CHECK(api.subscribe(api.context, &desc, &s->handle) == MMS_OK);
    }
    manager.RecordDeviceLost(11);
    CHECK(!manager.FlushDeviceEvents() && manager.DeviceEventsPending());
    CHECK(first.losses == 1 && !first.restores && !once.losses && !last.losses);
    CHECK(manager.FlushDeviceEvents() && !manager.DeviceEventsPending());
    CHECK(manager.FlushDeviceEvents() && p.losses == 1 && p.restores == 1);
    MmsEventSubscriptionStateV1 state{plugins::Header<MmsEventSubscriptionStateV1>()};
    CHECK(once.valid && once.losses == 1 && !once.restores);
    CHECK(api.query(api.context, once.handle, &state) == MMS_E_NOT_FOUND);
    for (auto* s : {&first, &last}) {
        CHECK(s->valid && s->losses == 1 && s->restores == 1);
        CHECK(api.query(api.context, s->handle, &state) == MMS_OK &&
              state.deliveredCount == 2 && !state.droppedCount && state.lastSequence == s->last);
        CHECK(api.unsubscribe(api.context, s->handle) == MMS_OK);
    }
    manager.RecordDeviceLost(12);
    CHECK(manager.FlushDeviceEvents());
    desc.context = &p;
    desc.onEvent = OnSubscribedEvent;
    MmsHandle late = 0;
    CHECK(api.subscribe(api.context, &desc, &late) == MMS_OK);
    manager.RecordDeviceRestored(13);
    CHECK(manager.FlushDeviceEvents() && p.losses == 2 && p.restores == 2);
    CHECK(api.query(api.context, late, &state) == MMS_OK && state.deliveredCount == 1 &&
          p.lastEventKind.load() == MMS_EVENT_DEVICE_RESTORED);
    CHECK(api.unsubscribe(api.context, late) == MMS_OK);
}

// Control the two streams independently. The first mixed subscription must
// receive both snapshots even when their publication counters are identical.
struct RowProvider final : plugins::TimelineSelectionProvider {
    unsigned reads = 0, memberReads = 0;
    uint32_t mask = 1;
    MmsResult ObserveRows(MmsRowSelectionV1& view, plugins::RowSelectionBaseline& last, bool& changed) override {
        ++reads;
        view.globalRowMask = mask;
        view.accessoryCount = 1;
        view.activeAccessory = {{12, 34}, 56};
        view.modelSlot = view.anchor.kind = UINT32_MAX;
        changed = mask != last.view.globalRowMask;
        last.view = view;
        return MMS_OK;
    }
    MmsResult ObserveMembers(MmsModelSelectionV1& view, plugins::ModelSelectionBaseline&, bool& changed) override {
        ++memberReads;
        view.modelSlot = UINT32_MAX;
        changed = false;
        return MMS_OK;
    }
    MmsResult Read(MmsTimelineSelectionV1&, const std::vector<MmsSelectionKeyV1>*&) override {
        return MMS_E_UNSUPPORTED;
    }
    MmsResult Prepare(const MmsTimelineSelectionV1&, uint32_t, const std::vector<MmsSelectionKeyV1>&,
                      const MmsUiTimelineCellV1*, std::unique_ptr<plugins::TimelineSelectionChange>&) override {
        return MMS_E_UNSUPPORTED;
    }
};

void MMS_CALL OnSelection(void* ctx, const MmsEventV1* ev) {
    auto& p = *static_cast<ProbePlugin*>(ctx);
    if (ev->kind == MMS_EVENT_MODEL_SELECTION_CHANGED) { ++p.memberHits; return; }
    ++p.rowHits;
    const auto* snapshot = static_cast<const MmsRowSelectionV1*>(ev->payload.data);
    p.validRows &= p.manager->InCallback() && ev->kind == MMS_EVENT_ROW_SELECTION_CHANGED &&
        plugins::Valid(ev) && ev->payloadVersion == 1 && ev->sequence > p.rowSequence &&
        !ev->object.id.lo && !ev->object.id.hi && !ev->object.generation &&
        ev->payload.bytes == sizeof(*snapshot) && plugins::Valid(snapshot) && snapshot->projectEpoch &&
        snapshot->accessoryCount == 1 && snapshot->activeAccessory.generation == 56;
    p.rowSequence = ev->sequence;
    if (p.validRows) p.globalRowMask = snapshot->globalRowMask;
}

void PumpSelection() {
    MSG message{};
    for (unsigned n = 0; PeekMessageW(&message, nullptr, WM_APP, 0xbfff, PM_REMOVE); ++n) {
        CHECK(n < 128);
        DispatchMessageW(&message);
    }
}

void CheckRowSubscription(plugins::Manager& manager, HMODULE exe, RowProvider& source) {
    CHECK(manager.AttachInternalPlugin(exe, "org.example.rows", plugins::Manager::MemberAccess::Read) == MMS_OK);
    auto& p = *activeProbe;
    p.manager = &manager;
    auto& api = p.events;
    MmsEventCapabilitiesV1 caps{plugins::Header<MmsEventCapabilitiesV1>()};
    constexpr auto row = 1ull << MMS_EVENT_ROW_SELECTION_CHANGED;
    constexpr auto model = 1ull << MMS_EVENT_MODEL_SELECTION_CHANGED;
    constexpr auto keys = 1ull << MMS_EVENT_TIMELINE_SELECTION_CHANGED;
    CHECK(api.getCapabilities(api.context, &caps) == MMS_OK &&
          (caps.supportedMask & (row | model | keys)) == (row | model));
    MmsEventSubscriptionDescV1 desc{plugins::Header<MmsEventSubscriptionDescV1>()};
    desc.context = &p;
    desc.onEvent = OnSelection;
    desc.eventMask = row | keys;
    CHECK(api.subscribe(api.context, &desc, &p.rowSubscription) == MMS_E_UNSUPPORTED && !p.rowSubscription);
    desc.eventMask = row | model;
    CHECK(api.subscribe(api.context, &desc, &p.rowSubscription) == MMS_OK && p.rowSubscription);
    CHECK(!p.rowHits && !p.memberHits && !source.reads);
    PumpSelection();
    CHECK(p.validRows && p.rowHits == 1 && p.globalRowMask == 1 && p.memberHits == 1);
    CHECK(source.reads == 1 && source.memberReads == 1);
    manager.Event(MMS_EVENT_ROW_SELECTION_CHANGED);
    CHECK(!p.rowBroadcasts && p.rowHits == 1);
    source.mask = 2;
    manager.NotifyRowSelection();
    source.mask = 10;
    manager.NotifyRowSelection();
    CHECK(p.rowHits == 1 && source.reads == 1);
    PumpSelection();
    CHECK(p.validRows && p.rowHits == 2 && p.globalRowMask == 10 && source.reads == 2 && source.memberReads == 1);
    manager.NotifyRowSelection();
    PumpSelection();
    CHECK(source.reads == 3 && p.rowHits == 2 && p.memberHits == 1);
    MmsEventSubscriptionStateV1 state{plugins::Header<MmsEventSubscriptionStateV1>()};
    CHECK(api.query(api.context, p.rowSubscription, &state) == MMS_OK && state.deliveredCount == 3 &&
          state.lastSequence == p.rowSequence);
    source.mask = 0;
    manager.NotifyRowSelection();
    CHECK(api.unsubscribe(api.context, p.rowSubscription) == MMS_OK);
    PumpSelection();
    CHECK(source.reads == 3 && p.rowHits == 2);
    // A fresh subscription has an initial delivery even when nothing is
    // marked. Leave the following change queued while the manager stops.
    desc.eventMask = row;
    CHECK(api.subscribe(api.context, &desc, &p.rowSubscription) == MMS_OK);
    PumpSelection();
    CHECK(p.validRows && p.rowHits == 3 && !p.globalRowMask && !p.rowBroadcasts);
    source.mask = 4;
    manager.NotifyRowSelection();
}

MmsResult MMS_CALL RunUiTask(void* ctx) {
    static_cast<ProbePlugin*>(ctx)->uiRan.fetch_add(1);
    return MMS_OK;
}
void MMS_CALL CancelUiTask(void* ctx) {
    static_cast<ProbePlugin*>(ctx)->uiCancelled.fetch_add(1);
}
void MMS_CALL DestroyUiTask(void* ctx) {
    static_cast<ProbePlugin*>(ctx)->uiDestroyed.fetch_add(1);
}

void CheckNestedUiTasks(plugins::Manager& manager, ProbePlugin& p, MmsTaskDescV1 desc) {
    auto& api = p.tasks;
    const auto runs = p.uiRan.load(), cancels = p.uiCancelled.load(), destroys = p.uiDestroyed.load();
    desc.coalesceKey = 0;
    MmsHandle run = 0, cancel = 0;
    CHECK(api.submit(api.context, &desc, &run) == MMS_OK);
    CHECK(api.submit(api.context, &desc, &cancel) == MMS_OK);
    CHECK(api.cancel(api.context, cancel) == MMS_OK);
    CHECK(manager.Ui().WithReadOnlyCallback([&]() -> MmsResult {
        PumpSelection(); // A nested message pump consumes all posted WM_APP wakes.
        return MMS_OK;
    }) == MMS_OK);
    MmsTaskStateV1 state{plugins::Header<MmsTaskStateV1>()};
    CHECK(api.query(api.context, run, &state) == MMS_OK && state.status == MMS_TASK_PENDING);
    CHECK(api.query(api.context, cancel, &state) == MMS_OK && state.status == MMS_TASK_PENDING);
    CHECK(p.uiRan.load() == runs && p.uiCancelled.load() == cancels);
    // No extra enqueue, wake or explicit Drain is allowed to rescue these tasks.
    const auto deadline = GetTickCount64() + 1000;
    while (GetTickCount64() < deadline && (p.uiRan.load() == runs || p.uiCancelled.load() == cancels)) {
        MSG message{};
        if (PeekMessageW(&message, nullptr, WM_TIMER, WM_TIMER, PM_REMOVE)) DispatchMessageW(&message);
        else Sleep(1);
    }
    CHECK(api.query(api.context, run, &state) == MMS_OK && state.status == MMS_TASK_COMPLETED);
    CHECK(api.query(api.context, cancel, &state) == MMS_OK && state.status == MMS_TASK_CANCELLED);
    CHECK(p.uiRan.load() == runs + 1 && p.uiCancelled.load() == cancels + 1);
    CHECK(api.release(api.context, run) == MMS_OK && api.release(api.context, cancel) == MMS_OK);
    CHECK(p.uiDestroyed.load() == destroys + 2);
}
MmsResult MMS_CALL RunWorkerTask(void* ctx) {
    static_cast<ProbePlugin*>(ctx)->workerRan.fetch_add(1);
    return MMS_OK;
}
void MMS_CALL DestroyWorkerTask(void* ctx) {
    static_cast<ProbePlugin*>(ctx)->workerDestroyed.fetch_add(1);
}

void CheckRecovery(plugins::Manager& manager, HMODULE exe, ProbePlugin& first) {
    CHECK(manager.AttachInternalPlugin(exe, "org.example.recovery") == MMS_OK);
    CHECK(activeProbe && activeProbe != &first);
    auto& second = *activeProbe;
    first.manager = second.manager = &manager;
    auto& api = first.recovery;
    MmsResult workerResult = MMS_OK;
    std::thread worker([&] { workerResult = api.setRefreshCheck(api.context, RecoveryCheck, &first); });
    worker.join();
    CHECK(workerResult == MMS_E_THREAD);

    first.recoveryResult = MMS_E_BUSY;
    CHECK(!manager.CanRefreshRecovery());
    CHECK(first.guarded && second.guarded && first.recoveryCalls == 1 && second.recoveryCalls == 1);
    first.recoveryResult = MMS_E_FAILED;
    second.throwOnCheck = true;
    CHECK(manager.CanRefreshRecovery() && !manager.InCallback());
    CHECK(first.recoveryCalls == 2 && second.recoveryCalls == 2);
    second.throwOnCheck = false;
    second.recoveryResult = MMS_E_BUSY;
    CHECK(!manager.CanRefreshRecovery());
    first.recoveryResult = MMS_E_BUSY;
    CHECK(api.setRefreshCheck(api.context, nullptr, nullptr) == MMS_OK);
    CHECK(api.setRefreshCheck(api.context, RecoveryCheck, &first) == MMS_E_NOT_READY);
    second.recoveryResult = MMS_OK;
    CHECK(manager.CanRefreshRecovery() && first.recoveryCalls == 3 && second.recoveryCalls == 4);
    // Leave the second registration attached through normal plugin destruction.
}
}  // namespace

#pragma comment(linker, "/EXPORT:MMSPluginGetApi")

extern "C" MmsResult MMS_CALL MMSPluginGetApi(
    uint32_t major, uint32_t minor, uint32_t bytes, MmsPluginApiV1* out) {
    if (major != 1 || minor != 0) return MMS_E_VERSION;
    if (!out || bytes < sizeof(MmsPluginApiV1)) return MMS_E_ARGUMENT;
    *out = {plugins::Header<MmsPluginApiV1>(), &ProbeCreate, &ProbeStart, &ProbeOnEvent, &ProbeStop, &ProbeDestroy};
    return MMS_OK;
}

int main() {
    try {
        const auto exe = GetModuleHandleW(nullptr);
        CHECK(exe != nullptr);
        wchar_t buf[32768]{};
        const auto len = GetModuleFileNameW(exe, buf, 32768);
        CHECK(len > 0 && len < 32768);
        const auto scratch = fs::path(buf).parent_path() /
            (L"events-tasks-test-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        fs::create_directories(scratch);

        plugins::Manager manager(scratch, [](const std::string&) {});
        auto provider = std::make_unique<RowProvider>();
        auto& source = *provider;
        manager.Ui().Input().SetSelectionProvider(std::move(provider));
        CHECK(manager.CanRefreshRecovery());
        CHECK(manager.AttachInternalPlugin(exe, "org.example.events-tasks") == MMS_OK);
        CHECK(activeProbe != nullptr);
        auto& p = *activeProbe;

        // 1. mms.events 1.0 capabilities, subscribe, filter, deliver, query, unsubscribe.
        MmsEventCapabilitiesV1 evCaps{}; evCaps.h = plugins::Header<MmsEventCapabilitiesV1>();
        CHECK(p.events.getCapabilities(p.events.context, &evCaps) == MMS_OK);
        CHECK(evCaps.maxSubscriptionsPerPlugin >= 64 && (evCaps.supportedMask & (1ull << MMS_EVENT_LANGUAGE_CHANGED)));

        MmsEventSubscriptionDescV1 subDesc{}; subDesc.h = plugins::Header<MmsEventSubscriptionDescV1>();
        subDesc.eventMask = (1ull << MMS_EVENT_LANGUAGE_CHANGED) | (1ull << MMS_EVENT_DPI_CHANGED);
        subDesc.context = &p; subDesc.onEvent = &OnSubscribedEvent;

        // This plugin has no selection permissions. Reject a mixed mask
        // atomically, including its otherwise valid language and DPI bits.
        static_assert(MMS_EVENT_TIMELINE_SELECTION_CHANGED == 18u);
        static_assert(MMS_EVENT_MODEL_SELECTION_CHANGED == 19u);
        static_assert(MMS_EVENT_ROW_SELECTION_CHANGED == 20u);
        constexpr uint64_t selectionBit = 1ull << MMS_EVENT_TIMELINE_SELECTION_CHANGED;
        constexpr uint64_t memberBit = 1ull << MMS_EVENT_MODEL_SELECTION_CHANGED;
        constexpr uint64_t rowBit = 1ull << MMS_EVENT_ROW_SELECTION_CHANGED;
        CHECK(!(evCaps.supportedMask & (selectionBit | memberBit | rowBit)));
        MmsSelectionApiV1 selection{};
        CHECK(p.host.queryService(p.host.context, S(MMS_SELECTION_SERVICE), 1, 0,
                                  sizeof(selection), &selection) == MMS_E_UNSUPPORTED);
        for (auto mask : {selectionBit, memberBit, rowBit, selectionBit | memberBit,
                          rowBit | memberBit, rowBit | subDesc.eventMask, rowBit | memberBit | selectionBit,
                          selectionBit | subDesc.eventMask, memberBit | subDesc.eventMask,
                          selectionBit | memberBit | subDesc.eventMask}) {
            auto denied = subDesc;
            denied.eventMask = mask;
            MmsHandle untouched = UINT64_MAX;
            CHECK(p.events.subscribe(p.events.context, &denied, &untouched) == MMS_E_UNSUPPORTED);
            CHECK(untouched == UINT64_MAX);
        }
        const MmsTimelineSelectionV1 payload{plugins::Header<MmsTimelineSelectionV1>(), 1, 2, 3, UINT32_MAX, 1};
        manager.Event(MMS_EVENT_TIMELINE_SELECTION_CHANGED, {&payload, sizeof(payload)}, 1);
        const MmsModelSelectionV1 members{plugins::Header<MmsModelSelectionV1>(), {{1,2},3}, 4, 5, 6, 7, 0, 1};
        manager.Event(MMS_EVENT_MODEL_SELECTION_CHANGED, {&members, sizeof(members)}, 1);
        const MmsRowSelectionV1 rows{plugins::Header<MmsRowSelectionV1>()};
        manager.Event(MMS_EVENT_ROW_SELECTION_CHANGED, {&rows, sizeof(rows)}, 1);
        manager.NotifyModelSelection();
        manager.NotifyRowSelection();
        manager.Drain();
        PumpSelection();
        CHECK(!p.selectionBroadcasts && !p.memberBroadcasts && !p.rowBroadcasts && !p.eventHits.load() && !source.reads);

        MmsHandle subHandle = 0;
        CHECK(p.events.subscribe(p.events.context, &subDesc, &subHandle) == MMS_OK && subHandle != 0);

        manager.Event(MMS_EVENT_SCENE_RESET);
        CHECK(p.eventHits.load() == 0);
        manager.Event(MMS_EVENT_LANGUAGE_CHANGED);
        CHECK(p.eventHits.load() == 1 && p.lastEventKind.load() == MMS_EVENT_LANGUAGE_CHANGED);
        CHECK(p.languageBroadcasts == 1 && !p.selectionBroadcasts && !p.memberBroadcasts);

        MmsEventSubscriptionStateV1 subState{}; subState.h = plugins::Header<MmsEventSubscriptionStateV1>();
        CHECK(p.events.query(p.events.context, subHandle, &subState) == MMS_OK);
        CHECK(subState.deliveredCount == 1 && subState.active == 1);

        CHECK(p.events.unsubscribe(p.events.context, subHandle) == MMS_OK);
        CHECK(p.events.query(p.events.context, subHandle, &subState) == MMS_E_NOT_FOUND);
        manager.Event(MMS_EVENT_DPI_CHANGED);
        CHECK(p.eventHits.load() == 1);

        // A rejected subscription must not silently occupy a slot even if
        // it never receives an event.
        std::vector<MmsHandle> granted(evCaps.maxSubscriptionsPerPlugin);
        for (auto& handle : granted)
            CHECK(p.events.subscribe(p.events.context, &subDesc, &handle) == MMS_OK && handle);
        for (auto handle : granted)
            CHECK(p.events.unsubscribe(p.events.context, handle) == MMS_OK);

        CheckDeviceSubscriptions(manager, p);

        // 2. mms.tasks 1.0 capabilities, byte-budget rejection, coalesceKey, UI & worker execution, cancel, release.
        MmsTaskCapabilitiesV1 taskCaps{}; taskCaps.h = plugins::Header<MmsTaskCapabilitiesV1>();
        CHECK(p.tasks.getCapabilities(p.tasks.context, &taskCaps) == MMS_OK);
        CHECK((taskCaps.supportedKinds & (MMS_TASK_UI | MMS_TASK_WORKER)) == (MMS_TASK_UI | MMS_TASK_WORKER));

        MmsTaskDescV1 overBudget{}; overBudget.h = plugins::Header<MmsTaskDescV1>();
        overBudget.kind = MMS_TASK_UI; overBudget.estimatedBytes = taskCaps.maxPendingBytesPerPlugin + 1;
        overBudget.context = &p; overBudget.run = &RunUiTask;
        MmsHandle rejected = 0;
        CHECK(p.tasks.submit(p.tasks.context, &overBudget, &rejected) == MMS_E_MEMORY && rejected == 0);

        // Coalesce two UI tasks with the same coalesceKey: first is cancelled, second runs.
        MmsTaskDescV1 uiDesc{}; uiDesc.h = plugins::Header<MmsTaskDescV1>();
        uiDesc.kind = MMS_TASK_UI; uiDesc.estimatedBytes = 1024; uiDesc.coalesceKey = 42;
        uiDesc.context = &p; uiDesc.run = &RunUiTask; uiDesc.onCancel = &CancelUiTask; uiDesc.destroy = &DestroyUiTask;
        MmsHandle t1 = 0, t2 = 0;
        CHECK(p.tasks.submit(p.tasks.context, &uiDesc, &t1) == MMS_OK);
        CHECK(p.tasks.submit(p.tasks.context, &uiDesc, &t2) == MMS_OK);
        manager.Drain();
        CHECK(p.uiCancelled.load() == 1 && p.uiRan.load() == 1);

        MmsTaskStateV1 st1{}; st1.h = plugins::Header<MmsTaskStateV1>();
        MmsTaskStateV1 st2{}; st2.h = plugins::Header<MmsTaskStateV1>();
        CHECK(p.tasks.query(p.tasks.context, t1, &st1) == MMS_OK && st1.status == MMS_TASK_CANCELLED && st1.result == MMS_E_CANCELLED);
        CHECK(p.tasks.query(p.tasks.context, t2, &st2) == MMS_OK && st2.status == MMS_TASK_COMPLETED && st2.result == MMS_OK);
        CHECK(p.tasks.release(p.tasks.context, t1) == MMS_OK && p.tasks.release(p.tasks.context, t2) == MMS_OK);
        CHECK(p.uiDestroyed.load() == 2);
        CheckNestedUiTasks(manager, p, uiDesc);

        // Worker task execution + release.
        MmsTaskDescV1 wDesc{}; wDesc.h = plugins::Header<MmsTaskDescV1>();
        wDesc.kind = MMS_TASK_WORKER; wDesc.estimatedBytes = 2048;
        wDesc.context = &p; wDesc.run = &RunWorkerTask; wDesc.destroy = &DestroyWorkerTask;
        MmsHandle wt = 0;
        CHECK(p.tasks.submit(p.tasks.context, &wDesc, &wt) == MMS_OK);
        MmsTaskStateV1 wst{}; wst.h = plugins::Header<MmsTaskStateV1>();
        for (int wait = 0; wait < 200; ++wait) {
            CHECK(p.tasks.query(p.tasks.context, wt, &wst) == MMS_OK);
            if (wst.status == MMS_TASK_COMPLETED) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        CHECK(wst.status == MMS_TASK_COMPLETED && wst.result == MMS_OK && p.workerRan.load() == 1);
        CHECK(p.tasks.release(p.tasks.context, wt) == MMS_OK && p.workerDestroyed.load() == 1);

        CheckRecovery(manager, exe, p);
        CheckRowSubscription(manager, exe, source);
        const auto beforeStop = source.reads;
        CHECK(manager.Stop());
        PumpSelection();
        CHECK(retiredRowSubscription && !activeProbe && !manager.CanRefreshRecovery() && source.reads == beforeStop);
        std::error_code ec;
        fs::remove_all(scratch, ec);
        std::printf("events_tasks_service_tests: PASS (%u checks)\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
