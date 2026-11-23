#include "mikumikustudio/local_data_path.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "manager.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "native_ui.hpp"
#include "ui_property_refresh.hpp"
#include "project_storage.hpp"
#include "history_runtime.hpp"
#include "native_pose_scope.hpp"
#include "native_viewport_history.hpp"
#include "native_history_commands.hpp"
#include "native_object_commands.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "offscreen_gdi_bridge.hpp"
#include "physics_simulation.hpp"
#endif
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/autosave.hpp"
#include "mikumikustudio/animation_curve_editor.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/legacy_undo_cursor.hpp"
#include "mikumikustudio/main_panel_layout.hpp"
#include "mikumikustudio/viewport_bounds.hpp"
#include "mikumikustudio/system_settings_ui.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "mikumikustudio/scene_ownership.hpp"
#include "mikumikustudio/runtime_log.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/ui_message.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "../window/ui_control_layout.hpp"
#include <ShlObj.h>
#include <d3d9.h>
#include <commctrl.h>
#include <atomic>
#include <cwchar>

namespace mikumikustudio { void LayoutViewportPanels(MMDApp*); }

namespace mikumikustudio::plugins {
namespace {
std::unique_ptr<Manager> manager;
std::unique_ptr<NativeUi> ui;
std::unique_ptr<SharedHistory> history;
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
        return target_.Reserve(std::move(record), publication);
    }
    MmsResult History(bool redo) override {
        if (!manager || !manager->CanInvokeEdit()) return MMS_E_BUSY;
        return RunBoundObjectHistory(app_, target_, redo, true);
    }
    void Poison() noexcept override { target_.Poison(); }
};
// Manager/EditStore must detach before this forwarding host or its target die.
std::unique_ptr<HistoryCommandHost> historyCommandHost;
std::unique_ptr<NativePoseTestBinding> migrationBinding;
#endif
std::unique_ptr<SharedHistory::ResetTransaction> projectHistoryReset;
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
            auto remaining=projectEvents.size();
            while(remaining-- && !projectEvents.empty()) {
                auto event=std::move(projectEvents.front());projectEvents.pop_front();
                MmsProjectEventV1 payload{Header<MmsProjectEventV1>(),event.id,0,Text(event.path)};
                manager->Event(event.kind,{&payload,sizeof(payload)},1);
            }
            remaining=businessEvents.size();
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
void PluginNotifyRetainedObjectRemoval(MMDApp* app, const MmsObjectRef& object) {
    if (object.id.lo || object.id.hi)
        QueueBusinessEvent(app, MMS_EVENT_OBJECT_REMOVED, 0, nullptr, 0, object);
}
void PluginNotifyDpiChanged(MMDApp* app, unsigned dpi) { NotifyDpiChangedEvent(app, dpi); }
void PluginFrameBegin(MMDApp* app) {
    if (!manager || !app || owner != app || manager->InCallback()) return;
    // An independent frame boundary retries pending property events even when
    // both the posted wake and dispatcher timer could not be installed.
    if (!closing && !refreshing && (!ui || !ui->Busy()) &&
        app->WindowLayoutReady() && !app->SceneMutationInProgress())
        (void)manager->FlushPropertyNotifications();
#if !MMD_ORIGINAL_PROFILE
    PumpOffscreenCleanup();
#endif
    if (!FlushDeviceWork(app)) { WakeDeviceWork(app); return; }
    manager->Render().FrameBegin();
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

static void InitializeRuntime(MMDApp* app, bool migrationTest) {
    if (build_profile::original || !app || manager) return;
    const auto initialized = Boundary([&] {
        if (runtimeBinding == UINT64_MAX) throw std::runtime_error("plugin runtime binding exhausted");
        ++runtimeBinding;
        owner = app; closing = false;
        deviceGeneration = 1; deviceLost = false;
        businessEvents.clear(); propertyProbeIds.clear();
        historyUiPending = false; pendingEffects = HistoryEffects::None; historyUiGeneration = 0;
        const auto data = local_data::File(L"plugins");
        if (data.empty()) throw std::runtime_error("plugin data directory unavailable");
        std::wstring module(32768, 0); auto n = GetModuleFileNameW(nullptr, module.data(), DWORD(module.size())); if (!n || n >= module.size()) throw std::runtime_error("process path unavailable"); module.resize(n);
        manager = std::make_unique<Manager>(data, LogMessage, [window = app->MainWindow()] { PostMessageW(window, kRefresh, 0, 0); },
            false, CreateSceneStore(app), true, CreateEvaluationStore(app), system_settings::Path());
#if !MMD_ORIGINAL_PROFILE
        manager->SetPhysicsProjectCapture([app](uint32_t bodies, uint32_t joints, physics_simulation::ProjectCapture& out) {
            if (owner != app || closing) return MMS_E_NOT_READY;
            return CapturePhysicsProject(app, bodies, joints, out);
        });
#endif
        manager->SetRefreshGuard([app] { return !closing && app->WindowLayoutReady() && !app->SceneMutationInProgress(); });
        manager->SetDx12ViewportProjectChanged([app] {
            if (app != owner || closing || app->SceneMutationInProgress()) return false;
            app->SceneModified() = 1;
            updates::RequestViewport(app);
            return true;
        });
        if (manager->Storage().Prepare(currentProject.records) != MMS_OK || !manager->Storage().Commit()) throw std::runtime_error("initialize plugin project data");
        history = std::make_unique<SharedHistory>(manager->Storage(), [app] {
            if (closing || owner != app) return MMS_E_NOT_READY;
            if (SceneSaveBlocksEdits()) return MMS_E_BUSY;
            // A half-loaded recovery scene stays out of the shared journal for
            // plugin and native edits alike. Only the host's own history reset
            // is exempt; object publication never authorizes this isolation.
            if (app->sceneRecoveryPending && !replacingHistory) return MMS_E_BUSY;
            bool objectPublication = false;
#if !MMD_ORIGINAL_PROFILE
            objectPublication = NativeObjectPublicationAuthorized(app);
            if ((NativeObjectOperationActive(app) && !objectPublication) || NativeObjectUiPending(app)) return MMS_E_BUSY;
#endif
            if ((manager->InCallback() && !manager->CanInvokeEdit()) ||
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
        manager->SetSceneObjectEdit(
            [app](MmsObjectRef object) { return RemoveAccessoryFromPlugin(*app, object); },
            [app](const wchar_t* path, MmsObjectRef& object) { return ImportAccessoryFromPlugin(*app, path, object); },
            [app](MmsObjectRef object) { return RemoveModelFromPlugin(*app, object); },
            [app](const wchar_t* path, MmsObjectRef& object) { return ImportModelFromPlugin(*app, path, object); });
        const auto historyPreference=system_settings_ui::HistoryPreference();
        if (history->Configure(historyPreference.recordAdjustments ? SharedHistory::RecordingMode::AllOperations :
            SharedHistory::RecordingMode::ExplicitOnly,historyPreference.steps,std::uint64_t(historyPreference.memoryMiB)*1024*1024) != MMS_OK)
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
        if (migrationTest) {
            historyCommandHost = std::make_unique<HistoryCommandHost>(*app, *history);
            if (manager->AttachEditHost(*historyCommandHost) != MMS_OK) throw std::runtime_error("attach common edit history");
            migrationBinding = std::make_unique<NativePoseTestBinding>(*app, *history);
            manager->SetEditPublished([app] {
                if (closing || owner != app || !history) return;
                // Exactly this publication's frozen mask decides the project
                // scalars. A renderer-only traversal must leave a saved scene
                // clean; physics invalidation stays an independent fact.
                const auto effects = history->LastPublicationEffects();
                if (HasHistoryEffect(effects, HistoryEffects::ProjectData)) {
                    app->SceneModified() = 1; app->RecordedFrameCountByte1() = 1;
                }
                if (history->LastPublicationRequiresPhysicsReset()) app->PhysicsResetPending() = 1;
                // The deferred controls and readouts consume the accumulated mask
                // at the host's normal safe point.
                ++historyUiGeneration;
                pendingEffects = pendingEffects | effects;
                historyUiPending = true;
                PostMessageW(app->MainWindow(), kRefresh, 0, 0);
            });
        }
#endif
        ui = std::make_unique<NativeUi>(manager->Ui(), app->MainWindow(), LogMessage);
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
                damage.left = app->SidebarWidth() + 9; damage.bottom = std::max(0, MainPanelLayout(app, damage.bottom).bottomTop + 3);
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
        manager->Load(pluginRoot.empty() ? fs::path(module).parent_path() / L"PLUGINS" : pluginRoot);
        const auto startupErrors = MmeStartupErrors();
        if (!startupErrors.empty()) MessageBoxW(app->MainWindow(), Wide(startupErrors).c_str(),
            L"MMDFacade: startup plugin load failed", MB_OK | MB_ICONERROR);
        Refresh(app); return MMS_OK;
    });
    if (initialized != MMS_OK) {
        runtime_log::Write("PLUGIN_ABI initialization failed: %d", initialized);
        Shutdown();
    }
}
void Initialize(MMDApp* app) { InitializeRuntime(app, false); }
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
    if (manager && manager->ExecutingCallback()) return;
#if !MMD_ORIGINAL_PROFILE
    if (NativeObjectOperationActive(owner)) return;
#endif
    if (closing || shutdownPreflight) return;
    shutdownPreflight = true;
    struct PreflightGuard { ~PreflightGuard() { shutdownPreflight = false; } } preflightGuard;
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
            history.release(); manager.release();
#if !MMD_ORIGINAL_PROFILE
            historyCommandHost.release();
#endif
        }
    }
#if !MMD_ORIGINAL_PROFILE
    historyCommandHost.reset();
#endif
    if (history) history->SetPublicationSignal({});
    history.reset(); manager.reset(); projectEvents.clear();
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
        int left = app->SidebarWidth() + 9;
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
bool HandleShortcut(unsigned key, bool viewportFocused) {
    unsigned modifiers = ((GetKeyState(VK_CONTROL) & 0x8000) ? 1 : 0) | ((GetKeyState(VK_SHIFT) & 0x8000) ? 2 : 0) | ((GetKeyState(VK_MENU) & 0x8000) ? 4 : 0);
    bool handled = false; Boundary([&] { if (ui) handled = ui->Shortcut(key, modifiers, viewportFocused); return MMS_OK; }); return handled;
}
bool HandleDialogMessage(MSG* message) { return ui && !closing && ui->DialogMessage(message); }
bool InCallback() { return manager && manager->InCallback(); }
bool HasDx12ViewportPass() noexcept { return manager && manager->HasDx12ViewportPass(); }
std::int32_t RecordDx12ViewportPass(const MmsDx12ViewportFrameV1& frame) noexcept {
    return manager ? manager->RecordDx12ViewportPass(frame) : MMS_E_NOT_READY;
}
void RetireDx12Viewport(std::uint64_t generation) noexcept {
    if (manager) manager->RetireDx12Viewport(generation);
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
    std::wstring destination;
    bool copy = false;
    std::uint64_t frozenRequestId = 0;
    std::uint64_t sceneGeneration = 0, sceneRevision = 0, historyBinding = 0, historyRevision = 0;
    bool frozenSceneAvailable = false;
    std::atomic<Stage> stage{Stage::Captured};
};
ProjectSave::ProjectSave(MMDApp* app) : impl_(std::make_unique<Impl>()) {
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
        const auto r = manager->Storage().Capture(impl_->data.records);
        if (r) throw std::runtime_error("plugin serializer save returned " + std::to_string(r));
        impl_->storeRecords=impl_->data.records;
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
ProjectSave::~ProjectSave() = default;
bool ProjectSave::PublishDisk(const wchar_t* staged, const wchar_t* destination, bool copy, bool keepPrevious, bool numberedManualVersions) noexcept {
    if (!staged || !*staged || !destination || !*destination) return false;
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
bool ProjectSave::PublishFrozenDisk(const wchar_t* staged,const wchar_t* destination,bool copy,
    bool keepPrevious,const effect_save::CapturedEffects& captured,effect_save::PublishedPair& result) noexcept {
    const auto& request=captured.GetRequest();
    const auto kind=request.kind;
    const auto& identity=request.identity;
    if (!staged || !*staged || !destination || !*destination ||
        copy!=(kind==effect_save::SaveKind::Backup) || !impl_->frozenSceneAvailable ||
        identity.sceneGeneration!=impl_->sceneGeneration || identity.sceneRevision!=impl_->sceneRevision ||
        identity.historyBinding!=impl_->historyBinding || identity.historyRevision!=impl_->historyRevision) return false;
    auto expected=Impl::Stage::Captured;
    if (!impl_->stage.compare_exchange_strong(expected,Impl::Stage::Publishing)) return false;
    try {
        impl_->destination=destination;
        impl_->copy=copy;
        const bool numbered=kind==effect_save::SaveKind::Incremental;
        result=PublishFrozenProjectPair(fs::path(destination),fs::path(staged),captured,&impl_->data,
            copy || numbered,keepPrevious && !numbered);
        impl_->frozenRequestId=result.request.requestId;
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
    const auto stage = impl_->stage.load(std::memory_order_acquire);
    if (stage != Impl::Stage::Published && stage != Impl::Stage::Completed) return false;
    if (copy != impl_->copy || _wcsicmp(destination, impl_->destination.c_str())) return false;
    if (stage == Impl::Stage::Completed) return true;
    // Compare the runtime token before following any captured native pointer.
    // In particular, allocator address reuse after unload/reload is not enough
    // to admit an old snapshot into the new manager's last-saved baseline.
    if (runtimeBinding != impl_->binding || owner != impl_->runtimeOwner || manager.get() != impl_->capturedManager ||
        (manager && (owner != impl_->app || closing || manager->InCallback() || manager->Storage().Prepared()))) return false;
    if (!copy) {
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
    bool mainOpenFailed = false;
    DWORD mainOpenError = ERROR_SUCCESS;
    try {
        auto data=ReadPluginProject(fs::absolute(path),true);
        loadingMain=CreateFileW(path,GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if(loadingMain==INVALID_HANDLE_VALUE){
            mainOpenError=GetLastError();
            mainOpenFailed=true;
            throw std::runtime_error("cannot lock PMM for loading");
        }
        if(!data.mainHash.empty() && FileHash(path)!=data.mainHash)throw std::runtime_error("PMM changed before loading");
        if (manager && owner == app) {
            if (auto r=PrepareHistoryReset(projectHistoryReset))
                throw std::runtime_error("history project preparation returned "+std::to_string(r));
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
