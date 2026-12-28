#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/cache_manager.hpp"
#include "mikumikustudio/cache_storage_policy.hpp"
#include <mms/cache.h>
#include "mikumikustudio/system_settings.hpp"
#include "mikumikustudio/isolated_test_desktop.hpp"
#include "manager.hpp"
#include "timeline_selection_signal.hpp"
#include "legacy_native_client.hpp"
#include "legacy_ui_coord_forward.hpp"
#include "../legacy_adapter/native_scene.hpp"
#include "dx12_postprocess_host.hpp"
#include "../legacy_mmhack/technique_table.hpp"
#include "../render/mme_material_colors.hpp"
#include "../render/recorded_outline.hpp"
#include "../render/mme_effect_clock.hpp"
#include "../render/legacy_mme_assignment_text.hpp"
#include <wrl/client.h>
#include "mikumikustudio/mme_render_startup.hpp"
#include "native_ui.hpp"
#include "shortcut_conflict.hpp"
#include "ui_property_refresh.hpp"
#include "ui_registry.hpp"
#include "project_storage.hpp"
#include "history_runtime.hpp"
#include "native_pose_scope.hpp"
#include "local_pose_host.hpp"
#include "native_display_keys.hpp"
#include "native_viewport_history.hpp"
#include "native_history_commands.hpp"
#include "native_object_commands.hpp"
#include "native_accessory_attachment_edit.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "../app/settings_json.hpp"
#include "offscreen_gdi_bridge.hpp"
#include "physics_simulation.hpp"
#include "ui_input.hpp"
#include "native_display_draft.hpp"
#endif
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/animation_curve_editor.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/display_preview.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/d3d12_native.hpp"
#include "mikumikustudio/image_sequence_export.hpp"
#include "mikumikustudio/recording_state.hpp"
#include "mikumikustudio/d3dx_effect.hpp"
#include "mikumikustudio/d3dx_mesh.hpp"
#include "mikumikustudio/effect_api.hpp"
#include "mikumikustudio/legacy_mme.hpp"
#include "mikumikustudio/legacy_undo_cursor.hpp"
#include "mikumikustudio/native_mesh.hpp"
#include "mikumikustudio/mesh_bake_cache.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/timeline_scroll.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"
#include "../window/timeline_rows.hpp"
#include "../window/curve_publication.hpp"
#include "mikumikustudio/bottom_panel_resize.hpp"
#include "mikumikustudio/viewport_bounds.hpp"
#include "mikumikustudio/system_settings_ui.hpp"
#include "mikumikustudio/progress_dialog.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/error_dialogs.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/ui_message.hpp"
#include "mikumikustudio/ui_language.hpp"
#include "mikumikustudio/text_encoding.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "../window/ui_control_layout.hpp"
#include <ShlObj.h>
#include <d3d9.h>
#include <commctrl.h>
#include <array>
#include <atomic>
#include <cstring>
#include <cwchar>
#include <io.h>
#include <limits>
#include <memory>
#include <optional>
#include <utility>
#include "mikumikustudio/pmm_paths.hpp"
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
#include "../app/viewport_gestures.hpp"
#include "../window/curve_editor_gestures.hpp"
#include "mikumikustudio/viewport_presentation_windows.hpp"
#include "mikumikustudio/model_duplicate.hpp"
#include "../app/timeline_gestures.hpp"
#endif

namespace mikumikustudio { void LayoutViewportPanels(MMDApp*); }

namespace mikumikustudio::plugins {
#if !MMD_ORIGINAL_PROFILE
static bool DispatchUiPointer(MMDApp*, HWND, UINT, WPARAM, LPARAM, bool, HWND) noexcept;
#endif
namespace {
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
// ChildWindowFromPointEx only checks WS_EX_TRANSPARENT. The two DX12
// presentation children use HTTRANSPARENT so they can keep their paint order.
bool EditorGesturePoint(HWND host, POINT point) noexcept {
    HWND child = ChildWindowFromPointEx(host, point, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
    if (!child || child == host) return child == host;
    if (!ClientToScreen(host, &point)) return false;
    using namespace viewport_presentation_windows;
    for (; child; child = GetWindow(child, GW_HWNDNEXT)) {
        RECT bounds{};
        if (!IsWindowVisible(child) || (GetWindowLongPtrW(child, GWL_EXSTYLE) & WS_EX_TRANSPARENT) ||
            !GetWindowRect(child, &bounds) || !PtInRect(&bounds, point)) continue;
        wchar_t name[64]{};
        if (!GetClassNameW(child, name, _countof(name)) ||
            (std::wcscmp(name, kNativeScene) && std::wcscmp(name, kNativeBackground))) {
            runtime_log::Trace("GESTURE hit child=%ls disabled=%d", name, !IsWindowEnabled(child));
            return false;
        }
    }
    return true;
}
#endif
// Shutdown orders callbacks and releases the journal while its registries and
// MMDApp are live. CRT teardown may begin without that host shutdown.
template<class T>
class ShutdownOnlyPtr {
    T* value_ = nullptr;
public:
    constexpr ShutdownOnlyPtr() noexcept = default;
    ShutdownOnlyPtr(const ShutdownOnlyPtr&) = delete;
    ShutdownOnlyPtr& operator=(const ShutdownOnlyPtr&) = delete;
    ShutdownOnlyPtr& operator=(std::unique_ptr<T> next) noexcept {
        delete std::exchange(value_, next.release());
        return *this;
    }
    T* get() const noexcept { return value_; }
    T* operator->() const noexcept { return value_; }
    T& operator*() const noexcept { return *value_; }
    explicit operator bool() const noexcept { return value_ != nullptr; }
    T* release() noexcept { return std::exchange(value_, nullptr); }
    void reset() noexcept { delete release(); }
};

ShutdownOnlyPtr<Manager> manager;
ShutdownOnlyPtr<UiClient> selectors;
ShutdownOnlyPtr<NativeUi> ui;
ShutdownOnlyPtr<SharedHistory> history;

// Camera mode hides the current model but retains the row used by "To model".
// Both values are UI rows. Neither is a model slot or a live object count.
void RegisterSelectors(UiRegistry& registry, MMDApp& app) {
    selectors = std::make_unique<UiClient>(UiClient{&registry, "mms"});
    const auto api = registry.Api(*selectors);
    const auto add = [&](MmsString id, MmsString label, auto read, unsigned maximum = kModelSlotCount) {
        MmsPropertyDescV1 property{};
        property.info.h = Header<MmsPropertyDescV1>();
        property.info.ownerPlugin = Text(selectors->id);
        property.info.id = id;
        property.info.label = label;
        property.info.flags = MMS_PROPERTY_READ_ONLY;
        property.info.valueType = MMS_VALUE_UINT;
        property.info.minimum.type = property.info.maximum.type = MMS_VALUE_UINT;
        property.info.maximum.value.unsignedValue = maximum;
        property.context = &app;
        property.read = read;
        property.releaseValue = [](void*, MmsHandle) {};
        MmsHandle handle = 0;
        if (api.registerProperty(api.context, &property, &handle) != MMS_OK)
            throw std::runtime_error("register selector property");
    };
    static constexpr auto row = [](MMDApp& app, bool active, MmsValue* value, MmsHandle* lease) -> MmsResult {
        if (app.SceneMutationInProgress()) return MMS_E_BUSY;
        const auto index = active && app.CameraMode() ? 0u : app.MainModelComboSelection();
        if (index > kModelSlotCount) return MMS_E_STALE;
        *value = {};
        value->type = MMS_VALUE_UINT;
        value->value.unsignedValue = index;
        *lease = 0;
        return MMS_OK;
    };
    add(Text("mms.property.model.selected"), Text("Active model row"),
        [](void* p, MmsObjectRef, MmsValue* out, MmsHandle* lease) {
            return row(*static_cast<MMDApp*>(p), true, out, lease);
        });
    add(Text("mms.property.model.remembered_row"), Text("Last model row"),
        [](void* p, MmsObjectRef, MmsValue* out, MmsHandle* lease) {
            return row(*static_cast<MMDApp*>(p), false, out, lease);
        });
    add(Text("mms.property.accessory.selected"), Text("Active accessory row"),
        [](void* p, MmsObjectRef, MmsValue* out, MmsHandle* lease) -> MmsResult {
            auto* app = static_cast<MMDApp*>(p);
            if (app->SceneMutationInProgress() || app->sceneRecoveryPending) return MMS_E_BUSY;
#if !MMD_ORIGINAL_PROFILE
            if (NativeObjectOperationActive(app) || NativeObjectUiPending(app)) return MMS_E_BUSY;
#endif
            const auto slot = app->SelectedAccessorySlot();
            const auto* item = slot < 255 ? app->AccessorySlot(slot) : nullptr;
            if (!item) return MMS_E_NOT_READY;
            if (item->order >= 255) return MMS_E_STALE;
            *out = {};
            out->type = MMS_VALUE_UINT;
            out->value.unsignedValue = item->order;
            *lease = 0;
            return MMS_OK;
        }, 254);
}
uint64_t dx9FrameSerial = 0;
MmsDx9ExportContextV1 dx9ExportFrame{};
thread_local bool dx9CarrierCaptureOnly = false;
D3DCOLOR dx9FrameClearColor = D3DCOLOR_XRGB(255, 255, 255);
uint64_t dx9ObjectFrame = UINT64_MAX;
std::vector<MmsDx9SceneObjectV1> dx9Objects;
std::array<uint32_t, kModelSlotCount> dx9ModelObjectIndex;
int dx9AccessoryCount = 0;
std::vector<const void*> dx9ObjectRecords;
std::unordered_map<const void*, uint32_t> dx9ObjectRecordIndex;
std::vector<uint8_t> dx9ObjectVisibility;
std::vector<uint64_t> dx9ObjectIdentities;
uint64_t nextDx9ObjectIdentity = 0;
struct Dx9MmeObject {
    const void* record = nullptr;
    uint64_t identity = 0;
    std::wstring path;
    std::optional<int32_t> vertexCount;
    float modulation[4][4]{{}, {1, 1, 1, 1}, {}, {1, 1, 1, 1}};
};
std::array<Dx9MmeObject, kModelSlotCount + 255> dx9MmeObjects;
uint64_t dx9MmeSceneGeneration = UINT64_MAX;
#if !MMD_ORIGINAL_PROFILE
class HistoryCommandHost final : public EditHost {
    MMDApp& app_;
    SharedHistory& target_;
public:
    HistoryCommandHost(MMDApp& app, SharedHistory& target) : app_(app), target_(target) {}
    void AttachStore(EditStore* store) override { target_.AttachStore(store); }
    void DetachStore(EditStore* store) noexcept override { target_.DetachStore(store); }
    MmsResult Revision(uint64_t& value) override { return target_.Revision(value); }
    MmsResult Enter() override { return target_.Enter(); }
    void Leave() noexcept override { target_.Leave(); }
    MmsResult Reserve(std::shared_ptr<const EditRecord> record, std::unique_ptr<EditPublication>& publication) override {
        if (!BoundNativePoseHistory(&app_))
            return ReserveOrdinaryPluginHistory(app_, target_, std::move(record), publication);
        return target_.Reserve(std::move(record), publication);
    }
    MmsResult History(bool redo) override {
        if (!manager || !manager->CanInvokeEdit()) return MMS_E_BUSY;
        if (!BoundNativePoseHistory(&app_)) {
            if (const auto result = CheckOrdinarySharedTraversal(app_, target_, redo)) return result;
        }
        return RunBoundObjectHistory(app_, target_, redo, true);
    }
    void Poison() noexcept override { target_.Poison(); }
};
// Manager/EditStore must detach before this forwarding host or its target die.
ShutdownOnlyPtr<HistoryCommandHost> historyCommandHost;
ShutdownOnlyPtr<NativePoseTestBinding> migrationBinding;
#endif
ShutdownOnlyPtr<SharedHistory::ResetTransaction> projectHistoryReset;
MMDApp* owner = nullptr;
std::uint64_t runtimeBinding = 0;
int toolbarHeight = 0, propertyAreaHeight = 0, leftAreaWidth = 0, rightAreaWidth = 0;
bool refreshing = false, closing = false, shutdownPreflight = false;
bool historyUiPending = false;
// Accumulated publication masks waiting for the next safe-point UI refresh.
// A successful history with a None mask still updates the history controls, so
// this cursor is separate from historyUiPending. Requests are only ORed here;
// they never mark the project dirty or authorize a history publication.
HistoryEffects pendingEffects = HistoryEffects::None;
// Bumped by every enqueue so consumption can tell whether a new request arrived
// while the previous batch was being applied.
std::uint64_t historyUiGeneration = 0;
PluginProject currentProject, pendingProject;
bool loadingProject = false;
bool replacingHistory = false, historySceneReplaced = false;
HANDLE loadingMain = INVALID_HANDLE_VALUE;
struct ProjectNotification { uint32_t kind; MmsId id; std::string path; };
std::deque<ProjectNotification> projectEvents;
struct BusinessNotification {
    uint32_t kind = 0, version = 0;
    MmsObjectRef object{};
    std::vector<unsigned char> bytes;
};
std::deque<BusinessNotification> businessEvents;
// Probe-only property ids must outlive the deferred delivery payload.
std::deque<std::string> propertyProbeIds;
uint64_t deviceGeneration = 1;
bool deviceLost = false;
constexpr UINT kProjectEvent = WM_APP + 0x6b;
constexpr UINT_PTR kProjectRetry = 0x4d4d536b;
constexpr UINT_PTR kHistoryUiRetry = 0x4d4d536c;
#if !MMD_ORIGINAL_PROFILE
// Independent of the main HWND so a failed shutdown can retain and retry
// cleanup after WM_NCDESTROY. These fields are accessed only by the UI thread.
constexpr UINT kOffscreenCleanup = WM_APP + 0x6d;
constexpr UINT_PTR kOffscreenRetry = 0x4d4d536d;
HWND offscreenCleanupWindow = nullptr;
OffscreenGdiRuntimeCore<16>* offscreenRuntime = nullptr;
bool offscreenRuntimeReady = false, offscreenCleanupPending = false;
bool offscreenShutdownPending = false, offscreenCleanupBusy = false, offscreenWakePosted = false;

bool OffscreenSafePoint() noexcept {
    return !offscreenCleanupBusy && !refreshing &&
        (!closing || !owner) &&
        (!manager || !manager->InCallback()) && (!ui || !ui->Busy()) &&
        (!owner || (!owner->SceneMutationInProgress() && owner->WindowLayoutReady()));
}
void WakeOffscreenCleanup() noexcept {
    offscreenCleanupPending = true;
    if (!offscreenCleanupWindow || !IsWindow(offscreenCleanupWindow)) return;
    // The timer is an independent fallback if posting fails or the posted
    // wake is consumed at an unsafe nested message boundary.
    SetTimer(offscreenCleanupWindow, kOffscreenRetry, 100, nullptr);
    if (!offscreenWakePosted && PostMessageW(offscreenCleanupWindow, kOffscreenCleanup, 0, 0))
        offscreenWakePosted = true;
}
void PumpOffscreenCleanup() noexcept {
    if (!offscreenCleanupPending || !offscreenRuntime || !OffscreenSafePoint()) return;
    offscreenCleanupBusy = true;
    const bool done = offscreenShutdownPending
        ? offscreenRuntime->ShutdownAtSafePoint() : offscreenRuntime->RetryAtSafePoint();
    if (done) {
        offscreenCleanupPending = false;
        if (offscreenCleanupWindow && IsWindow(offscreenCleanupWindow))
            KillTimer(offscreenCleanupWindow, kOffscreenRetry);
        if (offscreenShutdownPending) {
            offscreenShutdownPending = false;
            // An earlier runtime may have been closing while a new main
            // window initialized. Reopen only after every old slot is gone.
            offscreenRuntimeReady = owner && manager && !closing && offscreenRuntime->Start();
        }
    }
    offscreenCleanupBusy = false;
}
LRESULT CALLBACK OffscreenCleanupWndProc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (message == kOffscreenCleanup || (message == WM_TIMER && wp == kOffscreenRetry)) {
        if (message == kOffscreenCleanup) offscreenWakePosted = false;
        PumpOffscreenCleanup();
        return 0;
    }
    if (message == WM_NCDESTROY && offscreenCleanupWindow == window) {
        offscreenCleanupWindow = nullptr; offscreenWakePosted = false;
    }
    return DefWindowProcW(window, message, wp, lp);
}
bool EnsureOffscreenCleanupWindow() noexcept {
    if (offscreenCleanupWindow && IsWindow(offscreenCleanupWindow))
        return GetWindowThreadProcessId(offscreenCleanupWindow, nullptr) == GetCurrentThreadId();
    const auto instance = GetModuleHandleW(nullptr);
    constexpr wchar_t name[] = L"MMS.PluginAbi.OffscreenCleanup.V1";
    WNDCLASSW klass{}; klass.hInstance = instance; klass.lpfnWndProc = OffscreenCleanupWndProc;
    klass.lpszClassName = name;
    if (!RegisterClassW(&klass)) {
        if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        WNDCLASSW existing{};
        if (!GetClassInfoW(instance, name, &existing) || existing.lpfnWndProc != OffscreenCleanupWndProc)
            return false;
    }
    offscreenCleanupWindow = CreateWindowExW(0, name, L"", 0, 0, 0, 0, 0,
        HWND_MESSAGE, nullptr, instance, nullptr);
    return offscreenCleanupWindow != nullptr;
}
#endif
MmsResult PrepareHistoryReset(std::unique_ptr<SharedHistory::ResetTransaction>& out) {
    if (!history) return MMS_OK;
#if !MMD_ORIGINAL_PROFILE
    if (NativeObjectOperationActive(owner) || NativeObjectUiPending(owner)) return MMS_E_BUSY;
    if(owner)CancelViewportCameraGesture(*owner);
#endif
    // ResetAppState is also used to recover a partially read PMM while the
    // native loader owns ScopedSceneMutation. Only this internal boundary may
    // bypass that gate; serializer and plugin callback checks still apply.
    replacingHistory = true;
    const auto result = history->PrepareReset(out);
    replacingHistory = false;
    return result;
}
void QueueProjectEvent(MMDApp* app, uint32_t kind, const wchar_t* path) {
    if (!manager || owner != app) return;
    Boundary([&] {
        MmsId id{}; unsigned char bytes[16]{};
        if(currentProject.projectId.size()==32){
            const auto digit=[](char c){return c<='9'?c-'0':c-'a'+10;};
            for(size_t i=0;i<16;++i)bytes[i]=static_cast<unsigned char>((digit(currentProject.projectId[2*i])<<4)|digit(currentProject.projectId[2*i+1]));
            std::memcpy(&id,bytes,sizeof(id));
        }
        projectEvents.push_back({kind,id,Utf8(path?path:L"")});
        if(!PostMessageW(app->MainWindow(),kProjectEvent,0,0)){projectEvents.pop_back();return MMS_E_FAILED;}
        return MMS_OK;
    });
}
void QueueBusinessEvent(MMDApp* app, uint32_t kind, uint32_t version,
                        const void* bytes, std::size_t size,
                        MmsObjectRef object = {}) {
    if (!manager || owner != app) return;
    Boundary([&] {
        BusinessNotification event{kind, version, object, {}};
        if (bytes && size) {
            const auto* first = static_cast<const unsigned char*>(bytes);
            event.bytes.assign(first, first + size);
        }
        businessEvents.push_back(std::move(event));
        if (!PostMessageW(app->MainWindow(), kProjectEvent, 0, 0)) {
            businessEvents.pop_back();
            return MMS_E_FAILED;
        }
        return MMS_OK;
    });
}
const wchar_t* ProjectClosedPath(MMDApp* app) {
    return app && app->EnvFileName()[0] ? app->EnvFileName() : L"";
}
void NotifyProjectClosedEvent(MMDApp* app) {
    if (!manager || owner != app) return;
    Boundary([&] {
        MmsId id{}; unsigned char bytes[16]{};
        if (currentProject.projectId.size() == 32) {
            const auto digit = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
            for (size_t i = 0; i < 16; ++i)
                bytes[i] = static_cast<unsigned char>((digit(currentProject.projectId[2 * i]) << 4) |
                    digit(currentProject.projectId[2 * i + 1]));
            std::memcpy(&id, bytes, sizeof(id));
        }
        projectEvents.push_back({MMS_EVENT_PROJECT_CLOSED, id, Utf8(ProjectClosedPath(app))});
        if (!PostMessageW(app->MainWindow(), kProjectEvent, 0, 0)) {
            projectEvents.pop_back();
            return MMS_E_FAILED;
        }
        return MMS_OK;
    });
}
void NotifyLanguageChangedEvent(MMDApp* app) {
    if (!manager || owner != app) return;
    if (ui) ui->Refresh();
    MmsCodeEventV1 payload{Header<MmsCodeEventV1>(), app->EnglishUI(), 0};
    QueueBusinessEvent(app, MMS_EVENT_LANGUAGE_CHANGED, 1, &payload, sizeof(payload));
}
bool FlushDeviceLoss(MMDApp* app) {
    if (!manager || owner != app) return true;
    if (closing || manager->InCallback()) return false;
    return manager->Render().FlushDeviceLost();
}
bool DeviceWorkPending() {
    return manager && (manager->Render().DeviceLossPending() || manager->DeviceEventsPending());
}
void WakeDeviceWork(MMDApp* app) {
    if (!manager || owner != app || closing || !DeviceWorkPending()) return;
    if (!PostMessageW(app->MainWindow(), kProjectEvent, 0, 0))
        SetTimer(app->MainWindow(), kProjectRetry, 16, nullptr);
}
bool FlushDeviceWork(MMDApp* app) {
    if (!FlushDeviceLoss(app)) return false;
    return !manager || owner != app || manager->FlushDeviceEvents();
}
void DispatchQueuedProjectEvents() {
    auto remaining = projectEvents.size();
    while (remaining-- && !projectEvents.empty()) {
        auto event = std::move(projectEvents.front());
        projectEvents.pop_front();
        MmsProjectEventV1 payload{Header<MmsProjectEventV1>(), event.id, 0, Text(event.path)};
        manager->Event(event.kind, {&payload, sizeof(payload)}, 1);
    }
}
void NotifyDeviceLostEvent(MMDApp* app) {
    if (!manager || owner != app || closing) return;
    if (!deviceLost) {
        deviceLost = true;
        manager->Render().MarkDeviceLost(deviceGeneration);
        manager->RecordDeviceLost(deviceGeneration);
    }
    FlushDeviceLoss(app);
    WakeDeviceWork(app);
}
void NotifyDeviceRestoredEvent(MMDApp* app) {
    if (!manager || owner != app || closing || !deviceLost || manager->InCallback() ||
        manager->Render().DeviceLossPending()) return;
    ++deviceGeneration;
    manager->Render().DeviceRestored(deviceGeneration);
    deviceLost = false;
    manager->RecordDeviceRestored(deviceGeneration);
    WakeDeviceWork(app);
}
void NotifyObjectRemovedEvent(MMDApp* app, const void* native) {
    if (!manager || owner != app || !native) return;
    MmsObjectRef object{};
    if (!FindSceneObjectIdentity(native, object) || (!object.id.lo && !object.id.hi)) return;
    QueueBusinessEvent(app, MMS_EVENT_OBJECT_REMOVED, 0, nullptr, 0, object);
}
void NotifyObjectDuplicatedEvent(MMDApp* app, const void* sourceNative, const void* copyNative, bool linked, std::int32_t frameOffset) {
    if (!manager || owner != app || !sourceNative || !copyNative) return;
    MmsObjectRef source{}, copy{};
    if (!FindSceneObjectIdentity(sourceNative, source) || (!source.id.lo && !source.id.hi)) return;
    if (!FindSceneObjectIdentity(copyNative, copy) || (!copy.id.lo && !copy.id.hi)) return;
    MmsObjectDuplicatedEventV1 payload{Header<MmsObjectDuplicatedEventV1>(), source, copy, linked ? 1u : 0u, frameOffset};
    QueueBusinessEvent(app, MMS_EVENT_OBJECT_DUPLICATED, 1, &payload, sizeof(payload), copy);
}
void NotifyDpiChangedEvent(MMDApp* app, unsigned dpi) {
    if (!manager || owner != app || !dpi) return;
    MmsCodeEventV1 payload{Header<MmsCodeEventV1>(), dpi, 0};
    QueueBusinessEvent(app, MMS_EVENT_DPI_CHANGED, 1, &payload, sizeof(payload));
}
constexpr UINT kRefresh = WM_APP + 0x6a;
void LogMessage(const std::string& s) {
    runtime_log::Write("PLUGIN_ABI %s", s.c_str());
    runtime_log::Trace("PLUGIN_ABI %s", s.c_str());
}
LRESULT CALLBACK Subclass(HWND hwnd, UINT message, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR) {
    if (message == WM_DPICHANGED) {
        const unsigned dpi = HIWORD(wp);
        if (owner && dpi) NotifyDpiChangedEvent(owner, dpi);
    }
#if !MMD_ORIGINAL_PROFILE
    const bool closeRequest = message == WM_CLOSE || (message == WM_SYSCOMMAND && (wp & 0xfff0) == SC_CLOSE);
    if (closeRequest && owner && owner->MainWindow() == hwnd) {
        if (owner->sceneMainCloseProcessing) return 0;
        if (manager && manager->InCallback()) {
            owner->deferredSceneMainClose = hwnd;
            return 0;
        }
    }
#else
    if (message == WM_CLOSE && ui && ui->DeferClose(wp, lp)) return 0;
    if (message == WM_CLOSE && manager && manager->InCallback()) { PostMessageW(hwnd, WM_CLOSE, wp, lp); return 0; }
#endif
#if !MMD_ORIGINAL_PROFILE
    if (message == WM_CLOSE && ui && ui->DeferClose(wp, lp)) return 0;
#endif
    if (message == kRefresh || (message == WM_TIMER && wp == kHistoryUiRetry)) {
        KillTimer(hwnd, kHistoryUiRetry);
        if (!closing && owner) {
            Refresh(owner);
            // A modal plugin callback may consume the wake before it returns.
            // Retry at a safe boundary without spinning its message loop.
            if (historyUiPending) SetTimer(hwnd, kHistoryUiRetry, 16, nullptr);
        }
        return 0;
    }
    if (message == kProjectEvent || (message == WM_TIMER && wp == kProjectRetry)) {
        KillTimer(hwnd,kProjectRetry);
        if(manager && !closing && !manager->InCallback() && owner && owner->WindowLayoutReady() && !owner->SceneMutationInProgress() && FlushDeviceWork(owner)) {
            DispatchQueuedProjectEvents();
            auto remaining=businessEvents.size();
            while(remaining-- && !businessEvents.empty()) {
                if (!FlushDeviceWork(owner)) break;
                auto event=std::move(businessEvents.front());businessEvents.pop_front();
                manager->Event(event.kind,
                    {event.bytes.empty()?nullptr:static_cast<void*>(event.bytes.data()),event.bytes.size()},
                    event.version, event.object);
            }
        } else if(owner && !closing && (!projectEvents.empty() || !businessEvents.empty() ||
            DeviceWorkPending()))
            SetTimer(hwnd,kProjectRetry,16,nullptr);
        return 0;
    }
    if (message == WM_NCDESTROY) { RemoveWindowSubclass(hwnd, Subclass, id); Shutdown(); }
    return DefSubclassProc(hwnd, message, wp, lp);
}
}
void PluginNotifyProjectClosed(MMDApp* app) { NotifyProjectClosedEvent(app); }
void PluginNotifyLanguageChanged(MMDApp* app) { NotifyLanguageChangedEvent(app); }
void PluginNotifyDeviceLost(MMDApp* app) { NotifyDeviceLostEvent(app); }
void PluginNotifyDeviceRestored(MMDApp* app) { NotifyDeviceRestoredEvent(app); }
bool PluginPrepareDeviceReset(MMDApp* app) {
    NotifyDeviceLostEvent(app);
    return FlushDeviceLoss(app);
}
void PluginNotifyObjectRemoved(MMDApp* app, const void* native) { NotifyObjectRemovedEvent(app, native); }
void PluginNotifyObjectDuplicated(MMDApp* app, const void* sourceNative, const void* copyNative, bool linked, std::int32_t frameOffset) {
    NotifyObjectDuplicatedEvent(app, sourceNative, copyNative, linked, frameOffset);
}
void PluginNotifyRetainedObjectRemoval(MMDApp* app, const MmsObjectRef& object) {
    if (object.id.lo || object.id.hi)
        QueueBusinessEvent(app, MMS_EVENT_OBJECT_REMOVED, 0, nullptr, 0, object);
}
void PluginNotifyDpiChanged(MMDApp* app, unsigned dpi) { NotifyDpiChangedEvent(app, dpi); }
#if !MMD_ORIGINAL_PROFILE
void NotifyTimelineSelectionChanged(MMDApp* app) noexcept {
    InvalidateTimelineSnapshot(app);
    if (manager && owner == app && !closing) manager->NotifyTimelineSelection();
}
void NotifyModelSelectionChanged(MMDApp* app) noexcept {
    InvalidateTimelineSnapshot(app);
    if (manager && owner == app && !closing) manager->NotifyModelSelection();
}
void NotifyRowSelectionChanged(MMDApp* app) noexcept {
    InvalidateTimelineSnapshot(app);
    if (manager && owner == app && !closing) manager->NotifyRowSelection();
}
#endif
void PluginFrameBegin(MMDApp* app) {
    if (!manager || !app || owner != app || manager->InCallback()) return;
    // An independent frame boundary retries pending property events even when
    // both the posted wake and dispatcher timer could not be installed.
    if (!closing && !refreshing && (!ui || !ui->Busy()) &&
        app->WindowLayoutReady() && !app->SceneMutationInProgress()) {
        (void)manager->FlushPropertyNotifications();
        manager->RetryTimelineSelectionWake();
    }
#if !MMD_ORIGINAL_PROFILE
    PumpOffscreenCleanup();
#endif
    if (!FlushDeviceWork(app)) { WakeDeviceWork(app); return; }
    // The message pump can yield to rendering before the posted project wake.
    // Let renderers see the committed project before they bind its first frame.
    if (!projectEvents.empty() && !closing && !refreshing && (!ui || !ui->Busy()) &&
        app->WindowLayoutReady() && !app->SceneMutationInProgress()) {
        DispatchQueuedProjectEvents();
    }
    manager->Render().FrameBegin();
}
bool PluginDrawPaused(MMDApp* app) noexcept {
    return manager && app && owner == app && manager->Render().DrawPaused();
}

void SetDx9FrameClearColor(D3DCOLOR color) noexcept { dx9FrameClearColor = color; }

static bool NativeDx9EffectsEnabled(MMDApp* app, IDirect3DDevice9* device) {
    return Dx9ViewportFallbackActive() && manager && app && app == owner && !closing && !deviceLost &&
        app->Renderer() && device == app->Renderer()->device && !app->SceneMutationInProgress() &&
        (!LegacyMmeLoaded() || LegacyMmeEffectsDisabled(app));
}

bool RecordDx9Clear(MMDApp* app, IDirect3DDevice9* device, DWORD count, const D3DRECT* rectangles,
                    DWORD flags, D3DCOLOR color, float depth, DWORD stencil, bool sceneTarget) noexcept {
    if (!NativeDx9EffectsEnabled(app, device)) return false;
    const MmsDx9ClearV1 clear{Header<MmsDx9ClearV1>(), device, rectangles, count, flags, color, depth,
        stencil, sceneTarget && (flags & D3DCLEAR_TARGET)};
    return manager->RecordDx9Clear(clear);
}

HRESULT ClearDx9Offscreen(MMDApp* app, IDirect3DDevice9* device, DWORD count, const D3DRECT* rectangles,
                          DWORD flags, D3DCOLOR color, float depth, DWORD stencil) noexcept {
    if (RecordDx9Clear(app, device, count, rectangles, flags, color, depth, stencil, false)) return S_OK;
    return device->Clear(count, rectangles, flags, color, depth, stencil);
}

static void CollectDx9FrameObjects(MMDApp& app) {
    if (dx9ObjectFrame == dx9FrameSerial) return;
    if (dx9MmeSceneGeneration != app.SceneGeneration()) {
        dx9MmeObjects = {};
        dx9MmeSceneGeneration = app.SceneGeneration();
    }
    dx9Objects.clear();
    dx9ObjectRecords.clear();
    dx9ObjectRecordIndex.clear();
    dx9ObjectVisibility.clear();
    dx9ObjectIdentities.clear();
    const int split = app.state.accessoryRenderSplitOrder;
    const auto addIdentity = [](std::size_t index, const void* record, const wchar_t* path) {
        auto& cached = dx9MmeObjects[index];
        if (cached.record != record || (record && cached.path != path)) {
            cached = {};
            cached.record = record;
            if (record) {
                cached.path = path;
                cached.identity = ++nextDx9ObjectIdentity;
            }
        }
        if (record) dx9ObjectIdentities.push_back(cached.identity);
    };
    dx9ModelObjectIndex.fill(UINT32_MAX);
    int modelCount = 0;
    for (int slot = 0; slot < kModelSlotCount; ++slot) {
        const auto* raw = app.ModelSlot(slot);
        addIdentity(slot, raw, raw ? mdl::Mdl(raw)->path : nullptr);
        if (!raw) continue;
        const auto& model = *mdl::Mdl(raw);
        dx9ModelObjectIndex[slot] = static_cast<uint32_t>(dx9Objects.size());
        dx9Objects.push_back({model.path, MMS_OBJECT_MODEL, static_cast<uint32_t>(slot),
            model.comboSelIndex + split});
        dx9ObjectRecordIndex.emplace(raw, static_cast<uint32_t>(dx9ObjectRecords.size()));
        dx9ObjectRecords.push_back(raw);
        dx9ObjectVisibility.push_back(display_preview::Visible(model) ? 1 : 0);
        ++modelCount;
    }
    for (int slot = 0; slot < 255; ++slot) {
        const auto* accessory = app.AccessorySlot(slot);
        addIdentity(kModelSlotCount + slot, accessory, accessory ? accessory->sourcePath : nullptr);
        if (!accessory) continue;
        dx9Objects.push_back({accessory->sourcePath, MMS_OBJECT_ACCESSORY, static_cast<uint32_t>(slot),
            accessory->order < split ? accessory->order : accessory->order + modelCount + 1});
        dx9ObjectRecordIndex.emplace(accessory, static_cast<uint32_t>(dx9ObjectRecords.size()));
        dx9ObjectRecords.push_back(accessory);
        dx9ObjectVisibility.push_back(accessory->visible ? 1 : 0);
    }
    dx9AccessoryCount = static_cast<int>(dx9Objects.size()) - modelCount;
    dx9ObjectFrame = dx9FrameSerial;
}

static unsigned char* ReadDx9EffectModel(MMDApp& app, uint32_t index) {
    if (index >= dx9Objects.size() || dx9Objects[index].kind != MMS_OBJECT_MODEL) return nullptr;
    return native_mesh::RenderModel(app.ModelSlot(dx9Objects[index].slot));
}

static mdl::AccessoryRecord* ReadDx9EffectAccessory(MMDApp& app, uint32_t index) {
    if (index >= dx9Objects.size() || dx9Objects[index].kind != MMS_OBJECT_ACCESSORY) return nullptr;
    return native_mesh::RenderAccessory(app.AccessorySlot(dx9Objects[index].slot));
}

static MmsResult MMS_CALL ReadDx9EffectObject(void* context, uint32_t index, MmsDx9EffectObjectV1* out) {
    if (!context || !out || index >= dx9Objects.size()) return MMS_E_ARGUMENT;
    auto& app = *static_cast<MMDApp*>(context);
    MmsDx9EffectObjectV1 result{};
    result.identity = dx9ObjectIdentities[index];
    result.parentObjectIndex = result.parentBone = UINT32_MAX;
    const int split = app.state.accessoryRenderSplitOrder;
    if (auto* raw = ReadDx9EffectModel(app, index)) {
        const auto& model = *mdl::Mdl(raw);
        result.materialCount = model.materialCount;
        result.boneCount = model.boneCount;
        result.morphCount = model.morphCount;
        result.drawOrder = dx9Objects[index].order - split + (std::min)(split, dx9AccessoryCount);
    } else if (const auto* accessory = ReadDx9EffectAccessory(app, index)) {
        result.materialCount = accessory->materialCount;
        result.drawOrder = accessory->order < split ? -static_cast<int>(accessory->order + 1) : dx9Objects[index].order;
        EffectAccessoryWorldMatrix(app, *accessory, &result.accessoryWorld.m[0][0]);
        std::copy_n(accessory->position, 3, result.position);
        std::copy_n(accessory->rotation, 3, result.rotation);
        result.scale = static_cast<float>(accessory->scale * 10.0);
        result.opacity = accessory->opacity;
        if (accessory->parentModel >= 0 && accessory->parentModel < kModelSlotCount && accessory->parentBone >= 0) {
            const auto parentIndex = dx9ModelObjectIndex[accessory->parentModel];
            if (parentIndex != UINT32_MAX) {
                const auto* raw = ReadDx9EffectModel(app, parentIndex);
                if (raw && static_cast<uint32_t>(accessory->parentBone) < mdl::Mdl(raw)->boneCount) {
                    result.parentObjectIndex = parentIndex;
                    result.parentBone = accessory->parentBone;
                }
            }
        }
    } else return MMS_E_NOT_FOUND;
    *out = result;
    return MMS_OK;
}

static MmsResult MMS_CALL ReadDx9EffectMaterial(void* context, uint32_t index, uint32_t subset, D3DMATERIAL9* out) {
    if (!context || !out) return MMS_E_ARGUMENT;
    auto& app = *static_cast<MMDApp*>(context);
    if (auto* raw = ReadDx9EffectModel(app, index)) {
        const auto& model = *mdl::Mdl(raw);
        if (!model.materials || subset >= model.materialCount) return MMS_E_NOT_FOUND;
        std::memcpy(out, &mdl::Materials(raw)[subset], sizeof(*out));
    } else if (const auto* accessory = ReadDx9EffectAccessory(app, index)) {
        if (!accessory->materials || subset >= accessory->materialCount) return MMS_E_NOT_FOUND;
        *out = static_cast<const D3DMATERIAL9*>(accessory->materials)[subset];
    } else return MMS_E_NOT_FOUND;
    return MMS_OK;
}

static MmsResult MMS_CALL ReadDx9EffectBone(void* context, uint32_t index, uint32_t bone, const char** name, D3DMATRIX* world) {
    if (!context || (!name && !world)) return MMS_E_ARGUMENT;
    auto* raw = ReadDx9EffectModel(*static_cast<MMDApp*>(context), index);
    if (!raw || bone >= mdl::Mdl(raw)->boneCount || !mdl::Mdl(raw)->boneTable) return MMS_E_NOT_FOUND;
    const auto& record = mdl::Bones(raw)[bone];
    if (name) *name = record.name;
    if (world) EffectBoneWorldMatrix(display_preview::Bones(raw)[bone], &world->m[0][0]);
    return MMS_OK;
}

static MmsResult MMS_CALL ReadDx9EffectMorph(void* context, uint32_t index, uint32_t morph, const char** name, float* value) {
    if (!context || (!name && !value)) return MMS_E_ARGUMENT;
    auto* raw = ReadDx9EffectModel(*static_cast<MMDApp*>(context), index);
    if (!raw || morph >= mdl::Mdl(raw)->morphCount || !mdl::Mdl(raw)->morphs) return MMS_E_NOT_FOUND;
    const auto& record = mdl::Morphs(raw)[morph];
    if (name) *name = record.name;
    if (value) *value = record.value;
    return MMS_OK;
}

static MmsResult MMS_CALL ReadDx9MaterialName(void* context, uint32_t index, uint32_t subset,
                                             uint32_t english, const wchar_t** name) {
    if (!context || !name || english > 1) return MMS_E_ARGUMENT;
    *name = nullptr;
    try {
        auto& app = *static_cast<MMDApp*>(context);
        if (const auto* accessory = ReadDx9EffectAccessory(app, index)) {
            if (subset >= accessory->materialCount) return MMS_E_NOT_FOUND;
            const auto names = mesh_bake_cache::ImportedMaterialNames(app.AccessorySlot(dx9Objects[index].slot));
            if (!names || subset >= names->size() || (*names)[subset].empty()) return MMS_E_NOT_FOUND;
            thread_local std::wstring label;
            label = (*names)[subset];
            *name = label.c_str();
            return MMS_OK;
        }
        const auto* raw = ReadDx9EffectModel(app, index);
        if (!raw || subset >= mdl::Mdl(raw)->materialCount) return MMS_E_NOT_FOUND;
        const auto id = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(raw));
        if (const auto* generated = native_mesh::MaterialName(id, static_cast<int>(subset), english != 0)) {
            *name = generated;
        } else {
            thread_local std::wstring text;
            text = text_encoding::MaterialName(*mdl::Mdl(raw), subset, english != 0);
            *name = text.c_str();
        }
        return MMS_OK;
    } catch (...) { return MMS_E_FAILED; }
}

static const MmeEffectClock::Snapshot& Dx9EffectClocks(MMDApp& app) noexcept {
    return app.RecordingWindow() ? HostMmeOutputEffectClock().Values() : HostMmeEffectClock().Values();
}

static MmsDx9ExportContextV1 CaptureDx9ExportContext(MMDApp& app) noexcept {
    MmsDx9ExportContextV1 frame{};
    frame.h = Header<MmsDx9ExportContextV1>();
    frame.deviceGeneration = deviceGeneration;
    frame.frameSerial = dx9FrameSerial;
    if (!app.RecordingWindow() || !app.RecordingStartGeneration()) return frame;

    frame.isExport = 1;
    frame.exportSessionId = app.RecordingStartGeneration();
    if (image_sequence::StillActive(&app)) {
        frame.exportMode = MMS_DX9_EXPORT_MODE_STILL;
    } else {
        frame.exportMode = image_sequence::Active(&app) ? MMS_DX9_EXPORT_MODE_IMAGE_SEQUENCE : MMS_DX9_EXPORT_MODE_VIDEO;
        // Graph and window startup can dispatch a redraw before RecordStartTail
        // resets the counter left by the preceding export.
        if (!recording_state::Guard::Active(&app, recording_state::Operation::Start))
            frame.outputFrame = static_cast<uint64_t>(app.state.recordedFrameCount);
    }
    // Each real render, including a temporal AA warm-up, enters CAPTURE_FRAME
    // once. Geometry replays and later scene phases reuse that sample.
    if (dx9ExportFrame.exportSessionId == frame.exportSessionId && dx9ExportFrame.outputFrame == frame.outputFrame)
        frame.sampleIndex = dx9ExportFrame.sampleIndex + 1;
    return frame;
}

bool RecordDx9Scene(MMDApp* app, IDirect3DDevice9* device, uint32_t phase) noexcept {
    if (!NativeDx9EffectsEnabled(app, device)) return false;
    const bool captureFrame = phase == MMS_DX9_SCENE_CAPTURE_FRAME;
    if (captureFrame) {
        ++dx9FrameSerial;
        dx9ExportFrame = CaptureDx9ExportContext(*app);
        const auto now = MmeEffectClock::Clock::now();
        const auto timeline = EffectTimelineSeconds(*app);
        if (app->RecordingWindow())
            HostMmeOutputEffectClock().Sample(now, timeline, app->state.recordedFrameCount);
        else
            HostMmeEffectClock().SampleFrame(now, timeline, !app->PlaybackActive());
    }
    if (!manager->HasDx9SceneRecorder(phase)) return false;
    try {
        CollectDx9FrameObjects(*app);
        MmsDx9SceneFrameV1 frame{};
        const auto& clocks = Dx9EffectClocks(*app);
        frame.h = Header<MmsDx9SceneFrameV1>();
        frame.device = device;
        frame.projectPath = app->EnvFileName();
        frame.deviceGeneration = deviceGeneration;
        frame.frameSerial = dx9FrameSerial;
        frame.objects = dx9Objects.data();
        frame.visible = dx9ObjectVisibility.data();
        frame.objectCount = static_cast<uint32_t>(dx9Objects.size());
        frame.frameSeconds = clocks[2];
        std::copy_n(app->LightDirection(), 3, frame.lightDirection);
        std::memcpy(frame.lightViewProjection, &app->LightViewProjection(), sizeof(frame.lightViewProjection));
        frame.clearColor = dx9FrameClearColor;
        const bool lifecycle = manager->HasDx9SceneRecorder(MMS_DX9_SCENE_GEOMETRY_BEGIN);
        int requested = app->state.renderPassCount;
        if (lifecycle) {
            frame.inputs = {app, reinterpret_cast<IUnknown*>(app->Renderer()->effect),
                !app->PlaybackActive(), UiUsesEnglishNames(app->EnglishUI()),
                ReadDx9EffectObject, ReadDx9EffectMaterial, ReadDx9EffectBone, ReadDx9EffectMorph};
            frame.readMaterialName = ReadDx9MaterialName;
            frame.remainingGeometryReplays = static_cast<uint32_t>((std::max)(requested, 0));
            if (captureFrame) {
                frame.replayContext = &requested;
                frame.setGeometryReplays = [](void* context, uint32_t count) -> MmsResult {
                    if (!context || count > static_cast<uint32_t>((std::numeric_limits<int>::max)()))
                        return MMS_E_ARGUMENT;
                    *static_cast<int*>(context) = static_cast<int>(count);
                    return MMS_OK;
                };
            }
        }
        if (captureFrame || lifecycle)
            std::copy_n(clocks.data(), 4, frame.clocks);
        const auto accepted = manager->RecordDx9Scene(frame, phase, dx9ExportFrame);
        if (accepted && lifecycle && captureFrame) app->state.renderPassCount = requested;
        return accepted;
    } catch (...) { return false; }
}

static std::optional<int32_t> ReadDx9MmeVertexCount(IDirect3DDevice9& device, const MmsDx9GeometryV1& geometry) {
    Microsoft::WRL::ComPtr<IDirect3DVertexBuffer9> buffer;
    UINT offset = 0, stride = 0;
    if (geometry.mesh) {
        // DrawSubset binds the mesh's stream after this callback.
        stride = d3dx::MeshMethod<DWORD(WINAPI*)(void*), 8>(geometry.mesh)(geometry.mesh);
        if (FAILED(d3dx::MeshVertexBuffer(geometry.mesh, &buffer))) return {};
    } else if (FAILED(device.GetStreamSource(0, &buffer, &offset, &stride))) {
        return {};
    }
    D3DVERTEXBUFFER_DESC desc{};
    if (!buffer || !stride || FAILED(buffer->GetDesc(&desc))) return {};
    return static_cast<int32_t>(desc.Size / stride);
}

static void CaptureDx9MmeFlags(MmsDx9MaterialDrawV1& draw, IDirect3DDevice9& device,
                              void* effect, bool shader, bool accessory, bool object) {
    draw.baseTextureStage = draw.sphereTextureStage = UINT32_MAX;
    DWORD blend = D3DBLEND_INVSRCALPHA;
    device.GetRenderState(D3DRS_DESTBLEND, &blend);
    if (blend == D3DBLEND_ONE) draw.mmeFlags |= MMS_MME_ADDITIVE;
    if (effect && d3dx::FxGetBool(effect, "parthf")) draw.mmeFlags |= MMS_MME_SHADOW_PARTIAL;

    const auto hasTexture = [&device](DWORD stage) {
        Microsoft::WRL::ComPtr<IDirect3DBaseTexture9> texture;
        return SUCCEEDED(device.GetTexture(stage, &texture)) && texture;
    };
    if (shader && effect) {
        if (d3dx::FxGetBool(effect, "transp")) draw.mmeFlags |= MMS_MME_CHARACTER_TRANSPARENT;
        using mme_re::mmhack::technique_table;
        const auto* name = d3dx::FxCurrentTechniqueName(effect);
        const auto found = std::find_if(technique_table.begin(), technique_table.end(), [name](const auto& technique) {
            return name && std::strcmp(name, technique.name) == 0;
        });
        const DWORD flags = found == technique_table.end() ? 0 : found->flags;
        const bool baseUsed = (flags & 0xff) != 0;
        if (baseUsed && hasTexture(1)) draw.baseTextureStage = 1;
        if (flags & 0xff00) {
            const DWORD stage = baseUsed ? 2 : 1;
            if (hasTexture(stage)) draw.sphereTextureStage = stage;
            draw.mmeFlags |= MMS_MME_USE_SPHERE_MAP;
            if (flags & 0xff0000) draw.mmeFlags |= MMS_MME_USE_SUBTEXTURE;
            else if (d3dx::FxGetBool(effect, "spadd")) draw.mmeFlags |= MMS_MME_SPHERE_MAP_ADD;
        }
        if (object && !(flags & 0xff000000)) draw.mmeFlags |= MMS_MME_USE_TOON;
    } else {
        if (object && !accessory) draw.mmeFlags |= MMS_MME_USE_TOON;
        for (DWORD stage = accessory ? 0 : 1; stage < 3; ++stage) {
            DWORD operation = D3DTOP_DISABLE;
            device.GetTextureStageState(stage, D3DTSS_COLOROP, &operation);
            if (operation == D3DTOP_DISABLE) break;
            if (!hasTexture(stage)) continue;
            DWORD transform = 0;
            device.GetTextureStageState(stage, D3DTSS_TEXTURETRANSFORMFLAGS, &transform);
            if (transform != D3DTTFF_COUNT2) {
                draw.baseTextureStage = stage;
                continue;
            }
            draw.sphereTextureStage = stage;
            draw.mmeFlags |= MMS_MME_USE_SPHERE_MAP;
            draw.mmeFlags &= ~(MMS_MME_USE_SUBTEXTURE | MMS_MME_SPHERE_MAP_ADD);
            DWORD coordinates = 0;
            device.GetTextureStageState(stage, D3DTSS_TEXCOORDINDEX, &coordinates);
            if (coordinates != D3DTSS_TCI_CAMERASPACENORMAL) draw.mmeFlags |= MMS_MME_USE_SUBTEXTURE;
            else if (operation == D3DTOP_ADD) draw.mmeFlags |= MMS_MME_SPHERE_MAP_ADD;
        }
    }
    if (draw.baseTextureStage != UINT32_MAX) draw.mmeFlags |= MMS_MME_USE_TEXTURE;
}

void SetDx9CarrierCaptureOnly(bool enabled) noexcept { dx9CarrierCaptureOnly = enabled; }

bool RecordDx9Background(MMDApp* app, IDirect3DDevice9* device,
                        const MmsDx9GeometryV1& geometry, bool indexed) noexcept {
    const bool enabled = !dx9CarrierCaptureOnly && NativeDx9EffectsEnabled(app, device);
    if (!enabled) return false;
    const MmsDx9BackgroundDrawV1 draw{Header<MmsDx9BackgroundDrawV1>(), device, geometry, indexed};
    return manager->RecordDx9Background(draw);
}

bool HasDx9MaterialRecorder(MMDApp* app, IDirect3DDevice9* device) noexcept {
    return NativeDx9EffectsEnabled(app, device) && manager->HasDx9MaterialRecorder();
}

bool RecordDx9Material(MMDApp* app, IDirect3DDevice9* device, HRESULT (*submit)(void*),
                       void* context, const MmsDx9GeometryV1& geometry, HRESULT& result,
                       const float* edgeColor, const D3DMATRIX* zplotObjectWorld) noexcept {
    const bool captureOnly = dx9CarrierCaptureOnly;
    if (captureOnly) result = S_OK;
    if (!HasDx9MaterialRecorder(app, device) || !app->state.activeRenderObject) return captureOnly;
    const auto pass = app->ActiveRenderPass();
    uint32_t mode;
    switch (pass) {
    case AccessoryRenderPass::FixedFunction: mode = MMS_DX9_DRAW_OBJECT; break;
    case AccessoryRenderPass::Effect: mode = MMS_DX9_DRAW_OBJECT_SS; break;
    case AccessoryRenderPass::ShadowDepth: mode = MMS_DX9_DRAW_ZPLOT; break;
    case AccessoryRenderPass::ModelOutline: mode = MMS_DX9_DRAW_EDGE; break;
    case AccessoryRenderPass::ProjectedGroundShadow: mode = MMS_DX9_DRAW_SHADOW; break;
    default: return captureOnly;
    }
    try {
        CollectDx9FrameObjects(*app);
        const auto* source = native_mesh::SourceObject(app->state.activeRenderObject);
        const auto found = dx9ObjectRecordIndex.find(source);
        if (found == dx9ObjectRecordIndex.end()) return captureOnly;
        const auto index = found->second;
        const int subset = dx9Objects[index].kind == MMS_OBJECT_ACCESSORY ?
            mdl::Accessory(app->state.activeRenderObject)->currentMaterial :
            mdl::Mdl(static_cast<unsigned char*>(app->state.activeRenderObject))->toonShared;
        if (subset < 0) return captureOnly;
        MmsDx9MaterialDrawV1 draw{};
        draw.h = Header<MmsDx9MaterialDrawV1>();
        draw.device = device;
        draw.projectPath = app->EnvFileName();
        draw.deviceGeneration = deviceGeneration;
        draw.frameSerial = dx9FrameSerial;
        draw.objects = dx9Objects.data();
        draw.objectCount = static_cast<uint32_t>(dx9Objects.size());
        draw.objectIndex = index;
        draw.subset = static_cast<uint32_t>(subset);
        draw.mode = mode;
        draw.frameSeconds = Dx9EffectClocks(*app)[2];
        if (edgeColor && mode == MMS_DX9_DRAW_EDGE) {
            std::copy_n(edgeColor, 4, draw.edgeColor);
            draw.hasHostEdgeColor = 1;
        }
        if (mode == MMS_DX9_DRAW_OBJECT_SS || mode == MMS_DX9_DRAW_ZPLOT) {
            std::fill_n(draw.toonColor, 4, 1.f);
            if (dx9Objects[index].kind == MMS_OBJECT_MODEL) {
                auto* model = static_cast<unsigned char*>(app->state.activeRenderObject);
                if (static_cast<unsigned>(subset) < mdl::Mdl(model)->materialCount)
                    std::memcpy(&draw.material, &mdl::Materials(model)[subset], sizeof(draw.material));
                if (pass == AccessoryRenderPass::Effect) {
                    std::fill_n(draw.toonColor, 4, 0.f);
                    if (auto* effect = app->Renderer()->effect) {
                        struct EffectParamCache {
                            void* effect = nullptr;
                            const char* toon = "ToonColor";
                            const char* eg = "EgColor";
                            const char* spc = "SpcColor";
                            const char* dif = "DifColor";
                            const char* mod[4]{"TexCAdd", "TexCMul", "SphCAdd", "SphCMul"};
                            void Refresh(void* fx) noexcept {
                                if (effect == fx) return;
                                effect = fx;
                                using GetParam = const char*(WINAPI*)(void*, const char*, const char*);
                                const auto resolve = [&](const char* name) noexcept -> const char* {
                                    const auto h = d3dx::EffectMethod<GetParam, 9>(fx)(fx, nullptr, name);
                                    return h ? h : name;
                                };
                                toon = resolve("ToonColor");
                                eg = resolve("EgColor");
                                spc = resolve("SpcColor");
                                dif = resolve("DifColor");
                                constexpr const char* kMod[4]{"TexCAdd", "TexCMul", "SphCAdd", "SphCMul"};
                                for (unsigned k = 0; k < 4; ++k) mod[k] = resolve(kMod[k]);
                            }
                        };
                        static thread_local EffectParamCache fxCache;
                        fxCache.Refresh(effect);
                        using GetValue = HRESULT(WINAPI*)(void*, const char*, void*, UINT);
                        d3dx::EffectMethod<GetValue, 21>(effect)(effect, fxCache.toon, draw.toonColor,
                            sizeof(draw.toonColor));
                    }
                }
            } else {
                const auto& accessory = *mdl::Accessory(app->state.activeRenderObject);
                if (accessory.materials && static_cast<unsigned>(subset) < accessory.materialCount)
                    draw.material = static_cast<const D3DMATERIAL9*>(accessory.materials)[subset];
            }
            draw.specularPower = draw.material.Power;
        }
        if (mode == MMS_DX9_DRAW_ZPLOT) {
            if (zplotObjectWorld) draw.objectWorld = *zplotObjectWorld;
            else for (unsigned i = 0; i < 4; ++i) draw.objectWorld.m[i][i] = 1.f;
        }
        Microsoft::WRL::ComPtr<IDirect3DVertexShader9> vertexShader;
        const auto readVertex = device->GetVertexShader(&vertexShader);
        auto* effect = app->Renderer()->effect;
        const bool accessory = dx9Objects[index].kind == MMS_OBJECT_ACCESSORY;
        const auto& object = dx9Objects[index];
        auto& cached = dx9MmeObjects[(accessory ? kModelSlotCount : 0u) + object.slot];
        if (!cached.vertexCount) cached.vertexCount = ReadDx9MmeVertexCount(*device, geometry);
        const auto subsetCount = accessory ? mdl::Accessory(app->state.activeRenderObject)->materialCount :
            mdl::Mdl(static_cast<unsigned char*>(app->state.activeRenderObject))->materialCount;
        draw.counts = {cached.vertexCount.value_or(0), static_cast<int32_t>(subsetCount)};
        CaptureDx9MmeFlags(draw, *device, effect, vertexShader != nullptr, accessory, mode <= MMS_DX9_DRAW_OBJECT_SS);
        Microsoft::WRL::ComPtr<IDirect3DPixelShader9> pixelShader;
        if (!captureOnly && mode == MMS_DX9_DRAW_EDGE && !accessory && !geometry.mesh &&
            app->antialiasing.silhouetteHullEnabled &&
            geometry.primitiveType == D3DPT_TRIANGLELIST && !geometry.baseVertexIndex && !geometry.minimumVertex &&
            SUCCEEDED(readVertex) && SUCCEEDED(device->GetPixelShader(&pixelShader))) {
            draw.mmeFlags |= MMS_DX9_HOST_OUTLINE_VERTEX;
        }
        if (vertexShader && effect) {
            struct EffectParamCache {
                void* effect = nullptr;
                const char* eg = "EgColor";
                const char* spc = "SpcColor";
                const char* dif = "DifColor";
                const char* mod[4]{"TexCAdd", "TexCMul", "SphCAdd", "SphCMul"};
                void Refresh(void* fx) noexcept {
                    if (effect == fx) return;
                    effect = fx;
                    using GetParam = const char*(WINAPI*)(void*, const char*, const char*);
                    const auto resolve = [&](const char* name) noexcept -> const char* {
                        const auto h = d3dx::EffectMethod<GetParam, 9>(fx)(fx, nullptr, name);
                        return h ? h : name;
                    };
                    eg = resolve("EgColor");
                    spc = resolve("SpcColor");
                    dif = resolve("DifColor");
                    constexpr const char* kMod[4]{"TexCAdd", "TexCMul", "SphCAdd", "SphCMul"};
                    for (unsigned k = 0; k < 4; ++k) mod[k] = resolve(kMod[k]);
                }
            };
            static thread_local EffectParamCache fxCache;
            fxCache.Refresh(effect);
            using GetValue = HRESULT(WINAPI*)(void*, const char*, void*, UINT);
            const auto read = d3dx::EffectMethod<GetValue, 21>(effect);
            read(effect, fxCache.eg, draw.mmeColors.egColor, sizeof(draw.mmeColors.egColor));
            read(effect, fxCache.spc, draw.mmeColors.spcColor, sizeof(draw.mmeColors.spcColor));
            read(effect, fxCache.dif, draw.mmeColors.difColor, sizeof(draw.mmeColors.difColor));
            std::memset(cached.modulation, 0, sizeof(cached.modulation));
            for (unsigned i = 0; i < 4u; ++i)
                read(effect, fxCache.mod[i], cached.modulation[i], sizeof(cached.modulation[i]));
            draw.useModelShaderModulation = !accessory;
        } else {
            D3DMATERIAL9 material{};
            D3DLIGHT9 light{};
            device->GetMaterial(&material);
            device->GetLight(0, &light);
            draw.mmeColors = ComposeMmeFixedColors(material, light, accessory);
        }
        std::memcpy(draw.textureModulation, cached.modulation, sizeof(draw.textureModulation));
        draw.clearColor = dx9FrameClearColor;
        draw.subsetCount = 1u;
        draw.materialRevision = static_cast<uint32_t>(dx9FrameSerial);
        draw.dataContext = nullptr;
        draw.queryData = [](void*, MmsString dataId, void* outStruct, uint32_t outSize) -> MmsResult {
            if (!dataId.data || !dataId.bytes) return MMS_E_ARGUMENT;
            if ((outStruct == nullptr) != (outSize == 0)) return MMS_E_ARGUMENT;
            if (outStruct) {
                if (outSize < sizeof(MmsHeader)) return MMS_E_ARGUMENT;
                MmsHeader header{};
                std::memcpy(&header, outStruct, sizeof(header));
                if (header.size != outSize) return MMS_E_ARGUMENT;
                if (header.major != 1 || header.minor != 0) return MMS_E_VERSION;
            }
            return MMS_E_UNSUPPORTED;
        };
        draw.geometry = &geometry;
        std::copy_n(app->LightDirection(), 3, draw.lightDirection);
        std::memcpy(draw.lightViewProjection, &app->LightViewProjection(), sizeof(draw.lightViewProjection));
        auto* model = static_cast<unsigned char*>(app->ActiveRenderObject());
        const auto submitGeometry = [&]() -> HRESULT {
            if ((draw.mmeFlags & MMS_DX9_HOST_OUTLINE_VERTEX) && antialias::DrawRecordedOutline(
                    app, model, geometry.startIndex, geometry.primitiveCount * 3, edgeColor,
                    {vertexShader.Get(), pixelShader.Get()})) return S_OK;
            return submit(context);
        };
        struct Submission {
            const decltype(submitGeometry)& issue;
            HRESULT result = S_OK;
            bool issued = false;
        } state{submitGeometry};
        draw.context = &state;
        draw.submit = [](void* p) -> HRESULT {
            if (dx9CarrierCaptureOnly) return D3DERR_INVALIDCALL;
            auto& state = *static_cast<Submission*>(p);
            state.issued = true;
            const auto current = state.issue();
            if (SUCCEEDED(state.result)) state.result = current;
            return current;
        };
        const bool handled = manager->RecordDx9Material(draw);
        result = state.result;
        return captureOnly || handled || state.issued;
    } catch (...) { return captureOnly; }
}
void PluginFrameEnd(MMDApp* app) {
    if (!manager || !app || owner != app || manager->InCallback()) return;
    manager->Render().FrameEnd();
}
void PluginFramePresented(MMDApp* app) {
    if (!manager || !app || owner != app || manager->InCallback()) return;
    auto* renderer = app->Renderer();
    if (!renderer || !renderer->device) return;
    IDirect3DSurface9* backbuffer = nullptr;
    if (FAILED(renderer->device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &backbuffer)) || !backbuffer) return;
    D3DSURFACE_DESC description{};
    const bool described = SUCCEEDED(backbuffer->GetDesc(&description));
    backbuffer->Release();
    manager->Render().FramePresented(described ? description.Width : 0,
        described ? description.Height : 0, described ? unsigned(description.Format) : 0);
}
void PluginNotifyPropertyChanged(MMDApp* app, const std::string& propertyId, uint64_t revision) {
    if (!manager || !app || propertyId.empty() || !revision) return;
    propertyProbeIds.push_back(propertyId);
    const std::string& stored = propertyProbeIds.back();
    MmsPropertyEventV1 payload{Header<MmsPropertyEventV1>(),
        {stored.data(), stored.size()}, {}, revision};
    QueueBusinessEvent(app, MMS_EVENT_PROPERTY_CHANGED, 1, &payload, sizeof(payload));
}

#if !MMD_ORIGINAL_PROFILE
static bool safeUiRequested = false;
void RequestSafeUi() noexcept { safeUiRequested = true; }

static bool AllowWorkspaceReplacement(const fs::path& path) noexcept {
    if (safeUiRequested) return false;
    try {
        std::string bytes;
        const auto result = system_settings::Store(path).TryReadSection("workspace", bytes);
        if (result != system_settings::Result::Ok) return result == system_settings::Result::Missing;
        return settings_json::Bool(settings_json::Object(bytes), "allowNativeReplacement", true);
    } catch (...) {
        return false;
    }
}
#endif

static void InitializeRuntime(MMDApp* app, bool migrationTest) {
    if (build_profile::original || !app || manager) return;
    const auto initialized = Boundary([&] {
        if (runtimeBinding == UINT64_MAX) throw std::runtime_error("plugin runtime binding exhausted");
        ++runtimeBinding;
        owner = app; closing = false;
        HostMmeEffectClock() = {};
        dx9ObjectFrame = UINT64_MAX;
        dx9MmeSceneGeneration = UINT64_MAX;
        deviceGeneration = 1; deviceLost = false;
        businessEvents.clear(); propertyProbeIds.clear();
        historyUiPending = false; pendingEffects = HistoryEffects::None; historyUiGeneration = 0;
        const auto data = local_data::File(L"plugins");
        if (data.empty()) throw std::runtime_error("plugin data directory unavailable");
        std::wstring module(32768, 0); auto n = GetModuleFileNameW(nullptr, module.data(), DWORD(module.size())); if (!n || n >= module.size()) throw std::runtime_error("process path unavailable"); module.resize(n);
        const auto settingsPath = system_settings::Path();
        manager = std::make_unique<Manager>(data, LogMessage, [window = app->MainWindow()] { PostMessageW(window, kRefresh, 0, 0); },
            false, CreateSceneStore(app), true, CreateEvaluationStore(app), settingsPath);
#if !MMD_ORIGINAL_PROFILE
        // Service discovery stays available for plugins with other UI features.
        manager->Ui().Input().SetWorkspaceEnabled(AllowWorkspaceReplacement(settingsPath));
        static std::vector<HWND> hiddenBottomChildren, hiddenSidebarChildren;
        hiddenBottomChildren.clear();
        hiddenSidebarChildren.clear();
        const auto syncHiddenRegions = [app](bool forceRelayout) -> MmsResult {
            if (!app || app != owner) return MMS_OK;
            HWND main = app->MainWindow();
            const std::uint32_t mask = app->leasedWorkspaceRegions | app->shellHiddenRegions;
            const bool wasBottom = (app->hiddenWorkspaceRegions & MMS_UI_WORKSPACE_REGION_BOTTOM) != 0;
            const bool nowBottom = (mask & MMS_UI_WORKSPACE_REGION_BOTTOM) != 0;
            const bool wasSidebar = (app->hiddenWorkspaceRegions & MMS_UI_WORKSPACE_REGION_SIDEBAR) != 0;
            const bool nowSidebar = (mask & MMS_UI_WORKSPACE_REGION_SIDEBAR) != 0;
            const bool changed = (wasBottom != nowBottom) || (wasSidebar != nowSidebar);
            if (changed) {
                const auto hideMatching = [&](std::vector<HWND>& saved, auto pred) {
                    saved.clear();
                    const HWND focus = GetFocus();
                    for (HWND child = GetWindow(main, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
                        const int id = GetDlgCtrlID(child);
                        if (!pred(id) || !(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) continue;
                        saved.push_back(child);
                        if (focus && (focus == child || IsChild(child, focus))) SetFocus(main);
                        ShowWindow(child, SW_HIDE);
                    }
                };
                const auto restoreMatching = [&](std::vector<HWND>& saved) {
                    for (HWND child : saved) {
                        if (IsWindow(child) && GetParent(child) == main) ShowWindow(child, SW_SHOWNA);
                    }
                    saved.clear();
                };
                if (main && !wasBottom && nowBottom) {
                    hideMatching(hiddenBottomChildren, [](int id) {
                        return (id >= 430 && id <= 531) || (id >= 534 && id <= 535) ||
                               (id >= 560 && id <= 569) || (id >= 578 && id <= 699);
                    });
                }
                if (main && !wasSidebar && nowSidebar) {
                    hideMatching(hiddenSidebarChildren, [](int id) {
                        return (id >= 400 && id <= 429) || id == 532 || id == 533 || id == 558 || id == 559;
                    });
                }
                app->hiddenWorkspaceRegions = mask;
                if (main && wasBottom && !nowBottom) restoreMatching(hiddenBottomChildren);
                if (main && wasSidebar && !nowSidebar) restoreMatching(hiddenSidebarChildren);
            } else {
                app->hiddenWorkspaceRegions = mask;
            }
            if (main && (changed || forceRelayout)) {
                HandleWindowSize(app);
                PostViewRefresh(app);
                InvalidateRect(main, nullptr, FALSE);
            }
            return MMS_OK;
        };
        manager->Ui().Input().SetWorkspaceRegionHandler([app, syncHiddenRegions](std::uint32_t mask) -> MmsResult {
            if (!app || app != owner) return MMS_OK;
            app->leasedWorkspaceRegions = mask;
            return syncHiddenRegions(false);
        });
        WorkspaceShellHost shellHost;
        shellHost.mainWindow = [app]() -> uintptr_t {
            return (app && app == owner) ? reinterpret_cast<uintptr_t>(app->MainWindow()) : 0;
        };
        shellHost.apply = [app, syncHiddenRegions](bool active, uint32_t flags, bool hasViewport,
                                                   const MmsUiShellViewportV1& vp) -> MmsResult {
            if (!app || app != owner) return MMS_OK;
            app->shellActive = active;
            app->shellHiddenRegions = (active && (flags & MMS_UI_SHELL_HIDE_NATIVE_CHROME))
                ? (MMS_UI_WORKSPACE_REGION_SIDEBAR | MMS_UI_WORKSPACE_REGION_BOTTOM) : 0u;
            app->shellViewportOverride = active && hasViewport;
            if (app->shellViewportOverride) {
                app->shellViewportVisible = (vp.flags & MMS_UI_SHELL_VIEWPORT_VISIBLE) != 0;
                app->shellViewportExact = (vp.flags & MMS_UI_SHELL_VIEWPORT_EXACT) != 0;
                app->shellViewportRect = {vp.left, vp.top, vp.right, vp.bottom};
            } else {
                app->shellViewportVisible = true;
                app->shellViewportExact = false;
                app->shellViewportRect = {};
            }
            return syncHiddenRegions(true);
        };
        manager->Ui().Input().SetWorkspaceShellHost(std::move(shellHost));
#endif
        manager->SetDx9ValidationContext([app](MmsDx9ValidationContextV1& out) -> MmsResult {
            if (owner != app || closing || deviceLost || app->SceneMutationInProgress()) return MMS_E_NOT_READY;
            const auto* renderer = app->Renderer();
            if (!renderer || !renderer->device) return MMS_E_NOT_READY;
            D3DVIEWPORT9 viewport{};
            if (FAILED(renderer->device->GetViewport(&viewport))) return MMS_E_NOT_READY;
            out = {Header<MmsDx9ValidationContextV1>(), renderer->device,
                reinterpret_cast<IUnknown*>(renderer->effect), deviceGeneration, viewport,
                MMS_DX9_VALIDATION_SOURCE_CURRENT_DEVICE, 0};
            return MMS_OK;
        });
#if MMD_ENABLE_DX12
        manager->SetSamplerSnapshot(&app->samplerDefaults);
#endif
#if !MMD_ORIGINAL_PROFILE
        manager->SetPhysicsProjectCapture([app](uint32_t bodies, uint32_t joints, physics_simulation::ProjectCapture& out) {
            if (owner != app || closing) return MMS_E_NOT_READY;
            return CapturePhysicsProject(app, bodies, joints, out);
        });
#endif
        manager->SetRefreshGuard([app] { return !closing && app->WindowLayoutReady() && !app->SceneMutationInProgress(); });
        manager->SetDx12ViewportProjectChanged([app](bool dirty) {
            if (app != owner || closing || app->SceneMutationInProgress()) return false;
            if (dirty) app->SceneModified() = 1;
            updates::RequestViewport(app);
            return true;
        });
        manager->SetViewportBackendControl([app](bool preferDx9) -> MmsResult {
            if (app != owner || closing) return MMS_E_NOT_READY;
            if (app->SceneMutationInProgress() || app->RecordingWindow() ||
                app->FrameStepPlayback() || app->state.recordPlaybackStartPending) return MMS_E_BUSY;
            if (preferDx9 && LegacyMmeLoaded() && !LegacyMmeEffectsDisabled(app)) return MMS_E_UNSUPPORTED;
            const auto result = SetDx9ViewportPreference(preferDx9);
            if (result == MMS_OK) {
                if (!preferDx9) EnableD3D12Native(true);
                updates::RequestViewport(app);
            }
            return result;
        });
        manager->SetDx12MaterialRedraw([app] {
            if (app != owner || closing || app->SceneMutationInProgress()) return false;
            InvalidateD3D12MaterialPreview();
            updates::RequestViewport(app);
            return true;
        });
        manager->SetCacheHost({
            []() -> uint32_t {
                uint32_t flags = 0;
                if (cache_manager::Enabled()) flags |= MMS_CACHE_FLAG_ENABLED;
                if (cache_storage_policy::MemoryOnly()) flags |= MMS_CACHE_FLAG_MEMORY_ONLY;
                return flags;
            },
            []() -> std::filesystem::path {
                return cache_manager::Root();
            },
            [](const std::filesystem::path& path) {
                cache_manager::Touch(path);
            }
        });
        if (manager->Storage().Prepare(currentProject.records) != MMS_OK || !manager->Storage().Commit()) throw std::runtime_error("initialize plugin project data");
        history = std::make_unique<SharedHistory>(manager->Storage(), [app] {
            if (closing || owner != app) return MMS_E_NOT_READY;
            if (SceneSaveBlocksEdits()) return MMS_E_BUSY;
            // A live draft owns its source until release. Its own commit
            // enters this gate only after the router has retired capture.
            const auto& input = manager->Ui().Input();
            const bool planning = input.TimelineEditing() && manager->CanPlanTimelineDraft();
            if (!replacingHistory && (input.CurveEditing() || input.DisplayEditing() || (input.TimelineEditing() && !planning)))
                return MMS_E_BUSY;
            // A half-loaded recovery scene stays out of the shared journal for
            // plugin and native edits alike. Only the host's own history reset
            // is exempt; object publication never authorizes this isolation.
            if (app->sceneRecoveryPending && !replacingHistory) return MMS_E_BUSY;
            bool objectPublication = false;
#if !MMD_ORIGINAL_PROFILE
            objectPublication = NativeObjectPublicationAuthorized(app);
            if ((NativeObjectOperationActive(app) && !objectPublication) || NativeObjectUiPending(app)) return MMS_E_BUSY;
#endif
            if ((manager->InCallback() && !manager->CanInvokeEdit() && !planning) ||
                (app->SceneMutationInProgress() && !replacingHistory && !objectPublication)) return MMS_E_BUSY;
            if (!replacingHistory && (app->PlaybackActive() || app->FrameStepPlayback() ||
                app->state.recordPlaybackStartPending)) return MMS_E_BUSY;
            return MMS_OK;
        });
        // This trusted signal only records a revision and wakes the existing
        // dispatcher. Property callbacks run later at its normal safe point.
        if (history->SetPublicationSignal({manager.get(), [](void* context, uint64_t revision) noexcept {
            static_cast<Manager*>(context)->NotifyHistoryPublication(revision);
        }}) != MMS_OK) throw std::runtime_error("initialize property history refresh signal");
        manager->Ui().Refresh().PropertyRefresh().SetHistoryAvailable(true);
#if !MMD_ORIGINAL_PROFILE
        manager->SetLocalPoseAccess(
            [app](MmsLocalPoseViewV1& view, MmsLocalBonePoseV1* rows, uint32_t count, uint32_t first, MmsId* ids) {
                return ReadLocalBonePoses(*app, view, rows, count, first, ids);
            },
            [app](const MmsLocalPoseViewV1& view, const MmsLocalBoneEditV1* rows, uint32_t count) {
                return ApplyLocalBonePoses(*app, view, rows, count);
            },
            [app](MmsBoneKeySetV1& view, MmsRegisteredBoneKeyV1* rows, uint32_t capacity) {
                return ReadRegisteredBoneKeys(*app, view, rows, capacity);
            },
            [app](MmsLocalMorphViewV1& view, float* rows, uint32_t capacity) {
                return ReadLocalMorphWeights(*app, view, rows, capacity);
            },
            [app](const MmsPoseBatchV1& batch, const std::shared_ptr<SceneEditSourceProof>& source) {
                return ApplyPoseBatchFromPlugin(*app, batch, source);
            },
            [app](const MmsBoneKeyBatchV1& batch, const std::shared_ptr<SceneEditSourceProof>& source) {
                return ApplyBoneKeysFromPlugin(*app, batch, source);
            },
            [app](MmsMorphKeySetV1& view, MmsRegisteredMorphKeyV1* rows, uint32_t capacity) {
                return ReadRegisteredMorphKeys(*app, view, rows, capacity);
            },
            [app](const MmsMorphKeyBatchV1& batch, const std::shared_ptr<SceneEditSourceProof>& source) {
                return ApplyMorphKeysFromPlugin(*app, batch, source);
            },
            [app](MmsPoseTrackViewV1& view, MmsPoseTrackStateV1* rows, uint32_t capacity) {
                return ReadPoseTrackStates(*app, view, rows, capacity);
            },
            [app](MmsDisplayKeySetV1& view, MmsRegisteredDisplayKeyV1* rows, uint32_t capacity,
                  uint8_t* ik, uint32_t ikCapacity, MmsDisplayParentV1* parents, uint32_t parentCapacity) {
                return ReadRegisteredDisplayKeys(*app,view,rows,capacity,ik,ikCapacity,parents,parentCapacity);
            },
            [app](const MmsDisplayKeyBatchV1& batch, const std::shared_ptr<SceneEditSourceProof>& source) {
                return ApplyDisplayKeysFromPlugin(*app, batch, source);
            },
            [app](const MmsDisplayKeyModelEditV1& input, MmsDisplayKeyPreviewV1& preview, uint8_t* ik,
                  uint32_t ikCapacity, MmsDisplayParentStateV1* parents, uint32_t parentCapacity) {
                return PreviewDisplayKeyPayload(*app,input,preview,ik,ikCapacity,parents,parentCapacity);
            });
        manager->SetSceneObjectEdit(
            [app](MmsObjectRef object) { return RemoveAccessoryFromPlugin(*app, object); },
            [app](const wchar_t* path, MmsObjectRef& object) { return ImportAccessoryFromPlugin(*app, path, object); },
            [app](MmsObjectRef object) { return RemoveModelFromPlugin(*app, object); },
            [app](const wchar_t* path, MmsObjectRef& object) { return ImportModelFromPlugin(*app, path, object); },
            [app](const MmsAccessoryAttachmentEditV1& request) { return SetAccessoryAttachmentFromPlugin(*app, request); },
            [app](const MmsAccessoryAttachmentBatchEditV1& request,
                const std::shared_ptr<SceneEditSourceProof>& source) { return SetAccessoryAttachmentsFromPlugin(*app, request, source); });
        const auto historyPreference=system_settings_ui::HistoryPreference();
        auto historyBytes = std::uint64_t(historyPreference.memoryMiB) * 1024 * 1024;
        if (isolated_test_desktop::active) {
            wchar_t limit[4]{};
            if (GetEnvironmentVariableW(L"MMS_TEST_BONE_BATCH_HISTORY_BYTES", limit, _countof(limit)) == 3 &&
                std::wcscmp(limit, L"256") == 0)
                historyBytes = 256;
        }
        if (history->Configure(historyPreference.recordAdjustments ? SharedHistory::RecordingMode::AllOperations :
            SharedHistory::RecordingMode::ExplicitOnly,historyPreference.steps,historyBytes) != MMS_OK)
            throw std::runtime_error("initialize history recording mode and limits");
        legacy_undo::SetPublicationObserver([](const mdl::ModelRecord& model) noexcept {
            if (!owner || !history || closing || BoundNativePoseHistory(owner)) return;
            for (unsigned slot = 0; slot < kModelSlotCount; ++slot) {
                if (mdl::Mdl(owner->ModelSlot(slot)) == &model) {
                    history->ObserveLegacyEdit();
                    return;
                }
            }
        });
        historyCommandHost = std::make_unique<HistoryCommandHost>(*app, *history);
        if (manager->AttachEditHost(*historyCommandHost) != MMS_OK) throw std::runtime_error("attach common edit history");
        if (migrationTest)
            migrationBinding = std::make_unique<NativePoseTestBinding>(*app, *history);
        manager->SetEditPublished([app] {
            if (closing || owner != app || !history) return;
            const auto effects = history->LastPublicationEffects();
            if (HasHistoryEffect(effects, HistoryEffects::ProjectData)) {
                app->SceneModified() = 1; app->RecordedFrameCountByte1() = 1;
            }
            if (history->LastPublicationRequiresPhysicsReset()) app->PhysicsResetPending() = 1;
            RequestBoundHistoryUiRefresh(app, effects);
        });
#endif
        RegisterSelectors(manager->Ui(), *app);
        manager->Ui().Catalog().SetTimelineSource([app](MmsUiTimelineViewV1& view, MmsUiTimelineCellV1* cell) -> MmsResult {
            namespace rows = timeline_rows;
            static_assert(rows::Camera == MMS_TIMELINE_CAMERA && rows::Light == MMS_TIMELINE_LIGHT &&
                rows::Shadow == MMS_TIMELINE_SHADOW && rows::Gravity == MMS_TIMELINE_GRAVITY &&
                rows::Accessory == MMS_TIMELINE_ACCESSORY && rows::Bone == MMS_TIMELINE_BONE &&
                rows::Morph == MMS_TIMELINE_MORPH && rows::Display == MMS_TIMELINE_DISPLAY &&
                rows::Group == MMS_UI_TIMELINE_GROUP && rows::Empty == MMS_UI_TIMELINE_EMPTY &&
                rows::Collapsed == MMS_UI_TIMELINE_COLLAPSED);
            if (owner != app || closing) return MMS_E_NOT_READY;
            if (app->SceneMutationInProgress() || bake::UiLocked()) return MMS_E_BUSY;
#if !MMD_ORIGINAL_PROFILE
            // The object journal may already have removed a slot while its
            // deferred Win32 list refresh is still queued.
            if (NativeObjectOperationActive(app) || NativeObjectUiPending(app)) return MMS_E_BUSY;
#endif
            const auto* published = rows::Current(app);
            if (!published) return MMS_E_NOT_READY;
            if (app->CameraMode() ? !rows::detail::published.order.Current(*app) :
                                    !rows::ModelLayoutCurrent(*app)) return MMS_E_STALE;
            view.scrollRevision = timeline_scroll::Revision(*app);
            view.rowsRevision = published->revision;
            view.firstFrame = app->TimelineStartFrame();
            view.modelSlot = published->modelSlot;
            view.listScroll = published->listScroll;
            if (cell) {
                const auto& track = published->rows[cell->row];
                if (track.kind == rows::Accessory &&
                    !rows::CurrentAccessory(*app, *published, cell->row - rows::FixedRows, track.ownerSlot))
                    return MMS_E_STALE;
                cell->kind = track.kind;
                cell->ownerSlot = track.ownerSlot;
                cell->index = track.index;
                cell->flags = track.flags;
            }
            return MMS_OK;
        });
#if !MMD_ORIGINAL_PROFILE
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        EditorGestures gestures{};
        gestures.curveBounds = curve_editor::GestureBounds;
        gestures.curveAction = curve_editor::Navigate;
        gestures.touchpad = UiInputRouter::EnableTouchpad(app->MainWindow());
        runtime_log::Trace("GESTURE main touchpadWindow=%d", int(gestures.touchpad));
        gestures.available = [app] {
            return app == owner && !closing && !loadingProject && !shutdownPreflight && !refreshing &&
                !app->sceneRecoveryPending && !app->SceneMutationInProgress() && !bake::UiLocked() &&
                !SceneSaveBlocksEdits() && !app->RecordingWindow() && !recording_state::Stopping(app) &&
                !recording_state::Guard::Active(app, recording_state::Operation::Start) &&
                !recording_state::Guard::Active(app->Recorder(), recording_state::Operation::GraphTeardown);
        };
        gestures.viewport = [app](HudSurface& s) {
            if (owner != app || !app->WindowLayoutReady() || app->shellActive || app->FloatingWindow() ||
                app->ViewportLockedByPlugin() || app->FullscreenMode() || app->externalBonePick.active() ||
                app->FrameRangeDialog() || model_duplicate::IsViewportModelPickPending()) return false;
            const RECT vp = app->ViewportRect();
            if (IsRectEmpty(&vp)) return false;
            s.window = app->MainWindow();
            using DpiFn = UINT(WINAPI*)(HWND);
            static const auto dpi = reinterpret_cast<DpiFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
            s.dpi = dpi ? dpi(s.window) : 96;
            s.x = vp.left; s.y = vp.top;
            s.width = vp.right - vp.left; s.height = vp.bottom - vp.top;
            s.revision = app->SceneRevision();
            return s.dpi && IsWindowEnabled(s.window) && IsWindowVisible(s.window) && !IsIconic(s.window);
        };
        gestures.pick = [app](int x, int y, MmsUiHudHitV1& hit) {
            const auto slot = PickViewportModel(app, x, y, &hit);
            if (slot < 0 || slot >= kModelSlotCount || !app->ModelSlot(slot)) return false;
            const auto* model = app->ModelSlot(slot);
            if (!FindSceneObjectIdentity(model, hit.model)) {
                try { hit.model = SceneObjectIdentity(model); }
                catch (...) { return false; }
            }
            hit.revision = app->SceneRevision();
            return true;
        };
        gestures.hit = [app](bool timeline, int x, int y) {
            const bool ready = !app->shellActive && app->WindowLayoutReady();
            const bool clear = ready && EditorGesturePoint(app->MainWindow(), {x, y});
            const bool hit = clear && (timeline ? TimelineGestureHit(app, x, y) : ViewportGestureHit(app, x, y));
            if (!timeline && !hit && GetEnvironmentVariableW(L"MIKUMIKUSTUDIO_GESTURE_TRACE_FILE", nullptr, 0)) {
                const auto rect = app->ViewportRect();
                POINT mouse{};
                const bool known = GetCursorPos(&mouse) && ScreenToClient(app->MainWindow(), &mouse);
                runtime_log::Trace("GESTURE hit ready=%d clear=%d inside=%d capture=%d floating=%d locked=%d mouseInside=%d anchorMatches=%d",
                    int(ready), int(clear), PtInRect(&rect, {x,y}), int(!!GetCapture()), int(!!app->FloatingWindow()),
                    int(!!app->ViewportLockedByPlugin()), int(known && PtInRect(&rect, mouse)),
                    int(known && abs(x - mouse.x) <= 2 && abs(y - mouse.y) <= 2));
            }
            return hit;
        };
        gestures.action = [app](bool timeline, const MmsUiGestureEventV1& e, uint32_t dpi) {
            if (!timeline) return ViewportGesture(app, e, dpi);
            const int pitch = MainPanelVerticalLayout::FramePitch();
            const bool handled = TimelineGesture(app, e, dpi);
            if (pitch != MainPanelVerticalLayout::FramePitch()) {
                manager->Ui().Catalog().InvalidateEditorGeometry();
                manager->Ui().RequestPresentation();
            }
            return handled;
        };
        manager->Ui().Input().SetEditorGestures(std::move(gestures));
        curve_editor::SetGestureHost({app->MainWindow(), [](HWND canvas) noexcept {
                const bool attached = UiInputRouter::EnableTouchpad(canvas);
                runtime_log::Trace("GESTURE curve touchpadWindow=%d", int(attached));
                return attached;
            },
            [](HWND canvas, UINT msg, WPARAM wp, LPARAM lp) noexcept {
                return manager && manager->Ui().Input().CurveMessage(canvas, msg, wp, lp);
            }});
#endif
        manager->Ui().Input().SetPanelDispatcher([app](HWND host, HWND panel, UINT msg, WPARAM wp, LPARAM lp) {
            const bool available = !bake::UiLocked() && !SceneSaveBlocksEdits() &&
                !recording_state::Stopping(app) &&
                !recording_state::Guard::Active(app, recording_state::Operation::Start) &&
                !recording_state::Guard::Active(app->Recorder(), recording_state::Operation::GraphTeardown);
            return DispatchUiPointer(app, host, msg, wp, lp, available, panel);
        });
        manager->Ui().Input().SetTimelineDraftFactory(
            [app](const MmsUiTimelineCellV1& cell, uint32_t& flags) -> MmsResult {
                if (owner != app || closing || shutdownPreflight || loadingProject) return MMS_E_NOT_READY;
                if (app->SceneMutationInProgress() || bake::UiLocked() ||
                    NativeObjectOperationActive(app) || NativeObjectUiPending(app)) return MMS_E_BUSY;
                return ReadCommittedTimelineKey(*app, cell, flags);
            },
            [app](const MmsUiTimelineCellV1& cell, std::unique_ptr<UiTimelineDraft>& out) -> MmsResult {
                if (owner != app || closing || shutdownPreflight || loadingProject || !history) return MMS_E_NOT_READY;
                if (app->SceneMutationInProgress() || bake::UiLocked() || SceneSaveBlocksEdits() ||
                    NativeObjectOperationActive(app) || NativeObjectUiPending(app)) return MMS_E_BUSY;
                return negative_frames::CreateTimelineDraft(*app, cell, out);
            });
        manager->Ui().Input().SetCurveDraftFactory([app](const MmsUiCurveViewV1& view, unsigned handle,
                std::unique_ptr<UiCurveDraft>& out) -> MmsResult {
            if (owner != app || closing || shutdownPreflight || loadingProject || !history) return MMS_E_NOT_READY;
            if (app->SceneMutationInProgress() || bake::UiLocked() || SceneSaveBlocksEdits() ||
                NativeObjectOperationActive(app) || NativeObjectUiPending(app)) return MMS_E_BUSY;
            return interpolation_ui::CreateCurveDraft(*app, view, handle, out);
        });
        const auto editorAccess = [app]() -> MmsResult {
            if (owner != app || closing || shutdownPreflight || loadingProject || !history) return MMS_E_NOT_READY;
            if (app->SceneMutationInProgress() || app->sceneRecoveryPending || bake::UiLocked() ||
                SceneSaveBlocksEdits() || NativeObjectOperationActive(app) || NativeObjectUiPending(app) ||
                app->PlaybackActive() || app->FrameStepPlayback() || app->state.recordPlaybackStartPending)
                return MMS_E_BUSY;
            return MMS_OK;
        };
        manager->Ui().Input().SetDisplayDraftFactory(
            [app, editorAccess](const MmsDisplayKeyModelEditV1& baseline, std::unique_ptr<UiDisplayDraft>& out) {
                return CreateDisplayDraft(*app, baseline, editorAccess, out);
            });
        manager->Ui().Input().SetParameterDraftFactory(
            [app](const MmsUiCurveParametersV1& source, unsigned handle,
                               std::unique_ptr<UiCurveDraft>& out) -> MmsResult {
                return interpolation_ui::CreateParameterDraft(*app, source, handle, out);
            }, editorAccess);
        manager->Ui().Input().SetSelectionProvider(CreateTimelineSelectionProvider(*app, editorAccess));
        manager->Ui().Input().SetCurveParameters(
            [app, editorAccess](MmsUiCurveParametersV1& out, CurveRead mode) -> MmsResult {
                if (auto r = editorAccess()) return r;
                return interpolation_ui::ReadCurveParameters(*app, out, mode);
            }, interpolation_ui::PreviewCurveParameter,
            [app, editorAccess](const MmsUiCurveParametersV1& source, unsigned handle,
                    MmsUiGeometryPointV1 requested, MmsUiGeometryPointV1 effective) -> MmsResult {
                if (auto r = editorAccess()) return r;
                return interpolation_ui::CommitCurveParameter(*app, source, handle, requested, effective);
            });
        manager->Ui().Input().SetCurveSettings(
            [app, editorAccess](MmsUiCurveSettingsV1& out) -> MmsResult {
                if (auto r = editorAccess()) return r;
                return interpolation_ui::ReadCurveSettings(*app, out);
            },
            [app, editorAccess](const MmsUiCurveSettingsV1& source,
                    const MmsUiCurveOptionsV1& options) -> MmsResult {
                if (auto r = editorAccess()) return r;
                return interpolation_ui::CommitCurveSettings(*app, source, options);
            });
#endif
        manager->Ui().Catalog().SetPointerSource([app](MmsUiPointerStateV1& out) -> MmsResult {
            if (owner != app || closing || loadingProject) return MMS_E_NOT_READY;
            out.xPx = app->MouseX();
            out.yPx = app->MouseY();
            out.previousXPx = app->PreviousMouseX();
            out.previousYPx = app->PreviousMouseY();
            return MMS_OK;
        });
        manager->Ui().Catalog().SetViewportLockSink([app](bool locked) {
            if (locked) {
                ++app->pluginViewportLockCount;
            } else if (app->pluginViewportLockCount > 0) {
                --app->pluginViewportLockCount;
            }
        });
        manager->Ui().Catalog().SetCurveRateSource([app](MmsUiCurveRateStateV1& out) -> MmsResult {
            if (owner != app || closing || loadingProject) return MMS_E_NOT_READY;
            const auto& s = app->state;
            const auto& point = s.interpCurveControlCache;
            // Retain the last rate plot even when there is no active curve.
            // The editor draws downward, the SDK and copied keys use upward Y.
            out.flags = (s.interpCurveUniformFound ? MMS_UI_RATE_UNIFORM : 0u) |
                        (s.lightA[0] < 128 ? MMS_UI_RATE_HAS_COPY : 0u);
            out.dragHandle = static_cast<uint32_t>(app->PendingTimelineSelectionRow());
            out.controls = {point[0], uint8_t(127 - point[1]), point[2], uint8_t(127 - point[3])};
            // A native draft paints from its own controls. Keep the committed
            // cache intact so cancellation restores the previous snapshot.
            if (out.dragHandle) {
                const auto* plot = interpolation_ui::Current(app);
                if (plot && !plot->valueMode && plot->preview) {
                    const auto& a = plot->controls[0].design;
                    const auto& b = plot->controls[1].design;
                    out.controls = {uint8_t(a.x), uint8_t(127 - a.y), uint8_t(b.x), uint8_t(127 - b.y)};
                }
            }
            static_assert(sizeof(s.lightA) == 6 && sizeof(s.lightB) == 6 &&
                          sizeof(s.lightC) == 6 && sizeof(s.lightD) == 6);
            for (unsigned i = 0; i < std::size(out.clipboard); ++i)
                out.clipboard[i] = {s.lightA[i], s.lightB[i], s.lightC[i], s.lightD[i]};
            return MMS_OK;
        });
        manager->Ui().Catalog().SetCurveSource([app](interpolation_ui::Mapping& out) -> MmsResult {
            if (owner != app || closing || loadingProject) return MMS_E_NOT_READY;
            if (app->SceneMutationInProgress() || bake::UiLocked()) return MMS_E_BUSY;
#if !MMD_ORIGINAL_PROFILE
            if (NativeObjectOperationActive(app) || NativeObjectUiPending(app)) return MMS_E_BUSY;
#endif
            const auto* mapping = interpolation_ui::Current(app);
            if (!mapping) return MMS_E_NOT_READY;
            out = *mapping;
            return MMS_OK;
        });
        ui = std::make_unique<NativeUi>(manager->Ui(), app->MainWindow(), LogMessage, [app](const RECT& client) {
            const auto layout = MainPanelLayout(app, client.bottom);
            const auto hits = layout.TimelineHits(app->SidebarWidth());
            const bool visible = !app->FullscreenMode() && !app->sceneRecoveryPending;
            const bool interactive = visible && !app->PlaybackActive() && !app->SceneMutationInProgress();
            NativeEditorRegions regions{hits.ruler, hits.grid, hits.tracks, BottomCurveRect(app, client.bottom),
                visible, interactive, interactive && interpolation_ui::OffersInput(app)};
            // Use the native inverse DesignX/Y boundaries. Regions already
            // contain the enlarged first column and the excluded separators.
            for (int col = 1; col < 200; ++col) {
                const int x = layout.Pixels(6) + layout.Pixels(layout.FrameOrigin() + col * layout.FramePitch() - 6);
                if (x >= hits.grid.right) break;
                regions.columns.push_back(x);
            }
            for (int row = 1; row < 200; ++row) {
                const int y = layout.GridTop() + layout.Pixels(160 + row * 14 - kTimelineGridTop);
                if (y >= hits.grid.bottom) break;
                regions.rows.push_back(y);
            }
            return regions;
        });
        ui->SetCommandStateChanged([app](uint64_t revision) {
            MmsRevisionEventV1 payload{Header<MmsRevisionEventV1>(), revision};
            QueueBusinessEvent(app, MMS_EVENT_COMMAND_STATE_CHANGED, 1, &payload, sizeof(payload));
        });
        ui->SetLayoutPublished([app](const LayoutReservations& areas) -> MmsResult {
            if (closing || owner != app || !app->WindowLayoutReady() || app->SceneMutationInProgress()) return MMS_E_NOT_READY;
            toolbarHeight = areas.toolbarHeight;
            propertyAreaHeight = areas.propertyHeight;
            leftAreaWidth = areas.leftWidth;
            rightAreaWidth = areas.rightWidth;
            // Only the geometry that depends on the plugin strip changes.
            // Do not enter HandleWindowSize, FrameDriver or scene evaluation.
            return Boundary([&] {
                mikumikustudio::ui::LayoutBatch batch;
                RefreshMainWindowViewport(app);
                LayoutViewportPanels(app);
                const bool applied = batch.Commit();
                RECT damage{}; GetClientRect(app->MainWindow(), &damage);
                damage.left = ViewportLeftInset(app); damage.bottom = std::max(0, MainPanelLayout(app, damage.bottom).bottomTop + 3);
                mikumikustudio::ui::RepaintLayout(app->MainWindow(), batch.Changes(), damage);
                return applied ? MMS_OK : MMS_E_FAILED;
            });
        });
        if (!SetWindowSubclass(app->MainWindow(), Subclass, 0x4d4d5301, 0)) throw std::runtime_error("plugin lifetime hook failed");
#if !MMD_ORIGINAL_PROFILE
        // Failure only disables the future off-screen presenter. Existing UI
        // and plugin services remain usable. The message-only window is kept
        // after the main HWND is destroyed to retry failed GDI cleanup.
        if (GetWindowThreadProcessId(app->MainWindow(), nullptr) == GetCurrentThreadId() &&
            EnsureOffscreenCleanupWindow()) {
            offscreenRuntime = ProcessOffscreenGdiRuntime();
            if (offscreenRuntime) {
                if (offscreenShutdownPending) WakeOffscreenCleanup();
                else offscreenRuntimeReady = offscreenRuntime->Start();
            }
        }
#endif
        // The focused host test supplies an explicit package tree; production
        // always resolves PLUGINS next to the executable.
        const auto pluginRoot = [] {
            wchar_t value[32768]{};
            const DWORD length = GetEnvironmentVariableW(L"MMS_PLUGIN_TEST_DIR", value, _countof(value));
            return length && length < _countof(value) ? fs::path(value)
                : fs::path();
        }();
        progress_dialog::SetOwnerWindow(app->MainWindow());
        progress_dialog::SetDefaultUiLanguage(app->EnglishUI());
        {
            std::string cacheBytes;
            bool cacheEnabled = true;
            try {
                if (system_settings::ReadSection("cache", cacheBytes) == system_settings::Result::Ok) {
                    const auto sec = Json::Parse(cacheBytes);
                    const auto field = sec.object.find("enabled");
                    if (field != sec.object.end() && field->second.kind == Json::Boolean)
                        cacheEnabled = (field->second.text == "true");
                }
            } catch (...) {}
            SetEnvironmentVariableW(L"MMS_DISABLE_DISK_CACHE", cacheEnabled ? nullptr : L"1");
        }
        manager->Load(pluginRoot.empty() ? fs::path(module).parent_path() / L"plugins" : pluginRoot);
        if (const auto facade = GetModuleHandleW(L"MMDFacade.dll")) {
            const auto attached = AttachFacadeNativeClient(facade);
            if (attached != MMS_OK) LogMessage("Facade native client unavailable result=" + std::to_string(attached));
        }
        Refresh(app); return MMS_OK;
    });
    if (initialized != MMS_OK) {
        runtime_log::Write("PLUGIN_ABI initialization failed: %d", initialized);
        Shutdown();
    }
}
void Initialize(MMDApp* app) { InitializeRuntime(app, false); }
MmsResult AttachFacadeNativeClient(HMODULE module) noexcept {
    if (!manager || !owner || closing || !module) return MMS_E_NOT_READY;
    return manager->AttachInternalPlugin(module, "org.mikumikustudio.facade", Manager::MemberAccess::ReadWithLocalPose);
}
MmsResult MMS_CALL ProjectFacadeEditorFlags(void* destination, uint64_t bytes) noexcept {
    if (!destination || bytes != sizeof(MMDAppState)) return MMS_E_ARGUMENT;
    if (!manager || !owner || closing) return MMS_E_NOT_READY;
    if (GetWindowThreadProcessId(owner->MainWindow(), nullptr) != GetCurrentThreadId()) return MMS_E_THREAD;
    const auto module = GetModuleHandleW(L"MMDFacade.dll");
    if (!module) return MMS_E_NOT_READY;
    const auto project = reinterpret_cast<facade_native::ProjectEditorFlagsFn>(
        GetProcAddress(module, "MMSFacadeProjectEditorFlags"));
    const auto read = reinterpret_cast<decltype(&MMSFacadeReadModelRow)>(
        GetProcAddress(module, "MMSFacadeReadModelRow"));
    if (!project || !read) return MMS_E_UNSUPPORTED;
    uint32_t row = 0;
    if (auto result = read(&row)) return result;
    if (auto result = project(destination, bytes)) return result;
    // The caller owns an unpublished legacy image. The 9.32 field named
    // model_count follows the remembered model row even in camera mode.
    static_cast<MMDAppState*>(destination)->mainModelComboSelection = row;
    return MMS_OK;
}
std::unique_ptr<ScopedHostSceneEditSource> EnterFacadeEditSource(std::shared_ptr<SceneEditSourceProof> proof) {
    if (!manager || !owner || closing) return {};
    if (GetWindowThreadProcessId(owner->MainWindow(), nullptr) != GetCurrentThreadId()) return {};
    return manager->EnterHostSceneEditSource(std::move(proof));
}
namespace {
template<class Function> Function FacadeParentExport(const char* name) noexcept {
    if (!manager || !owner) return nullptr;
    if (GetWindowThreadProcessId(owner->MainWindow(), nullptr) != GetCurrentThreadId()) return nullptr;
    const auto module = GetModuleHandleW(L"MMDFacade.dll");
    return module ? reinterpret_cast<Function>(GetProcAddress(module, name)) : nullptr;
}
}
MmsResult ReadFacadeUiCoordApis(MmsUiGeometryApiV1* outGeo, MmsUiTimelineApiV1* outTl,
                                MmsUiCurveApiV1* outCurve, MmsUiCanvasGeometryApiV1* outCanvas) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadUiCoordApis)>("MMSFacadeReadUiCoordApis");
    return read ? read(outGeo, outTl, outCurve, outCanvas) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadePointerState(void*, MmsUiPointerStateV1* out) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadPointerState)>("MMSFacadeReadPointerState");
    const MmsResult r = read ? read(out) : MMS_E_NOT_READY;
    if (r == MMS_OK && out && owner &&
        (owner->shellActive || owner->hiddenWorkspaceRegions != 0 ||
         ui_scale::Percent() != 100 || owner->SidebarWidth() != 242)) {
        RECT client{};
        if (GetClientRect(owner->MainWindow(), &client) && client.right > 0 && client.bottom > 0) {
            MmsUiGeometryApiV1 geo{}; MmsUiTimelineApiV1 tl{};
            MmsUiCurveApiV1 curve{}; MmsUiCanvasGeometryApiV1 canvas{};
            LegacyCoordTargetBundle bundle{};
            if (ReadFacadeUiCoordApis(&geo, &tl, &curve, &canvas) == MMS_OK) {
                bundle.geometry = &geo;
                bundle.timeline = &tl;
                bundle.curve = &curve;
                bundle.canvasGeometry = &canvas;
            }
            bundle.viewportRect = owner->ViewportRect();
            bundle.viewportVisible = !IsRectEmpty(&bundle.viewportRect) &&
                                     (!owner->shellActive || owner->shellViewportVisible);
            ClassicMmdLayoutRef ref{};
            ref.clientWidth = client.right;
            ref.clientHeight = client.bottom;
            ref.firstFrame = owner->TimelineStartFrame();
            TranslateLivePointerStateToClassic(bundle, ref, *out);
        }
    }
    return r;
}
MmsResult MMS_CALL ReadFacadeCurveRateState(void*, MmsUiCurveRateStateV1* out) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadCurveRateState)>("MMSFacadeReadCurveRateState");
    return read ? read(out) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeTimeline(void*, MmsTimelineViewV1* out, MmsTimelineKeyV1* keys, uint32_t capacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadTimeline)>("MMSFacadeReadTimeline");
    return read ? read(out, keys, capacity) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeAccessoryTracks(void*, MmsAccessoryTracksV1* out, MmsAccessoryTrackV1* tracks,
                                           uint32_t capacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadAccessoryTracks)>("MMSFacadeReadAccessoryTracks");
    return read ? read(out, tracks, capacity) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeModelTracks(void*, MmsModelTracksV1* out, MmsModelTrackV1* tracks,
                                       uint32_t capacity, MmsModelTimelineKeyV1* keys, uint32_t keyCapacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadModelTracks)>("MMSFacadeReadModelTracks");
    return read ? read(out, tracks, capacity, keys, keyCapacity) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeModelTrackLabels(void*, MmsModelTrackLabelsV1* inout, MmsModelTrackLabelV1* labels,
                                            uint32_t capacity, char* text, uint32_t textCapacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadModelTrackLabels)>("MMSFacadeReadModelTrackLabels");
    return read ? read(inout, labels, capacity, text, textCapacity) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeBoneEdits(void*, MmsBoneEditsV1* inout, uint8_t* flags, uint32_t capacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadBoneEdits)>("MMSFacadeReadBoneEdits");
    return read ? read(inout, flags, capacity) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeLocalBones(void* context, MmsLocalPoseViewV1* inout, MmsLocalBonePoseV1* poses, uint32_t count) noexcept {
    return ReadFacadeLocalBonesWithIds(context, inout, poses, count, nullptr);
}
MmsResult MMS_CALL ReadFacadeLocalBonesWithIds(void*, MmsLocalPoseViewV1* inout, MmsLocalBonePoseV1* poses,
                                             uint32_t count, MmsId* ids) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadLocalBoneSamples)>("MMSFacadeReadLocalBoneSamples");
    return read ? read(inout, poses, count, ids) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeBoneKeys(void*, MmsBoneKeySetV1* inout, MmsRegisteredBoneKeyV1* rows, uint32_t capacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadBoneKeys)>("MMSFacadeReadBoneKeys");
    return read ? read(inout, rows, capacity) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeMorphKeys(void*, MmsMorphKeySetV1* inout, MmsRegisteredMorphKeyV1* rows, uint32_t capacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadMorphKeys)>("MMSFacadeReadMorphKeys");
    return read ? read(inout, rows, capacity) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeTrackStates(void*, MmsPoseTrackViewV1* view, MmsPoseTrackStateV1* rows, uint32_t capacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadTrackStates)>("MMSFacadeReadTrackStates");
    return read ? read(view, rows, capacity) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeDisplayKeys(void*, MmsDisplayKeySetV1* view, MmsRegisteredDisplayKeyV1* rows,
    uint32_t capacity, uint8_t* ik, uint32_t ikCapacity, MmsDisplayParentV1* parents, uint32_t parentCapacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadDisplayKeys)>("MMSFacadeReadDisplayKeys");
    return read ? read(view,rows,capacity,ik,ikCapacity,parents,parentCapacity) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeLocalMorphs(void*, MmsLocalMorphViewV1* view, float* rows, uint32_t capacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadLocalMorphs)>("MMSFacadeReadLocalMorphs");
    return read ? read(view, rows, capacity) : MMS_E_NOT_READY;
}
MmsResult ApplyFacadePoseBatch(const MmsPoseBatchV1& batch) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto apply = FacadeParentExport<decltype(&MMSFacadeApplyPoseBatch)>("MMSFacadeApplyPoseBatch");
    return apply ? apply(&batch) : MMS_E_NOT_READY;
}
MmsResult ApplyFacadeBoneKeys(const MmsBoneKeyBatchV1& batch) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto apply = FacadeParentExport<decltype(&MMSFacadeApplyBoneKeys)>("MMSFacadeApplyBoneKeys");
    return apply ? apply(&batch) : MMS_E_NOT_READY;
}
MmsResult ApplyFacadeMorphKeys(const MmsMorphKeyBatchV1& batch) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto apply = FacadeParentExport<decltype(&MMSFacadeApplyMorphKeys)>("MMSFacadeApplyMorphKeys");
    return apply ? apply(&batch) : MMS_E_NOT_READY;
}
MmsResult ApplyFacadeDisplayKeys(const MmsDisplayKeyBatchV1& batch) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto apply = FacadeParentExport<decltype(&MMSFacadeApplyDisplayKeys)>("MMSFacadeApplyDisplayKeys");
    return apply ? apply(&batch) : MMS_E_NOT_READY;
}
MmsResult MMS_CALL ReadFacadeModelMarks(void*, MmsModelMarksV1* inout, uint8_t* marks, uint32_t capacity) noexcept {
    if (closing) return MMS_E_NOT_READY;
    const auto read = FacadeParentExport<decltype(&MMSFacadeReadModelMarks)>("MMSFacadeReadModelMarks");
    return read ? read(inout, marks, capacity) : MMS_E_NOT_READY;
}
MmsResult CaptureFacadeAccessoryParents(const facade_native::ParentProjectionInput& input, MmsHandle& out) noexcept {
    const auto capture = FacadeParentExport<facade_native::CaptureAccessoryParentsFn>("MMSFacadeCaptureAccessoryParents");
    return capture ? capture(&input, &out) : MMS_E_NOT_READY;
}
MmsResult ApplyFacadeAccessoryParents(MmsHandle projection, const facade_native::ParentProjectionBlock* blocks,
    uint32_t count, uint32_t& changed) noexcept {
    const auto apply = FacadeParentExport<facade_native::ApplyAccessoryParentsFn>("MMSFacadeApplyAccessoryParents");
    return apply ? apply(projection, blocks, count, &changed) : MMS_E_NOT_READY;
}
MmsResult CancelFacadeAccessoryParents(MmsHandle projection) noexcept {
    const auto cancel = FacadeParentExport<facade_native::CancelAccessoryParentsFn>("MMSFacadeCancelAccessoryParents");
    return cancel ? cancel(projection) : MMS_E_NOT_READY;
}
MmsResult ReleaseFacadeAccessoryParents(MmsHandle projection) noexcept {
    const auto release = FacadeParentExport<facade_native::ReleaseAccessoryParentsFn>("MMSFacadeReleaseAccessoryParents");
    return release ? release(projection) : MMS_E_NOT_READY;
}
bool InitializeHistoryTestRuntime(MMDApp* app) noexcept {
    if (build_profile::original || !app || !app->MainWindow() || manager) return false;
    InitializeRuntime(app, true);
    return manager && owner == app && history;
}
void Shutdown() {
    // Native painting/layout and popup loops can pump messages without plugin
    // callback permissions. Retain their adapter until the outermost return;
    // STATE remains usable and the pending close is posted at that boundary.
    if (ui && ui->DeferClose(0, 0)) return;
    if (manager && (manager->ExecutingCallback() || manager->Ui().Input().Completing())) return;
#if !MMD_ORIGINAL_PROFILE
    if (NativeObjectOperationActive(owner)) return;
#endif
    if (closing || shutdownPreflight) return;
    shutdownPreflight = true;
    struct PreflightGuard { ~PreflightGuard() { shutdownPreflight = false; } } preflightGuard;
#if !MMD_ORIGINAL_PROFILE
    if (manager) manager->Ui().Input().Cancel(MMS_UI_CANCEL_STOPPING);
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
    curve_editor::SetGestureHost({});
#endif
#endif
    FinishD3D12VideoExport(owner);
    QuiesceD3D12Postprocess();
    // A prepared load blocks event dispatch. Cancel it while the app and all
    // plugin services are still alive, then deliver committed edit events
    // before setting the integration's closing flag or disabling history.
    CancelProjectLoad(owner);
    if (manager && !manager->FlushPropertyNotifications())
        runtime_log::Write("PLUGIN_ABI pending property notification could not be delivered before shutdown");
    closing = true;
#if !MMD_ORIGINAL_PROFILE
    legacy_undo::SetPublicationObserver(nullptr);
    if(owner)CancelViewportCameraGesture(*owner);
    if (offscreenRuntimeReady && offscreenRuntime) {
        offscreenRuntimeReady = false;
        offscreenShutdownPending = true;
        WakeOffscreenCleanup();
    }
#endif
    if (owner && owner->MainWindow()) {
        KillTimer(owner->MainWindow(), kHistoryUiRetry);
        KillTimer(owner->MainWindow(), kProjectRetry);
    }
    if (manager) manager->Ui().Refresh().PropertyRefresh().SetHistoryAvailable(false);
    if (manager) manager->Stop();
    ui.reset();
#if !MMD_ORIGINAL_PROFILE
    migrationBinding.reset();
    ForgetBoundObjectUi(owner);
#endif
    if (manager) {
        auto detached = manager->DetachEditHost();
        // A failed cancel callback clears pending entries and poisons history.
        // Retry only that completed cancellation; BUSY/THREAD remain attached.
        if (detached == MMS_E_FAILED) detached = manager->DetachEditHost();
        if (detached != MMS_OK) {
            runtime_log::Write("PLUGIN_ABI edit detach failed: %d; retaining host until process exit", detached);
            // The retained manager still references this exact host/storage.
            // Closing rejects later calls before accessing the application.
            history.release(); manager.release(); selectors.release();
#if !MMD_ORIGINAL_PROFILE
            historyCommandHost.release();
#endif
        }
    }
#if !MMD_ORIGINAL_PROFILE
    historyCommandHost.reset();
#endif
    if (history) history->SetPublicationSignal({});
    history.reset(); manager.reset(); selectors.reset(); projectEvents.clear();
    businessEvents.clear(); propertyProbeIds.clear(); deviceLost = false; deviceGeneration = 1;
    toolbarHeight = propertyAreaHeight = leftAreaWidth = rightAreaWidth = 0;
    owner = nullptr; historyUiPending = false;
    pendingEffects = HistoryEffects::None; historyUiGeneration = 0;
#if !MMD_ORIGINAL_PROFILE
    // No manager, presenter or app is live now. A failed close remains held
    // by the process-lifetime runtime and the independent retry window.
    PumpOffscreenCleanup();
#endif
}
#if !MMD_ORIGINAL_PROFILE
OffscreenGdiRuntimeCore<16>* OffscreenRuntimeForUi(MMDApp* app) noexcept {
    if (!app || app != owner || !offscreenRuntimeReady || !offscreenRuntime || closing ||
        !app->MainWindow() || GetWindowThreadProcessId(app->MainWindow(), nullptr) != GetCurrentThreadId() ||
        !OffscreenSafePoint()) return nullptr;
    return offscreenRuntime;
}
void RequestOffscreenCleanup(MMDApp* app) noexcept {
    if (!app || app != owner || closing || !offscreenRuntimeReady || !offscreenRuntime || !app->MainWindow() ||
        GetWindowThreadProcessId(app->MainWindow(), nullptr) != GetCurrentThreadId()) return;
    WakeOffscreenCleanup();
}
#endif
SharedHistory* NativeHistory(MMDApp* app) noexcept { return app == owner && !closing ? history.get() : nullptr; }
void RequestBoundHistoryUiRefresh(MMDApp* app, HistoryEffects effects) noexcept {
    if (!app || app != owner || closing || !app->MainWindow()) return;
    // The mask is accumulated, never applied here: this only schedules the
    // existing message-boundary consumer and cannot mark the project dirty.
    ++historyUiGeneration;
    pendingEffects = pendingEffects | effects;
    historyUiPending = true;
    PostMessageW(app->MainWindow(), kRefresh, 0, 0);
}
void Layout(MMDApp* app) {
    if (!ui || app != owner) return;
    const auto window = app->MainWindow();
    // A refused reentrant/thread call does not start a new publication and
    // must not invalidate the last completed layout.
    if (!window || GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId() ||
        closing || (manager && manager->InCallback()) || ui->Busy()) return;
    // Refresh may already have published geometry at this registry revision.
    // This explicit host pass can change its layout context, so even failure
    // during early measurement must retire that earlier snapshot and targets.
    if (manager) {
        manager->Ui().Refresh().SuspendTargets();
        manager->Ui().SuspendGeometry();
    }
    Boundary([&] {
        RECT rect{}; GetClientRect(app->MainWindow(), &rect);
        int left = ViewportLeftInset(app);
        const bool shown = !app->FullscreenMode() && !app->FloatingWindow();
        const int bottomTop = MainPanelLayout(app, rect.bottom).bottomTop;
        const auto rows = FitViewportToolbarRows(bottomTop, ui_scale::Percent());
        const int maximum = std::max(0, (bottomTop - rows.top - rows.bottom) / 3);
        const int availableWidth = std::max(0L, rect.right - left);
        ui->SetSideAreas({left, rows.top, rect.right, std::max(rows.top, bottomTop - rows.bottom)},
                         availableWidth / 3, shown);
        ui->SetPropertyArea(std::max(0, bottomTop), maximum, shown);
        toolbarHeight = ui->Layout(left, availableWidth, maximum, shown);
        ui->DetectCommandStateChanges();
        propertyAreaHeight = ui->PropertyAreaHeight();
        leftAreaWidth = ui->LeftAreaWidth();
        rightAreaWidth = ui->RightAreaWidth();
        return MMS_OK;
    });
}
bool BeginLayoutInteraction(MMDApp* app, std::uint32_t mounts, std::uint64_t& out) noexcept {
#if MMD_ORIGINAL_PROFILE
    if (!app) return false;
    out = 0; return true;
#else
    if (!app || !mounts || (mounts & ~HostLayoutAll)) return false;
    const auto window = app->MainWindow();
    if (!window || GetWindowThreadProcessId(window, nullptr) != GetCurrentThreadId()) return false;
    if (app != owner || !manager || !ui) { out = 0; return true; }
    if (closing || refreshing || manager->InCallback() || ui->Busy() ||
        app->SceneMutationInProgress() || !app->WindowLayoutReady()) return false;
    ScopedSceneCloseDeferral closeHold(*app);
    uint64_t token = 0;
    const auto result = Boundary([&]() -> MmsResult {
        const auto begun = manager->Ui().BeginHostLayout(mounts, token);
        if (begun) return begun;
        // The registry has blocked reacquisition before notifying observers.
        // Synchronously restore real HWNDs/reservations using the normal path.
        Refresh(app);
        if (closing || app != owner || !manager || !ui ||
            !manager->Ui().IsHostLayoutCurrent(mounts, token)) return MMS_E_STALE;
        if (!app->WindowLayoutReady() || app->SceneMutationInProgress() ||
            !manager->Ui().GeometryReady()) return MMS_E_NOT_READY;
        return MMS_OK;
    });
    if (result != MMS_OK) { EndLayoutInteraction(app, token); return false; }
    out = token; return true;
#endif
}
void EndLayoutInteraction(MMDApp* app, std::uint64_t token) noexcept {
#if !MMD_ORIGINAL_PROFILE
    // Tokens are process-unique. A stale completion cannot unlock another
    // registry after shutdown/reinitialization, even at the same app address.
    if (token && app == owner && manager) manager->Ui().EndHostLayout(token);
#endif
}
int ToolbarHeight(MMDApp* app) { return app && app == owner && !app->FullscreenMode() && !app->FloatingWindow() ? toolbarHeight : 0; }
int PropertyAreaHeight(MMDApp* app) { return app && app == owner && !app->FullscreenMode() && !app->FloatingWindow() ? propertyAreaHeight : 0; }
int LeftAreaWidth(MMDApp* app) { return app && app == owner && !app->FullscreenMode() && !app->FloatingWindow() ? leftAreaWidth : 0; }
int RightAreaWidth(MMDApp* app) { return app && app == owner && !app->FullscreenMode() && !app->FloatingWindow() ? rightAreaWidth : 0; }
void CurveMappingChanged(MMDApp* app, bool eligibilityChanged) noexcept {
    if (!app || app != owner || !manager || !ui || closing) return;
    // Revalidate a mounted canvas even when the mapping changed without a drag.
    const auto& input = manager->Ui().Input();
    if (eligibilityChanged || input.Active() || input.HasWorkspaceCanvas())
        manager->Ui().RequestPresentation();
}

void Refresh(MMDApp* app) {
    if (!ui || app != owner || refreshing || closing) return;
    if (manager && manager->InCallback()) { SetTimer(app->MainWindow(), kHistoryUiRetry, 16, nullptr); return; }
#if !MMD_ORIGINAL_PROFILE
    PumpOffscreenCleanup();
#endif
    refreshing = true;
    const auto old = toolbarHeight, oldProperties = propertyAreaHeight, oldLeft = leftAreaWidth, oldRight = rightAreaWidth;
    Boundary([&] { ui->Refresh(); Layout(app);
        if (toolbarHeight != old || propertyAreaHeight != oldProperties || leftAreaWidth != oldLeft || rightAreaWidth != oldRight)
            HandleWindowSize(app);
#if !MMD_ORIGINAL_PROFILE
        if ((historyUiPending || pendingEffects != HistoryEffects::None) && history && manager &&
            !manager->InCallback() && !app->SceneMutationInProgress()) {
            // Take this batch out before consuming it. A request enqueued by the
            // consumer (or by a nested publication) must survive to the next safe
            // point instead of being cleared by a tail assignment.
            const auto batch = pendingEffects;
            const auto generation = historyUiGeneration;
            pendingEffects = HistoryEffects::None;
            bool refreshed = false;
            try {
                refreshed = RefreshBoundHistoryUi(*app, *history, batch);
            } catch (...) {
                // Keep this batch and anything requested while it ran.
                pendingEffects = pendingEffects | batch;
                throw;
            }
            if (refreshed) {
                // A new request during consumption re-armed the flag itself.
                historyUiPending = historyUiGeneration != generation;
            } else {
                // Refused or failed control writes stay retryable.
                pendingEffects = pendingEffects | batch;
                historyUiPending = true;
            }
        }
#endif
        if (manager && !manager->InCallback()) manager->SaveUiPreferences();
        if (history && manager && !manager->InCallback() && !app->SceneMutationInProgress()) history->Collect(); return MMS_OK; });
    refreshing = false;
}
bool HandleCommand(unsigned id) { bool handled = false; Boundary([&] { if (ui) handled = ui->Command(id); return MMS_OK; }); return handled; }
std::string ShortcutConflict(unsigned key, unsigned modifiers, bool viewport) {
    if (!manager || closing) return {};
    if (auto id = manager->ShortcutConflict(key, modifiers, viewport); !id.empty()) return id;
    // A layout shortcut runs on key down, before a held function key can
    // become part of a viewport click. Its scope is global or viewport.
    if (modifiers & MMS_UI_KEYMOD_FUNCTION_MASK) {
        key = VK_F1 + (modifiers >> 8) - 1;
        modifiers = 0;
    }
    const auto& registry = manager->Ui();
    for (const auto& [id, element] : registry.elements) {
        if (!element.nativeObserved && element.key == key && element.modifiers == modifiers &&
            registry.EffectiveLayout(element).visible) return id;
    }
    return {};
}
bool HandleShortcut(unsigned key, bool viewportFocused) {
    unsigned modifiers = ((GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0) | ((GetKeyState(VK_SHIFT) & 0x8000) ? 2 : 0) | ((GetKeyState(VK_MENU) & 0x8000) ? 4 : 0);
    bool handled = false; Boundary([&] { if (ui) handled = ui->Shortcut(key, modifiers, viewportFocused); return MMS_OK; }); return handled;
}
bool HandleDialogMessage(MSG* message) {
    return !closing && ((manager && manager->HandleDx12EditorMessage(message)) ||
                       (ui && ui->DialogMessage(message)));
}
#if !MMD_ORIGINAL_PROFILE
bool UiPointerActive(const MMDApp* app) noexcept {
    return app && app == owner && manager && manager->Ui().Input().Active();
}
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
// Internal isolated-host tests use the production WndProc and replace only
// digitizer sampling. No plugin service or exported symbol exposes the seam.
bool SetEditorGestureTestSource(MMDApp* app, mms_gesture::WindowsSource source) noexcept {
    if (!isolated_test_desktop::active || !app || app != owner || !manager || !ui ||
        manager->InCallback() || GetWindowThreadProcessId(app->MainWindow(), nullptr) != GetCurrentThreadId())
        return false;
    manager->Ui().Input().SetGestureSource(source);
    return true;
}
#endif
bool PaintWorkspaceCanvas(MMDApp* app, HDC dc, const RECT& dirty, const RECT& canvas, size_t slot) noexcept {
    return app && app == owner && manager && ui && !closing && !loadingProject &&
        !app->SceneMutationInProgress() && app->WindowLayoutReady() &&
        manager->Ui().Input().PaintWorkspaceCanvas(dc, dirty, canvas, slot);
}
void PaintUiLayers(MMDApp* app, HDC dc, const RECT& dirty) noexcept {
    if (app && app == owner && manager && ui && !closing && !loadingProject &&
        !app->SceneMutationInProgress() && app->WindowLayoutReady())
        manager->Ui().Paint().Replay(dc, dirty);
}
bool HandleUiPointer(MMDApp* app, HWND window, UINT message, WPARAM wp, LPARAM lp, bool hostAvailable) noexcept {
    return DispatchUiPointer(app, window, message, wp, lp, hostAvailable, nullptr);
}
bool HandleShellNcHitTest(MMDApp* app, HWND window, LPARAM lp, LRESULT& outHit) noexcept {
    if (!app || app != owner || !manager || !ui || closing || window != app->MainWindow() || !app->shellActive)
        return false;
    const int32_t sx = static_cast<short>(LOWORD(lp));
    const int32_t sy = static_cast<short>(HIWORD(lp));
    int32_t hit = MMS_UI_NCHIT_DEFAULT;
    if (!manager->Ui().Input().ShellNcHitTest(sx, sy, hit)) return false;
    outHit = static_cast<LRESULT>(hit);
    return true;
}
bool ShellBlocksViewportInput(MMDApp* app, HWND window, UINT message, WPARAM wp, LPARAM lp) noexcept {
    if (!app || app != owner || !manager || !ui || closing || window != app->MainWindow() || !app->shellActive)
        return false;
    const bool wheel = message == WM_MOUSEWHEEL || message == WM_MOUSEHWHEEL;
    const bool mouse = wheel || message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK ||
        message == WM_RBUTTONDOWN || message == WM_RBUTTONDBLCLK ||
        message == WM_MBUTTONDOWN || message == WM_MBUTTONDBLCLK || message == WM_MOUSEMOVE;
    if (!mouse) return false;
    POINT pt{static_cast<short>(LOWORD(lp)), static_cast<short>(HIWORD(lp))};
    if (wheel && !ScreenToClient(window, &pt)) return false;
    const RECT vp = app->ViewportRect();
    const bool inViewport = !IsRectEmpty(&vp) && PtInRect(&vp, pt);
    if (app->shellViewportVisible && !inViewport) return false;
    const uint32_t mods = ((wp & MK_SHIFT) ? MMS_UI_POINTER_SHIFT : 0u) |
                          ((wp & MK_CONTROL) ? MMS_UI_POINTER_CONTROL : 0u) |
                          ((message == WM_LBUTTONDBLCLK || message == WM_RBUTTONDBLCLK || message == WM_MBUTTONDBLCLK) ? MMS_UI_POINTER_DOUBLE : 0u);
    return manager->Ui().Input().ShellViewportInputConsumed(static_cast<uint32_t>(message), pt.x, pt.y, mods);
}
void SetShellViewportSurfaceProvider(MMDApp* app, const ShellViewportSurfaceProvider* provider) noexcept {
    if (!app || app != owner || !manager || !ui || closing) return;
    if (!provider || !provider->queryCaps || !provider->acquire) {
        manager->Ui().Input().SetWorkspaceShellSurfaceHost({});
        return;
    }
    const auto copy = *provider;
    WorkspaceShellSurfaceHost host{};
    host.queryCaps = [copy](uint32_t& caps, uint64_t& gen) -> MmsResult {
        return copy.queryCaps(copy.context, &caps, &gen);
    };
    host.acquire = [copy](MmsHandle lease, MmsUiShellViewportSurfaceV1& out) -> MmsResult {
        return copy.acquire(copy.context, lease, &out);
    };
    host.release = [copy](MmsHandle lease) {
        if (copy.release) copy.release(copy.context, lease);
    };
    manager->Ui().Input().SetWorkspaceShellSurfaceHost(std::move(host));
}
static bool DispatchUiPointer(MMDApp* app, HWND window, UINT message, WPARAM wp, LPARAM lp,
                              bool hostAvailable, HWND panel) noexcept {
    if (!app || app != owner || !manager || !ui || window != app->MainWindow()) return false;
    auto& input = manager->Ui().Input();
    // HasRegions includes a pending release from a cancelled click. Keep
    // synchronous capture-loss delivery even as the last region goes away.
    if (message != WM_CAPTURECHANGED && !input.HasRegions() && !input.Active()
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
        && !UiInputRouter::IsGestureMessage(message)
#endif
    ) return false;
    const bool pointer =
#if defined(MMS_ENABLE_UI_GESTURES) && MMS_ENABLE_UI_GESTURES
                         UiInputRouter::IsGestureMessage(message) ||
                         (message >= WM_RBUTTONDOWN && message <= WM_MOUSEHWHEEL) ||
#endif
                         message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK ||
                         message == WM_MOUSEMOVE || message == WM_LBUTTONUP;
    if (pointer) {
        hostAvailable = hostAvailable && !closing && !shutdownPreflight && !loadingProject &&
            !app->sceneRecoveryPending && !app->SceneMutationInProgress() && app->WindowLayoutReady() &&
            !app->FullscreenMode() && !app->PlaybackActive() && !app->FrameStepPlayback() &&
            !app->RecordingWindow() && !app->state.recordPlaybackStartPending &&
            !app->sidebarSizing.preparing && !app->sidebarSizing.active &&
            !app->bottomPanelSizing.preparing && app->bottomPanelSizing.dragging < 0 &&
            !app->audioTimelineDrag.active && !app->SelectionBoxDragging() &&
            app->PendingTimelineSelectionRow() == TimelineSelectionRow::None &&
            app->InteractionDragMode() == ViewportDragMode::None &&
            !refreshing && !ui->Busy() && !manager->InCallback();
    }
    ScopedSceneCloseDeferral hold(*app);
    return input.Dispatch(window, message, wp, lp, hostAvailable, panel);
}
#endif
bool InCallback() { return manager && manager->InCallback(); }
bool CanRefreshRecovery(MMDApp* app) noexcept {
    return !manager || owner != app || manager->CanRefreshRecovery();
}
bool HasDx12ViewportPass() noexcept { return manager && manager->HasDx12ViewportPass(); }
bool IsDx12PathTracingPreview(bool video) noexcept { return manager && manager->IsDx12PathTracingPreview(video); }
bool HasDx12FramePrepare(bool video) noexcept { return manager && manager->HasDx12FramePrepare(video); }
bool HasDx12VideoExportPass(std::uint32_t mode) noexcept { return manager && manager->HasDx12VideoExportPass(mode); }
std::int32_t BeginDx12VideoExport(std::uint64_t generation, std::uint32_t mode, std::uint64_t previewGeneration) noexcept {
    return manager ? manager->BeginDx12VideoExport(generation, mode, previewGeneration) : MMS_E_NOT_READY;
}
void EndDx12VideoExport(std::uint64_t generation) noexcept {
    if (manager) manager->EndDx12VideoExport(generation);
}
void ReadDx12Carriers(const wchar_t* project, const MmsDx12SceneObjectV1* objects,
                      std::uint32_t count, std::uint8_t* consumed) noexcept {
    if (manager) manager->ReadDx12Carriers(project, objects, count, consumed);
}
std::int32_t RecordDx12ViewportPass(const MmsDx12ViewportFrameV1& frame,
    const MmsDx12EffectClocksV1& clocks, const MmsSpan& styles, const MmsSpan& materialShadows,
    const MmsDx12SceneTargetsV1& outputs, const MmsSpan& postprocessImages,
    const MmsDx12VideoSampleInfoV1* video) noexcept {
    return manager ? manager->RecordDx12ViewportPass(frame, clocks, styles, materialShadows, outputs,
        postprocessImages, video) : MMS_E_NOT_READY;
}
std::int32_t RecordDx12ViewportPreprocess(const MmsDx12ViewportFrameV1& frame,
    const MmsDx12EffectClocksV1& clocks, const Dx12SceneTargetSink* targets,
    const MmsDx12VideoSampleInfoV1* video) noexcept {
    return manager ? manager->RecordDx12ViewportPreprocess(frame, clocks, targets, video) : MMS_E_NOT_READY;
}
std::int32_t PrepareDx12ViewportFrame(const MmsDx12ViewportFrameV1& frame,
    const MmsDx12EffectClocksV1& clocks, const Dx12SceneTargetSink* targets,
    const MmsDx12VideoSampleInfoV1* video) noexcept {
    return manager ? manager->PrepareDx12ViewportFrame(frame, clocks, targets, video) : MMS_E_NOT_READY;
}
bool HasDx12LayerProducers() noexcept {
    return manager && manager->HasDx12LayerProducers();
}
std::int32_t RecordDx12LayerProducers(const MmsDx12ViewportFrameV1& frame,
    const MmsDx12EffectClocksV1& clocks, const MmsSpan& styles, const MmsSpan& materialShadows,
    const MmsDx12VideoSampleInfoV1* video, std::uint64_t radianceRevision,
    const Dx12PostprocessCommandSink& sink) noexcept {
    return manager ? manager->RecordDx12LayerProducers(frame, clocks, styles, materialShadows, video,
                                                       radianceRevision, sink) : MMS_E_NOT_READY;
}
void ClearDx12FrameLayers() noexcept {
    if (manager) manager->ClearDx12FrameLayers();
}
std::int32_t QueryDx12FrameLayer(const char* name, MmsDx12FrameLayerV1& out) noexcept {
    return manager ? manager->QueryDx12FrameLayer(name, out) : MMS_E_NOT_FOUND;
}
std::int32_t QueryDx12FrameLayers(MmsDx12FrameLayerListV1& out) noexcept {
    return manager ? manager->QueryDx12FrameLayers(out) : MMS_E_NOT_READY;
}
void RetireDx12Viewport(std::uint64_t generation) noexcept {
    if (manager) manager->RetireDx12Viewport(generation);
}
bool HasGpuDx12Deformers(std::uint32_t stage) noexcept {
    return manager && manager->HasGpuDx12Deformers(stage);
}
std::int32_t EvaluateGpuDx12Deformers(std::uint32_t stage, const MmsDx12DeformerFrameV1& frame) noexcept {
    return manager ? manager->EvaluateGpuDx12Deformers(stage, frame) : MMS_E_NOT_READY;
}
bool HasDx12Postprocess(uint32_t exportMode) noexcept { return manager && manager->HasDx12Postprocess(exportMode); }
MmsResult RecordDx12Postprocess(MmsDx12PostprocessFrameV1 frame, const Dx12PostprocessCommandSink& sink) noexcept {
    return manager ? manager->RecordDx12Postprocess(frame, sink) : MMS_E_NOT_READY;
}
void RetireDx12Postprocess(std::uint64_t generation) noexcept {
    if (manager) manager->RetireDx12Postprocess(generation);
}
bool HasDx12MaterialSelectors(std::uint32_t minimumMinor) noexcept {
    return manager && manager->HasDx12MaterialSelectors(minimumMinor);
}
bool SelectingDxfxMaterial() noexcept { return manager && manager->SelectingDxfxMaterial(); }
ID3D12PipelineState* SelectDx12Material(const MmsDx12MaterialDrawV1& draw, bool* programReady, std::uint32_t mode) noexcept {
    return manager ? manager->SelectDx12Material(draw, programReady, mode) : nullptr;
}
bool CloseBlocked(MMDApp* app) noexcept {
    if (owner != app) return false;
#if !MMD_ORIGINAL_PROFILE
    if (NativeObjectOperationActive(app)) return true;
#endif
    return closing || shutdownPreflight || refreshing || (manager && manager->InCallback()) || (ui && ui->Busy());
}

struct ProjectSave::Impl {
    enum class Stage { Captured, Publishing, Published, Failed, Completed, FrozenPublished };
    MMDApp* app = nullptr;
    MMDApp* runtimeOwner = nullptr;
    Manager* capturedManager = nullptr;
    DWORD thread = GetCurrentThreadId();
    std::uint64_t binding = 0;
    PluginProject data;
    StoredRecords storeRecords;
    StorageSaveBatch serializers;
    std::wstring destination;
    bool copy = false;
    std::uint64_t frozenRequestId = 0;
    std::uint64_t sceneGeneration = 0, sceneRevision = 0, historyBinding = 0, historyRevision = 0;
    bool frozenSceneAvailable = false;
    std::atomic<Stage> stage{Stage::Captured};
    uint64_t effectProvider = 0;
    bool legacyEffects = false;
    std::unique_ptr<const effect_save::CapturedEffects> effects;
    std::unique_ptr<effect_save::CompletionTracker> effectCompletion;
    effect_save::PublishedPair effectPublication;

    effect_save::LiveIdentity ObserveEffects() const;
    std::optional<effect_save::CaptureIdentity> ObserveSceneIdentity() const;
};

std::optional<effect_save::CaptureIdentity> ProjectSave::Impl::ObserveSceneIdentity() const {
    if (manager.get() != capturedManager || owner != runtimeOwner || closing ||
        runtimeBinding != binding || app->SceneMutationInProgress()) return {};
    effect_save::CaptureIdentity identity;
    identity.sceneGeneration = app->SceneGeneration();
    identity.sceneRevision = app->SceneRevision();
#if !MMD_ORIGINAL_PROFILE
    identity.historyBinding = BoundNativePoseGeneration(app);
    if (auto* bound = BoundNativePoseHistory(app); bound && bound->Revision(identity.historyRevision) != MMS_OK)
        return {};
#endif
    for (unsigned slot = 0; slot < kModelSlotCount; ++slot)
        if (const auto* model = app->ModelSlot(slot)) identity.objectIds.push_back(SceneObjectIdentity(model).generation);
    for (unsigned slot = 0; slot < 255; ++slot)
        if (const auto* accessory = app->AccessorySlot(slot)) identity.objectIds.push_back(SceneObjectIdentity(accessory).generation);
    return identity;
}

effect_save::LiveIdentity ProjectSave::Impl::ObserveEffects() const {
    if (!manager || owner != app) return {};
    auto identity = ObserveSceneIdentity();
    if (!identity) return {};
    MmsProjectEffectsStateV1 state{Header<MmsProjectEffectsStateV1>(), 0, 0, 0};
    const bool available = manager->InvokeProjectEffects(effectProvider, [&](const auto& provider) {
        return provider.state(provider.context, &state);
    }) == MMS_OK && Valid(&state);
    if (available) {
        identity->providerInstance = effectProvider;
        identity->effectRevision = state.revision;
    }
    return {std::move(*identity), available};
}

namespace {
MmsProjectEffectsRequestV1 EffectProviderRequest(const effect_save::Request& request) {
    return {Header<MmsProjectEffectsRequestV1>(), request.requestId, request.identity.effectRevision,
        request.pmmPath.c_str(), request.emmPath.c_str(),
        request.kind == effect_save::SaveKind::Backup ? MMS_PROJECT_EFFECTS_BACKUP : 0u, 0u};
}

bool ValidFrozenEmm(effect_save::EffectBytes bytes) {
    namespace emm = native_mesh::legacy_mme_assignment_text::detail;
    const std::string_view text(reinterpret_cast<const char*>(bytes.data), bytes.size);
    constexpr std::string_view header = "[Info]\r\nVersion = 3\r\n";
    if (text.find('\0') != text.npos || text.substr(0, header.size()) != header) return false;
    const auto sections = emm::FindSections(text);
    if (!sections || !sections->objects || !sections->effect) return false;
    const auto first = emm::ReadLine(text, sections->effect->begin).text;
    const auto equals = first.find('=');
    return equals != first.npos && emm::Trim(first.substr(0, equals)) == "Default" &&
        !emm::Trim(first.substr(equals + 1)).empty();
}
}
ProjectSave::ProjectSave(MMDApp* app) : ProjectSave(app, nullptr, 0) {}
ProjectSave::ProjectSave(MMDApp* app, const wchar_t* destination, uint32_t kind) : impl_(std::make_unique<Impl>()) {
    if (!app || (app->MainWindow() && GetWindowThreadProcessId(app->MainWindow(), nullptr) != impl_->thread))
        throw std::runtime_error("project save capture requires the UI thread");
    if(app->SceneMutationInProgress() || (manager && owner==app && manager->InCallback()))throw std::runtime_error("project save during callback or scene mutation");
    auto* journal = owner == app ? history.get() : nullptr;
#if !MMD_ORIGINAL_PROFILE
    if (!journal) journal = BoundNativePoseHistory(app);
    if (NativeObjectOperationActive(app) || NativeObjectUiPending(app)) throw std::runtime_error("object UI refresh pending");
#endif
    // Capture may run under the save edit gate, so use the read-only admission
    // probe. A pending applied native edit can already have temporary live
    // values which are still cancellable and must never reach a saved pair.
    if (journal && journal->CheckNativeNavigation() != MMS_OK)
        throw std::runtime_error("project save during a pending history transaction");
    impl_->sceneGeneration=app->SceneGeneration();
    impl_->sceneRevision=app->SceneRevision();
    // A verified effect capture must also identify this particular plugin
    // serializer snapshot. Failure to observe the frozen boundary does not
    // change legacy SAVE-01 serializer behavior.
    const auto observeHistory=[&](std::uint64_t& revision) noexcept {
        try {
#if !MMD_ORIGINAL_PROFILE
            auto* bound=BoundNativePoseHistory(app);
            return !bound || bound->Revision(revision)==MMS_OK;
#else
            (void)revision;
            return true;
#endif
        } catch (...) { return false; }
    };
#if !MMD_ORIGINAL_PROFILE
    impl_->historyBinding=BoundNativePoseGeneration(app);
#endif
    const bool observed=observeHistory(impl_->historyRevision);
    if(currentProject.projectId.empty())currentProject.projectId=StorageId();
    impl_->app = app; impl_->data = currentProject;
    impl_->runtimeOwner = owner; impl_->capturedManager = manager.get(); impl_->binding = runtimeBinding;
    if (manager && owner == app) {
        auto& batch = impl_->serializers;
        if (destination) {
            batch.destination = destination;
            batch.kind = kind;
            batch.generation = impl_->sceneGeneration;
        }
        try {
            const auto r = manager->Storage().Capture(impl_->data.records, destination ? &batch : nullptr);
            if (r) throw std::runtime_error("plugin serializer save returned " + std::to_string(r));
            impl_->storeRecords = impl_->data.records;
        } catch (...) {
            FinishSerializers(false);
            throw;
        }
    }
    std::uint64_t historyRevision=0;
    impl_->frozenSceneAvailable=observed && impl_->sceneGeneration &&
        app->SceneGeneration()==impl_->sceneGeneration && app->SceneRevision()==impl_->sceneRevision &&
        observeHistory(historyRevision) && historyRevision==impl_->historyRevision;
#if !MMD_ORIGINAL_PROFILE
    impl_->frozenSceneAvailable=impl_->frozenSceneAvailable &&
        BoundNativePoseGeneration(app)==impl_->historyBinding;
#endif
}
ProjectSave::~ProjectSave() { FinishSerializers(false); }

void ProjectSave::FinishSerializers(bool published) noexcept {
    if (impl_->serializers.participants.empty() || GetCurrentThreadId() != impl_->thread ||
        runtimeBinding != impl_->binding || !manager || manager.get() != impl_->capturedManager ||
        owner != impl_->app || closing || manager->InCallback() || impl_->app->SceneMutationInProgress()) return;
    manager->Storage().FinishSave(impl_->serializers, published ? MMS_OK : MMS_E_FAILED);
}

bool ProjectSave::CanPublishTo(const wchar_t* destination) const noexcept {
    if (!destination || !*destination) return false;
    if (!impl_->serializers.destination.empty() && _wcsicmp(impl_->serializers.destination.c_str(), destination)) return false;
    const auto& source=impl_->data.unreadableSidecarSource;
    if (source.empty()) return true;
    try {
        const auto target=fs::absolute(destination);
        if (SamePath(source,target)) return false;
        std::error_code error;
        if (fs::equivalent(source,target,error)) return false;
        return !fs::equivalent(PluginSidecar(source),PluginSidecar(target),error);
    } catch (...) {
        return false;
    }
}

bool ProjectSave::CaptureEffects(const wchar_t* destination, bool copy, bool numbered, bool captureLegacyBackupEffects) {
    if (!pmm_paths::IsProject(destination)) return true;
    if (manager && owner == impl_->app) impl_->effectProvider = manager->ProjectEffectsProvider();
    const bool legacy = !impl_->effectProvider && (!copy || captureLegacyBackupEffects) &&
        CanFreezeLegacyMmeAssignments(*impl_->app);
    if (!impl_->effectProvider && !legacy) return true;

    std::uint64_t providerRevision = 0;
    if (!legacy) {
        MmsProjectEffectsStateV1 state{Header<MmsProjectEffectsStateV1>(), 0, 0, 0};
        const auto described = manager->InvokeProjectEffects(impl_->effectProvider, [&](const auto& provider) {
            return provider.state(provider.context, &state);
        });
        if (described != MMS_OK || !Valid(&state)) {
            runtime_log::Write("SAVE-02: could not read effect provider state during capture (result=%d)", described);
            return false;
        }
        if (!state.enabled || !state.hasDocument) return true;
        providerRevision = state.revision;
    }
    if (!impl_->frozenSceneAvailable) return false;

    const auto observe = [&]() -> std::optional<effect_save::CaptureIdentity> {
        if (legacy) {
            if (!CanFreezeLegacyMmeAssignments(*impl_->app)) return {};
            auto identity = impl_->ObserveSceneIdentity();
            if (identity) identity->providerInstance = reinterpret_cast<std::uintptr_t>(LegacyMmeModule());
            return identity;
        }
        auto current = impl_->ObserveEffects();
        return current.providerAvailable ? std::optional{std::move(current.identity)} : std::nullopt;
    };
    const auto live = observe();
    if (!live || live->effectRevision != providerRevision ||
        live->sceneGeneration != impl_->sceneGeneration || live->sceneRevision != impl_->sceneRevision ||
        live->historyBinding != impl_->historyBinding || live->historyRevision != impl_->historyRevision)
        return false;

    static uint64_t next = 0;
    const bool saveAs = _wcsicmp(destination, impl_->app->EnvFileName()) != 0;
    const auto kind = copy ? effect_save::SaveKind::Backup : numbered ? effect_save::SaveKind::Incremental :
        saveAs ? effect_save::SaveKind::SaveAs : effect_save::SaveKind::Manual;
    effect_save::Request request{++next, *live, destination, pmm_paths::Effect(destination).wstring(), kind, true};
    static effect_save::CaptureAdmission admission;
    effect_save::CaptureCallbacks callbacks;
    callbacks.observe = observe;
    callbacks.freeze = [&](const auto& expected, effect_save::CaptureSink& sink) {
        if (legacy) {
            std::vector<std::uint8_t> bytes;
            if (!FreezeLegacyMmeAssignments(*impl_->app, bytes) || !sink.Begin(bytes.size()) ||
                !sink.Append(bytes.data(), bytes.size())) return effect_save::FreezeResult{};
            return effect_save::FreezeResult{effect_save::FreezeStatus::Frozen, expected.identity};
        }
        const auto providerRequest = EffectProviderRequest(expected);
        const MmsProjectEffectsSinkV1 output{&sink, [](void* context, MmsBytes bytes) -> MmsResult {
            auto& target = *static_cast<effect_save::CaptureSink*>(context);
            if (bytes.bytes > effect_save::MaximumEffectBytes) return MMS_E_MEMORY;
            const auto size = static_cast<std::size_t>(bytes.bytes);
            return target.Begin(size) && target.Append(bytes.data, size) ? MMS_OK : MMS_E_FAILED;
        }};
        const auto result = manager->InvokeProjectEffects(impl_->effectProvider, [&](const auto& provider) {
            return provider.freeze(provider.context, &providerRequest, &output);
        });
        if (result == MMS_E_CANCELLED) return effect_save::FreezeResult{effect_save::FreezeStatus::Cancelled, {}};
        if (result != MMS_OK) return effect_save::FreezeResult{effect_save::FreezeStatus::Failed, {}};
        return effect_save::FreezeResult{effect_save::FreezeStatus::Frozen, expected.identity};
    };
    callbacks.validate = [](const auto&, auto bytes) { return ValidFrozenEmm(bytes); };
    callbacks.sha256 = [](auto bytes, auto& digest) { digest = FrozenEffectSha256(bytes); return true; };
    auto captured = admission.Capture(request, effect_save::MaximumEffectBytes, callbacks);
    if (!captured.snapshot) {
        runtime_log::Write("SAVE-02: effect capture refused (%d)", static_cast<int>(captured.status));
        return false;
    }
    if (!legacy) {
        impl_->effectCompletion = std::make_unique<effect_save::CompletionTracker>(request);
        if (!impl_->effectCompletion->StartWrite(request.requestId)) return false;
    }
    impl_->legacyEffects = legacy;
    impl_->effects = std::move(captured.snapshot);
    return true;
}

bool ProjectSave::HasCapturedEffects() const noexcept { return impl_->effects != nullptr; }

bool ProjectSave::CapturedEffectsCurrent() const noexcept {
    try {
        if (impl_->legacyEffects) {
            // Old MME has no revision query. Its synchronous writer captures
            // the live assignments without changing the loaded document.
            std::vector<std::uint8_t> current;
            if (!FreezeLegacyMmeAssignments(*impl_->app, current)) return false;
            const auto saved = impl_->effects->Bytes();
            return current.size() == saved.size && std::memcmp(current.data(), saved.data, saved.size) == 0;
        }
        if (!impl_->effectCompletion) return true;
        const auto live = impl_->ObserveEffects();
        return impl_->effectCompletion->AllowsClearCapturedDirty(live.identity, live.providerAvailable);
    } catch (...) { return false; }
}

bool ProjectSave::AdoptEffectProjectPath(const wchar_t* destination) const noexcept {
    if (!impl_->effectProvider) return true;
    if (!manager || owner != impl_->app || runtimeBinding != impl_->binding ||
        impl_->app->SceneGeneration() != impl_->sceneGeneration) return false;
    return manager->InvokeProjectEffects(impl_->effectProvider, [&](const auto& provider) {
        return provider.projectPathChanged(provider.context, destination);
    }) == MMS_OK;
}

bool ProjectSave::PublishDisk(const wchar_t* staged, const wchar_t* destination, bool copy, bool keepPrevious, bool numberedManualVersions) noexcept {
    if (!staged || !*staged || !CanPublishTo(destination)) return false;
    if (impl_->effects)
        return PublishFrozenDisk(staged, -1, destination, copy, keepPrevious);
    auto expected = Impl::Stage::Captured;
    if (!impl_->stage.compare_exchange_strong(expected, Impl::Stage::Publishing)) return false;
    try {
        impl_->destination = destination; impl_->copy = copy;
        // An incremental save publishes a fresh unique path; it must neither
        // replace an existing project nor shift the .pmm1 history chain.
        PublishProjectPair(fs::absolute(destination),fs::absolute(staged),impl_->data,
            copy || numberedManualVersions,{},keepPrevious && !numberedManualVersions);
        impl_->stage.store(Impl::Stage::Published, std::memory_order_release);
        return true;
    } catch (const std::exception& e) {
        runtime_log::Write("PLUGIN_ABI project save failed: %s", e.what());
        try { RecoverProjectPair(fs::absolute(destination)); }
        catch (const std::exception& recovery) { runtime_log::Write("PLUGIN_ABI project recovery pending: %s", recovery.what()); }
        catch (...) { runtime_log::Write("PLUGIN_ABI project recovery pending after an unknown exception"); }
    } catch (...) {
        runtime_log::Write("PLUGIN_ABI project save failed with an unknown exception");
    }
    impl_->stage.store(Impl::Stage::Failed, std::memory_order_release);
    return false;
}
bool ProjectSave::PublishFrozenDisk(int stagedFd, const wchar_t* destination, bool copy, bool keepPrevious) noexcept {
    return stagedFd >= 0 && PublishFrozenDisk(nullptr, stagedFd, destination, copy, keepPrevious);
}
bool ProjectSave::PublishFrozenDisk(const wchar_t* staged, int stagedFd, const wchar_t* destination,
    bool copy, bool keepPrevious) noexcept {
    if (!impl_->effects || !CanPublishTo(destination)) return false;
    const auto& captured = *impl_->effects;
    const auto& request=captured.GetRequest();
    const auto kind=request.kind;
    const auto& identity=request.identity;
    if (copy!=(kind==effect_save::SaveKind::Backup) || !impl_->frozenSceneAvailable ||
        identity.sceneGeneration!=impl_->sceneGeneration || identity.sceneRevision!=impl_->sceneRevision ||
        identity.historyBinding!=impl_->historyBinding || identity.historyRevision!=impl_->historyRevision) return false;
    auto expected=Impl::Stage::Captured;
    if (!impl_->stage.compare_exchange_strong(expected,Impl::Stage::Publishing)) return false;
    try {
        impl_->destination=destination;
        impl_->copy=copy;
        const bool numbered=kind==effect_save::SaveKind::Incremental;
        if (stagedFd >= 0) {
            const auto file = reinterpret_cast<HANDLE>(_get_osfhandle(stagedFd));
            impl_->effectPublication = PublishFrozenProjectPair(fs::path(destination), file, captured, &impl_->data,
                copy || numbered, keepPrevious && !numbered);
        } else {
            impl_->effectPublication = PublishFrozenProjectPair(fs::path(destination), fs::path(staged), captured, &impl_->data,
                copy || numbered, keepPrevious && !numbered);
        }
        impl_->frozenRequestId=impl_->effectPublication.request.requestId;
        impl_->stage.store(Impl::Stage::FrozenPublished,std::memory_order_release);
        return true;
    } catch (const std::exception& error) {
        runtime_log::Write("SAVE-02 frozen project publication failed: %s",error.what());
    } catch (...) {
        runtime_log::Write("SAVE-02 frozen project publication failed with an unknown exception");
    }
    // Do not synthesize success even if an independent recovery later
    // finishes a writer which stopped at a durable journal.
    impl_->stage.store(Impl::Stage::Failed,std::memory_order_release);
    return false;
}
bool ProjectSave::CompleteFrozenDisk(const wchar_t* destination,const effect_save::CompletionTracker& completion,
    const effect_save::LiveIdentity& live) noexcept {
    if (GetCurrentThreadId()!=impl_->thread || !destination ||
        impl_->stage.load(std::memory_order_acquire)!=Impl::Stage::FrozenPublished ||
        impl_->frozenRequestId!=completion.GetRequest().requestId ||
        _wcsicmp(destination,impl_->destination.c_str()) ||
        !completion.AllowsApplySceneCompletion(live.identity,live.providerAvailable)) return false;
    // Only the acknowledged route can advance this state into the ordinary
    // plugin baseline logic. A failed attempt cannot enable legacy completion.
    impl_->stage.store(Impl::Stage::Published,std::memory_order_release);
    if (Complete(destination,false)) return true;
    impl_->stage.store(Impl::Stage::FrozenPublished,std::memory_order_release);
    return false;
}
bool ProjectSave::Complete(const wchar_t* destination, bool copy) noexcept {
    if (GetCurrentThreadId() != impl_->thread || !destination) return false;
    auto stage = impl_->stage.load(std::memory_order_acquire);
    if (stage == Impl::Stage::FrozenPublished && impl_->legacyEffects) {
        // The storage transaction verified all members. Legacy MME has no
        // completion callback. Apply the ordinary serializer baseline only.
        if (copy != impl_->copy || _wcsicmp(destination, impl_->destination.c_str())) return false;
        if (copy) {
            impl_->stage.store(Impl::Stage::Completed, std::memory_order_release);
            return true;
        }
        stage = Impl::Stage::Published;
    }
    if (stage == Impl::Stage::FrozenPublished && impl_->effects && impl_->effectCompletion) {
        if (copy != impl_->copy || _wcsicmp(destination, impl_->destination.c_str())) return false;
        const auto observe = [&] { return impl_->ObserveEffects(); };
        const auto acknowledge = [&](const effect_save::PublishedPair& pair) -> std::optional<effect_save::ProviderReceipt> {
            const MmsProjectEffectsReceiptV1 receipt{Header<MmsProjectEffectsReceiptV1>(), EffectProviderRequest(pair.request),
                Text(pair.pmmSha256), {pair.emmSha256.data(), pair.emmSha256.size()}};
            if (manager->InvokeProjectEffects(impl_->effectProvider, [&](const auto& provider) {
                return provider.committed(provider.context, &receipt);
            }) != MMS_OK) return {};
            return effect_save::ProviderReceipt{pair.request.requestId, pair.request.identity, pair.request.pmmPath,
                pair.request.emmPath, pair.pmmSha256, pair.emmSha256};
        };
        try {
            if (!effect_save::CompleteFrozenPublication(*impl_->effectCompletion, *impl_->effects,
                impl_->effectPublication, observe, acknowledge)) return false;
            if (copy) {
                impl_->stage.store(Impl::Stage::Completed, std::memory_order_release);
                return true;
            }
            return CompleteFrozenDisk(destination, *impl_->effectCompletion, observe());
        } catch (...) { return false; }
    }
    if (stage != Impl::Stage::Published && stage != Impl::Stage::Completed) return false;
    if (copy != impl_->copy || _wcsicmp(destination, impl_->destination.c_str())) return false;
    if (stage == Impl::Stage::Completed) return true;
    // Compare the runtime token before following any captured native pointer.
    // In particular, allocator address reuse after unload/reload is not enough
    // to admit an old snapshot into the new manager's last-saved baseline.
    if (runtimeBinding != impl_->binding || owner != impl_->runtimeOwner || manager.get() != impl_->capturedManager ||
        (manager && (owner != impl_->app || closing || manager->InCallback() || manager->Storage().Prepared()))) return false;
    if (!copy) {
        if (impl_->app->SceneGeneration() != impl_->sceneGeneration) return false;
        // Saved is a last-saved byte baseline, not prepareLoad/commitLoad.
        // Newer live edits and the common journal remain untouched.
        if (manager) manager->Storage().Saved(impl_->storeRecords);
        currentProject = std::move(impl_->data);
    }
    impl_->stage.store(Impl::Stage::Completed, std::memory_order_release);
    return true;
}
bool ProjectSave::Publish(const wchar_t* staged, const wchar_t* destination, bool copy) {
    if (GetCurrentThreadId() != impl_->thread || !PublishDisk(staged, destination, copy)) return false;
    Complete(destination, copy);
    FinishSerializers(true);
    return true;
}
bool PrepareProjectLoad(MMDApp* app, const wchar_t* path) {
    const auto reportRecoveryFailure = [&](const char* reason) {
        runtime_log::Write("PROJECT recovery pending: %s", reason);
        if (app && app->MainWindow())
            ShowUiMessage(app, app->MainWindow(), UiMessage::ProjectSaveRecoveryFailed,
                MB_OK | MB_ICONERROR, path);
        return false;
    };
    if (build_profile::original) {
        if (!path || !*path) { SetLastError(ERROR_INVALID_PARAMETER); return false; }
        try { RecoverProjectPair(fs::absolute(path)); return true; }
        catch (const std::exception& e) { return reportRecoveryFailure(e.what()); }
        catch (...) { return reportRecoveryFailure("unknown exception"); }
    }
#if !MMD_ORIGINAL_PROFILE
    if (NativeObjectOperationActive(app) || NativeObjectUiPending(app)) return false;
#endif
    if (loadingProject || (manager && manager->InCallback())) return false;
#if !MMD_ORIGINAL_PROFILE
    if (manager && app == owner) manager->Ui().Input().Cancel(MMS_UI_CANCEL_STALE);
#endif
    bool mainOpenFailed = false;
    DWORD mainOpenError = ERROR_SUCCESS;
    try {
        const auto target=fs::absolute(path);
        PluginProject data;
        bool unreadableSidecar=false;
        try {
            data=ReadPluginProject(target,true);
        } catch(const ProjectSidecarReadError& error) {
            runtime_log::Write("PROJECT could not read plugin sidecar: %s",error.what());
            unreadableSidecar=true;
        }
        loadingMain=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(loadingMain==INVALID_HANDLE_VALUE){
            mainOpenError=GetLastError();
            mainOpenFailed=true;
            throw std::runtime_error("cannot lock PMM for loading");
        }
        if(unreadableSidecar) {
            const auto sidecar = PluginSidecar(target);
            const HWND window = app->MainWindow();
            const std::wstring source(app->EnvFileName());
            const auto generation = app->SceneGeneration(), revision = app->SceneRevision();
            const bool recoveryPending = app->sceneRecoveryPending;
            const bool approved = window && ShowUiMessage(app, window, UiMessage::OpenWithoutPluginSidecar,
                MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2, sidecar.c_str()) == IDYES;
            // The confirmation dispatches messages while the current project is still editable.
            const bool current = approved && g_Block == app && app->MainWindow() == window && IsWindow(window) &&
                app->SceneGeneration() == generation && app->SceneRevision() == revision &&
                app->EnvFileName() == source && app->sceneRecoveryPending == recoveryPending &&
                !app->SceneMutationInProgress() && !SceneSaveInProgress()
#if !MMD_ORIGINAL_PROFILE
                && !app->sceneMutationFinishing && !app->deferredSceneMainClose &&
                !NativeObjectOperationActive(app) && !NativeObjectUiPending(app)
#endif
                ;
            if (!current) {
                CloseHandle(loadingMain);
                loadingMain = INVALID_HANDLE_VALUE;
                if (approved) runtime_log::Write("PROJECT sidecar recovery canceled after the scene changed or became busy");
                return false;
            }
            data.projectId=StorageId();
            data.mainHash=FileHash(target);
            data.unreadableSidecarSource=target;
        }
        if(!data.mainHash.empty() && FileHash(path)!=data.mainHash)throw std::runtime_error("PMM changed before loading");
        if (manager && owner == app) {
            std::unique_ptr<SharedHistory::ResetTransaction> reset;
            if (auto r=PrepareHistoryReset(reset))
                throw std::runtime_error("history project preparation returned "+std::to_string(r));
            projectHistoryReset = std::move(reset);
            auto r=manager->Storage().Prepare(data.records);
            if(r)throw std::runtime_error("plugin serializer prepareLoad returned "+std::to_string(r));
        }
        pendingProject=std::move(data);loadingProject=true;historySceneReplaced=false;return true;
    } catch (const ProjectSaveRecoveryError& e) {
        return reportRecoveryFailure(e.what());
    } catch(const std::exception& e) {
        projectHistoryReset.reset();
        if(loadingMain!=INVALID_HANDLE_VALUE){CloseHandle(loadingMain);loadingMain=INVALID_HANDLE_VALUE;}
        LogMessage(std::string("project load refused: ")+e.what());
        if(mainOpenFailed){
            const wchar_t* formats[]={L"%ls\nエラーコード: %lu",L"%ls\nError code: %lu",L"%ls\n错误码：%lu"};
            wchar_t detail[512]{};
            _snwprintf_s(detail,_countof(detail),_TRUNCATE,formats[app->EnglishUI()<=2?app->EnglishUI():1],path,static_cast<unsigned long>(mainOpenError));
            if(app->MainWindow())ShowUiMessage(app,app->MainWindow(),UiMessage::OpenProjectError,MB_OK|MB_ICONERROR,detail);
            return false;
        }
        const wchar_t* messages[]={L"プラグインのプロジェクトデータを読み込めません。PMM と付随ファイルの対応、およびプラグインのバージョンを確認してください。",L"Cannot load plugin project data. Check the PMM/sidecar pair and plugin versions.",L"无法读取插件工程数据。请检查 PMM 与扩展文件是否配套，以及插件版本是否匹配。"};
        if(app->MainWindow())MessageBoxW(app->MainWindow(),messages[app->EnglishUI()<=2?app->EnglishUI():1],L"MMS",MB_OK|MB_ICONERROR);
        return false;
    }
}
bool BeginProjectSceneReplacement(MMDApp* app) {
    if (build_profile::original || !history || owner != app) return true;
    if (!loadingProject || !projectHistoryReset || historySceneReplaced) return false;
    const auto result = projectHistoryReset->Commit();
    if (result != MMS_OK) { LogMessage("history scene replacement refused: "+std::to_string(result)); return false; }
    historySceneReplaced = true;
    if (manager) manager->AdvanceRefreshEpoch();
    return true;
}
void CommitProjectLoad(MMDApp* app) {
    if (!loadingProject) return;
    const bool storageFailed = manager && owner == app && !manager->Storage().Commit();
    if (storageFailed) {
        LogMessage("serializer commitLoad violated its no-fail contract");
        // A refused commit (wrong thread or busy) leaves the prepared candidates
        // live: keep loadingProject set so CancelProjectLoad cancels them. A
        // poisoned commitLoad consumed them, and the scene and history reset are
        // already committed, so the loaded identity is still adopted below.
        if (manager->Storage().Prepared()) return;
    }
    currentProject=std::move(pendingProject);loadingProject=false;historySceneReplaced=false;
    projectHistoryReset.reset();
    if(loadingMain!=INVALID_HANDLE_VALUE){CloseHandle(loadingMain);loadingMain=INVALID_HANDLE_VALUE;}
    QueueProjectEvent(app,MMS_EVENT_PROJECT_OPENED,app->EnvFileName());
}
void CancelProjectLoad(MMDApp* app) {
    if(!loadingProject)return;
    if(manager && owner==app)manager->Storage().Cancel();
    pendingProject={};loadingProject=false;historySceneReplaced=false;
    projectHistoryReset.reset();
    if(loadingMain!=INVALID_HANDLE_VALUE){CloseHandle(loadingMain);loadingMain=INVALID_HANDLE_VALUE;}
}
bool ResetPluginProject(MMDApp* app) {
    if(build_profile::original)return true;
#if !MMD_ORIGINAL_PROFILE
    if (NativeObjectOperationActive(app) || NativeObjectUiPending(app)) return false;
#endif
    if(manager && owner==app && manager->Storage().InCallback())return false;
    if(manager && owner==app && manager->InCallback() && !loadingProject)return false;
#if !MMD_ORIGINAL_PROFILE
    if (manager && app == owner) manager->Ui().Input().Cancel(MMS_UI_CANCEL_STALE);
    if(app)CancelViewportCameraGesture(*app);
#endif
    CancelProjectLoad(app);
    std::unique_ptr<SharedHistory::ResetTransaction> reset;
    if(manager && owner==app){
        if (PrepareHistoryReset(reset) != MMS_OK) { LogMessage("history project reset refused"); return false; }
        const auto r=manager->Storage().Prepare({});
        if(r){LogMessage("plugin project reset refused");return false;}
        if (reset && reset->Commit()!=MMS_OK) { manager->Storage().Cancel(); LogMessage("history project reset refused"); return false; }
        manager->AdvanceRefreshEpoch();
        if(!manager->Storage().Commit()){
            LogMessage("serializer commitLoad violated its no-fail contract");
            // A refused commit (wrong thread or busy) leaves the prepared
            // candidates live, so the reset fails. A poisoned commitLoad
            // consumed them after the history reset committed, so finish the
            // scene reset to keep history and the native scene aligned.
            if(manager->Storage().Prepared())return false;
        }
    }
    if(!currentProject.projectId.empty()) NotifyProjectClosedEvent(app);
    currentProject={};QueueProjectEvent(app,MMS_EVENT_SCENE_RESET,L"");return true;
}
void PluginProjectSaved(MMDApp* app,const wchar_t* path){QueueProjectEvent(app,MMS_EVENT_PROJECT_SAVED,path);}
}
