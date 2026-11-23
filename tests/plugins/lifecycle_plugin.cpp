#include <mms/ui.h>
#include <mms/surface.h>
#include <mms/scene.h>
#include <mms/render.h>
#include <mms/layout.h>
#include <mms/storage.h>
#include <mms/cpp/refresh.hpp>
#include <array>
#include <string>
#include <cstring>
#include <filesystem>
#include <cstdio>
#include <thread>
#include <new>
#include <stdexcept>
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
template<class T> static MmsHeader H() { return {sizeof(T), 1, 0}; }
static MmsString S(const char* s) { return {s, std::strlen(s)}; }
struct Plugin { MmsHostV1 host; MmsUiApiV1 ui{}; MmsUiSurfaceApiV1 surface{}; MmsSceneApiV1 scene{}; MmsRenderApiV1 render{};
    MmsStorageApiV1 storage{}; MmsHandle savedLease=0; MmsBytes savedBytes{};
    mms::sdk::RefreshServices refresh; mms::sdk::RefreshTicket refreshTicket;
    uint32_t enabled = 1, checked = 0, visible = 1;
    unsigned stateToggle = 0;
    MmsHandle snapshot=0; std::string id; MmsHandle command = 0, menu = 0, button = 0, factory = 0, panel = 0, panel2 = 0, serializer = 0;
    MmsHandle propertyGroup = 0; std::array<MmsHandle, 4> propertyButtons{};
    int stops = 0, projectValue = 0, candidateValue = 0, capturedValue = 0;
    MmsHandle renderLease = 0; uint64_t renderGeneration = 0;
    MmsRenderApiV1_1 render11{}; MmsRenderApiV1_2 render12{};
    unsigned frameCallbacks = 0, phaseBegins = 0, phaseEnds = 0; };
static bool PropertiesMode(const Plugin* p) { return p->id == "org.example.gui-properties-panel"; }
static Plugin* refreshProbe = nullptr;
static Plugin* storageProbe = nullptr;
// Host-driven serializer controls. The host-event probe enables the serializer
// for a fixture whose id is not the storage profile, then makes exactly the next
// reset consume a commitLoad that violates the ABI's no-fail contract.
static Plugin* lifecycleProbe = nullptr;
static bool serializerCommitThrow = false;
// Test-only hook: production-style event dispatch can synchronously re-enter
// host frame entries without changing the fixture when no hook is installed.
using RenderReentryHook = void (MMS_CALL*)(void*);
static RenderReentryHook renderReentryHook = nullptr;
static void* renderReentryContext = nullptr;
static uint64_t renderProbeCounts[3]{};
static MmsRenderApiV1 renderProbeApi{};
using DeviceEventHook = bool (MMS_CALL*)(void*, const MmsEventV1*);
static DeviceEventHook deviceEventHook = nullptr;
static void* deviceEventContext = nullptr;
extern "C" __declspec(dllexport) void MMS_CALL MmsTestSetDeviceEventHook(DeviceEventHook hook, void* context) {
    deviceEventHook = hook;
    deviceEventContext = context;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsTestGetRenderApi(MmsRenderApiV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    if (!renderProbeApi.query) return MMS_E_NOT_READY;
    *out = renderProbeApi;
    return MMS_OK;
}
extern "C" __declspec(dllexport) void MMS_CALL MmsTestSetRenderReentryHook(RenderReentryHook hook, void* context) {
    renderReentryHook = hook;
    renderReentryContext = context;
    for (auto& count : renderProbeCounts) count = 0;
}
extern "C" __declspec(dllexport) void MMS_CALL MmsTestGetRenderProbeCounts(uint64_t* counts) {
    if (counts) for (unsigned i = 0; i < 3; ++i) counts[i] = renderProbeCounts[i];
}
extern "C" __declspec(dllexport) void MMS_CALL MmsTestReadRenderCounts(uint64_t* frames, uint64_t* begins, uint64_t* ends) {
    if (frames) *frames = renderProbeCounts[0];
    if (begins) *begins = renderProbeCounts[1];
    if (ends) *ends = renderProbeCounts[2];
}
static void Log(Plugin* p, const char* s) {
    p->host.log(p->host.context, 1, S(s));
    wchar_t path[32768]{}; auto n = GetEnvironmentVariableW(L"MMS_ABI_PROBE_LOG", path, 32768);
    if (n && n < 32768) {
        HANDLE file = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) { DWORD written; WriteFile(file, s, DWORD(std::strlen(s)), &written, nullptr); WriteFile(file, "\n", 1, &written, nullptr); CloseHandle(file); }
    }
}
struct IsolatedDialogProbe {
    DWORD mainThread, workerThread{};
    wchar_t desktop[256]{};
    HWND window{};
    bool enumerated{};
    ULONGLONG deadline{};
};
static INT_PTR CALLBACK ProbeDialog(HWND hwnd, UINT msg, WPARAM, LPARAM param) {
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrW(hwnd, DWLP_USER, param);
        auto& probe = *reinterpret_cast<IsolatedDialogProbe*>(param);
        probe.window = hwnd;
        probe.deadline = GetTickCount64() + 5000;
        if (!SetTimer(hwnd, 1, 25, nullptr)) EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    if (msg != WM_TIMER) return FALSE;
    auto& probe = *reinterpret_cast<IsolatedDialogProbe*>(GetWindowLongPtrW(hwnd, DWLP_USER));
    if (!IsWindowVisible(hwnd)) {
        if (GetTickCount64() >= probe.deadline) EndDialog(hwnd, IDCANCEL);
        return TRUE;
    }
    EnumDesktopWindows(GetThreadDesktop(probe.workerThread), [](HWND item, LPARAM value) -> BOOL {
        auto& p = *reinterpret_cast<IsolatedDialogProbe*>(value);
        DWORD pid{};
        if (p.window == item && GetWindowThreadProcessId(item, &pid) == p.workerThread &&
            pid == GetCurrentProcessId()) p.enumerated = true;
        return TRUE;
    }, reinterpret_cast<LPARAM>(&probe));
    EndDialog(hwnd, IDOK);
    return TRUE;
}
static bool RunIsolatedDialogProbe(Plugin* p) {
    IsolatedDialogProbe probe{GetCurrentThreadId()};
    const auto mainDesktop = GetThreadDesktop(probe.mainThread);
    BOOL input = TRUE;
    if (!GetUserObjectInformationW(mainDesktop, UOI_IO, &input, sizeof(input), nullptr) || input ||
        !GetUserObjectInformationW(mainDesktop, UOI_NAME, probe.desktop, sizeof(probe.desktop), nullptr)) return false;
    std::thread worker([&] {
        probe.workerThread = GetCurrentThreadId();
        const auto desktop = GetThreadDesktop(probe.workerThread);
        wchar_t name[256]{};
        BOOL receivesInput = TRUE;
        if (!GetUserObjectInformationW(desktop, UOI_IO, &receivesInput, sizeof(receivesInput), nullptr) || receivesInput ||
            !GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), nullptr) ||
            wcscmp(name, probe.desktop)) return;
        struct alignas(DWORD) { DLGTEMPLATE dlg; WORD menu, windowClass, title; } layout{};
        layout.dlg.style = WS_POPUP | WS_CAPTION | DS_MODALFRAME;
        layout.dlg.cx = 80;
        layout.dlg.cy = 30;
        DialogBoxIndirectParamW(GetModuleHandleW(nullptr), &layout.dlg, nullptr, ProbeDialog,
                                reinterpret_cast<LPARAM>(&probe));
    });
    // USER32 may synchronously message this thread while creating a dialog.
    // Service those sends without dispatching queued host commands during start.
    const HANDLE workerHandle = worker.native_handle();
    MSG message{};
    while (MsgWaitForMultipleObjectsEx(1, &workerHandle, INFINITE, QS_SENDMESSAGE,
                                      MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0 + 1)
        PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
    worker.join();
    if (!probe.enumerated || probe.workerThread == probe.mainThread) return false;
    char entry[512]{};
    std::snprintf(entry, sizeof(entry), "ISOLATED_DIALOG\t%lu\t%lu\t%lu\t%ls",
                  GetCurrentProcessId(), probe.mainThread, probe.workerThread, probe.desktop);
    Log(p, entry);
    return true;
}
struct Task { Plugin* plugin; MmsHandle handle = 0; bool orphan = false; };
struct PanelView { Plugin* plugin; HWND window; };
static constexpr int kPanelInputId = 0x7101;
static void LayoutPanel(HWND window) {
    RECT client{}; GetClientRect(window, &client);
    // These are client coordinates in the host's DPI context; do not apply a
    // second screen scale to a DPI-unaware MMS window.
    const int width = client.right > 0 ? client.right : 0;
    const int height = client.bottom > 0 ? client.bottom : 0;
    const int x = width < 16 ? width / 2 : 8;
    const int y = height < 16 ? height / 2 : 8;
    const int inputHeight = height - y * 2 < 24 ? height - y * 2 : 24;
    MoveWindow(GetDlgItem(window, kPanelInputId), x, y, width - x * 2, inputHeight, TRUE);
}
static MmsResult MMS_CALL CreatePanel(void* p, const MmsUiMountV1* m, void** view, uintptr_t* native) {
    *view = nullptr; *native = 0;
    HWND window = CreateWindowExW(WS_EX_CONTROLPARENT, L"STATIC", L"", WS_CHILD | WS_CLIPCHILDREN,
        m->bounds.x, m->bounds.y, m->bounds.width, m->bounds.height, reinterpret_cast<HWND>(m->parentWindow), nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!window) return MMS_E_FAILED;
    HWND input = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"中文输入测试", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, window, reinterpret_cast<HMENU>(INT_PTR(kPanelInputId)), GetModuleHandleW(nullptr), nullptr);
    if (!input) { DestroyWindow(window); return MMS_E_FAILED; }
    auto* v = new(std::nothrow) PanelView{static_cast<Plugin*>(p), window}; if (!v) { DestroyWindow(window); return MMS_E_MEMORY; }
    SendMessageW(input, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
    LayoutPanel(window);
    *view = v; *native = reinterpret_cast<uintptr_t>(window); Log(v->plugin, "SURFACE_CREATE"); return MMS_OK;
}
static void MMS_CALL ResizePanel(void* p, const MmsUiRectV1* b, uint32_t) { auto* v = static_cast<PanelView*>(p); MoveWindow(v->window, b->x, b->y, b->width, b->height, TRUE); LayoutPanel(v->window); Log(v->plugin, "SURFACE_RESIZE"); }
static void MMS_CALL ShowPanel(void* p, uint32_t show) { auto* v = static_cast<PanelView*>(p); ShowWindow(v->window, show ? SW_SHOWNA : SW_HIDE); Log(v->plugin, show ? "SURFACE_SHOW" : "SURFACE_HIDE"); }
static MmsResult MMS_CALL FocusPanel(void* p) { auto* v = static_cast<PanelView*>(p); SetFocus(GetWindow(v->window, GW_CHILD)); Log(v->plugin, "SURFACE_FOCUS"); return MMS_OK; }
static void MMS_CALL DestroyPanel(void* p) { auto* v = static_cast<PanelView*>(p); Log(v->plugin, "SURFACE_DESTROY"); DestroyWindow(v->window); delete v; }
static void MMS_CALL Run(void* context) {
    auto* task = static_cast<Task*>(context); auto* p = task->plugin;
    if (p->host.cancelUi(p->host.context, task->handle) == MMS_E_BUSY) Log(p, "RUNNING_CANCEL_BUSY");
    Log(p, "TASK_RUN"); if (task->orphan) delete p; delete task;
}
static void MMS_CALL Cancel(void* context) { auto* task = static_cast<Task*>(context); Log(task->plugin, "TASK_CANCEL"); if (task->orphan) delete task->plugin; delete task; }
static MmsResult MMS_CALL State(void* context, MmsObjectRef, MmsCommandStateV1* out) {
    const auto* p = static_cast<Plugin*>(context);
    // The command-state probe flips its checked bit on a 50 ms cadence so a
    // real layout pass can observe a stable change without invoking commands.
    *out = {H<MmsCommandStateV1>(), p->enabled, p->checked, p->visible, 0, {}}; return MMS_OK;
}
static void MMS_CALL ReleaseRenderLease(void* context) {
    auto* p = static_cast<Plugin*>(context);
    p->renderLease = 0;
    Log(p, "RENDER_LEASE_RELEASED");
}
static MmsResult RenderInfo(Plugin* p, const char* marker) {
    if (!p->render.query) return MMS_E_NOT_FOUND;
    MmsRenderInfoV1 info{}; info.h = H<MmsRenderInfoV1>();
    const auto result = p->render.query(p->render.context, &info);
    if (result) { Log(p, "RENDER_QUERY_FAIL"); return result; }
    p->renderGeneration = info.deviceGeneration;
    char line[96]{};
    std::snprintf(line, sizeof(line), "%s gen=%llu lost=%u frame=%llu size=%ux%u fmt=%u", marker,
        static_cast<unsigned long long>(info.deviceGeneration), info.lost,
        static_cast<unsigned long long>(info.frameIndex), info.width, info.height,
        info.backBufferFormat);
    Log(p, line);
    Log(p, info.frameIndex ? "RENDER_FRAME_SEEN" : "RENDER_FRAME_EMPTY");
    return MMS_OK;
}
static MmsResult AcquireRenderLease(Plugin* p) {
    if (!p->render.acquireLease) return MMS_E_NOT_FOUND;
    MmsRenderLeaseDescV1 desc{}; desc.h = H<MmsRenderLeaseDescV1>();
    desc.name = S("lifecycle.device"); desc.release = ReleaseRenderLease; desc.context = p;
    desc.flags = MMS_RENDER_LEASE_DEVICE;
    MmsHandle lease = 0;
    const auto result = p->render.acquireLease(p->render.context, &desc, &lease);
    if (result) { Log(p, "RENDER_LEASE_FAIL"); return result; }
    p->renderLease = lease;
    Log(p, "RENDER_LEASE_ACQUIRED");
    return MMS_OK;
}
static void MMS_CALL FrameCallback(void* context, const MmsRenderInfoV1* info) {
    auto* p = static_cast<Plugin*>(context);
    if (!info || !info->frameIndex || !info->deviceGeneration) { Log(p, "FRAME_CALLBACK_FAIL"); return; }
    ++renderProbeCounts[0];
    if (p->frameCallbacks >= 3) return;
    ++p->frameCallbacks;
    char line[96]{};
    std::snprintf(line, sizeof(line), "FRAME_CALLBACK frame=%llu gen=%llu",
        static_cast<unsigned long long>(info->frameIndex),
        static_cast<unsigned long long>(info->deviceGeneration));
    Log(p, line);
}
static void MMS_CALL PhaseCallback(void* context, const MmsRenderInfoV1* info, uint32_t phase) {
    auto* p = static_cast<Plugin*>(context);
    if (!info || !info->deviceGeneration) { Log(p, "FRAME_PHASE_FAIL"); return; }
    if (phase == MMS_RENDER_PHASE_BEGIN) {
        ++renderProbeCounts[1];
        if (p->phaseBegins < 2) { ++p->phaseBegins; Log(p, "FRAME_PHASE_BEGIN"); }
    } else if (phase == MMS_RENDER_PHASE_END) {
        ++renderProbeCounts[2];
        if (p->phaseEnds < 2) { ++p->phaseEnds; Log(p, "FRAME_PHASE_END"); }
    } else {
        Log(p, "FRAME_PHASE_FAIL");
    }
}
static MmsResult InitRender(Plugin* p) {
    const auto result = p->host.queryService(p->host.context, S("mms.render"), 1, 0,
        sizeof(p->render), &p->render);
    if (result) { Log(p, "RENDER_SERVICE_MISSING"); return MMS_OK; }
    renderProbeApi = p->render;
    if (RenderInfo(p, "RENDER_INFO") != MMS_OK) return MMS_OK;
    MmsRenderApiV1_1 render11{};
    if (p->host.queryService(p->host.context, S("mms.render"), 1, 1, sizeof(render11), &render11) == MMS_OK &&
        render11.setFrameCallback && render11.clearFrameCallback) {
        p->render11 = render11;
        if (p->render11.setFrameCallback(p->render11.context, FrameCallback, p) == MMS_OK) Log(p, "FRAME_CALLBACK_REGISTERED");
    }
    MmsRenderApiV1_2 render12{};
    if (p->host.queryService(p->host.context, S("mms.render"), 1, 2, sizeof(render12), &render12) == MMS_OK &&
        render12.setPhaseCallback && render12.clearPhaseCallback) {
        p->render12 = render12;
        if (p->render12.setPhaseCallback(p->render12.context, PhaseCallback, p) == MMS_OK) Log(p, "FRAME_PHASE_REGISTERED");
    }
    AcquireRenderLease(p);
    return MMS_OK;
}
static MmsResult ReadScene(Plugin* p, bool retain) {
    auto r=p->host.queryService(p->host.context,S("mms.scene"),1,0,sizeof(p->scene),&p->scene); if(r) return r;
    MmsSceneQueryV1 query{};query.h=H<MmsSceneQueryV1>();query.flags=MMS_SCENE_CURRENT_TIME;query.channels=MMS_CHANNEL_BONES;
    MmsSnapshotV1 snapshot{};r=p->scene.acquire(p->scene.context,&query,&snapshot);if(r) return r;
    MmsSpan objects{};r=p->scene.objects(p->scene.context,snapshot.handle,&objects);
    if(retain && !r) p->snapshot=snapshot.handle;else p->scene.release(p->scene.context,snapshot.handle);
    if(!r) Log(p,"SCENE_READ_PASS");return r;
}
static MmsResult HideLayout(Plugin* p) {
        MmsUiSnapshotV1 snapshot{};snapshot.h=H<MmsUiSnapshotV1>();
        auto result=p->ui.acquireSnapshot(p->ui.context,0,&snapshot);if(result)return result;
        const auto id=p->id+".button";uint64_t generation=0;const auto revision=snapshot.revision;
        const auto* elements=static_cast<const MmsUiElementV1*>(snapshot.elements.data);
        for(size_t i=0;i<snapshot.elements.count;++i)if(std::string(elements[i].id.data,size_t(elements[i].id.bytes))==id)generation=elements[i].generation;
        p->ui.releaseSnapshot(p->ui.context,snapshot.handle);if(!generation)return MMS_E_NOT_FOUND;
        MmsHandle tx=0;result=p->ui.beginLayout(p->ui.context,revision,&tx);if(result)return result;
        MmsLayoutOpV1 op{};op.h=H<MmsLayoutOpV1>();op.operation=MMS_LAYOUT_VISIBLE;
        op.elementId={id.data(),id.size()};op.expectedGeneration=generation;op.value.visible=0;
        result=p->ui.applyLayout(p->ui.context,tx,&op);
        if(result){p->ui.cancelLayout(p->ui.context,tx);return result;}
        result=p->ui.commitLayout(p->ui.context,tx);if(!result)Log(p,"LAYOUT_HIDDEN");return result;
}
static void MMS_CALL ApplyLayout(void* context) {
    auto* p=static_cast<Plugin*>(context);
    if(HideLayout(p)!=MMS_OK)Log(p,"LAYOUT_FAILED");
}
static void MMS_CALL CancelLayout(void*) {}
static MmsResult QueueRefresh(Plugin* p) {
    if (p->refreshTicket) return MMS_E_BUSY;
    MmsUiRefreshTargetV1 target{}; target.h = H<MmsUiRefreshTargetV1>();
    auto result = p->refresh.Target(p->button, target);
    if (result) return result;
    Log(p, "REFRESH_TARGET_IN_COMMAND");
    std::thread worker([&] {
        MmsUiDirtyRectV1 rect{3, 4, 11, 9};
        result = p->refresh.RepaintRect(target, rect, p->refreshTicket, 17);
        if (!result) {
            MmsUiRefreshStateV1 state{}; state.h = H<MmsUiRefreshStateV1>();
            result = p->refreshTicket.Query(state);
            if (!result && state.status != MMS_UI_REFRESH_PENDING) result = MMS_E_FAILED;
        }
    });
    worker.join();
    Log(p, result ? "REFRESH_WORKER_FAILED" : "REFRESH_WORKER_PENDING");
    if (!result && p->id.find("auto-release") != std::string::npos) {
        result = p->refreshTicket.Release();
        Log(p, result ? "REFRESH_RELEASE_FAILED" : "REFRESH_RELEASED");
    }
    return result;
}
static MmsResult MMS_CALL Invoke(void* context, MmsObjectRef, MmsSpan, MmsHandle) {
    auto* p=static_cast<Plugin*>(context);Log(p,"COMMAND_INVOKED");
    if (p->id.find("gui-state") != std::string::npos) ++p->checked;
    if (p->id.find("gui-refresh") != std::string::npos) return QueueRefresh(p);
    if(p->id.find("gui-layout")!=std::string::npos) {
        MmsHandle task=0;return p->host.enqueueUi(p->host.context,ApplyLayout,CancelLayout,p,&task);
    }
    if(p->serializer)++p->projectValue;
    return p->id.find("scene")!=std::string::npos?ReadScene(p,false):MMS_OK;
}
static MmsResult RegisterSerializer(Plugin* p){
    MmsSerializerV1 s{H<MmsSerializerV1>(),p};
    s.prepareLoad=[](void* context,MmsBytes bytes,uint32_t schema,MmsHandle* out)->MmsResult{
        auto* p=static_cast<Plugin*>(context);if(schema && (schema!=1 || bytes.bytes!=sizeof(int)))return MMS_E_VERSION;
        p->candidateValue=0;if(schema)std::memcpy(&p->candidateValue,bytes.data,sizeof(int));*out=1;Log(p,"SERIALIZER_PREPARE");return MMS_OK;
    };
    s.commitLoad=[](void* context,MmsHandle){
        auto* p=static_cast<Plugin*>(context);
        // A real exception object, not an error code, is the contract violation
        // under test; the host boundary must catch it and still finish the reset.
        if(serializerCommitThrow){Log(p,"SERIALIZER_COMMIT_THROW_BEGIN");throw std::runtime_error("test serializer commitLoad failure");}
        p->projectValue=p->candidateValue;Log(p,"SERIALIZER_COMMIT");
        if (p->id.find("sync-storage") != std::string::npos)
            Log(p, ("RESTORED\t" + p->id + "\t" + std::to_string(p->projectValue)).c_str());
    };
    s.cancelLoad=[](void* context,MmsHandle){Log(static_cast<Plugin*>(context),"SERIALIZER_CANCEL");};
    s.save=[](void* context,MmsBytes* bytes,uint32_t* schema,MmsHandle* out)->MmsResult{
        auto* p=static_cast<Plugin*>(context);wchar_t fail[8]{};if(GetEnvironmentVariableW(L"MMS_TEST_SERIALIZER_FAIL",fail,8))return MMS_E_FAILED;
        *bytes={&p->projectValue,sizeof(int)};*schema=1;*out=2;Log(p,"SERIALIZER_SAVE");return MMS_OK;
    };
    s.releaseBytes=[](void* context,MmsHandle){Log(static_cast<Plugin*>(context),"SERIALIZER_RELEASE");};
    if (p->id.find("sync-storage") != std::string::npos) {
        MmsStorageApiV1_1 api{};
        auto query = [&](uint32_t minor, uint32_t size) {
            return p->host.queryService(p->host.context,S("mms.storage"),1,minor,size,&api);
        };
        if (query(2,sizeof(api)) != MMS_E_VERSION || query(1,sizeof(api.base)) != MMS_E_ARGUMENT ||
            query(1,sizeof(api)) != MMS_OK || api.base.h.minor != 1 ||
            api.base.h.size != sizeof(api) || api.maxSerializerMinor < 1) return MMS_E_VERSION;
        p->storage = api.base;
        MmsSerializerV1_1 ext{s};
        ext.base.h = {sizeof(ext),1,1};
        ext.captureProject = [](void* ctx,const MmsProjectSaveRequestV1* req,MmsBytes* bytes,uint32_t* schema,MmsHandle* lease)->MmsResult {
            auto* p = static_cast<Plugin*>(ctx);
            if (!req || req->h.size != sizeof(*req) || !req->requestId || !req->sceneGeneration ||
                !req->projectPath || !std::filesystem::path(req->projectPath).is_absolute() || req->reserved) return MMS_E_ARGUMENT;
            wchar_t marker[MAX_PATH]{};
            if (p->id.back() == 'b' && GetEnvironmentVariableW(L"MMS_SYNC_DENY_MARKER",marker,MAX_PATH) &&
                GetFileAttributesW(marker) != INVALID_FILE_ATTRIBUTES) return MMS_E_FAILED;
            p->capturedValue = int(req->requestId * 10 + (p->id.back() == 'b' ? 2 : 1));
            *bytes = {&p->capturedValue,sizeof(int)}; *schema = 1; *lease = 2;
            const auto line = "CAPTURE\t" + p->id + "\t" + std::to_string(req->requestId) + "\t" +
                std::to_string(req->kind) + "\t" + std::filesystem::path(req->projectPath).u8string() + "\t" +
                std::to_string(GetCurrentThreadId());
            Log(p,line.c_str());
            return MMS_OK;
        };
        ext.finished = [](void* ctx,const MmsProjectSaveRequestV1* req,MmsResult result) {
            auto* p = static_cast<Plugin*>(ctx);
            MmsBytes bytes{};
            uint32_t schema{};
            MmsHandle lease{};
            int lastSaved = 0;
            auto status = p->storage.readSaved(p->storage.context, &bytes, &schema, &lease);
            if (status == MMS_OK) {
                if (bytes.bytes == sizeof(lastSaved) && schema == 1 && bytes.data)
                    std::memcpy(&lastSaved, bytes.data, sizeof(lastSaved));
                else status = MMS_E_ARGUMENT;
                p->storage.releaseSaved(p->storage.context, lease);
            }
            const auto baseline = "BASELINE\t" + p->id + "\t" + std::to_string(req->requestId) + "\t" +
                std::to_string(req->sceneGeneration) + "\t" + std::to_string(status) + "\t" + std::to_string(lastSaved);
            Log(p, baseline.c_str());
            const auto line = "FINISH\t" + p->id + "\t" + std::to_string(req->requestId) + "\t" +
                std::to_string(req->kind) + "\t" + std::filesystem::path(req->projectPath).u8string() + "\t" +
                std::to_string(GetCurrentThreadId()) + "\t" + std::to_string(result);
            Log(p,line.c_str());
        };
        return p->host.registerProvider(p->host.context,S("mms.serializer"),{p->id.data(),p->id.size()},&ext,sizeof(ext),&p->serializer);
    }
    return p->host.registerProvider(p->host.context,S("mms.serializer"),{p->id.data(),p->id.size()},&s,sizeof(s),&p->serializer);
}
static bool CheckLayoutNegotiation(const MmsHostV1& host) {
    const auto name = S("mms.ui.layout");
    alignas(MmsUiLayoutApiV1_1) unsigned char buffer[sizeof(MmsUiLayoutApiV1_1)];
    unsigned char original[sizeof(buffer)];
    std::memset(original, 0x5a, sizeof(original));
    std::memcpy(buffer, original, sizeof(buffer));
    const auto rejected = [&](uint32_t major, uint32_t minor, uint32_t bytes, MmsResult expected) {
        return host.queryService(host.context, name, major, minor, bytes, buffer) == expected &&
            std::memcmp(buffer, original, sizeof(buffer)) == 0;
    };
    if (!rejected(2, 1, sizeof(buffer), MMS_E_VERSION) ||
        !rejected(1, 2, sizeof(buffer), MMS_E_VERSION) ||
        !rejected(1, 0, sizeof(MmsUiLayoutApiV1) - 1, MMS_E_ARGUMENT) ||
        !rejected(1, 1, sizeof(MmsUiLayoutApiV1), MMS_E_ARGUMENT) ||
        !rejected(1, 1, sizeof(MmsUiLayoutApiV1_1) - 1, MMS_E_ARGUMENT)) return false;

    MmsUiLayoutApiV1 base{};
    if (host.queryService(host.context, name, 1, 0, sizeof(buffer), buffer) != MMS_OK ||
        std::memcmp(buffer + sizeof(base), original + sizeof(base), sizeof(buffer) - sizeof(base))) return false;
    std::memcpy(&base, buffer, sizeof(base));
    if (base.h.size != 48 || base.h.major != 1 || base.h.minor != 0 ||
        !base.context || !base.setDefaultHints || !base.stageHints || !base.acquireSnapshot || !base.releaseSnapshot) return false;

    MmsUiLayoutApiV1_1 history{};
    if (host.queryService(host.context, name, 1, 1, sizeof(history), &history) != MMS_OK ||
        history.h.size != 72 || history.h.major != 1 || history.h.minor != 1 ||
        history.context != base.context || history.setDefaultHints != base.setDefaultHints ||
        history.stageHints != base.stageHints || history.acquireSnapshot != base.acquireSnapshot ||
        history.releaseSnapshot != base.releaseSnapshot || !history.queryHistory || !history.undo || !history.redo) return false;

    MmsUiLayoutHistoryInfoV1 info{};
    info.h = H<MmsUiLayoutHistoryInfoV1>();
    return history.queryHistory(history.context, &info) == MMS_OK &&
        info.h.size == 40 && info.h.major == 1 && info.h.minor == 0;
}
static MmsResult MMS_CALL Create(const MmsHostV1* host, const MmsCreateInfoV1* info, void** out) {
    *out = nullptr; auto* p = new Plugin{*host}; p->id.assign(info->pluginId.data, size_t(info->pluginId.bytes));
    auto r = host->queryService(host->context, S("mms.ui"), 1, 0, sizeof(p->ui), &p->ui); if (r) { delete p; return r; }
    unsigned char buffer[256], original[256]; std::memset(buffer, 0x5a, sizeof(buffer)); std::memcpy(original, buffer, sizeof(buffer));
    if (host->queryService(host->context, S("mms.ui"), 2, 0, sizeof(buffer), buffer) != MMS_E_VERSION || std::memcmp(buffer, original, sizeof(buffer))) { delete p; return MMS_E_FAILED; }
    if (host->queryService(host->context, S("mms.ui"), 1, 1, sizeof(buffer), buffer) != MMS_E_VERSION || std::memcmp(buffer, original, sizeof(buffer))) { delete p; return MMS_E_FAILED; }
    if (host->queryService(host->context, S("mms.ui"), 1, 0, 8, buffer) != MMS_E_ARGUMENT || std::memcmp(buffer, original, sizeof(buffer))) { delete p; return MMS_E_FAILED; }
    if (host->queryService(host->context, S("mms.test.unavailable"), 1, 0, sizeof(buffer), buffer) != MMS_E_NOT_FOUND || std::memcmp(buffer, original, sizeof(buffer))) { delete p; return MMS_E_FAILED; }
    if (host->queryService(host->context, S("mms.ui"), 1, 0, sizeof(buffer), buffer) != MMS_OK || std::memcmp(buffer + sizeof(MmsUiApiV1), original + sizeof(MmsUiApiV1), sizeof(buffer) - sizeof(MmsUiApiV1))) { delete p; return MMS_E_FAILED; }
    Log(p, CheckLayoutNegotiation(*host) ? "LAYOUT_HISTORY_PASS" : "LAYOUT_HISTORY_MISSING");
    Log(p, "NEGOTIATION_PASS");
    if (p->id.find("gui-refresh") != std::string::npos) {
        r = mms::sdk::RefreshServices::Query(*host, p->refresh);
        if (r) { delete p; return r; }
        MmsUiRefreshCapabilitiesV1 capabilities{}; capabilities.h = H<MmsUiRefreshCapabilitiesV1>();
        r = p->refresh.Capabilities(capabilities);
        // This fixture consumes SELF. Additive scopes negotiated by another
        // consumer must not make its existing SELF capability disappear.
        if (r || !(capabilities.supportedKinds & MMS_UI_REFRESH_REPAINT) ||
            !(capabilities.supportedScopes & MMS_UI_REFRESH_SELF)) {
            const auto detail = std::string("REFRESH_SERVICE_FAILED result=") + std::to_string(r) +
                " kinds=" + std::to_string(capabilities.supportedKinds) + " scopes=" + std::to_string(capabilities.supportedScopes);
            Log(p, detail.c_str()); delete p; return r ? r : MMS_E_FAILED;
        }
        if (host->queryService(host->context, S("mms.edit"), 1, 0, sizeof(buffer), buffer) != MMS_E_NOT_FOUND) { delete p; return MMS_E_FAILED; }
        Log(p, "REFRESH_SERVICE_PASS");
    }
    if (p->id.find("failcreate") != std::string::npos) {
        auto* task = new Task{p, 0, true}; r = host->enqueueUi(host->context, Run, Cancel, task, &task->handle);
        if (r) { delete task; delete p; return r; }
        Log(p, "CREATE_TASK_ACCEPTED"); return MMS_E_FAILED;
    }
    *out = p; return MMS_OK;
}
static MmsResult MMS_CALL Start(void* context) {
    auto* p = static_cast<Plugin*>(context); MmsCommandDescV1 command{}; command.info.h = H<MmsCommandDescV1>();
    if (p->id == "org.example.sync-storage-a" && GetEnvironmentVariableW(L"MMS_TEST_ISOLATED_DIALOG", nullptr, 0)
        && !RunIsolatedDialogProbe(p)) return MMS_E_FAILED;
    const auto id = p->id + ".command"; command.info.id = {id.data(), id.size()}; command.info.ownerPlugin = {p->id.data(), p->id.size()}; command.info.label = S("Lifecycle test");
    command.context = p; command.getState = State; command.invoke = Invoke;
    auto r = p->ui.registerCommand(p->ui.context, &command, &p->command); if (r) return r;
    r = InitRender(p); if (r) return r;
    if(p->id.find("storage")!=std::string::npos){r=RegisterSerializer(p);if(r)return r;}
    if(p->id.find("storagelease")!=std::string::npos) {
        r=p->host.queryService(p->host.context,S("mms.storage"),1,0,sizeof(p->storage),&p->storage);if(r)return r;
        uint32_t schema=0;r=p->storage.readSaved(p->storage.context,&p->savedBytes,&schema,&p->savedLease);
        if(r || schema!=1 || p->savedBytes.bytes!=sizeof(int)) return r?r:MMS_E_FAILED;
        storageProbe=p;Log(p,"STORAGE_LEASE_ACQUIRED");
    }
    if(p->id.find("scenelease")!=std::string::npos) {r=ReadScene(p,true);if(r)return r;}
    if (p->id.find("failstart") != std::string::npos) return MMS_E_FAILED;
    if (p->id.find("gui") != std::string::npos) {
        MmsUiElementV1 e{}; e.h = H<MmsUiElementV1>(); const auto itemId = p->id + ".menu";
        e.id = {itemId.data(), itemId.size()}; e.ownerPlugin = command.info.ownerPlugin; e.label = S("ABI GUI probe");
        e.parentId = S("mms.menu.plugins"); e.commandId = command.info.id; e.kind = MMS_UI_MENU_ITEM;
        e.capabilities = MMS_UI_HIDE | MMS_UI_MOVE; r = p->ui.registerElement(p->ui.context, &e, &p->menu); if (r) return r;
        const auto buttonId = p->id + ".button"; e.id = {buttonId.data(), buttonId.size()}; e.parentId = S("mms.toolbar.main.extensions"); e.kind = MMS_UI_BUTTON;
        if (p->id.find("reserved") != std::string::npos) e.capabilities |= MMS_UI_LAYOUT;
        r = p->ui.registerElement(p->ui.context, &e, &p->button); if (r) return r; Log(p, "GUI_REGISTERED");
        if (p->id.find("reserved") != std::string::npos) {
            MmsUiLayoutApiV1 layout{};
            r = p->host.queryService(p->host.context, S("mms.ui.layout"), 1, 0, sizeof(layout), &layout); if (r) return r;
            MmsUiLayoutHintsV1 hints{}; hints.h = H<MmsUiLayoutHintsV1>(); hints.flags = MMS_HINT_PRESERVE_HIDDEN_SLOT;
            hints.preferred[0] = 100; hints.preferred[1] = 24;
            r = layout.setDefaultHints(layout.context, {buttonId.data(), buttonId.size()}, &hints); if (r) return r;
        }
        if (PropertiesMode(p)) {
            MmsUiLayoutApiV1 layout{};
            r = p->host.queryService(p->host.context, S("mms.ui.layout"), 1, 0, sizeof(layout), &layout); if (r) return r;
            const auto groupId = p->id + ".properties";
            MmsUiElementV1 group{}; group.h = H<MmsUiElementV1>();
            group.id = {groupId.data(), groupId.size()}; group.ownerPlugin = command.info.ownerPlugin;
            group.label = S("Property commands"); group.parentId = S("mms.properties.main.extensions");
            group.kind = MMS_UI_GROUP; group.capabilities = MMS_UI_CONTAINER | MMS_UI_LAYOUT | MMS_UI_MOVE | MMS_UI_HIDE;
            r = p->ui.registerElement(p->ui.context, &group, &p->propertyGroup); if (r) return r;
            MmsUiLayoutHintsV1 wrap{}; wrap.h = H<MmsUiLayoutHintsV1>(); wrap.flow = MMS_FLOW_WRAP;
            wrap.grow[0] = wrap.shrink[0] = 1;
            r = layout.setDefaultHints(layout.context, group.id, &wrap); if (r) return r;
            for (size_t index = 0; index < p->propertyButtons.size(); ++index) {
                const auto itemId = p->id + ".property-button-" + std::to_string(index);
                const auto label = std::string("Property command ") + std::to_string(index + 1);
                MmsUiElementV1 item{}; item.h = H<MmsUiElementV1>(); item.id = {itemId.data(), itemId.size()};
                item.ownerPlugin = command.info.ownerPlugin; item.parentId = group.id;
                item.label = {label.data(), label.size()}; item.commandId = command.info.id;
                item.kind = MMS_UI_BUTTON; item.capabilities = MMS_UI_LAYOUT | MMS_UI_MOVE | MMS_UI_HIDE;
                r = p->ui.registerElement(p->ui.context, &item, &p->propertyButtons[index]); if (r) return r;
                MmsUiLayoutHintsV1 hints{}; hints.h = H<MmsUiLayoutHintsV1>();
                hints.minimum[0] = hints.preferred[0] = hints.maximum[0] = 180;
                hints.minimum[1] = hints.preferred[1] = hints.maximum[1] = 28;
                hints.order = int32_t(index);
                r = layout.setDefaultHints(layout.context, item.id, &hints); if (r) return r;
            }
            Log(p, "PROPERTIES_REGISTERED");
        }
    }
    if (p->id.find("queue") != std::string::npos) {
        auto* run = new Task{p}; auto* cancel = new Task{p};
        std::thread worker([&] {
            r = p->host.enqueueUi(p->host.context, Run, Cancel, run, &run->handle);
            if (!r) r = p->host.enqueueUi(p->host.context, Run, Cancel, cancel, &cancel->handle);
            if (!r) r = p->host.cancelUi(p->host.context, cancel->handle);
        }); worker.join(); if (r) return r;
    }
    if (p->id.find("panel") != std::string::npos) {
        r = p->host.queryService(p->host.context, S("mms.ui.surface"), 1, 0, sizeof(p->surface), &p->surface); if (r) return r;
        const auto factory = p->id + ".factory", panel = p->id + ".panel", panel2 = p->id + ".panel2";
        MmsUiSurfaceDescV1 d{}; d.h = H<MmsUiSurfaceDescV1>(); d.id = {factory.data(), factory.size()}; d.context = p; d.flags = MMS_SURFACE_MULTIPLE_VIEWS;
        d.minimumWidth = 200; d.minimumHeight = 48; d.preferredWidth = 320; d.preferredHeight = 100;
        d.createView = CreatePanel; d.resizeView = ResizePanel; d.showView = ShowPanel; d.focusView = FocusPanel; d.destroyView = DestroyPanel;
        r = p->surface.registerSurface(p->surface.context, &d, &p->factory); if (r) return r;
        MmsUiElementV1 e{}; e.h = H<MmsUiElementV1>(); e.id = {panel.data(), panel.size()}; e.ownerPlugin = {p->id.data(), p->id.size()}; e.label = S("自定义面板一");
        e.parentId = S("mms.workspace.tabs.extensions"); e.surfaceId = d.id; e.kind = MMS_UI_PANEL; e.capabilities = MMS_UI_MOVE | MMS_UI_HIDE | MMS_UI_RESIZE;
        r = p->ui.registerElement(p->ui.context, &e, &p->panel); if (r) return r;
        e.id = {panel2.data(), panel2.size()}; e.label = S("自定义面板二");
        r = p->ui.registerElement(p->ui.context, &e, &p->panel2); if (r) return r;
        Log(p, "PANELS_REGISTERED");
    }
    if (p->id.find("gui-refresh") != std::string::npos) refreshProbe = p;
    lifecycleProbe = p;
    return MMS_OK;
}
static void MMS_CALL Event(void* context, const MmsEventV1* event) {
    auto* p=static_cast<Plugin*>(context);
    if(event->kind==MMS_EVENT_UI_REGISTRY_CHANGED || event->kind==MMS_EVENT_LAYOUT_CHANGED) {
        if(event->payloadVersion!=1 || event->payload.bytes!=sizeof(MmsRevisionEventV1)) {
            Log(p,"REVISION_PAYLOAD_FAIL");return;
        }
        const auto revision=static_cast<const MmsRevisionEventV1*>(event->payload.data)->revision;
        if(!revision) {Log(p,"REVISION_ZERO_FAIL");return;}
        Log(p,event->kind==MMS_EVENT_UI_REGISTRY_CHANGED?"EVENT_UI_REGISTRY":"EVENT_LAYOUT");
        return;
    }
    if(event->kind==MMS_EVENT_PROJECT_CLOSED) {
        if(event->payloadVersion!=1 || event->payload.bytes!=sizeof(MmsProjectEventV1)) {
            Log(p,"PROJECT_CLOSED_PAYLOAD_FAIL");return;
        }
        Log(p,"EVENT_PROJECT_CLOSED");
        // The host builds this payload only when it dispatches the queued event,
        // so reading the path here proves the deferred string outlived the queue.
        // The ABI path is UTF-8; append its bytes verbatim to keep the text exact.
        const auto& project=*static_cast<const MmsProjectEventV1*>(event->payload.data);
        std::string marker="EVENT_PROJECT_CLOSED_PATH data=";
        marker+=project.path.data?"non-null":"null";
        marker+=" bytes="+std::to_string(project.path.bytes)+" text=";
        if(project.path.data)marker.append(project.path.data,size_t(project.path.bytes));
        Log(p,marker.c_str());
        // The identity captured before the host cleared the project is the only
        // externally visible proof that close consumed the current identity.
        char identity[128]{};
        std::snprintf(identity,sizeof(identity),"EVENT_PROJECT_CLOSED_ID nonzero=%u lo=%016llx hi=%016llx",
            (project.projectId.lo||project.projectId.hi)?1u:0u,
            static_cast<unsigned long long>(project.projectId.lo),static_cast<unsigned long long>(project.projectId.hi));
        Log(p,identity);return;
    }
    if(event->kind==MMS_EVENT_SCENE_RESET) { Log(p,"EVENT_SCENE_RESET");return; }
    if(event->kind==MMS_EVENT_COMMAND_STATE_CHANGED) {
        if(event->payloadVersion!=1 || event->payload.bytes!=sizeof(MmsRevisionEventV1)) {
            Log(p,"COMMAND_STATE_PAYLOAD_FAIL");return;
        }
        const auto revision=static_cast<const MmsRevisionEventV1*>(event->payload.data)->revision;
        if(!revision){Log(p,"COMMAND_STATE_REVISION_FAIL");return;}
        Log(p,"EVENT_COMMAND_STATE");return;
    }
    if(event->kind==MMS_EVENT_PROPERTY_CHANGED) {
        if(event->payloadVersion!=1 || event->payload.bytes!=sizeof(MmsPropertyEventV1)) {
            Log(p,"PROPERTY_PAYLOAD_FAIL");return;
        }
        const auto* payload=static_cast<const MmsPropertyEventV1*>(event->payload.data);
        if(!payload->propertyId.data || !payload->propertyId.bytes || !payload->revision) {
            Log(p,"PROPERTY_VALUE_FAIL");return;
        }
        Log(p,"EVENT_PROPERTY_CHANGED");return;
    }
    if(event->kind==MMS_EVENT_OBJECT_REMOVED) {
        if((!event->object.id.lo && !event->object.id.hi) || !event->object.generation) {
            Log(p,"OBJECT_REMOVED_PAYLOAD_FAIL");return;
        }
        Log(p,"EVENT_OBJECT_REMOVED");return;
    }
    if(event->kind==MMS_EVENT_LANGUAGE_CHANGED || event->kind==MMS_EVENT_DPI_CHANGED) {
        if(event->payloadVersion!=1 || event->payload.bytes!=sizeof(MmsCodeEventV1)) {
            Log(p,"CODE_PAYLOAD_FAIL");return;
        }
        const auto value=static_cast<const MmsCodeEventV1*>(event->payload.data)->value;
        if(event->kind==MMS_EVENT_LANGUAGE_CHANGED) {
            if(value>2){Log(p,"LANGUAGE_VALUE_FAIL");return;}
            Log(p,"EVENT_LANGUAGE");
            if (renderReentryHook) {
                const std::array<uint64_t, 3> before{{renderProbeCounts[0], renderProbeCounts[1], renderProbeCounts[2]}};
                MmsRenderInfoV1 beforeInfo{}, afterInfo{};
                const auto beforeResult = p->render.query(p->render.context, &beforeInfo);
                Log(p, "RENDER_REENTRY_BEGIN");
                renderReentryHook(renderReentryContext);
                Log(p, "RENDER_REENTRY_END");
                const auto afterResult = p->render.query(p->render.context, &afterInfo);
                const bool unchanged = beforeResult == MMS_OK && afterResult == MMS_OK &&
                    beforeInfo.frameIndex == afterInfo.frameIndex &&
                    before[0] == renderProbeCounts[0] && before[1] == renderProbeCounts[1] && before[2] == renderProbeCounts[2];
                Log(p, unchanged ? "RENDER_REENTRY_PASS" : "RENDER_REENTRY_FAIL");
            }
        } else {
            if(!value){Log(p,"DPI_VALUE_FAIL");return;}
            Log(p,"EVENT_DPI");
        }
        return;
    }
    if(event->kind==MMS_EVENT_DEVICE_LOST || event->kind==MMS_EVENT_DEVICE_RESTORED) {
        if (deviceEventHook && deviceEventHook(deviceEventContext, event)) return;
        if(event->payloadVersion!=1 || event->payload.bytes!=sizeof(MmsDeviceEventV1)) {
            Log(p,"DEVICE_PAYLOAD_FAIL");return;
        }
        const auto generation=static_cast<const MmsDeviceEventV1*>(event->payload.data)->deviceGeneration;
        if(!generation){Log(p,"DEVICE_GENERATION_FAIL");return;}
        if(event->kind==MMS_EVENT_DEVICE_LOST) {
            Log(p,"EVENT_DEVICE_LOST");
            RenderInfo(p,"RENDER_LOST_QUERY");
        } else {
            Log(p,"EVENT_DEVICE_RESTORED");
            RenderInfo(p,"RENDER_RESTORED_QUERY");
            AcquireRenderLease(p);
        }
        return;
    }
    if(event->kind==MMS_EVENT_UI_CLOSING)Log(p,"UI_CLOSING");
    if(event->kind==MMS_EVENT_UI_CLOSING && p->id.find("gui-layout")!=std::string::npos) {
        wchar_t enabled[8]{};
        if(GetEnvironmentVariableW(L"MMS_UI_LAYOUT_ON_CLOSE",enabled,8) && HideLayout(p)!=MMS_OK)Log(p,"LAYOUT_CLOSE_FAILED");
    }
    if(p->serializer && (event->kind==MMS_EVENT_PROJECT_OPENED || event->kind==MMS_EVENT_PROJECT_SAVED)){
        if(event->payloadVersion!=1 || event->payload.bytes!=sizeof(MmsProjectEventV1)){Log(p,"PROJECT_PAYLOAD_FAIL");return;}
        auto& project=*static_cast<const MmsProjectEventV1*>(event->payload.data);
        if(!(project.projectId.lo||project.projectId.hi) || !project.path.bytes){Log(p,"PROJECT_PAYLOAD_FAIL");return;}
        MmsStorageApiV1 api{};MmsBytes bytes{};uint32_t schema=0;MmsHandle lease=0;
        if(p->host.queryService(p->host.context,S("mms.storage"),1,0,sizeof(api),&api) || api.readSaved(api.context,&bytes,&schema,&lease)){Log(p,"SAVED_READ_FAIL");return;}
        const auto expected = p->id.find("sync-storage") != std::string::npos && event->kind == MMS_EVENT_PROJECT_SAVED ?
            p->capturedValue : p->projectValue;
        const bool same=schema==1 && bytes.bytes==sizeof(int) && !std::memcmp(bytes.data,&expected,sizeof(int));
        api.releaseSaved(api.context,lease);
        Log(p,same?(event->kind==MMS_EVENT_PROJECT_OPENED?"PROJECT_OPENED_PASS":"PROJECT_SAVED_PASS"):"SAVED_BYTES_FAIL");
        if(ReadScene(p,false))Log(p,"PROJECT_SCENE_FAIL");
    }
}
static MmsResult MMS_CALL Stop(void* context) {
    auto* p = static_cast<Plugin*>(context); ++p->stops;
    if (p->refreshTicket) {
        // Deliberately return success. The host's outstanding-ticket guard,
        // rather than a plugin BUSY result, must retain this module/context.
        Log(p, "STOP_REFRESH_TICKET_RETAINED"); return MMS_OK;
    }
    if (p->snapshot && p->stops==1) { Log(p,"STOP_SCENE_BUSY"); return MMS_E_BUSY; }
    if (p->savedLease && p->id.find("storagelease-busy")!=std::string::npos) {
        if (p->stops==1) { Log(p,"STOP_STORAGE_BUSY");return MMS_E_BUSY; }
        p->storage.releaseSaved(p->storage.context,p->savedLease);p->savedLease=0;Log(p,"STOP_STORAGE_RELEASED");
    }
    if (p->savedLease && p->id.find("storagelease-hold")!=std::string::npos) {
        Log(p,"STOP_STORAGE_RETAINED");return MMS_OK;
    }
    if(p->snapshot && p->stops>1) {
        std::thread worker([&] {MmsSpan objects{};
            if(p->scene.objects(p->scene.context,p->snapshot,&objects)==MMS_OK)Log(p,"STOP_SCENE_READ_PASS");
            p->scene.release(p->scene.context,p->snapshot);p->snapshot=0;
        });worker.join();
    }
    if ((p->id == "org.example.busy" || p->id == "org.example.render-busy") && p->stops < 3) { Log(p, "STOP_BUSY"); return MMS_E_BUSY; }
    if(p->serializer){auto r=p->host.unregisterProvider(p->host.context,p->serializer);if(r)return r;p->serializer=0;}
    if (PropertiesMode(p)) {
        for (auto& item : p->propertyButtons) if (item) { auto r = p->ui.unregisterItem(p->ui.context, item); if (r) return r; item = 0; }
        if (p->propertyGroup) { auto r = p->ui.unregisterItem(p->ui.context, p->propertyGroup); if (r) return r; p->propertyGroup = 0; }
        Log(p, "PROPERTIES_UNREGISTERED");
    }
    for (auto* item : {&p->panel, &p->panel2, &p->button, &p->menu}) if (*item) { auto r = p->ui.unregisterItem(p->ui.context, *item); if (r) return r; *item = 0; }
    if (p->factory) { auto r = p->surface.unregisterSurface(p->surface.context, p->factory); if (r) return r; p->factory = 0; }
    if (p->command) { auto r = p->ui.unregisterItem(p->ui.context, p->command); if (r) return r; p->command = 0; }
    Log(p, "STOP_OK"); return MMS_OK;
}
static void MMS_CALL Destroy(void* context) { auto* p = static_cast<Plugin*>(context); Log(p, "DESTROY"); if (refreshProbe == p) refreshProbe = nullptr; if (storageProbe == p) storageProbe = nullptr; if (lifecycleProbe == p) lifecycleProbe = nullptr; if (renderProbeApi.context == p->render.context) renderProbeApi = {}; deviceEventHook = nullptr; deviceEventContext = nullptr; delete p; }
extern "C" __declspec(dllexport) uint32_t MMS_CALL StorageLeaseProbeStops() { return storageProbe ? static_cast<uint32_t>(storageProbe->stops) : 0; }
extern "C" __declspec(dllexport) MmsResult MMS_CALL StorageLeaseProbeRelease() {
    if (!storageProbe || !storageProbe->savedLease) return MMS_E_NOT_READY;
    auto* p=storageProbe;int value=0;std::memcpy(&value,p->savedBytes.data,sizeof(value));
    if (value!=42) return MMS_E_FAILED;
    p->storage.releaseSaved(p->storage.context,p->savedLease);p->savedLease=0;return MMS_OK;
}
// Host-event probe controls. Enabling the serializer here leaves the plugin-id
// storage profile untouched, and arming commitLoad targets only the next reset
// the host drives; both hide the fault behind the same production entries.
extern "C" __declspec(dllexport) MmsResult MMS_CALL MmsTestEnableSerializer() {
    auto* p = lifecycleProbe;
    if (!p) return MMS_E_NOT_READY;
    if (p->serializer) return MMS_OK;
    const auto result = RegisterSerializer(p);
    if (result == MMS_OK) Log(p, "SERIALIZER_PROVIDER_ENABLED");
    return result;
}
extern "C" __declspec(dllexport) void MMS_CALL MmsTestSetSerializerCommitThrow(uint32_t enabled) {
    serializerCommitThrow = enabled != 0;
    if (lifecycleProbe) Log(lifecycleProbe, serializerCommitThrow ? "SERIALIZER_COMMIT_THROW_ARMED" : "SERIALIZER_COMMIT_THROW_DISARMED");
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL RefreshProbeState(MmsUiRefreshStateV1* out) {
    if (!refreshProbe || !refreshProbe->refreshTicket) return MMS_E_NOT_READY;
    if (!out) return MMS_E_ARGUMENT;
    return refreshProbe->refreshTicket.Query(*out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL RefreshProbeRelease() {
    if (!refreshProbe || !refreshProbe->refreshTicket) return MMS_E_NOT_READY;
    return refreshProbe->refreshTicket.Release();
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL RefreshProbeSetState(uint32_t enabled, uint32_t checked, uint32_t visible) {
    auto* p = refreshProbe;
    if (!p || p->refreshTicket) return MMS_E_NOT_READY;
    MmsUiRefreshTargetV1 target{};
    if (const auto result = p->refresh.Target(p->button, target)) return result;
    p->enabled = enabled; p->checked = checked; p->visible = visible;
    MmsResult result = MMS_E_FAILED;
    std::thread worker([&] { result = p->refresh.RefreshState(target, p->refreshTicket, 31); }); worker.join();
    return result;
}
extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t ma, uint32_t mi, uint32_t n, MmsPluginApiV1* out) {
    if (!out || n < sizeof(*out)) return MMS_E_ARGUMENT; if (ma != 1 || mi) return MMS_E_VERSION;
    *out = {H<MmsPluginApiV1>(), Create, Start, Event, Stop, Destroy}; return MMS_OK;
}
