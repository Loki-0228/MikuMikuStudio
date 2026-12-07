#include "../../src/plugins/manager.hpp"
#include <mms/events.h>
#include <mms/tasks.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>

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
    std::atomic<int> eventHits{0};
    std::atomic<uint32_t> lastEventKind{0};
    std::atomic<int> uiRan{0};
    std::atomic<int> uiCancelled{0};
    std::atomic<int> uiDestroyed{0};
    std::atomic<int> workerRan{0};
    std::atomic<int> workerDestroyed{0};
};

ProbePlugin* activeProbe = nullptr;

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
    return MMS_OK;
}
void MMS_CALL ProbeOnEvent(void*, const MmsEventV1*) {}
MmsResult MMS_CALL ProbeStop(void*) { return MMS_OK; }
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
MmsResult MMS_CALL RunWorkerTask(void* ctx) {
    static_cast<ProbePlugin*>(ctx)->workerRan.fetch_add(1);
    return MMS_OK;
}
void MMS_CALL DestroyWorkerTask(void* ctx) {
    static_cast<ProbePlugin*>(ctx)->workerDestroyed.fetch_add(1);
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
        MmsHandle subHandle = 0;
        CHECK(p.events.subscribe(p.events.context, &subDesc, &subHandle) == MMS_OK && subHandle != 0);

        manager.Event(MMS_EVENT_SCENE_RESET);
        CHECK(p.eventHits.load() == 0);
        manager.Event(MMS_EVENT_LANGUAGE_CHANGED);
        CHECK(p.eventHits.load() == 1 && p.lastEventKind.load() == MMS_EVENT_LANGUAGE_CHANGED);

        MmsEventSubscriptionStateV1 subState{}; subState.h = plugins::Header<MmsEventSubscriptionStateV1>();
        CHECK(p.events.query(p.events.context, subHandle, &subState) == MMS_OK);
        CHECK(subState.deliveredCount == 1 && subState.active == 1);

        CHECK(p.events.unsubscribe(p.events.context, subHandle) == MMS_OK);
        CHECK(p.events.query(p.events.context, subHandle, &subState) == MMS_E_NOT_FOUND);
        manager.Event(MMS_EVENT_DPI_CHANGED);
        CHECK(p.eventHits.load() == 1);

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

        CHECK(manager.Stop());
        std::error_code ec;
        fs::remove_all(scratch, ec);
        std::printf("events_tasks_service_tests: PASS (%u checks)\n", checks);
        return 0;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
