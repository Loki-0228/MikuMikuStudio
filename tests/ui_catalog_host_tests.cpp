// MAINTENANCE: regression-keep. Private desktop MMS + original C ABI fixture DLL.
// The runner must copy this EXE/dependencies into a fresh private scratch.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "private_host_arguments.hpp"
#include "ui_scale_popup_fixture.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/display_capacity.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/bone_scale.hpp"
#include "mikumikustudio/globals.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "../src/model/model_playback_tracks.hpp"
#include "mikumikustudio/autosave.hpp"
#include "../src/plugins/native_pose_axis.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/system_settings.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "../src/plugins/native_object_commands.hpp"
#include "mikumikustudio/accessory_import.hpp"
#include "../src/plugins/native_morph_commands.hpp"
#include "mikumikustudio/display_preview.hpp"
#include "mikumikustudio/d3d_wrapper.hpp"
#include "mikumikustudio/update_coordinator.hpp"
#include "mikumikustudio/mme_render_startup.hpp"
#include "mikumikustudio/frame_sampling.hpp"
#include <d3d9.h>
#include <wrl/client.h>
#include "../src/plugins/native_camera_interpolation.hpp"
#include "../src/plugins/native_signed_key_delete.hpp"
#include "../src/plugins/native_history_commands.hpp"
#include "../src/animation/negative_model_sampling.hpp"
#include "../src/animation/negative_authoring.hpp"
#include "mikumikustudio/bone_motion_snapshot.hpp"
#include "../src/plugins/native_bone_registration.hpp"
#include "mikumikustudio/plugin_storage.hpp"
#include "mikumikustudio/build_profile.hpp"
#include "mikumikustudio/animation_curve_host.hpp"
#include "mikumikustudio/bottom_panel_resize.hpp"
#include "mikumikustudio/frame_presentation.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/timeline_scroll.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/ui_metrics.hpp"
#include "../src/plugins/history_runtime.hpp"
#include "../src/plugins/native_pose_scope.hpp"
#include <mms/ui_catalog.h>
#include <mms/ui_geometry.h>
#include <mms/ui_input.h>
#include <mms/ui_paint.h>
#include <mms/ui_workspace.h>
#include <mms/ui_shell.h>
#include "legacy_ui_coord_forward.hpp"
#include <mms/ui_timeline.h>
#include <mms/timeline.h>
#include <mms/ui_timeline_edit.h>
#include <mms/ui_display_edit.h>
#include <mms/selection.h>
#include <mms/pose.h>
#include <mms/ui_curve.h>
#include <mms/ui_pointer.h>
#include <mms/ui_curve_edit.h>
#include <mms/bone_motion_curve.h>
#include <mms/bone_curve_edit.h>
#include <MinHook.h>
#include <commctrl.h>
#include <array>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <limits>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

using namespace mikumikustudio;
namespace fs=std::filesystem;
namespace {
unsigned checks=0;
const char* stage="setup";
void Require(bool condition,const char* message) {
    ++checks;if(!condition){std::fprintf(stderr,"FAIL [%s] %s\n",stage,message);throw std::runtime_error(message);}
}
template<class T> constexpr MmsHeader H(){return {sizeof(T),1,0};}
std::string Text(MmsString value) {
    Require(!value.bytes||value.data,"nonempty ABI string has readable leased storage");
    return value.bytes?std::string(value.data,size_t(value.bytes)):std::string{};
}
bool Is(MmsString value,const char* literal){return value.bytes==std::strlen(literal)&&(!value.bytes||!std::memcmp(value.data,literal,size_t(value.bytes)));}
bool OwnTopLevel(HWND window){DWORD process=0;GetWindowThreadProcessId(window,&process);return process==GetCurrentProcessId()&&!GetParent(window);}
decltype(&ShowWindow) realShow=nullptr;
decltype(&SetWindowPos) realPosition=nullptr;
BOOL WINAPI Hidden(HWND window,int command){return realShow(window,OwnTopLevel(window)?SW_HIDE:command);}
BOOL WINAPI HiddenPosition(HWND window,HWND after,int x,int y,int width,int height,UINT flags){
    if(OwnTopLevel(window))flags=(flags&~SWP_SHOWWINDOW)|SWP_NOACTIVATE;
    return realPosition(window,after,x,y,width,height,flags);
}
int WINAPI UnexpectedA(HWND,LPCSTR text,LPCSTR,UINT){std::fprintf(stderr,"FAIL unexpected fixture dialog: %s\n",text);std::exit(2);}
int WINAPI UnexpectedW(HWND,LPCWSTR text,LPCWSTR,UINT){std::fwprintf(stderr,L"FAIL unexpected fixture dialog: %ls\n",text);std::exit(2);}
void Hook(void* target,void* replacement,void** original=nullptr){
    Require(MH_CreateHook(target,replacement,original)==MH_OK,"create own hidden-host guard");
    Require(MH_EnableHook(target)==MH_OK,"enable own hidden-host guard");
}
enum class CurveAccess { Full, Settings, Handles, NoInput, NoCommand };
fs::path PreparePackage(const fs::path& source,CurveAccess access,bool morph21,bool poseReadOnly,bool displayPanel,
                        bool twoPanels,bool camera,bool canvasReader){
    Require(source.is_absolute()&&fs::is_regular_file(source),"probe DLL is an existing absolute path");
    wchar_t module[32768]{};const auto length=GetModuleFileNameW(nullptr,module,32768);
    Require(length&&length<32768,"read this dedicated fixture executable path");
    const fs::path executable(module),directory=executable.parent_path();
    Require(executable.stem()==L"ui_catalog_host_tests"&&directory.filename().wstring().rfind(L"mms-ui-catalog-host-",0)==0,
        "run only a copied dedicated EXE in a fresh mms-ui-catalog-host-* scratch directory");
    const auto plugins=directory/L"PLUGINS",data=directory/L"data";
    Require(!fs::exists(plugins)&&!fs::exists(data),"refuse existing plugin packages or data before making any fixture claim");
    const auto lock=directory/L"ui-catalog-owner.lock";
    HANDLE claim=CreateFileW(lock.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    Require(claim!=INVALID_HANDLE_VALUE,"refuse reused fixture scratch directory");CloseHandle(claim);
    Require(fs::create_directory(plugins)&&fs::create_directory(data),"exclusively create own PLUGINS and data roots");
    const auto install=[&](const char* id,const char* entry,const wchar_t* folder,bool reader=false){
        const auto package=plugins/folder;
        Require(fs::create_directory(package)&&fs::copy_file(source,package/entry,fs::copy_options::none),
            "copy only the original probe into its newly owned package");
        std::ofstream manifest(package/L"plugin.json",std::ios::binary|std::ios::out);
        Require(bool(manifest),"create the exclusively owned probe manifest");
        manifest<<R"({"schemaVersion":1,"id":")"<<id<<R"(","name":"UI catalog real host fixture","version":"1.0.0","kind":"native","abi":{"major":1,"minMinor":0},"entry":")"
                <<entry<<R"(","architecture":"x64","minWindows":"6.1.7601","capabilities":["ui.element")";
        if(reader){
            manifest<<R"(],"requiresServices":[{"id":"mms.ui.geometry","major":1,"minMinor":0},)"
                    <<R"({"id":"mms.ui.curve","major":1,"minMinor":0},{"id":"mms.ui.canvas.geometry","major":1,"minMinor":0}],)"
                    <<R"("dependencies":[],"nativeDependencies":[],"reloadPolicy":"restart"})";
            manifest.close();Require(bool(manifest),"finish read-only canvas probe manifest");
            return;
        }
        manifest<<R"(,"ui.paint","ui.timeline.edit")";
        if(access!=CurveAccess::NoCommand)manifest<<R"(,"ui.command")";
        if(access==CurveAccess::Full)manifest<<R"(,"scene.evaluate","animation.bone_curve.edit")";
        if(access!=CurveAccess::NoInput)manifest<<R"(,"ui.input")";
        if(camera&&(access==CurveAccess::Full||access==CurveAccess::NoInput))manifest<<R"(,"ui.workspace.replace")";
        if(camera&&access==CurveAccess::Full)manifest<<R"(,"ui.shell")";
        if(displayPanel)manifest<<R"(,"ui.panel")";
        if(access!=CurveAccess::Settings)manifest<<R"(,"ui.curve.edit","ui.curve.parameters")";
        if(access!=CurveAccess::Handles)manifest<<R"(,"ui.curve.settings")";
        const bool writeKeys=access==CurveAccess::Full||access==CurveAccess::NoInput||access==CurveAccess::NoCommand;
        manifest<<(writeKeys?R"(,"selection.timeline.edit")":R"(,"selection.timeline.read")");
        if(access==CurveAccess::Full||access==CurveAccess::NoCommand)manifest<<R"(,"selection.members.edit","ui.timeline.scroll","ui.timeline.seek","ui.timeline.mode")";
        else if(access!=CurveAccess::Settings)manifest<<R"(,"selection.members.read")";
        if(poseReadOnly)manifest<<R"(,"pose.read")";
        else if(access==CurveAccess::Full||access==CurveAccess::NoCommand)
            manifest<<R"(,"pose.edit","pose.batch.edit","pose.keys.edit","pose.flags.edit")";
        else if(access==CurveAccess::Handles)manifest<<R"(,"pose.batch.edit")";
        else if(access==CurveAccess::NoInput)manifest<<R"(,"pose.flags.edit")";
        manifest<<R"(],"requiresServices":[{"id":"mms.ui","major":1,"minMinor":0},{"id":"mms.ui.catalog","major":1,"minMinor":0},{"id":"mms.ui.refresh","major":1,"minMinor":0},{"id":"mms.ui.geometry","major":1,"minMinor":0},{"id":"mms.selection","major":1,"minMinor":0},)";
        manifest<<R"({"id":"mms.events","major":1,"minMinor":0},)";
        if(morph21)manifest<<R"({"id":"mms.scene","major":1,"minMinor":0},)";
        if(displayPanel)manifest<<R"({"id":"mms.ui.surface","major":1,"minMinor":0},)";
        if(access!=CurveAccess::Settings)manifest<<R"({"id":"mms.pose","major":1,"minMinor":0},)";
        if(access==CurveAccess::Full&&!poseReadOnly)manifest<<R"({"id":"mms.ui.display.edit","major":1,"minMinor":0},)";
        if(access==CurveAccess::Full)manifest<<R"({"id":"mms.timeline","major":1,"minMinor":0},{"id":"mms.scene.evaluate","major":1,"minMinor":0},{"id":"mms.animation.bone_curve","major":1,"minMinor":0},)";
        if(access!=CurveAccess::NoInput)manifest<<R"({"id":"mms.ui.input","major":1,"minMinor":0},)";
        if(camera&&access==CurveAccess::Full)manifest<<R"({"id":"mms.ui.workspace","major":1,"minMinor":0},{"id":"mms.ui.shell","major":1,"minMinor":0},)";
        manifest<<R"({"id":"mms.ui.paint","major":1,"minMinor":0},{"id":"mms.ui.timeline","major":1,"minMinor":0},{"id":"mms.ui.timeline.edit","major":1,"minMinor":0},{"id":"mms.ui.curve","major":1,"minMinor":0},{"id":"mms.ui.curve.edit","major":1,"minMinor":0}],"dependencies":[],"nativeDependencies":[],"reloadPolicy":"restart"})";
        manifest.close();Require(bool(manifest),"finish own probe manifest");
    };
    install("org.mms.test.uicatalog","ui_catalog_probe.dll",L"ui-catalog-probe");
    if(twoPanels)install("org.mms.test.uisecond","ui_second_probe.dll",L"ui-second-probe");
    if(canvasReader)install("org.mms.test.uireader","ui_canvas_reader.dll",L"ui-canvas-reader",true);
    Require(SetCurrentDirectoryW(directory.c_str())!=FALSE,"keep legacy relative I/O inside the copied fixture directory");
    return directory;
}
void PumpOwn(){
    MSG message{};unsigned dispatched=0;
    while(dispatched++<512&&PeekMessageW(&message,nullptr,0,0,PM_REMOVE)){
        Require(message.message!=WM_QUIT,"keep own host alive during verification");
        if(!message.hwnd)continue;
        DWORD process=0;GetWindowThreadProcessId(message.hwnd,&process);
        Require(process==GetCurrentProcessId(),"dispatch only this fixture process's window messages");
        TranslateMessage(&message);DispatchMessageW(&message);
    }
}
void Settle(MMDApp& app){for(unsigned n=0;n<4;++n){PumpOwn();plugins::Refresh(&app);}PumpOwn();}

struct ProbeState {
    uint32_t size,readyEvents,stateCalls,invokes,acquires,resolves,releases;
    MmsResult editGate;
    MmsHandle command,button,menu;
    uint32_t startupScopes,startupEntries;
};
struct AccessResults {
    uint32_t size;
    MmsResult refreshGet,refreshRequest,layoutBegin,layoutApply,layoutCommit,unregisterNative;
    uint32_t reserved;
};
static_assert(sizeof(ProbeState)==64&&sizeof(AccessResults)==32,"original DLL test protocols");
struct InputTrace {
    uint32_t size,count;
    MmsResult capture,focus,add,update,remove;
    uint32_t invalid;
    MmsUiPointerEventV1 events[16];
};
static_assert(sizeof(InputTrace)==1696,"pointer trace protocol");
// Shared only with the catalog host fixture.
enum class DraftPlan : uint32_t { Off, Submit, Omit, Cancel, FailAfterSubmit, MissingFinal, Unchanged, Unselected, Select };
struct Probe {
    MmsResult(MMS_CALL* modelRows)(uint32_t,uint32_t)=nullptr;
    MmsResult(MMS_CALL* accessoryRow)(uint32_t)=nullptr;
    MmsResult(MMS_CALL* state)(ProbeState*)=nullptr;
    MmsResult(MMS_CALL* capabilities)(MmsUiCatalogCapabilitiesV1*)=nullptr;
    MmsResult(MMS_CALL* acquire)(uint32_t,MmsUiCatalogSnapshotV1*)=nullptr;
    MmsResult(MMS_CALL* resolve)(const MmsUiTargetRefV1*,MmsUiCatalogEntryV1*,MmsHandle*)=nullptr;
    MmsResult(MMS_CALL* release)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* readOnly)(const MmsUiCatalogEntryV1*,AccessResults*)=nullptr;
    MmsResult(MMS_CALL* geometryResolve)(MmsString,MmsUiTargetRefV1*)=nullptr;
    MmsResult(MMS_CALL* geometryAcquire)(const MmsUiTargetRefV1*,uint64_t,MmsUiGeometrySnapshotV1*)=nullptr;
    MmsResult(MMS_CALL* geometryMap)(MmsHandle,uint32_t,uint32_t,const MmsUiGeometryPointV1*,uint32_t,MmsUiGeometryPointV1*)=nullptr;
    MmsResult(MMS_CALL* geometryRelease)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* inputPlan)(MmsHandle,uint32_t,uint32_t,uint32_t,uint32_t,uint32_t)=nullptr;
    MmsResult(MMS_CALL* inputMeasure)(uint32_t,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* inputTrace)(InputTrace*)=nullptr;
    MmsResult(MMS_CALL* inputRegion)(MmsHandle,const MmsUiInputRegionV1*,MmsHandle*)=nullptr;
    MmsResult(MMS_CALL* inputRemove)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* inputRelease)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* invalidatePanelMapping)(const MmsUiTargetRefV1*,uint64_t)=nullptr;
    MmsResult(MMS_CALL* inputWorker)(MmsHandle,const MmsUiInputRegionV1*)=nullptr;
    MmsResult(MMS_CALL* paintCreate)(const MmsUiTargetRefV1*,uint64_t,MmsHandle*)=nullptr;
    MmsResult(MMS_CALL* paintSubmit)(MmsHandle,const MmsUiPaintListV1*)=nullptr;
    MmsResult(MMS_CALL* paintDestroy)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* paintPreviewRegion)(MmsHandle,uint32_t)=nullptr;
    MmsResult(MMS_CALL* workspaceAccess)()=nullptr;
    MmsResult(MMS_CALL* canvasQuery)(const MmsUiTargetRefV1*,uint64_t,MmsUiCanvasStateV1*)=nullptr;
    MmsResult(MMS_CALL* canvasMount)(const MmsUiPaintListV1*,uint64_t,MmsHandle*)=nullptr;
    MmsResult(MMS_CALL* canvasPresent)(MmsHandle,const MmsUiPaintListV1*,uint64_t)=nullptr;
    MmsResult(MMS_CALL* canvasPresentParts)(MmsHandle,const MmsUiPaintListV1*,uint64_t,const MmsUiCanvasPartV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* workspaceQueryRegions)(uint32_t*,uint32_t*,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* workspaceAcquireRegion)(uint32_t,MmsHandle*)=nullptr;
    MmsResult(MMS_CALL* workspaceReleaseRegion)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* workspaceOpenFloating)(const MmsUiFloatingWindowDescV1*,MmsHandle*)=nullptr;
    MmsResult(MMS_CALL* workspaceCloseFloating)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* workspaceSetFloatingBounds)(MmsHandle,int32_t,int32_t,uint32_t,uint32_t,uint32_t)=nullptr;
    MmsResult(MMS_CALL* workspaceQueryFloating)(MmsHandle,MmsUiFloatingWindowStateV1*)=nullptr;
    MmsResult(MMS_CALL* workspaceFloatingViewInfo)(HWND*,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* workspaceSavePreset)(MmsString)=nullptr;
    MmsResult(MMS_CALL* workspaceApplyPreset)(MmsString)=nullptr;
    MmsResult(MMS_CALL* workspaceDeletePreset)(MmsString)=nullptr;
    MmsResult(MMS_CALL* workspaceListPresets)(MmsUiWorkspacePresetInfoV1*,uint32_t,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* workspaceExportPresetJson)(MmsString,char*,uint32_t,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* workspaceImportPresetJson)(MmsString,MmsString)=nullptr;
    MmsResult(MMS_CALL* workspaceQueryDockTree)(MmsUiDockTreeInfoV1*,MmsUiDockNodeV1*,uint32_t,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* workspaceSetDockTree)(const MmsUiDockNodeV1*,uint32_t,uint64_t)=nullptr;
    MmsResult(MMS_CALL* workspaceDockPanel)(MmsString,uint32_t,uint32_t,float,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* workspaceSetSplitRatio)(uint32_t,float)=nullptr;
    MmsResult(MMS_CALL* workspaceSetActiveTab)(uint32_t,uint32_t,uint32_t)=nullptr;
    MmsResult(MMS_CALL* shellAccess)()=nullptr;
    MmsResult(MMS_CALL* shellRegister)(uint32_t,MmsResult,MmsHandle*)=nullptr;
    MmsResult(MMS_CALL* shellSetActivateResult)(MmsResult)=nullptr;
    MmsResult(MMS_CALL* shellActivate)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* shellDeactivate)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* shellUnregister)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* shellSetViewport)(MmsHandle,const MmsUiShellViewportV1*)=nullptr;
    MmsResult(MMS_CALL* shellQueryState)(MmsUiShellStateV1*)=nullptr;
    MmsResult(MMS_CALL* shellListPanels)(MmsHandle,MmsUiShellPanelInfoV1*,uint32_t,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* shellMountPanel)(MmsHandle,MmsString,uintptr_t,const MmsUiRectV1*,uint32_t,uint32_t)=nullptr;
    MmsResult(MMS_CALL* shellUnmountPanel)(MmsHandle,MmsString)=nullptr;
    MmsResult(MMS_CALL* shellFocusPanel)(MmsHandle,MmsString)=nullptr;
    MmsResult(MMS_CALL* shellQueryViewportSurfaceCaps)(MmsHandle,uint32_t*,uint64_t*)=nullptr;
    MmsResult(MMS_CALL* shellAcquireViewportSurface)(MmsHandle,MmsUiShellViewportSurfaceV1*)=nullptr;
    MmsResult(MMS_CALL* shellReleaseViewportSurface)(MmsHandle,MmsHandle)=nullptr;
    MmsResult(MMS_CALL* legacyCoordRawApis)(const MmsUiGeometryApiV1**,const MmsUiTimelineApiV1**,
        const MmsUiCurveApiV1**,const MmsUiCanvasGeometryApiV1**)=nullptr;
    MmsResult(MMS_CALL* canvasRelease)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* canvasReadMap)(const MmsUiTargetRefV1*,uint64_t,uint64_t,MmsUiCanvasMapV1*)=nullptr;
    MmsResult(MMS_CALL* canvasLocate)(const MmsUiCanvasMapV1*,uint32_t,MmsUiCanvasPartV1*)=nullptr;
    MmsResult(MMS_CALL* canvasHit)(const MmsUiCanvasMapV1*,const MmsUiGeometryPointV1*,MmsUiCanvasPartV1*)=nullptr;
    MmsResult(MMS_CALL* workspaceRate)(const MmsUiTargetRefV1*,uint64_t,MmsHandle*)=nullptr;
    MmsResult(MMS_CALL* timelineRead)(const MmsUiTargetRefV1*,uint64_t,MmsUiTimelineViewV1*)=nullptr;
    MmsResult(MMS_CALL* accessoryTracks)(MmsAccessoryTracksV1*,MmsAccessoryTrackV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* modelTracks)(MmsModelTracksV1*,MmsModelTrackV1*,uint32_t,MmsModelTimelineKeyV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* modelTrackLabels)(MmsModelTrackLabelsV1*,MmsModelTrackLabelV1*,uint32_t,char*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* timelineSparse)(MmsTimelineViewV1*,MmsTimelineKeyV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* timelineHit)(const MmsUiTimelineViewV1*,const MmsUiGeometryPointV1*,MmsUiTimelineCellV1*)=nullptr;
    MmsResult(MMS_CALL* timelineLocate)(const MmsUiTimelineViewV1*,int32_t,uint32_t,MmsUiTimelineCellV1*)=nullptr;
    MmsResult(MMS_CALL* timelineRegion)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* timelineWorker)(const MmsUiTimelineViewV1*,MmsHandle)=nullptr;
    MmsResult(MMS_CALL* timelineKey)(const MmsUiTimelineViewV1*,int32_t,uint32_t,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* selectionRead)(MmsTimelineSelectionV1*,MmsSelectionKeyV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* selectionListen)(uint32_t)=nullptr;
    MmsResult(MMS_CALL* selectionCheck)(uint32_t,const MmsTimelineSelectionV1*,const MmsSelectionKeyV1*)=nullptr;
    MmsResult(MMS_CALL* selectionCommand)(const MmsTimelineSelectionV1*,uint32_t,const MmsSelectionKeyV1*,uint32_t,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* membersRead)(MmsModelSelectionV1*,MmsModelMemberV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* modelMarks)(MmsModelMarksV1*,uint8_t*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* boneEdits)(MmsBoneEditsV1*,uint8_t*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* localBones)(MmsLocalPoseViewV1*,MmsLocalBonePoseV1*,uint32_t,uint32_t,MmsId*)=nullptr;
    MmsResult(MMS_CALL* localMorphs)(MmsLocalMorphViewV1*,float*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* trackStates)(MmsPoseTrackViewV1*,MmsPoseTrackStateV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* displayKeys)(MmsDisplayKeySetV1*,MmsRegisteredDisplayKeyV1*,uint32_t,
                                    uint8_t*,uint32_t,MmsDisplayParentV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* previewDisplayKeys)(const MmsDisplayKeyModelEditV1*,MmsDisplayKeyPreviewV1*,
                                           uint8_t*,uint32_t,MmsDisplayParentStateV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* trackStateChecks)(const MmsObjectRef*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* poseBatch)(const MmsPoseBatchV1*,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* boneKeyBatch)(const MmsBoneKeyBatchV1*,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* morphKeyBatch)(const MmsMorphKeyBatchV1*,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* displayKeyBatch)(const MmsDisplayKeyBatchV1*,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* displayPanel)(uint32_t)=nullptr;
    MmsResult(MMS_CALL* panelMovePlan)(MmsHandle,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* panelBoneMovePlan)(MmsHandle,DraftPlan,uint32_t)=nullptr;
    MmsResult(MMS_CALL* panelCurvePlan)(MmsHandle,DraftPlan,uint32_t,const MmsUiCurveParametersV1*)=nullptr;
    MmsResult(MMS_CALL* displayDraftPlan)(MmsHandle,DraftPlan,const MmsObjectRef*)=nullptr;
    MmsHandle(MMS_CALL* displayDraftId)()=nullptr;
    MmsResult(MMS_CALL* displayDraftRead)(MmsHandle,MmsDisplayKeyPreviewV1*,uint8_t*,uint32_t,
                                         MmsDisplayParentStateV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* displayDraftResult)(MmsHandle,MmsResult*)=nullptr;
    MmsResult(MMS_CALL* displayDraftGuards)()=nullptr;
    MmsResult(MMS_CALL* boneKeys)(MmsBoneKeySetV1*,MmsRegisteredBoneKeyV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* morphKeys)(MmsMorphKeySetV1*,MmsRegisteredMorphKeyV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* localPoseApply)(const MmsLocalPoseViewV1*,const MmsLocalBoneEditV1*,uint32_t,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* localPoseWorker)()=nullptr;
    MmsResult(MMS_CALL* membersChoose)(const MmsModelSelectionV1*,uint32_t,const MmsModelMemberV1*,uint32_t,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* membersListen)(uint32_t)=nullptr;
    MmsResult(MMS_CALL* membersCheck)(uint32_t,const MmsModelSelectionV1*,const MmsModelMemberV1*)=nullptr;
    MmsResult(MMS_CALL* membersWorker)()=nullptr;
    MmsResult(MMS_CALL* groupsChoose)(const MmsModelSelectionV1*,const MmsModelGroupStateV1*,uint32_t,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* groupsWorker)()=nullptr;
    MmsResult(MMS_CALL* timelineScroll)(const MmsUiTimelineViewV1*,const MmsUiTimelineScrollV1*,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* timelineScrollWorker)()=nullptr;
    MmsResult(MMS_CALL* timelineSeek)(const MmsUiTimelineViewV1*,int32_t,uint32_t,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* timelineSeekWorker)()=nullptr;
    MmsResult(MMS_CALL* timelineSetEditMode)(const MmsUiTimelineViewV1*,int32_t,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* timelineSelectModel)(const MmsUiTimelineViewV1*,const MmsObjectRef*,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* rowsRead)(MmsRowSelectionV1*,MmsObjectRef*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* rowsChoose)(const MmsRowSelectionV1*,uint32_t,const MmsTimelineRowV1*,uint32_t,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* rowsListen)(uint32_t)=nullptr;
    MmsResult(MMS_CALL* rowsCheck)(uint32_t,const MmsRowSelectionV1*,const MmsObjectRef*)=nullptr;
    MmsResult(MMS_CALL* rowsWorker)()=nullptr;
    MmsResult(MMS_CALL* timelineRange)(const MmsTimelineSelectionV1*,const MmsUiTimelineViewV1*,const MmsTimelineRangeV1*,
                                       MmsSelectionKeyV1*,uint32_t,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* marqueePlan)(MmsHandle,uint32_t,DraftPlan,uint32_t)=nullptr;
    MmsResult(MMS_CALL* panelMarqueePlan)(MmsHandle,uint32_t,DraftPlan,uint32_t,uint32_t)=nullptr;
    MmsHandle(MMS_CALL* marqueeId)()=nullptr;
    MmsResult(MMS_CALL* marqueeRead)(MmsHandle,MmsTimelineRangeV1*,MmsSelectionKeyV1*,uint32_t,uint32_t*)=nullptr;
    MmsResult(MMS_CALL* marqueeResult)(MmsHandle,MmsResult*)=nullptr;
    MmsResult(MMS_CALL* marqueeDenied)(const MmsTimelineSelectionV1*,uint32_t)=nullptr;
    MmsResult(MMS_CALL* marqueeGuards)()=nullptr;
    MmsResult(MMS_CALL* planMove)(MmsHandle,DraftPlan,int32_t)=nullptr;
    MmsResult movePlan(MmsHandle region,DraftPlan plan,int32_t companion=0)const{return planMove(region,plan,companion);}
    MmsHandle(MMS_CALL* moveId)()=nullptr;
    MmsResult(MMS_CALL* moveRead)(MmsHandle,int32_t*)=nullptr;
    MmsResult(MMS_CALL* moveResult)(MmsHandle,MmsResult*)=nullptr;
    MmsResult(MMS_CALL* moveGuards)(MmsHandle)=nullptr;
    MmsResult(MMS_CALL* curveRead)(const MmsUiTargetRefV1*,uint64_t,MmsUiCurveViewV1*)=nullptr;
    MmsResult(MMS_CALL* rateState)(MmsUiCurveRateStateV1*)=nullptr;
    MmsResult(MMS_CALL* pointerState)(MmsUiPointerStateV1*)=nullptr;
    MmsResult(MMS_CALL* curveParameters)(MmsUiCurveParametersV1*)=nullptr;
    MmsResult(MMS_CALL* boneValues)(uint32_t,int32_t,uint32_t,MmsSignedBoneValuesV1*,MmsBoneMotionInfoV1*)=nullptr;
    MmsResult(MMS_CALL* boneCurveAxis)(uint32_t,uint32_t,MmsBoneCurveInfoV1*,MmsBoneCurvePageV1*)=nullptr;
    MmsResult(MMS_CALL* targetAccess)()=nullptr;
    MmsResult(MMS_CALL* targetCapture)(uint32_t,uint32_t,MmsBoneCurveHandleV1*)=nullptr;
    MmsResult(MMS_CALL* targetPreview)(const MmsBoneCurveHandleV1*,MmsBoneCurvePreviewV1*)=nullptr;
    MmsResult(MMS_CALL* targetCommand)(const MmsBoneCurveHandleV1*,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* targetRelease)()=nullptr;
    MmsResult(MMS_CALL* heldBoneValues)(uint32_t,MmsSignedBoneValuesV1*)=nullptr;
    MmsResult(MMS_CALL* selectionCurve)(MmsUiCurveParametersV1*)=nullptr;
    MmsResult(MMS_CALL* curveSettings)(MmsUiCurveSettingsV1*)=nullptr;
    MmsResult(MMS_CALL* settingsCommand)(const MmsUiCurveSettingsV1*,const MmsUiCurveOptionsV1*,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* parameterPreview)(const MmsUiCurveParametersV1*,uint32_t,
                                         const MmsUiGeometryPointV1*,MmsUiGeometryPointV1*)=nullptr;
    MmsResult(MMS_CALL* parameterCommand)(const MmsUiCurveParametersV1*,uint32_t,
                                         const MmsUiGeometryPointV1*,DraftPlan)=nullptr;
    MmsResult(MMS_CALL* curveHit)(const MmsUiCurveViewV1*,const MmsUiGeometryPointV1*,MmsUiCurveHitV1*)=nullptr;
    MmsResult(MMS_CALL* curveLocate)(const MmsUiCurveViewV1*,const MmsUiGeometryPointV1*,MmsUiGeometryPointV1*)=nullptr;
    MmsResult(MMS_CALL* curveRegion)(MmsHandle,uint32_t)=nullptr;
    MmsResult(MMS_CALL* curveWorker)(const MmsUiCurveViewV1*,MmsHandle)=nullptr;
    MmsResult(MMS_CALL* draftPlan)(DraftPlan)=nullptr;
    MmsHandle(MMS_CALL* draftId)()=nullptr;
    MmsResult(MMS_CALL* draftRead)(MmsHandle,MmsUiGeometryPointV1*)=nullptr;
    MmsResult(MMS_CALL* draftResult)(MmsHandle,MmsResult*)=nullptr;
    MmsResult(MMS_CALL* draftGuards)(MmsHandle)=nullptr;
    explicit Probe(const wchar_t* filename=L"ui_catalog_probe.dll"){
        const auto module=GetModuleHandleW(filename);Require(module!=nullptr,"production Manager loaded the original probe DLL");
#define PROBE_EXPORT(member,name) member=reinterpret_cast<decltype(member)>(GetProcAddress(module,name));Require(member!=nullptr,"resolve original C ABI probe export " name)
        PROBE_EXPORT(state,"UiCatalogProbeState");PROBE_EXPORT(capabilities,"UiCatalogProbeCapabilities");
        PROBE_EXPORT(modelRows,"UiModelRows");
        PROBE_EXPORT(accessoryRow,"UiAccessoryRow");
        PROBE_EXPORT(acquire,"UiCatalogProbeAcquire");PROBE_EXPORT(resolve,"UiCatalogProbeResolve");
        PROBE_EXPORT(release,"UiCatalogProbeRelease");PROBE_EXPORT(readOnly,"UiCatalogProbeReadOnly");
        PROBE_EXPORT(geometryResolve,"UiGeometryResolve");PROBE_EXPORT(geometryAcquire,"UiGeometryAcquire");
        PROBE_EXPORT(geometryMap,"UiGeometryMap");PROBE_EXPORT(geometryRelease,"UiGeometryRelease");
        PROBE_EXPORT(inputPlan,"UiInputPlan");PROBE_EXPORT(inputTrace,"UiInputTrace");
        PROBE_EXPORT(inputMeasure,"UiInputMeasure");
        PROBE_EXPORT(inputRegion,"UiInputRegion");PROBE_EXPORT(inputRemove,"UiInputRemove");
        PROBE_EXPORT(inputRelease,"UiInputRelease");PROBE_EXPORT(inputWorker,"UiInputWorker");
        PROBE_EXPORT(invalidatePanelMapping,"UiInvalidatePanelMapping");
        PROBE_EXPORT(paintCreate,"UiPaintCreate");PROBE_EXPORT(paintSubmit,"UiPaintSubmit");
        PROBE_EXPORT(paintDestroy,"UiPaintDestroy");PROBE_EXPORT(paintPreviewRegion,"UiPaintPreviewRegion");
        PROBE_EXPORT(workspaceAccess,"UiWorkspaceAccess");PROBE_EXPORT(canvasQuery,"UiCanvasQuery");
        PROBE_EXPORT(canvasMount,"UiCanvasMount");PROBE_EXPORT(canvasPresent,"UiCanvasPresent");
        PROBE_EXPORT(canvasPresentParts,"UiCanvasPresentParts");
        PROBE_EXPORT(workspaceQueryRegions,"UiWorkspaceQueryRegions");
        PROBE_EXPORT(workspaceAcquireRegion,"UiWorkspaceAcquireRegion");
        PROBE_EXPORT(workspaceReleaseRegion,"UiWorkspaceReleaseRegion");
        PROBE_EXPORT(workspaceOpenFloating,"UiWorkspaceOpenFloating");
        PROBE_EXPORT(workspaceCloseFloating,"UiWorkspaceCloseFloating");
        PROBE_EXPORT(workspaceSetFloatingBounds,"UiWorkspaceSetFloatingBounds");
        PROBE_EXPORT(workspaceQueryFloating,"UiWorkspaceQueryFloating");
        PROBE_EXPORT(workspaceFloatingViewInfo,"UiWorkspaceFloatingViewInfo");
        PROBE_EXPORT(workspaceSavePreset,"UiWorkspaceSavePreset");
        PROBE_EXPORT(workspaceApplyPreset,"UiWorkspaceApplyPreset");
        PROBE_EXPORT(workspaceDeletePreset,"UiWorkspaceDeletePreset");
        PROBE_EXPORT(workspaceListPresets,"UiWorkspaceListPresets");
        PROBE_EXPORT(workspaceExportPresetJson,"UiWorkspaceExportPresetJson");
        PROBE_EXPORT(workspaceImportPresetJson,"UiWorkspaceImportPresetJson");
        PROBE_EXPORT(workspaceQueryDockTree,"UiWorkspaceQueryDockTree");
        PROBE_EXPORT(workspaceSetDockTree,"UiWorkspaceSetDockTree");
        PROBE_EXPORT(workspaceDockPanel,"UiWorkspaceDockPanel");
        PROBE_EXPORT(workspaceSetSplitRatio,"UiWorkspaceSetSplitRatio");
        PROBE_EXPORT(workspaceSetActiveTab,"UiWorkspaceSetActiveTab");
        PROBE_EXPORT(shellAccess,"UiShellAccess");
        PROBE_EXPORT(shellRegister,"UiShellRegister");
        PROBE_EXPORT(shellSetActivateResult,"UiShellSetActivateResult");
        PROBE_EXPORT(shellActivate,"UiShellActivate");
        PROBE_EXPORT(shellDeactivate,"UiShellDeactivate");
        PROBE_EXPORT(shellUnregister,"UiShellUnregister");
        PROBE_EXPORT(shellSetViewport,"UiShellSetViewport");
        PROBE_EXPORT(shellQueryState,"UiShellQueryState");
        PROBE_EXPORT(shellListPanels,"UiShellListPanels");
        PROBE_EXPORT(shellMountPanel,"UiShellMountPanel");
        PROBE_EXPORT(shellUnmountPanel,"UiShellUnmountPanel");
        PROBE_EXPORT(shellFocusPanel,"UiShellFocusPanel");
        PROBE_EXPORT(shellQueryViewportSurfaceCaps,"UiShellQueryViewportSurfaceCaps");
        PROBE_EXPORT(shellAcquireViewportSurface,"UiShellAcquireViewportSurface");
        PROBE_EXPORT(shellReleaseViewportSurface,"UiShellReleaseViewportSurface");
        PROBE_EXPORT(legacyCoordRawApis,"UiLegacyCoordRawApis");
        PROBE_EXPORT(canvasRelease,"UiCanvasRelease");
        PROBE_EXPORT(workspaceRate,"UiWorkspaceRate");
        PROBE_EXPORT(canvasReadMap,"UiCanvasReadMap");PROBE_EXPORT(canvasLocate,"UiCanvasLocate");
        PROBE_EXPORT(canvasHit,"UiCanvasHit");
        PROBE_EXPORT(timelineRead,"UiTimelineRead");PROBE_EXPORT(timelineHit,"UiTimelineHit");
        PROBE_EXPORT(accessoryTracks,"UiAccessoryTracks");PROBE_EXPORT(timelineSparse,"UiTimelineSparse");
        PROBE_EXPORT(modelTracks,"UiModelTracks");
        PROBE_EXPORT(modelTrackLabels,"UiModelTrackLabels");
        PROBE_EXPORT(timelineLocate,"UiTimelineLocate");PROBE_EXPORT(timelineRegion,"UiTimelineRegion");
        PROBE_EXPORT(timelineWorker,"UiTimelineWorker");
        PROBE_EXPORT(timelineKey,"UiTimelineKey");PROBE_EXPORT(planMove,"UiTimelineMovePlan");
        PROBE_EXPORT(selectionRead,"UiTimelineSelectionRead");
        PROBE_EXPORT(selectionListen,"UiTimelineSelectionListen");
        PROBE_EXPORT(selectionCheck,"UiTimelineSelectionCheck");
        PROBE_EXPORT(selectionCommand,"UiTimelineSelectionCommand");
        PROBE_EXPORT(membersRead,"UiModelMembers");PROBE_EXPORT(membersChoose,"UiMembersChoose");
        PROBE_EXPORT(modelMarks,"UiModelMarks");
        PROBE_EXPORT(boneEdits,"UiBoneEdits");
        PROBE_EXPORT(localBones,"UiLocalBones");PROBE_EXPORT(localPoseApply,"UiLocalPoseApply");
        PROBE_EXPORT(boneKeys,"UiBoneKeys");
        PROBE_EXPORT(morphKeys,"UiMorphKeys");
        PROBE_EXPORT(trackStates,"UiTrackStates");
        PROBE_EXPORT(displayKeys,"UiDisplayKeys");
        PROBE_EXPORT(previewDisplayKeys,"UiPreviewDisplayKeys");
        PROBE_EXPORT(trackStateChecks,"UiTrackStateChecks");
        PROBE_EXPORT(localMorphs,"UiLocalMorphs");PROBE_EXPORT(poseBatch,"UiPoseBatch");
        PROBE_EXPORT(boneKeyBatch,"UiBoneKeyBatch");
        PROBE_EXPORT(morphKeyBatch,"UiMorphKeyBatch");
        PROBE_EXPORT(displayKeyBatch,"UiDisplayKeyBatch");
        PROBE_EXPORT(displayPanel,"UiDisplayPanel");
        PROBE_EXPORT(panelMovePlan,"UiPanelMovePlan");PROBE_EXPORT(panelBoneMovePlan,"UiPanelBoneMovePlan");
        PROBE_EXPORT(panelCurvePlan,"UiPanelCurvePlan");
        PROBE_EXPORT(displayDraftPlan,"UiDisplayDraftPlan");PROBE_EXPORT(displayDraftId,"UiDisplayDraftId");
        PROBE_EXPORT(displayDraftRead,"UiDisplayDraftRead");PROBE_EXPORT(displayDraftResult,"UiDisplayDraftResult");
        PROBE_EXPORT(displayDraftGuards,"UiDisplayDraftGuards");
        PROBE_EXPORT(localPoseWorker,"UiLocalPoseWorker");
        PROBE_EXPORT(membersListen,"UiMembersListen");PROBE_EXPORT(membersCheck,"UiMembersCheck");
        PROBE_EXPORT(membersWorker,"UiMembersWorker");
        PROBE_EXPORT(groupsChoose,"UiGroupsChoose");PROBE_EXPORT(groupsWorker,"UiGroupsWorker");
        PROBE_EXPORT(timelineScroll,"UiTimelineScroll");PROBE_EXPORT(timelineScrollWorker,"UiTimelineScrollWorker");
        PROBE_EXPORT(timelineSeek,"UiTimelineSeek");PROBE_EXPORT(timelineSeekWorker,"UiTimelineSeekWorker");
        PROBE_EXPORT(timelineSetEditMode,"UiTimelineSetEditMode");PROBE_EXPORT(timelineSelectModel,"UiTimelineSelectModel");
        PROBE_EXPORT(rowsRead,"UiRowsRead");PROBE_EXPORT(rowsChoose,"UiRowsChoose");
        PROBE_EXPORT(rowsListen,"UiRowsListen");PROBE_EXPORT(rowsCheck,"UiRowsCheck");
        PROBE_EXPORT(rowsWorker,"UiRowsWorker");
        PROBE_EXPORT(timelineRange,"UiTimelineRange");PROBE_EXPORT(marqueePlan,"UiMarqueePlan");
        PROBE_EXPORT(panelMarqueePlan,"UiPanelMarqueePlan");
        PROBE_EXPORT(marqueeId,"UiMarqueeId");PROBE_EXPORT(marqueeRead,"UiMarqueeRead");
        PROBE_EXPORT(marqueeResult,"UiMarqueeResult");PROBE_EXPORT(marqueeDenied,"UiMarqueeDenied");
        PROBE_EXPORT(marqueeGuards,"UiMarqueeGuards");
        PROBE_EXPORT(moveId,"UiTimelineMoveId");PROBE_EXPORT(moveRead,"UiTimelineMoveRead");
        PROBE_EXPORT(moveResult,"UiTimelineMoveResult");PROBE_EXPORT(moveGuards,"UiTimelineMoveGuards");
        PROBE_EXPORT(curveRead,"UiCurveRead");PROBE_EXPORT(curveHit,"UiCurveHit");
        PROBE_EXPORT(rateState,"UiCurveRateState");
        PROBE_EXPORT(pointerState,"UiPointerState");
        PROBE_EXPORT(curveParameters,"UiCurveParameters");
        PROBE_EXPORT(boneValues,"UiBoneValues");
        PROBE_EXPORT(boneCurveAxis,"UiBoneCurveAxis");
        PROBE_EXPORT(targetAccess,"UiTargetCurveAccess");
        PROBE_EXPORT(targetCapture,"UiTargetCurveCapture");
        PROBE_EXPORT(targetPreview,"UiTargetCurvePreview");
        PROBE_EXPORT(targetCommand,"UiTargetCurveCommand");
        PROBE_EXPORT(targetRelease,"UiTargetCurveRelease");
        PROBE_EXPORT(heldBoneValues,"UiReadHeldBoneValues");
        PROBE_EXPORT(selectionCurve,"UiTimelineSelectionCurve");
        PROBE_EXPORT(curveSettings,"UiCurveSettings");
        PROBE_EXPORT(settingsCommand,"UiCurveSettingsCommand");
        PROBE_EXPORT(parameterPreview,"UiCurveParameterPreview");
        PROBE_EXPORT(parameterCommand,"UiCurveParameterCommand");
        PROBE_EXPORT(curveLocate,"UiCurveLocate");PROBE_EXPORT(curveRegion,"UiCurveRegion");
        PROBE_EXPORT(curveWorker,"UiCurveWorker");
        PROBE_EXPORT(draftPlan,"UiCurveDraftPlan");PROBE_EXPORT(draftId,"UiCurveDraftId");
        PROBE_EXPORT(draftRead,"UiCurveDraftRead");PROBE_EXPORT(draftResult,"UiCurveDraftResult");
        PROBE_EXPORT(draftGuards,"UiCurveDraftGuards");
#undef PROBE_EXPORT
    }
    ProbeState State()const{ProbeState out{};out.size=sizeof(out);Require(state(&out)==MMS_OK,"read original DLL counters and registered handles");return out;}
    InputTrace Trace(unsigned expected)const{
        InputTrace trace{sizeof(InputTrace)};
        Require(inputTrace(&trace)==MMS_OK&&!trace.invalid,"read complete pointer events recorded by the DLL");
        if(trace.count!=expected)std::printf("Pointer events: got %u, expected %u\n",trace.count,expected);
        Require(trace.count==expected,"exactly the expected input callbacks were delivered");
        return trace;
    }
    void Plan(MmsHandle handler,bool capture,bool focus=false,bool nested=false,uint32_t failEvent=0,bool expectStop=false)const{
        Require(inputPlan(handler,capture,focus,nested,failEvent,expectStop)==MMS_OK,"configure the ordinary DLL pointer callback");
    }
};
constexpr uint32_t kAllScopes=MMS_UI_CATALOG_REGISTRY|MMS_UI_CATALOG_MAIN_MENU|MMS_UI_CATALOG_MAIN_CONTROLS;
struct Snapshot {
    const Probe& probe;MmsUiCatalogSnapshotV1 value{};
    explicit Snapshot(const Probe& p):probe(p){value.h=H<MmsUiCatalogSnapshotV1>();Require(probe.acquire(kAllScopes,&value)==MMS_OK,"acquire public catalog through actual loaded DLL");}
    ~Snapshot(){
        if(value.handle&&probe.release(value.handle)!=MMS_OK){
            std::fprintf(stderr,"FAIL [%s] release actual catalog snapshot before fixture shutdown\n",stage);
            std::exit(2);
        }
    }
    Snapshot(const Snapshot&)=delete;
};
template<class T> const T& At(MmsSpan span,uint64_t index){
    Require(index<span.count&&span.data&&span.stride>=sizeof(T)&&span.recordVersion==1,"leased span has the negotiated record type and bounded index");
    return *reinterpret_cast<const T*>(static_cast<const unsigned char*>(span.data)+size_t(index*span.stride));
}
const MmsUiCatalogEntryV1& Entry(const MmsUiCatalogSnapshotV1& snapshot,const char* id){
    const MmsUiCatalogEntryV1* found=nullptr;
    for(uint64_t i=0;i<snapshot.elements.count;++i){const auto& entry=At<MmsUiCatalogEntryV1>(snapshot.elements,i);
        if(Is(entry.id,id)){Require(!found,"catalog IDs never duplicate");found=&entry;}}
    Require(found!=nullptr,"required actual host element is present in the catalog");return *found;
}
const MmsUiCatalogEntryV1& Label(const MmsUiCatalogSnapshotV1& snapshot,const char* label){
    const MmsUiCatalogEntryV1* found=nullptr;
    for(uint64_t i=0;i<snapshot.elements.count;++i){const auto& entry=At<MmsUiCatalogEntryV1>(snapshot.elements,i);
        if(Is(entry.label,label)){Require(!found,"fixture label appears exactly once");found=&entry;}}
    Require(found!=nullptr,"actual materialized native menu label is discoverable");return *found;
}
std::string SnapshotBytes(const MmsUiCatalogSnapshotV1& snapshot){
    std::string result;
    const auto scalar=[&](const auto& value){result.append(reinterpret_cast<const char*>(&value),sizeof(value));};
    const auto string=[&](MmsString value){scalar(value.bytes);result+=Text(value);};
    scalar(snapshot.revision);scalar(snapshot.registryRevision);scalar(snapshot.projectEpoch);
    scalar(snapshot.requestedScopes);scalar(snapshot.availableScopes);scalar(snapshot.coverageFlags);
    for(uint64_t i=0;i<snapshot.elements.count;++i){const auto& e=At<MmsUiCatalogEntryV1>(snapshot.elements,i);
        scalar(e.element);string(e.id);string(e.ownerPlugin);string(e.parentId);string(e.label);string(e.commandId);string(e.propertyId);
        scalar(e.descriptionGeneration);scalar(e.target);scalar(e.bounds);scalar(e.kind);scalar(e.origin);scalar(e.scope);
        scalar(e.knownFields);scalar(e.state);scalar(e.role);scalar(e.ordinal);}
    for(uint64_t i=0;i<snapshot.registrations.count;++i){const auto& r=At<MmsUiCatalogRegistrationV1>(snapshot.registrations,i);
        scalar(r.handle);string(r.id);string(r.ownerPlugin);string(r.label);scalar(r.kind);scalar(r.flags);}
    return result;
}

struct MessageCounts{uint64_t commands=0,menu=0,popup=0,draw=0,measure=0;};
struct Messages {
    HWND window;MessageCounts counts{};
    explicit Messages(HWND value):window(value){Require(SetWindowSubclass(window,Procedure,0x55494341,reinterpret_cast<DWORD_PTR>(this))!=FALSE,"observe only the owned main window");}
    ~Messages(){if(IsWindow(window))RemoveWindowSubclass(window,Procedure,0x55494341);}
    static LRESULT CALLBACK Procedure(HWND window,UINT message,WPARAM wParam,LPARAM lParam,UINT_PTR,DWORD_PTR data){
        auto& self=*reinterpret_cast<Messages*>(data);
        switch(message){case WM_COMMAND:++self.counts.commands;break;case WM_INITMENU:++self.counts.menu;break;
        case WM_INITMENUPOPUP:++self.counts.popup;break;case WM_DRAWITEM:++self.counts.draw;break;case WM_MEASUREITEM:++self.counts.measure;break;}
        return DefSubclassProc(window,message,wParam,lParam);
    }
};
struct Invariant {
    MMDApp& app;const Probe& probe;Messages& messages;
    int frame;uint8_t modified;uint64_t sceneRevision,sceneGeneration;
    HWND focus,capture;ProbeState before;MessageCounts counts;
    plugins::SharedHistory* history;uint64_t revision=0,retained=0;size_t undo=0,redo=0;
    Invariant(MMDApp& a,const Probe& p,Messages& m):app(a),probe(p),messages(m),frame(a.CurrentFrame()),modified(a.state.sceneModified),
        sceneRevision(a.SceneRevision()),sceneGeneration(a.SceneGeneration()),focus(GetFocus()),capture(GetCapture()),before(p.State()),counts(m.counts),history(plugins::NativeHistory(&a)){
        if(history){Require(history->Revision(revision)==MMS_OK,"capture actual common history revision");retained=history->RetainedBytes();undo=history->UndoCount();redo=history->RedoCount();}
    }
    void Check(){
        const auto after=probe.State();
        Require(app.CurrentFrame()==frame&&app.state.sceneModified==modified&&app.SceneRevision()==sceneRevision&&app.SceneGeneration()==sceneGeneration,
            "catalog reads and rejected native writes preserve playhead, scene data and scene revisions");
        Require(GetFocus()==focus&&GetCapture()==capture,"catalog operations neither move focus nor capture input");
        Require(after.stateCalls==before.stateCalls&&after.invokes==before.invokes,"catalog reads invoke no command providers or commands");
        Require(!std::memcmp(&counts,&messages.counts,sizeof(counts)),"catalog calls send no command, popup initialization, measure or draw messages");
        Require(plugins::NativeHistory(&app)==history,"catalog calls preserve actual journal identity");
        if(history){uint64_t now=0;Require(history->Revision(now)==MMS_OK&&now==revision&&history->RetainedBytes()==retained&&history->UndoCount()==undo&&history->RedoCount()==redo,
            "catalog operations add no undo/redo steps or retained history payload");}
    }
};
void Stale(const Probe& probe,const MmsUiTargetRefV1& ref){
    MmsUiCatalogEntryV1 output;std::memset(&output,0x5a,sizeof(output));output.h=H<MmsUiCatalogEntryV1>();
    const auto untouched=output;MmsHandle lease=0x9595959595959595ull;
    Require(probe.resolve(&ref,&output,&lease)==MMS_E_STALE,"retired native instance or project epoch rejects the old target reference");
    Require(!std::memcmp(&output,&untouched,sizeof(output))&&lease==0x9595959595959595ull,"stale resolve leaves both caller outputs unchanged");
}
MmsUiCatalogEntryV1 Resolve(const Probe& probe,const MmsUiTargetRefV1& ref){
    MmsUiCatalogEntryV1 out{};out.h=H<MmsUiCatalogEntryV1>();MmsHandle lease=0;
    Require(probe.resolve(&ref,&out,&lease)==MMS_OK&&lease&&out.element==ref.element,"resolve the exact original current element through the public ABI");
    // Copy only scalars for the caller. Leased strings must be consumed before
    // release; the checks needing strings occur here.
    Require(out.target.element==ref.element&&out.target.instanceGeneration==ref.instanceGeneration&&out.target.projectEpoch==ref.projectEpoch,
        "resolve preserves original handle, presentation identity and project epoch");
    Require(probe.release(lease)==MMS_OK,"release the exact owner-scoped resolve lease");
    out.id={};out.ownerPlugin={};out.parentId={};out.label={};out.commandId={};out.propertyId={};return out;
}
unsigned FindMenu(HMENU menu,const wchar_t* label){
    unsigned result=0;
    for(int i=0;menu&&i<GetMenuItemCount(menu);++i){wchar_t text[256]{};GetMenuStringW(menu,UINT(i),text,256,MF_BYPOSITION);
        if(!std::wcscmp(text,label)){const auto id=GetMenuItemID(menu,i);Require(id&&id!=UINT(-1)&&!result,"one actual plugin command menu ID");result=id;}
        if(const auto child=GetSubMenu(menu,i)){const auto nested=FindMenu(child,label);if(nested){Require(!result,"no duplicate plugin command label");result=nested;}}}
    return result;
}
struct NativeMenu {
    HWND window;HMENU root,popup=nullptr;
    explicit NativeMenu(HWND main):window(main),root(GetMenu(main)){
        Require(root!=nullptr,"actual MMS main menu exists before fixture mutation");popup=CreatePopupMenu();Require(popup!=nullptr,"create own unopened native submenu");
        Require(AppendMenuW(popup,MF_STRING,0x7d10,L"Catalog native leaf \x03a9")&&AppendMenuW(popup,MF_SEPARATOR,0,nullptr)&&
            AppendMenuW(popup,MF_OWNERDRAW,0x7d11,reinterpret_cast<LPCWSTR>(UINT_PTR(0x1234))),"create native string, separator and unknown owner-draw metadata");
        Require(AppendMenuW(root,MF_POPUP,reinterpret_cast<UINT_PTR>(popup),L"Catalog fixture native root")!=FALSE,"append only the fixture's native submenu to its own main window");
    }
    ~NativeMenu(){
        if(!popup)return;
        if(IsMenu(root))for(int i=GetMenuItemCount(root)-1;i>=0;--i)if(GetSubMenu(root,i)==popup){RemoveMenu(root,UINT(i),MF_BYPOSITION);break;}
        if(IsMenu(popup))DestroyMenu(popup);
    }
};

#if !MMD_ORIGINAL_PROFILE
using GeometryPair=std::array<MmsUiGeometrySnapshotV1,2>;
constexpr const char* geometryIds[]={"mms.catalog.main.hotspot.timeline.grid","mms.catalog.main.hotspot.interpolation.curve"};
bool SameTarget(const MmsUiTargetRefV1& a,const MmsUiTargetRefV1& b){
    return a.element==b.element&&a.instanceGeneration==b.instanceGeneration&&a.projectEpoch==b.projectEpoch;
}
void CheckPointMapping(const Probe& probe,const MmsUiGeometrySnapshotV1& g,const RECT& rect){
    const double scale=96.0/g.targetDpi;
    const auto closeEnough=[](double a,double b){return std::abs(a-b)<1e-8;};
    Require(g.originPx.x==rect.left&&g.originPx.y==rect.top&&
            closeEnough(g.widthDip,(rect.right-rect.left)*scale)&&closeEnough(g.heightDip,(rect.bottom-rect.top)*scale),
            "geometry uses the exact native hit rectangle in main client pixels");
    // The last pixel is inside the half-open box. A captured pointer may
    // move outside it, so the last sample must survive without clamping.
    const MmsUiGeometryPointV1 points[]={{double(rect.left),double(rect.top)},
        {double(rect.right-1),double(rect.bottom-1)},{double(rect.left-7),double(rect.top-3)}};
    MmsUiGeometryPointV1 local[_countof(points)]{};
    Require(probe.geometryMap(g.handle,MMS_UI_GEOMETRY_CLIENT_PX,MMS_UI_GEOMETRY_LOCAL_DIP,
            points,_countof(points),local)==MMS_OK,"map actual main-client pixels to local DIP");
    for(unsigned i=0;i<_countof(points);++i)
        Require(closeEnough(local[i].x,(points[i].x-rect.left)*scale)&&closeEnough(local[i].y,(points[i].y-rect.top)*scale),
                "local DIP retains the native pixel offset and sign");
    Require(probe.geometryMap(g.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_CLIENT_PX,
            local,_countof(points),local)==MMS_OK,"invert local DIP in place through the same geometry lease");
    for(unsigned i=0;i<_countof(points);++i)
        Require(closeEnough(local[i].x,points[i].x)&&closeEnough(local[i].y,points[i].y),"pixel round trip");
}
void CheckEditorCoordinates(const Probe& probe,const GeometryPair& pair,const MainPanelVerticalLayout& layout,const RECT& curve){
    // Exercise a frame cell and both curve endpoints independently of the
    // rectangle comparison. A shared off-by-one must not move a key or handle.
    const auto& grid=pair[0];
    MmsUiGeometryPointV1 cell{double(layout.Pixels(6)+layout.Pixels(100+2*13-6)),double(layout.GridTop()+layout.Pixels(22))};
    Require(probe.geometryMap(grid.handle,MMS_UI_GEOMETRY_CLIENT_PX,MMS_UI_GEOMETRY_LOCAL_DIP,&cell,1,&cell)==MMS_OK&&
            cell.x>=0&&cell.x<grid.widthDip&&cell.y>=0&&cell.y<grid.heightDip,"timeline cell center inside current local geometry");
    Require(probe.geometryMap(grid.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_CLIENT_PX,&cell,1,&cell)==MMS_OK&&
            (layout.DesignX(int(std::lround(cell.x)))-100)/13==2&&(layout.DesignY(int(std::lround(cell.y)))-160)/14==0,
            "grid conversion retains frame column 2 and track row 0");
    const auto& g=pair[1];
    const double pixel=96.0/g.targetDpi;
    MmsUiGeometryPointV1 ends[]={{0,0},{g.widthDip-pixel,g.heightDip-pixel}};
    Require(probe.geometryMap(g.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_CLIENT_PX,ends,2,ends)==MMS_OK,
            "map first and last curve pixels");
    for(int i=0;i<2;++i){
        const POINT point{std::lround(ends[i].x),std::lround(ends[i].y)};
        const auto design=BottomCurveDesignPoint(curve,point);
        Require(PtInRect(&curve,point)&&design.x==127*i&&design.y==127*i,"interpolation input covers both endpoints");
    }
}
void MeasureMapping(const Probe& probe,const GeometryPair& pair){
    constexpr unsigned calls=32768;
    const auto begin=std::chrono::steady_clock::now();
    double checksum=0;
    for(unsigned i=0;i<calls;++i){
        const auto& g=pair[i%2];
        MmsUiGeometryPointV1 p{g.originPx.x+(i%32),g.originPx.y+(i%16)};
        if(probe.geometryMap(g.handle,MMS_UI_GEOMETRY_CLIENT_PX,MMS_UI_GEOMETRY_LOCAL_DIP,&p,1,&p)!=MMS_OK)
            throw std::runtime_error("live pointer mapping failed");
        checksum+=p.x+p.y;
    }
    const auto elapsed=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
    Require(std::isfinite(checksum)&&checksum>0,"nonempty pointer mapping sample");
    std::printf("Geometry: %u single-point DLL calls, %.1f ns/call, clientDpi=%u, UI=%d%%\n",
                calls,elapsed/calls,pair[0].clientDpi,ui_scale::Percent());
}
GeometryPair CurrentGeometry(MMDApp& app,const Probe& probe,Messages& messages){
    Invariant read(app,probe,messages);
    RECT client{};Require(GetClientRect(app.MainWindow(),&client)!=FALSE,"read current client");
    const auto layout=MainPanelLayout(&app,client.bottom);
    const RECT hits[]={layout.TimelineHits(app.SidebarWidth()).grid,BottomCurveRect(&app,client.bottom)};
    using DpiFn=UINT(WINAPI*)(HWND);
    const auto getDpi=reinterpret_cast<DpiFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetDpiForWindow"));
    const auto dc=GetDC(app.MainWindow());Require(dc!=nullptr,"obtain the fixture window DC");
    const UINT dpi=getDpi?getDpi(app.MainWindow()):UINT(GetDeviceCaps(dc,LOGPIXELSX));
    ReleaseDC(app.MainWindow(),dc);
    GeometryPair result{};
    Snapshot catalog(probe);
    for(size_t i=0;i<result.size();++i){
        const auto& entry=Entry(catalog.value,geometryIds[i]);
        MmsUiTargetRefV1 ref{H<MmsUiTargetRefV1>()};
        Require((entry.state&MMS_UI_CATALOG_STATE_VISIBLE)&&!IsRectEmpty(&hits[i])&&
                probe.geometryResolve(entry.id,&ref)==MMS_OK&&SameTarget(ref,entry.target),
                "resolve visible timeline and interpolation IDs to their published target");
        auto& g=result[i];g.h=H<MmsUiGeometrySnapshotV1>();
        Require(probe.geometryAcquire(&ref,0,&g)==MMS_OK&&g.handle&&g.geometryRevision&&SameTarget(g.target,ref)&&
                g.targetDpi==dpi&&g.clientDpi==dpi&&dpi,"acquire real geometry at the main coordinate DPI");
        CheckPointMapping(probe,g,hits[i]);
    }
    CheckEditorCoordinates(probe,result,layout,hits[1]);
    MeasureMapping(probe,result);
    read.Check();return result;
}
void CheckRetired(const Probe& probe,const GeometryPair& old,bool hidden){
    for(const auto& g:old){
        MmsUiGeometrySnapshotV1 out{H<MmsUiGeometrySnapshotV1>()};out.handle=77;
        const auto before=out;
        Require(probe.geometryAcquire(&g.target,hidden?0:g.geometryRevision,&out)==(hidden?MMS_E_NOT_READY:MMS_E_STALE)&&
                !std::memcmp(&before,&out,sizeof(out)),"hidden or superseded geometry cannot be reacquired");
        MmsUiGeometryPointV1 point{8,9};
        Require(probe.geometryMap(g.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_CLIENT_PX,&point,1,&point)==MMS_E_STALE&&
                point.x==8&&point.y==9,"stale geometry leaves in-place output untouched");
        Require(probe.geometryRelease(g.handle)==MMS_OK,"release invalidated geometry through its original owner");
    }
}
// Only this host-side fixture sends real messages. The ordinary native DLL
// receives value events from mms.ui.input for both native and owned views.
struct PointerFixture {
    HWND window;
    const Probe& probe;
    const MmsUiGeometrySnapshotV1& grid;

    static MmsUiInputRegionV1 Region(const MmsUiGeometrySnapshotV1& view){
        return {H<MmsUiInputRegionV1>(),view.target,view.geometryRevision,0,0,view.widthDip,view.heightDip};
    }
    MmsHandle Add(const MmsUiInputRegionV1& area)const{
        MmsHandle region=0;
        Require(probe.inputRegion(0,&area,&region)==MMS_OK&&region,"register live component input through the DLL");
        return region;
    }
    void Reject(const MmsUiInputRegionV1& area,MmsResult expected)const{
        MmsHandle out=0x1234;
        const auto result=probe.inputRegion(0,&area,&out);
        if(result!=expected)std::printf("Input registration: got %d, expected %d\n",result,expected);
        Require(result==expected&&out==0x1234,"reject an invalid or inaccessible input region atomically");
    }
    void Send(UINT message,int dx,int dy,WPARAM keys=0)const{
        SendMessageW(window,message,keys,MAKELPARAM(int(grid.originPx.x)+dx,int(grid.originPx.y)+dy));
    }
    COLORREF Pixel(int dx,int dy)const{
        const POINT at{LONG(grid.originPx.x)+dx,LONG(grid.originPx.y)+dy};
        Require(UpdateWindow(window)&&ChildWindowFromPointEx(window,at,CWP_SKIPINVISIBLE)==window,
                "sample the fixture client outside child controls after pending WM_PAINT");
        const auto dc=GetDC(window);
        const auto pixel=dc&&PtVisible(dc,at.x,at.y)?GetPixel(dc,at.x,at.y):CLR_INVALID;
        if(dc)ReleaseDC(window,dc);
        if(pixel==CLR_INVALID)std::printf("Unavailable client sample (%ld,%ld) UI=%d%%\n",at.x,at.y,ui_scale::Percent());
        Require(pixel!=CLR_INVALID,"sample an unobscured client pixel on the isolated desktop");
        return pixel;
    }
    void ExpectPixel(int dx,int dy,COLORREF expected,int tolerance=0)const{
        const auto actual=Pixel(dx,dy);
        const bool ok=std::abs(int(GetRValue(actual))-GetRValue(expected))<=tolerance&&
            std::abs(int(GetGValue(actual))-GetGValue(expected))<=tolerance&&
            std::abs(int(GetBValue(actual))-GetBValue(expected))<=tolerance;
        if(!ok)std::printf("Pixel (%d,%d) got %06lx expected %06lx UI=%d%%\n",dx,dy,actual,expected,ui_scale::Percent());
        Require(ok,"actual painted client pixel matches the expected layer composition");
    }
    MmsResult Submit(MmsHandle layer,const MmsUiPaintCommandV1* commands,uint32_t count)const{
        const MmsUiPaintListV1 list{H<MmsUiPaintListV1>(),grid.target,grid.geometryRevision,commands,count};
        return probe.paintSubmit(layer,&list);
    }
    void CheckPoint(const MmsUiPointerEventV1& event,MmsHandle region,uint32_t kind,int dx,int dy)const{
        Require(event.kind==kind&&event.region==region&&SameTarget(event.target,grid.target)&&
                event.geometryRevision==grid.geometryRevision,"pointer event carries the precise target, geometry and region");
        Require(event.clientPx.x==grid.originPx.x+dx&&event.clientPx.y==grid.originPx.y+dy&&
                std::abs(event.localDip.x-dx*96.0/grid.targetDpi)<1e-8&&
                std::abs(event.localDip.y-dy*96.0/grid.targetDpi)<1e-8,
                "event coordinates match the component origin and preserve signed out-of-bounds positions");
    }
    void Begin(MmsHandle region)const{
        probe.Plan(region,true);
        Send(WM_LBUTTONDOWN,7,6,MK_LBUTTON);
        const auto trace=probe.Trace(1);
        CheckPoint(trace.events[0],region,MMS_UI_POINTER_DOWN,7,6);
        Require(trace.capture==MMS_OK&&GetCapture()==window,"successful HANDLED press acquires real host capture");
    }
    void Cancelled(MmsHandle region,uint32_t reason,HWND expectedCapture=nullptr)const{
        const auto trace=probe.Trace(2);
        CheckPoint(trace.events[1],region,MMS_UI_POINTER_CANCEL,7,6);
        if(trace.events[1].cancelReason!=reason)std::printf("Cancel: got %u, expected %u\n",trace.events[1].cancelReason,reason);
        Require(trace.events[1].cancelReason==reason&&GetCapture()==expectedCapture,
                "cancellation has an explicit reason and releases only the capture it owns");
    }
};

constexpr COLORREF kPreview=RGB(231,13,167),kRetained=RGB(18,80,152);
constexpr uint32_t kOpaque=0xff000000u;
MmsUiPaintCommandV1 Background(const MmsUiGeometrySnapshotV1& view){
    const double p=96.0/view.targetDpi;
    return {MMS_UI_PAINT_FILL_RECT,kOpaque|kRetained,4*p,4*p,32*p,20*p};
}
MmsHandle CheckPaintLayers(MMDApp& app,const Probe& probe,const MmsUiGeometrySnapshotV1& grid){
    stage="paint-retained";
    const PointerFixture f{app.MainWindow(),probe,grid};
    const auto native=f.Pixel(12,12);
    const auto viewport=FramePresentationRect(&app);
    const auto exposure=[] { return ui_metrics::counts[ui_metrics::ViewportExposure].load(); };
    const auto initialExposure=exposure();
    const LONG midX=(viewport.left+viewport.right)/2,midY=(viewport.top+viewport.bottom)/2;
    const RECT inside{midX,midY,midX+1,midY+1};
    Require(!IsRectEmpty(&viewport)&&InvalidateRect(f.window,&inside,FALSE)&&UpdateWindow(f.window)&&
            exposure()==initialExposure+1,"positive control detects a one-pixel viewport exposure");
    const auto counters=[]{
        std::array<uint64_t,ui_metrics::Count> values{};
        for(size_t i=0;i<values.size();++i)values[i]=ui_metrics::counts[i].load();
        return values;
    };
    const auto before=counters();
    const auto scene=app.SceneRevision(),generation=app.SceneGeneration();
    const auto frame=app.CurrentFrame(),modified=int(app.state.sceneModified);
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history?history->UndoCount():0,redo=history?history->RedoCount():0;
    MmsHandle lower=0,upper=0;
    Require(probe.paintCreate(&grid.target,grid.geometryRevision,&lower)==MMS_OK&&lower&&
            probe.paintCreate(&grid.target,grid.geometryRevision,&upper)==MMS_OK&&upper&&lower!=upper,
            "create independent layers through the ordinary DLL");
    const double p=96.0/grid.targetDpi;
    MmsUiPaintCommandV1 overlay[]={
        {MMS_UI_PAINT_PUSH_CLIP,0,10*p,8*p,21*p,15*p},
        {MMS_UI_PAINT_FILL_RECT,0x80000000u|RGB(234,10,50),0,0,30*p,20*p},
        {MMS_UI_PAINT_LINE,kOpaque|RGB(27,224,59),8*p,9*p,24*p,9*p},
        {MMS_UI_PAINT_POP_CLIP}};
    // Submit in the opposite order to creation. Neither command storage
    // nor mutable state from the plugin is available at WM_PAINT.
    auto background=Background(grid);
    Require(f.Submit(upper,overlay,_countof(overlay))==MMS_OK&&f.Submit(lower,&background,1)==MMS_OK,
            "submit clipped translucent and opaque lists in reverse order");
    overlay[1].rgba=0;background.rgba=0;
    RECT damage{};
    Require(GetUpdateRect(f.window,&damage,FALSE)&&damage.left>=grid.originPx.x&&damage.top>=grid.originPx.y&&
            damage.right<=grid.originPx.x+33&&damage.bottom<=grid.originPx.y+21,
            "queued paint damage stays local to the submitted geometry");
    RECT client{},crossing{},bounding{};
    Require(GetClientRect(f.window,&client)&&client.bottom>viewport.bottom,"bottom chrome beneath the viewport");
    const RECT bottom{midX,client.bottom-2,midX+2,client.bottom};
    Require(InvalidateRect(f.window,&bottom,FALSE)&&GetUpdateRect(f.window,&bounding,FALSE)&&
            IntersectRect(&crossing,&bounding,&viewport),"disjoint chrome damage has a bounding box across the viewport");
    f.ExpectPixel(12,12,RGB(126,45,101),1);
    Require(exposure()==initialExposure+1,"merged chrome damage does not expose the intervening scene");
    f.ExpectPixel(12,9,RGB(27,224,59));
    f.ExpectPixel(9,9,kRetained);
    f.ExpectPixel(21,12,kRetained);
    f.ExpectPixel(12,15,kRetained);
    const MmsUiPaintCommandV1 broken[]={Background(grid),{MMS_UI_PAINT_POP_CLIP}};
    Require(f.Submit(upper,broken,2)==MMS_E_ARGUMENT,"reject a list with an unbalanced clip stack");
    Require(InvalidateRect(f.window,&damage,FALSE)!=FALSE,"force replay after rejected submission");
    f.ExpectPixel(12,12,RGB(126,45,101),1);
    Require(f.Submit(upper,nullptr,0)==MMS_OK,"clear the upper layer");
    f.ExpectPixel(12,12,kRetained);
    Require(probe.paintDestroy(upper)==MMS_OK&&probe.paintDestroy(lower)==MMS_OK,"destroy retained layers");
    f.ExpectPixel(12,12,native);

    stage="paint-input-preview";
    background=Background(grid);
    Require(probe.paintCreate(&grid.target,grid.geometryRevision,&lower)==MMS_OK&&f.Submit(lower,&background,1)==MMS_OK,
            "reuse the retained background underneath transient previews");
    const auto region=f.Add(f.Region(grid)),fallback=f.Add(f.Region(grid));
    Require(probe.paintPreviewRegion(region,kOpaque|kPreview)==MMS_OK,"enable callback-local preview commands");
    probe.Plan(fallback,true);
    f.Send(WM_LBUTTONDOWN,12,12,MK_LBUTTON);
    Require(probe.Trace(2).events[1].region==fallback&&GetCapture()==f.window,
            "the next region captures after the first preview passes");
    f.ExpectPixel(12,12,kRetained);
    f.Send(WM_LBUTTONUP,12,12);
    Require(probe.inputRemove(fallback)==MMS_OK,"retire the fallback input region");
    probe.Plan(region,true);
    f.Send(WM_LBUTTONDOWN,12,12,MK_LBUTTON);
    f.ExpectPixel(12,12,kPreview);
    uint32_t delivered=0;
    constexpr unsigned moves=1024;
    Require(probe.inputMeasure(1,&delivered)==MMS_OK,"start the captured preview sample");
    const auto start=std::chrono::steady_clock::now();
    for(unsigned i=0;i<moves;++i)f.Send(WM_MOUSEMOVE,17+int(i%8),12,MK_LBUTTON);
    const auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    Require(probe.inputMeasure(0,&delivered)==MMS_OK&&delivered==moves,"all captured preview submissions succeeded");
    f.ExpectPixel(12,12,kRetained);
    f.ExpectPixel(24,12,kPreview);
    SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);
    Require(probe.Trace(2).events[1].cancelReason==MMS_UI_CANCEL_ESCAPE&&!GetCapture(),"cancel preview capture");
    f.ExpectPixel(24,12,kRetained);
    f.Send(WM_LBUTTONUP,24,12);
    probe.Plan(region,true,false,false,MMS_UI_POINTER_MOVE);
    f.Send(WM_LBUTTONDOWN,12,12,MK_LBUTTON);
    f.ExpectPixel(12,12,kPreview);
    f.Send(WM_MOUSEMOVE,24,12,MK_LBUTTON);
    Require(probe.Trace(3).events[2].cancelReason==MMS_UI_CANCEL_ERROR&&!GetCapture(),
            "a move that fails after staging a preview cancels the whole gesture");
    f.ExpectPixel(12,12,kRetained);
    f.ExpectPixel(24,12,kRetained);
    f.Send(WM_LBUTTONUP,24,12);
    Require(probe.inputRemove(region)==MMS_OK&&probe.paintPreviewRegion(0,0)==MMS_OK,"retire preview input");
    const auto after=counters();
    Require(after[ui_metrics::Paint]>before[ui_metrics::Paint],"real WM_PAINT replay is measured");
    for(const auto index:{ui_metrics::FrameDriver,ui_metrics::Scene,ui_metrics::EffectBegin,
                           ui_metrics::Physics,ui_metrics::Present,ui_metrics::Reset,ui_metrics::ViewportExposure}){
        if(after[index]!=before[index])std::printf("Changed UI metric %d: %llu -> %llu\n",int(index),
            static_cast<unsigned long long>(before[index]),static_cast<unsigned long long>(after[index]));
        Require(after[index]==before[index],"synchronous paint and preview perform no scene, effect, physics or device work");
    }
    Require(app.SceneRevision()==scene&&app.SceneGeneration()==generation&&app.CurrentFrame()==frame&&
            app.state.sceneModified==modified&&plugins::NativeHistory(&app)==history&&
            (!history||(history->UndoCount()==undo&&history->RedoCount()==redo)),
            "retained and transient layers leave project data, playhead and undo branches intact");
    std::printf("Paint: %u captured DLL preview submissions, %.3f us/message before repaint, %llu synchronous paints\n",
                delivered,elapsed/delivered,static_cast<unsigned long long>(after[ui_metrics::Paint]-before[ui_metrics::Paint]));
    return lower;
}

MmsHandle CheckPointerInput(MMDApp& app,const Probe& probe,const GeometryPair& views){
    stage="input-region-admission";
    const HWND main=app.MainWindow();
    const auto& grid=views[0];
    const PointerFixture f{main,probe,grid};
    const auto area=f.Region(grid);
    Require(!GetCapture()&&grid.widthDip>16&&grid.heightDip>16,"input cases start with a usable editor and no pointer owner");
    auto invalid=area;
    ++invalid.target.projectEpoch;f.Reject(invalid,MMS_E_STALE);
    invalid=area;++invalid.target.instanceGeneration;f.Reject(invalid,MMS_E_STALE);
    invalid=area;++invalid.geometryRevision;f.Reject(invalid,MMS_E_STALE);
    invalid=area;invalid.width=0;f.Reject(invalid,MMS_E_ARGUMENT);
    invalid=area;invalid.x=-1;f.Reject(invalid,MMS_E_ARGUMENT);
    invalid=area;invalid.height+=1;f.Reject(invalid,MMS_E_ARGUMENT);
    {
        Snapshot snapshot(probe);
        const auto& divider=Entry(snapshot.value,"mms.catalog.main.hotspot.layout.sidebar_divider");
        MmsUiGeometrySnapshotV1 raw{H<MmsUiGeometrySnapshotV1>()};
        Require(probe.geometryAcquire(&divider.target,0,&raw)==MMS_OK,"the live sidebar divider is readable through geometry");
        f.Reject(f.Region(raw),MMS_E_UNSUPPORTED);
        Require(probe.geometryRelease(raw.handle)==MMS_OK,"release the read-only divider geometry");
        const auto& curve=Entry(snapshot.value,geometryIds[1]);
        Require((curve.knownFields&MMS_UI_CATALOG_ENABLED)!=0,"interpolation target publishes editability independently of size");
        if(curve.state&MMS_UI_CATALOG_STATE_ENABLED){
            const auto handle=f.Add(f.Region(views[1]));
            Require(probe.inputRemove(handle)==MMS_OK,"unregister the enabled interpolation region");
        }else f.Reject(f.Region(views[1]),MMS_E_NOT_READY);
    }
    stage="input-order-and-boundaries";
    auto smallArea=area;
    smallArea.width=smallArea.height=8.0/(grid.targetDpi/96.0);
    const auto first=f.Add(smallArea),second=f.Add(area);
    Require(first!=second&&probe.inputWorker(first,&smallArea)==MMS_OK,"all six service calls enforce UI-thread ownership");
    Require(probe.inputRegion(first,&invalid,nullptr)==MMS_E_ARGUMENT,"invalid update preserves the original rectangle");
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history?history->UndoCount():0,redo=history?history->RedoCount():0;
    const auto modified=app.state.sceneModified;
    const auto revision=app.SceneRevision(),generation=app.SceneGeneration();
    const auto frame=app.CurrentFrame();
    const auto startFocus=GetFocus();
    probe.Plan(second,false,false,true);
    f.Send(WM_LBUTTONDOWN,0,0,MK_LBUTTON);
    const auto ordered=probe.Trace(2);
    f.CheckPoint(ordered.events[0],first,MMS_UI_POINTER_DOWN,0,0);
    f.CheckPoint(ordered.events[1],second,MMS_UI_POINTER_DOWN,0,0);
    Require(ordered.add==MMS_E_BUSY&&ordered.update==MMS_E_BUSY&&ordered.remove==MMS_E_BUSY,
            "a pointer callback cannot change region membership or order reentrantly");
    Require(!GetCapture()&&GetFocus()==startFocus,"HANDLED without capture leaves focus and pointer ownership alone");
    f.Send(WM_LBUTTONUP,0,0);probe.Trace(2);
    for(const auto& edge:{POINT{8,7},POINT{7,8}}){
        probe.Plan(second,false);
        f.Send(WM_LBUTTONDOWN,edge.x,edge.y,MK_LBUTTON);
        f.Send(WM_LBUTTONUP,edge.x,edge.y);
        const auto trace=probe.Trace(1);
        f.CheckPoint(trace.events[0],second,MMS_UI_POINTER_DOWN,edge.x,edge.y);
    }
    Require(probe.inputRemove(second)==MMS_OK,"remove the overlapping fallback region");
    Require(probe.inputRegion(first,&area,nullptr)==MMS_OK,"expand the first region without replacing its identity");

    stage="input-captured-drag";
    const int outsideX=-int(grid.originPx.x)-13,outsideY=-int(grid.originPx.y)-17;
    // Activate only the verified non-input desktop window. The input service
    // deliberately cannot activate a background application on request.
    SetActiveWindow(main);
    Require(GetActiveWindow()==main,"the isolated main window is active for the focus request");
    probe.Plan(first,true,true);
    f.Send(WM_LBUTTONDBLCLK,11,14,MK_LBUTTON|MK_SHIFT|MK_CONTROL);
    const auto down=probe.Trace(1);
    f.CheckPoint(down.events[0],first,MMS_UI_POINTER_DOWN,11,14);
    Require(down.capture==MMS_OK&&down.focus==MMS_OK&&GetCapture()==main&&GetFocus()==main&&
            down.events[0].modifiers==(MMS_UI_POINTER_DOUBLE|MMS_UI_POINTER_SHIFT|MMS_UI_POINTER_CONTROL),
            "double press reports modifiers and applies the staged focus and capture");
    f.Send(WM_LBUTTONDOWN,3,2,MK_LBUTTON);
    f.Send(WM_RBUTTONDOWN,3,2,MK_RBUTTON|MK_LBUTTON);
    f.Send(WM_RBUTTONUP,3,2,MK_LBUTTON);
    f.Send(WM_MOUSEWHEEL,3,2,MAKEWPARAM(MK_LBUTTON,WHEEL_DELTA));
    Require(GetCapture()==main,"secondary input does not steal a primary gesture");
    probe.Trace(1);
    f.Send(WM_MOUSEMOVE,outsideX,outsideY,MK_LBUTTON);
    f.Send(WM_LBUTTONUP,outsideX-2,outsideY-3);
    const auto drag=probe.Trace(3);
    f.CheckPoint(drag.events[1],first,MMS_UI_POINTER_MOVE,outsideX,outsideY);
    f.CheckPoint(drag.events[2],first,MMS_UI_POINTER_UP,outsideX-2,outsideY-3);
    Require(!GetCapture()&&!app.SelectionBoxDragging(),"release terminates only the captured plugin gesture");

    stage="input-captured-throughput";
    f.Begin(first);
    uint32_t delivered=0;
    constexpr unsigned moves=8192;
    Require(probe.inputMeasure(1,&delivered)==MMS_OK&&!delivered,"start pointer sample");
    const auto start=std::chrono::steady_clock::now();
    for(unsigned i=0;i<moves;++i) f.Send(WM_MOUSEMOVE,int(i%64)-8,int(i%32),MK_LBUTTON);
    const auto elapsed=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-start).count();
    Require(probe.inputMeasure(0,&delivered)==MMS_OK&&delivered==moves,"every move reached the same captured target");
    f.Send(WM_LBUTTONUP,8,7);
    Require(probe.Trace(2).events[1].kind==MMS_UI_POINTER_UP&&!GetCapture(),"the measured drag closed normally");
    std::printf("Input: %u captured WM_MOUSEMOVE messages to DLL, %.3f us/message\n",delivered,elapsed/delivered);

    stage="input-error-cancel";
    for(const auto failure:{MMS_UI_POINTER_DOWN,MMS_UI_POINTER_MOVE,MMS_UI_POINTER_UP}){
        probe.Plan(first,true,false,false,failure);
        f.Send(WM_LBUTTONDOWN,7,6,MK_LBUTTON);
        if(failure==MMS_UI_POINTER_MOVE)f.Send(WM_MOUSEMOVE,8,7,MK_LBUTTON);
        f.Send(WM_LBUTTONUP,9,8);
        const auto count=failure==MMS_UI_POINTER_DOWN?2u:3u;
        const auto trace=probe.Trace(count);
        Require(trace.events[count-2].kind==failure&&trace.events[count-1].kind==MMS_UI_POINTER_CANCEL&&
                trace.events[count-1].cancelReason==MMS_UI_CANCEL_ERROR&&!GetCapture(),
                "a failed callback aborts its draft once, including a failed release");
    }
    stage="input-cancel";
    const HWND other=GetDlgItem(main,455);
    Require(other&&IsChild(main,other),"capture transfer uses a child of this fixture");
    for(const auto reason:{MMS_UI_CANCEL_ESCAPE,MMS_UI_CANCEL_HOST,MMS_UI_CANCEL_FOCUS,
                           MMS_UI_CANCEL_CAPTURE,MMS_UI_CANCEL_RELEASE}){
        f.Begin(first);
        switch(reason){
        case MMS_UI_CANCEL_ESCAPE: SendMessageW(main,WM_KEYDOWN,VK_ESCAPE,0);break;
        case MMS_UI_CANCEL_HOST: SendMessageW(main,WM_CANCELMODE,0,0);break;
        case MMS_UI_CANCEL_FOCUS: SendMessageW(main,WM_KILLFOCUS,reinterpret_cast<WPARAM>(other),0);break;
        case MMS_UI_CANCEL_CAPTURE: SetCapture(other);break;
        case MMS_UI_CANCEL_RELEASE: Require(probe.inputRelease(first)==MMS_OK,"release capture through the input service");break;
        }
        f.Cancelled(first,reason,reason==MMS_UI_CANCEL_CAPTURE?other:nullptr);
        if(GetCapture()==other)ReleaseCapture();
        SendMessageW(main,WM_CANCELMODE,0,0);
        f.Send(WM_LBUTTONUP,9,5);
        probe.Trace(2);
    }
    Require(app.SceneRevision()==revision&&app.SceneGeneration()==generation&&app.CurrentFrame()==frame&&
            app.state.sceneModified==modified&&plugins::NativeHistory(&app)==history&&
            (!history||(history->UndoCount()==undo&&history->RedoCount()==redo)),
            "pure pointer routing changes no playhead, project data or history steps");
    stage="input-native-pass";
    probe.Plan(0,true);
    f.Send(WM_LBUTTONDOWN,7,6,MK_LBUTTON);
    const auto passed=probe.Trace(1);
    Require(passed.capture==MMS_OK&&GetCapture()==main&&!plugins::UiPointerActive(&app),
            "PASS discards a staged capture and hands the press to native timeline input");
    f.Send(WM_LBUTTONUP,7,6);
    probe.Trace(1);
    Require(!GetCapture(),"the native handler receives the matching release");
    f.Begin(first);
    return first;
}

void CheckTimelineScroll(MMDApp& app,const PointerFixture& f,const MmsUiTimelineViewV1& view){
    stage="timeline-guarded-capture";
    const auto& probe=f.probe;
    const MmsUiGeometryPointV1 origin{};
    MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
    cell.frame=1234;
    const auto sentinel=cell;
    const auto prior=app.TimelineStartFrame();
    const auto scene=app.SceneRevision();
    const auto frame=app.CurrentFrame();
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history?history->UndoCount():0,redo=history?history->RedoCount():0;
    const auto native=f.Pixel(7,6);
    const auto region=f.Add(f.Region(f.grid));
    Require(probe.timelineWorker(&view,region)==MMS_OK,"all timeline operations require the owning UI thread");
    Require(native!=kPreview&&probe.timelineRegion(region)==MMS_OK&&
            probe.paintPreviewRegion(region,kOpaque|kPreview)==MMS_OK,"arm the DLL's timeline guard and preview");
    f.Begin(region);
    f.ExpectPixel(7,6,kPreview);
    timeline_scroll::Set(app,-2);
    const LONG px=LONG(f.grid.originPx.x)+7,py=LONG(f.grid.originPx.y)+6;
    const RECT dirty{px,py,px+1,py+1};
    Require(InvalidateRect(f.window,&dirty,FALSE),"force repaint before any pointer move");
    f.ExpectPixel(7,6,native);
    probe.Trace(1);
    f.Send(WM_MOUSEMOVE,8,6,MK_LBUTTON);
    f.Cancelled(region,MMS_UI_CANCEL_STALE);
    f.Send(WM_LBUTTONUP,8,6);
    probe.Trace(2);
    Require(!plugins::UiPointerActive(&app)&&probe.inputRemove(region)==MMS_OK&&
            probe.timelineRegion(0)==MMS_OK&&probe.paintPreviewRegion(0,0)==MMS_OK,
            "stale cancellation releases the guard, region and preview");
    Require(probe.timelineHit(&view,&origin,&cell)==MMS_E_STALE&&!std::memcmp(&cell,&sentinel,sizeof(cell)),
            "old hit coordinates are stale at unchanged geometry after horizontal scroll");
    MmsUiTimelineViewV1 moved{H<MmsUiTimelineViewV1>()};
    Require(probe.timelineRead(&view.target,view.geometryRevision,&moved)==MMS_OK&&
            moved.firstFrame==-2&&moved.scrollRevision!=view.scrollRevision&&moved.rowsRevision==view.rowsRevision&&
            moved.geometryRevision==view.geometryRevision,"horizontal scroll changes the signed frame origin alone");
    timeline_scroll::Set(app,-2);
    Require(probe.timelineHit(&moved,&origin,&cell)==MMS_OK&&cell.frame==-2&&cell.column==0&&
            cell.kind==MMS_TIMELINE_CAMERA,"unchanged first frame preserves the live mapping for negative cells");
    MmsUiTimelineCellV1 inverse{H<MmsUiTimelineCellV1>()};
    Require(probe.timelineLocate(&moved,-2,0,&inverse)==MMS_OK&&!std::memcmp(&inverse,&cell,sizeof(cell)),
            "negative first frame round-trips unmodified");
    // No API call observes the temporary move away and back.
    timeline_scroll::Set(app,3);
    timeline_scroll::Set(app,-2);
    cell=sentinel;
    Require(probe.timelineLocate(&moved,-2,0,&cell)==MMS_E_STALE&&!std::memcmp(&cell,&sentinel,sizeof(cell)),
            "restoring a previous first frame cannot revive its obsolete view");
    timeline_scroll::Set(app,prior);
    f.ExpectPixel(7,6,native);
    Require(app.SceneRevision()==scene&&app.CurrentFrame()==frame&&plugins::NativeHistory(&app)==history&&
            (!history||(history->UndoCount()==undo&&history->RedoCount()==redo)),
            "timeline mapping and guard cancellation do not touch scene, playhead or history");
}

void CheckTimelineMapping(MMDApp& app,const PointerFixture& f,uint32_t part){
    stage="timeline-cell-mapping";
    const auto& probe=f.probe;
    const auto& g=f.grid;
    MmsUiTimelineViewV1 view{H<MmsUiTimelineViewV1>()};
    const auto initial=view;
    if(!part){
        Require(probe.timelineRead(&g.target,g.geometryRevision,&view)==MMS_E_UNSUPPORTED&&
                !std::memcmp(&view,&initial,sizeof(view)),"a curve is never interpreted as a timeline");
        return;
    }
    Require(probe.timelineRead(&g.target,g.geometryRevision+1,&view)==MMS_E_STALE&&
            !std::memcmp(&view,&initial,sizeof(view)),"timeline rejects the wrong geometry revision atomically");
    const auto rc=probe.timelineRead(&g.target,g.geometryRevision,&view);
    if(rc)std::printf("Timeline part %u read failed: %d\n",part,rc);
    Require(rc==MMS_OK&&view.part==part&&SameTarget(view.target,g.target)&&
            view.geometryRevision==g.geometryRevision&&view.modelSlot==UINT32_MAX,"read the expected global timeline part");
    RECT client{};
    Require(GetClientRect(f.window,&client)!=FALSE,"read the current layout for native-coordinate comparison");
    const auto layout=MainPanelLayout(&app,client.bottom);
    const auto scale=g.targetDpi/96.0;
    const int width=int(std::lround(g.widthDip*scale)),height=int(std::lround(g.heightDip*scale));
    const bool columns=part!=MMS_UI_TIMELINE_TRACKS,rows=part!=MMS_UI_TIMELINE_RULER;
    const auto columnAt=[&](int x){return (layout.DesignX(int(g.originPx.x)+x)-100)/13;};
    const auto rowAt=[&](int y){return (layout.DesignY(int(g.originPx.y)+y)-160)/14;};
    Require(view.columnCount==(columns?uint32_t(columnAt(width-1)+1):0)&&
            view.rowCount==(rows?uint32_t(rowAt(height-1)+1):0),"cell counts include both clipped outer edges");
    if(part==MMS_UI_TIMELINE_GRID)
        Require(layout.DesignX(int(g.originPx.x))==96&&columnAt(0)==0&&columnAt(layout.Pixels(3))==0,
                "design pixels 96 through 99 belong to the first grid cell");
    // Sweep both axes pixel by pixel. The native click path supplies the
    // expected identities, independently of the ABI's inverse rectangle.
    const auto verify=[&](int x,int y){
        const MmsUiGeometryPointV1 p{x/scale,y/scale};
        MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()},inverse{H<MmsUiTimelineCellV1>()};
        const auto row=rows?uint32_t(rowAt(y)):UINT32_MAX;
        const auto column=columns?uint32_t(columnAt(x)):UINT32_MAX;
        const auto frame=columns?app.TimelineStartFrame()+columnAt(x):0;
        const uint32_t globals[]={MMS_TIMELINE_CAMERA,MMS_TIMELINE_LIGHT,MMS_TIMELINE_SHADOW,MMS_TIMELINE_GRAVITY};
        const auto kind=row<_countof(globals)?globals[row]:MMS_UI_TIMELINE_EMPTY;
        Require(probe.timelineHit(&view,&p,&cell)==MMS_OK&&cell.frame==frame&&cell.row==row&&
                cell.column==column&&cell.kind==kind&&cell.ownerSlot==UINT32_MAX&&cell.index==UINT32_MAX&&
                !cell.flags&&!cell.reserved,"DLL hit agrees with native signed frame and visual track identity");
        Require(cell.left>=0&&cell.top>=0&&cell.right<=g.widthDip&&cell.bottom<=g.heightDip&&
                cell.left<=p.x&&p.x<cell.right&&cell.top<=p.y&&p.y<cell.bottom&&
                (x!=width-1||cell.right==g.widthDip)&&(y!=height-1||cell.bottom==g.heightDip),
                "pixel lies inside its clipped half-open local cell");
        Require(probe.timelineLocate(&view,frame,row,&inverse)==MMS_OK&&
                !std::memcmp(&inverse,&cell,sizeof(cell)),"locate returns the entire same cell");
    };
    for(int x=0;x<width;++x)verify(x,0);
    for(int y=1;y<height;++y)verify(0,y);
    verify(width-1,height-1);
    MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
    cell.frame=4321;
    const auto sentinel=cell;
    const MmsUiGeometryPointV1 outside[]={{-1,0},{0,-1},{g.widthDip,0},{0,g.heightDip}};
    for(const auto& p:outside)
        Require(probe.timelineHit(&view,&p,&cell)==MMS_E_NOT_FOUND&&!std::memcmp(&cell,&sentinel,sizeof(cell)),
                "a captured point outside the component never snaps to an adjacent cell");
    Require(probe.timelineLocate(&view,columns?view.firstFrame-1:0,rows?view.rowCount:UINT32_MAX,&cell)==MMS_E_NOT_FOUND&&
            !std::memcmp(&cell,&sentinel,sizeof(cell)),"locate rejects an offscreen cell without partial output");
    if(part!=MMS_UI_TIMELINE_GRID)return;
    if(ui_scale::Percent()==100 && g.clientDpi==96 && view.firstFrame==0){
        // Original 9.32 observer sequence: first key, press, move, return.
        // Check coordinates only. This fixture has no legacy key pool.
        const MmsUiGeometryPointV1 clientPoints[]={{106,167},{158,167},{184,167},{158,167}};
        MmsUiGeometryPointV1 local[_countof(clientPoints)]{};
        Require(probe.geometryMap(g.handle,MMS_UI_GEOMETRY_CLIENT_PX,MMS_UI_GEOMETRY_LOCAL_DIP,
                                  clientPoints,_countof(clientPoints),local)==MMS_OK,
                "convert the reference samples through the public geometry table");
        const int32_t frames[]={0,4,6,4};
        for(unsigned i=0;i<_countof(frames);++i){
            Require(probe.timelineHit(&view,&local[i],&cell)==MMS_OK&&cell.frame==frames[i]&&
                    cell.kind==MMS_TIMELINE_CAMERA&&cell.row==0,"reference sample lands on the camera row");
            std::printf("Timeline sample: client=(%.0f,%.0f) frame=%d row=%u\n",
                        clientPoints[i].x,clientPoints[i].y,cell.frame,cell.row);
        }
    }
    constexpr unsigned calls=16384;
    const auto begin=std::chrono::steady_clock::now();
    for(unsigned i=0;i<calls;++i){
        const MmsUiGeometryPointV1 p{(i%32)/scale,(i%16)/scale};
        if(probe.timelineHit(&view,&p,&cell)!=MMS_OK)throw std::runtime_error("timeline hit timing sample failed");
    }
    const auto elapsed=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
    std::printf("Timeline: %u DLL hits, %.1f ns/call, %u columns x %u rows, UI=%d%%\n",
                calls,elapsed/calls,view.columnCount,view.rowCount,ui_scale::Percent());
    CheckTimelineScroll(app,f,view);
}

MmsUiCurveViewV1 ReadCurveView(const PointerFixture& f,uint32_t mode){
    const auto& g=f.grid;
    MmsUiCurveViewV1 view{H<MmsUiCurveViewV1>()};
    const auto rc=f.probe.curveRead(&g.target,g.geometryRevision,&view);
    if(rc||view.mode!=mode)std::printf("Curve read: rc=%d mode=%u expected=%u flags=%u\n",rc,view.mode,mode,view.flags);
    const unsigned required=MMS_UI_CURVE_CONTROLS|MMS_UI_CURVE_EDITABLE;
    Require(rc==MMS_OK&&SameTarget(view.target,g.target)&&view.geometryRevision==g.geometryRevision&&
            view.curveRevision&&view.mode==mode&&(view.flags&required)==required&&
            view.kind==MMS_TIMELINE_CAMERA&&view.ownerSlot==UINT32_MAX&&view.boneIndex==UINT32_MAX,
            "the DLL resolves an editable camera curve in the current component geometry");
    return view;
}
POINT CurvePixel(const PointerFixture& f,MmsUiGeometryPointV1 local){
    const auto scale=f.grid.targetDpi/96.0;
    return {LONG(std::lround(local.x*scale)),LONG(std::lround(local.y*scale))};
}
void CheckCurveHandles(MMDApp& app,const PointerFixture& f,const MmsUiCurveViewV1& view,const POINT (&design)[2]){
    RECT client{};
    Require(GetClientRect(f.window,&client)!=FALSE,"read native interpolation layout");
    const auto plot=BottomCurveRect(&app,client.bottom);
    const double scale=f.grid.targetDpi/96.0;
    const bool rate=view.mode==MMS_UI_CURVE_RATE;
    for(unsigned i=0;i<2;++i){
        const auto& control=view.controls[i];
        MmsUiGeometryPointV1 output{};
        Require(f.probe.curveLocate(&view,&control.value,&output)==MMS_OK&&
                std::abs(output.x-control.localDip.x)<1e-8&&std::abs(output.y-control.localDip.y)<1e-8,
                "inverse mapping returns the published local handle center");
        const auto px=CurvePixel(f,output);
        const auto point=BottomCurveDesignPoint(plot,{plot.left+px.x,plot.top+px.y});
        if(point.x!=design[i].x||point.y!=design[i].y)
            std::printf("Curve mode=%u axis=%u handle=%u got (%ld,%ld), expected (%ld,%ld)\n",
                        view.mode,view.axis,i+1,point.x,point.y,design[i].x,design[i].y);
        Require(point.x==design[i].x&&point.y==design[i].y,"public handle center matches the native bitmap");
        // Exercise both sides of the real square (Rate) or circular (Value)
        // threshold at the actual layout scale, including diagonals.
        const int radius=rate?4:8;
        for(int dx=-radius-1;dx<=radius+1;++dx)for(int dy=-radius-1;dy<=radius+1;++dy){
            const int x=design[i].x+dx,y=design[i].y+dy;
            if(x<0||x>127||y<0||y>127)continue;
            const MmsUiGeometryPointV1 at{MulDiv(x,plot.right-plot.left-1,127)/scale,
                                          MulDiv(y,plot.bottom-plot.top-1,127)/scale};
            const bool inside=rate?(std::abs(dx)<=4&&std::abs(dy)<=4):dx*dx+dy*dy<=64;
            MmsUiCurveHitV1 hit{H<MmsUiCurveHitV1>()};
            Require(f.probe.curveHit(&view,&at,&hit)==MMS_OK&&hit.handle==(inside?i+1:MMS_UI_CURVE_NONE)&&
                    !hit.reserved,"curve hit agrees with native grip shape and threshold");
            if(rate)Require(hit.value.x==x&&hit.value.y==127-y,"rate pointer uses upward Y in [0,127]");
        }
    }
}
void CheckScaledRate(MMDApp& app,const PointerFixture& f){
    const auto view=ReadCurveView(f,MMS_UI_CURVE_RATE);
    Require(view.channel==0&&view.axis==UINT32_MAX&&view.selectedCount==1&&
            view.xMin==0&&view.yMin==0&&view.xMax==127&&view.yMax==127,"rate coordinates survive reflow");
    const auto& raw=app.state.interpCurveControlCache;
    const POINT design[]={{raw[0],raw[1]},{raw[2],raw[3]}};
    CheckCurveHandles(app,f,view,design);
}

// Reacquire after each reflow and round-trip actual delivered events through
// the same lease. Never reuse a pixel from the preceding scale.
void CheckReflowInput(MMDApp& app,const Probe& probe){
    stage="input-after-scale";
    Snapshot snapshot(probe);
    const auto main=app.MainWindow();
    unsigned enabled=0;
    for(const auto id:{geometryIds[0],"mms.catalog.main.hotspot.timeline.ruler",
                       "mms.catalog.main.hotspot.timeline.tracks",geometryIds[1]}){
        const auto& entry=Entry(snapshot.value,id);
        MmsUiGeometrySnapshotV1 view{H<MmsUiGeometrySnapshotV1>()};
        Require(probe.geometryAcquire(&entry.target,0,&view)==MMS_OK,"fresh input geometry after zoom");
        const PointerFixture f{main,probe,view};
        CheckTimelineMapping(app,f,!std::strcmp(id,geometryIds[0])?MMS_UI_TIMELINE_GRID:
            !std::strcmp(id,"mms.catalog.main.hotspot.timeline.ruler")?MMS_UI_TIMELINE_RULER:
            !std::strcmp(id,"mms.catalog.main.hotspot.timeline.tracks")?MMS_UI_TIMELINE_TRACKS:0);
        stage="input-after-scale";
        const auto area=f.Region(view);
        Require((entry.state&MMS_UI_CATALOG_STATE_ENABLED)!=0,
                "zoom retains all three timeline targets and the selected camera channel");
        if(!std::strcmp(id,geometryIds[1]))CheckScaledRate(app,f);
        if(!std::strcmp(id,geometryIds[0])){
            // Fractional zoom may leave one uncovered pixel beyond the
            // rounded panel bitmap. Exercise both exposed edges, skipping
            // pixels actually covered by a native child scrollbar.
            const auto w=int(std::lround(view.widthDip*view.targetDpi/96.0));
            const auto h=int(std::lround(view.heightDip*view.targetDpi/96.0));
            const auto dip=96.0/view.targetDpi;
            MmsHandle edgeLayer=0;
            Require(probe.paintCreate(&view.target,view.geometryRevision,&edgeLayer)==MMS_OK,
                    "create grid edge layer after reflow");
            unsigned sampled=0;
            for(const POINT pt:{POINT{w/2,h-1}, POINT{w-1,h/2}, POINT{w-2,h/2}}){
                const POINT client{LONG(view.originPx.x)+pt.x,LONG(view.originPx.y)+pt.y};
                if(ChildWindowFromPointEx(main,client,CWP_SKIPINVISIBLE)!=main)continue;
                const auto previous=f.Pixel(pt.x,pt.y);
                const MmsUiPaintCommandV1 edge{MMS_UI_PAINT_FILL_RECT,kOpaque|kPreview,
                    (pt.x-1)*dip,(pt.y-1)*dip,(pt.x+3)*dip,(pt.y+3)*dip};
                Require(f.Submit(edgeLayer,&edge,1)==MMS_OK,"clip beyond the last grid pixel");
                f.ExpectPixel(pt.x,pt.y,kPreview);
                Require(f.Submit(edgeLayer,nullptr,0)==MMS_OK,"clear the grid fringe");
                f.ExpectPixel(pt.x,pt.y,previous);
                ++sampled;
            }
            Require(sampled&&probe.paintDestroy(edgeLayer)==MMS_OK,"test a visible edge, then retire the layer");
        }
        {
            const auto handle=f.Add(area);
            const auto dx=int(std::lround(view.widthDip*view.targetDpi/192.0));
            const auto dy=int(std::lround(view.heightDip*view.targetDpi/192.0));
            const bool paint=!std::strcmp(id,geometryIds[0])||!std::strcmp(id,geometryIds[1]);
            const auto native=paint?f.Pixel(dx,dy):CLR_INVALID;
            if(paint)Require(native!=kPreview&&probe.paintPreviewRegion(handle,kOpaque|kPreview)==MMS_OK,
                            "enable preview at the newly acquired grid or interpolation point");
            probe.Plan(handle,true);
            f.Send(WM_LBUTTONDOWN,dx,dy,MK_LBUTTON);
            Require(GetCapture()==main&&plugins::UiPointerActive(&app),"scaled component starts capture");
            if(paint)f.ExpectPixel(dx,dy,kPreview);
            f.Send(WM_MOUSEMOVE,dx+1,dy-1,MK_LBUTTON);
            f.Send(WM_LBUTTONUP,dx+2,dy+1);
            if(paint){
                f.ExpectPixel(dx,dy,native);
                Require(probe.paintPreviewRegion(0,0)==MMS_OK,"drop preview mode on successful release");
            }
            const auto trace=probe.Trace(3);
            f.CheckPoint(trace.events[0],handle,MMS_UI_POINTER_DOWN,dx,dy);
            f.CheckPoint(trace.events[1],handle,MMS_UI_POINTER_MOVE,dx+1,dy-1);
            f.CheckPoint(trace.events[2],handle,MMS_UI_POINTER_UP,dx+2,dy+1);
            for(unsigned i=0;i<3;++i){
                const auto& event=trace.events[i];
                MmsUiGeometryPointV1 p{};
                Require(probe.geometryMap(view.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_CLIENT_PX,
                        &event.localDip,1,&p)==MMS_OK&&std::abs(p.x-event.clientPx.x)<1e-8&&
                        std::abs(p.y-event.clientPx.y)<1e-8,"captured points round-trip with the active lease");
            }
            Require(!GetCapture()&&probe.inputRemove(handle)==MMS_OK,"scaled input leaves no capture or region");
            ++enabled;
        }
        Require(probe.geometryRelease(view.handle)==MMS_OK,"release scaled component input geometry");
    }
    std::printf("Input reflow: UI=%d%% targets=%u curve=captured\n",ui_scale::Percent(),enabled);
}

void CheckGeometry(MMDApp& app,const Probe& probe){
    stage="visible-hotspot-geometry";
    const HWND main=app.MainWindow();
    RECT rect{};
    Require(isolated_test_desktop::active&&OwnTopLevel(main)&&GetWindowRect(main,&rect),
            "only exercise visible geometry in our own non-input desktop");
    Messages messages(main);
    realShow(main,SW_SHOWNOACTIVATE);Settle(app);
    Require(IsWindowVisible(main)!=FALSE,"real geometry requires visible components on the private desktop");
    const auto baseline=CurrentGeometry(app,probe,messages);
    const auto retained=CheckPaintLayers(app,probe,baseline[0]);
    const auto region=CheckPointerInput(app,probe,baseline);
    const auto resize=[&](int delta){
        Require(SetWindowPos(main,nullptr,0,0,rect.right-rect.left,rect.bottom-rect.top+delta,
            SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE,"resize the fixture's own main client");
        HandleWindowSize(&app);PumpOwn();
    };
    stage="geometry-after-layout";
    const auto begin=std::chrono::steady_clock::now();
    resize(64);
    std::printf("Geometry: resize and message pump %.3f ms\n",
        std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count());
    auto updated=CurrentGeometry(app,probe,messages);
    const PointerFixture initial{main,probe,baseline[0]};
    initial.Cancelled(region,MMS_UI_CANCEL_STALE);
    initial.Send(WM_LBUTTONUP,9,6);
    probe.Trace(2);
    const auto oldArea=initial.Region(baseline[0]);
    Require(probe.inputRegion(region,&oldArea,nullptr)==MMS_E_STALE,"reject a superseded rectangle during update");
    const auto replacement=initial.Region(updated[0]);
    Require(probe.inputRegion(region,&replacement,nullptr)==MMS_OK,"refresh the inert region with the latest geometry");
    const PointerFixture moved{main,probe,updated[0]};
    const auto retainedRect=Background(updated[0]);
    const auto native=moved.Pixel(12,12);
    Require(native!=kRetained&&initial.Submit(retained,&retainedRect,1)==MMS_E_STALE,
            "resize retires previously painted pixels and rejects the old list revision");
    Require(moved.Submit(retained,&retainedRect,1)==MMS_OK,"refresh the retained layer with the same target after resize");
    moved.ExpectPixel(12,12,kRetained);
    Require(probe.paintDestroy(retained)==MMS_OK,"destroy the rebound layer");
    moved.ExpectPixel(12,12,native);
    moved.Begin(region);
    Require(probe.inputRemove(region)==MMS_OK,"unregister a captured region through its owner");
    moved.Cancelled(region,MMS_UI_CANCEL_RELEASE);
    moved.Send(WM_LBUTTONUP,7,6);probe.Trace(2);
    for(size_t i=0;i<updated.size();++i){
        const auto& a=baseline[i];const auto& b=updated[i];
        Require(SameTarget(a.target,b.target)&&a.geometryRevision!=b.geometryRevision&&
                (a.originPx.y!=b.originPx.y||a.heightDip!=b.heightDip),
                "layout changes geometry without replacing either component");
    }
    CheckRetired(probe,baseline,false);
    stage="input-interpolation-selection";
    // Use the real timeline to select its initial camera key. The test DLL
    // never receives key buffers or forces the plot's enabled flag.
    {
        RECT client{};
        Require(GetClientRect(main,&client)&&app.CameraMode()&&app.TimelineStartFrame()==0,
                "initial camera key is visible on the timeline");
        const auto layout=MainPanelLayout(&app,client.bottom);
        const auto key=MAKELPARAM(layout.Pixels(6)+layout.Pixels(100),layout.GridTop()+layout.Pixels(22));
        SendMessageW(main,WM_LBUTTONDOWN,MK_LBUTTON,key);
        SendMessageW(main,WM_LBUTTONUP,0,key);
        // Different channels can have different curves in the all-channel view.
        const auto channel=GetDlgItem(main,panel::kInterpCurveCombo);
        Require(channel&&SendMessageW(channel,CB_SETCURSEL,0,0)==0,"select the camera X channel");
        SendMessageW(main,WM_COMMAND,MAKEWPARAM(panel::kInterpCurveCombo,CBN_SELCHANGE),
                     reinterpret_cast<LPARAM>(channel));
        Settle(app);
        Snapshot snapshot(probe);
        const auto& curve=Entry(snapshot.value,geometryIds[1]);
        Require(app.CameraKeys()&&app.CameraKeys()[0].selected&&app.state.interpCurveUniformFound&&
                (curve.state&MMS_UI_CATALOG_STATE_ENABLED)!=0,"selecting the first camera key enables the interpolation plot");
    }
    CheckReflowInput(app,probe);
    stage="editor-scale-reflow";
    const auto scene=app.SceneRevision(), generation=app.SceneGeneration();
    const auto initialScale=ui_scale::Percent();
    for(const auto percent:{125,137,150,175,200,initialScale}){
        Require(ui_scale_popup_fixture::Choose(main,percent),"use the host scaling dialog on the private desktop");
        Settle(app);
        auto next=CurrentGeometry(app,probe,messages);
        CheckReflowInput(app,probe);
        for(size_t i=0;i<updated.size();++i){
            const auto& previous=updated[i];
            const auto& current=next[i];
            Require(SameTarget(previous.target,current.target),"zoom preserves grid and curve identities");
            const bool changed=previous.originPx.x!=current.originPx.x||previous.originPx.y!=current.originPx.y||
                previous.widthDip!=current.widthDip||previous.heightDip!=current.heightDip;
            Require(!changed||previous.geometryRevision!=current.geometryRevision,"zoom invalidates changed geometry");
            MmsUiGeometryPointV1 p{0,0};
            const auto rc=probe.geometryMap(previous.handle,MMS_UI_GEOMETRY_LOCAL_DIP,MMS_UI_GEOMETRY_CLIENT_PX,&p,1,&p);
            Require(rc==(previous.geometryRevision==current.geometryRevision?MMS_OK:MMS_E_STALE),
                    "only still-current geometry can map a point after zoom");
            Require(probe.geometryRelease(previous.handle)==MMS_OK,"release pre-zoom lease");
        }
        updated=next;
    }
    Require(app.SceneRevision()==scene&&app.SceneGeneration()==generation,"UI scale changes leave the project intact");
    stage="hidden-hotspot-geometry";
    const PointerFixture closing{main,probe,updated[0]};
    const auto closingArea=closing.Region(updated[0]);
    const auto closingRegion=closing.Add(closingArea);
    closing.Begin(closingRegion);
    realShow(main,SW_HIDE);Settle(app);
    Require(!IsWindowVisible(main),"hide the main window before testing unavailable targets");
    closing.Cancelled(closingRegion,MMS_UI_CANCEL_HIDDEN);
    closing.Reject(closingArea,MMS_E_NOT_READY);
    Require(probe.inputRemove(closingRegion)==MMS_OK,"an inert hidden region remains removable");
    CheckRetired(probe,updated,true);
    resize(0);Settle(app);
}
void CheckPanelSemantics(const MmsUiCatalogSnapshotV1& snapshot) {
    const auto check = [&](int id, unsigned role, const std::string& label,
                           const std::string& command, const std::string& property) {
        const auto name = "mms.catalog.main.control." + std::to_string(id);
        const auto& entry = Entry(snapshot, name.c_str());
        Require(entry.origin == MMS_UI_CATALOG_NATIVE_OBSERVATION && entry.target.instanceGeneration &&
                entry.role == role && (entry.knownFields & MMS_UI_CATALOG_LABEL) &&
                Text(entry.label) == label && Text(entry.commandId) == command &&
                Text(entry.propertyId) == property, name.c_str());
    };
    // The register buttons follow screen order, not selectedMorphs[] order.
    struct Lane { int combo, registration; const char* title; const char* category; };
    constexpr Lane lanes[] = {
        {504, 525, "Eyebrow", "eyebrow"}, {509, 524, "Eye", "eye"},
        {514, 527, "Mouth", "mouth"}, {519, 526, "Other", "other"}
    };
    for (unsigned i = 0; i < std::size(lanes); ++i) {
        const auto& lane = lanes[i];
        const auto title = std::string(lane.title) + " morph ";
        const auto target = std::string(lane.category) + " morph";
        const auto suffix = ".model.morph_lane_" + std::to_string(i) + ".";
        const auto property = "mms.property" + suffix;
        const auto command = "mms.command" + suffix;
        check(lane.combo, MMS_UI_CATALOG_ROLE_COMBO, title + "selector", "", property + "target");
        check(lane.combo + 1, MMS_UI_CATALOG_ROLE_SLIDER, title + "slider", "", property + "weight");
        check(lane.combo + 2, MMS_UI_CATALOG_ROLE_INPUT, title + "weight", "", property + "weight");
        check(lane.combo + 3, MMS_UI_CATALOG_ROLE_BUTTON, "Previous " + target, command + "prev_target", "");
        check(lane.combo + 4, MMS_UI_CATALOG_ROLE_BUTTON, "Next " + target, command + "next_target", "");
        check(lane.registration, MMS_UI_CATALOG_ROLE_BUTTON, "Register " + target + " keyframe", command + "register", "");
    }
    struct Panel { int collapse; const char* name; const char* path; };
    constexpr Panel panels[] = {
        {453, "camera", "camera.panel"}, {469, "light", "light.panel"},
        {488, "accessory", "accessory.panel"}, {502, "bone", "model.bone_panel"},
        {528, "morph", "model.morph_panel"}, {566, "self-shadow", "light.self_shadow_panel"}
    };
    for (const auto& panel : panels) {
        const auto command = std::string("mms.command.") + panel.path;
        const auto label = std::string(panel.name) + " panel";
        check(panel.collapse, MMS_UI_CATALOG_ROLE_BUTTON, "Collapse " + label, command + ".collapse", "");
        check(panel.collapse + 1, MMS_UI_CATALOG_ROLE_BUTTON, "Expand " + label, command + ".expand", "");
    }
}

void Run(MMDApp& app){
    Settle(app);Probe probe;const auto state=probe.State();
    Require(probe.targetAccess()==MMS_OK,"the declared independent bone edit service exposes its exact 1.0 table");
    std::puts("Curve DLL target access PASS");
    std::printf("Catalog startup: scopes=%u entries=%u edit-query=%d\n",state.startupScopes,state.startupEntries,state.editGate);
    Require(state.command && state.button && state.menu && state.editGate == MMS_OK, "ordinary runtime registers probe objects and exposes public editing");
    Require((state.startupScopes&(MMS_UI_CATALOG_MAIN_MENU|MMS_UI_CATALOG_MAIN_CONTROLS))==(MMS_UI_CATALOG_MAIN_MENU|MMS_UI_CATALOG_MAIN_CONTROLS)&&state.startupEntries>20,
        "the real loaded DLL could read the first host-owned catalog before registering its own elements");
    Require(!IsWindowVisible(app.MainWindow()),"actual host stays hidden");
    CheckGeometry(app,probe);
    NativeMenu native(app.MainWindow());Settle(app);Messages messages(app.MainWindow());
    stage="real-manager-catalog-and-read-only-query";
    Invariant first(app,probe,messages);
    MmsUiCatalogCapabilitiesV1 caps{};caps.h=H<MmsUiCatalogCapabilitiesV1>();
    Require(probe.capabilities(&caps)==MMS_OK&&(caps.supportedScopes&kAllScopes)==kAllScopes&&caps.maxEntries&&caps.maxLeasesPerPlugin&&caps.maxSnapshotBytes,
        "actual service advertises bounded catalog scopes and lease limits");
    Snapshot initial(probe);const auto initialBytes=SnapshotBytes(initial.value);
    Require((initial.value.availableScopes&kAllScopes)==kAllScopes&&initial.value.projectEpoch&&
        (initial.value.coverageFlags&(MMS_UI_CATALOG_REGISTRY_COMPLETE|MMS_UI_CATALOG_MATERIALIZED_MENU|MMS_UI_CATALOG_DECLARED_CONTROLS|MMS_UI_CATALOG_INCOMPLETE_NATIVE))==
            (MMS_UI_CATALOG_REGISTRY_COMPLETE|MMS_UI_CATALOG_MATERIALIZED_MENU|MMS_UI_CATALOG_DECLARED_CONTROLS|MMS_UI_CATALOG_INCOMPLETE_NATIVE),
        "production publication honestly covers registry, current main menu and declared controls only");
    const auto& slider=Entry(initial.value,"mms.catalog.main.control.455");
    Require(slider.origin==MMS_UI_CATALOG_NATIVE_OBSERVATION&&Is(slider.ownerPlugin,"mms")&&slider.role==MMS_UI_CATALOG_ROLE_SLIDER&&
        (slider.knownFields&(MMS_UI_CATALOG_BOUNDS|MMS_UI_CATALOG_PRESENTATION|MMS_UI_CATALOG_ENABLED|MMS_UI_CATALOG_VISIBLE|MMS_UI_CATALOG_LABEL))==
            (MMS_UI_CATALOG_BOUNDS|MMS_UI_CATALOG_PRESENTATION|MMS_UI_CATALOG_ENABLED|MMS_UI_CATALOG_VISIBLE|MMS_UI_CATALOG_LABEL)&&
        Is(slider.label,"Light red")&&Is(slider.propertyId,"mms.property.light.color.r")&&slider.commandId.bytes==0&&
        slider.target.instanceGeneration&&slider.target.element==slider.element,
        "actual original light slider has semantic metadata, known bounds and one native instance");
    CheckPanelSemantics(initial.value);
    {
        // UI-06 P1: verify all 7 core main-window regions (timeline, bottom, model,
        // camera, light, accessory, viewport toolbar) carry stable identity, labels,
        // bounds, and command/property semantic associations.
        struct ExpectedControl { const char* id; const char* commandId; const char* propertyId; };
        constexpr ExpectedControl kExpectedRegions[] = {
            // Timeline
            {"mms.catalog.main.control.400", "mms.command.timeline.undo", ""},
            {"mms.catalog.main.control.408", "mms.command.timeline.play", ""},
            {"mms.catalog.main.control.417", "", "mms.property.timeline.current_frame"},
            {"mms.catalog.main.control.427", "", "mms.property.timeline.scroll_y"},
            {"mms.catalog.main.control.532", "mms.command.timeline.next_keyframe", ""},
            {"mms.catalog.main.control.533", "mms.command.timeline.prev_keyframe", ""},
            {"mms.catalog.main.control.250", "mms.command.timeline.force_paste", ""},
            // Bottom panel / interpolation
            {"mms.catalog.main.control.430", "mms.command.bottom.curve_copy", ""},
            {"mms.catalog.main.control.433", "", "mms.property.bottom.interpolation_channel"},
            {"mms.catalog.main.control.534", "", "mms.property.bottom.frame_volume"},
            {"mms.catalog.main.control.32907", "mms.command.bottom.open_interpolation_curve_editor", ""},
            {"mms.catalog.main.control.32940", "mms.command.bottom.interpolation_mode", ""},
            // Model / bone / morph
            {"mms.catalog.main.control.435", "mms.command.model.load", ""},
            {"mms.catalog.main.control.436", "", "mms.property.model.selected"},
            {"mms.catalog.main.control.490", "mms.command.model.bone_mode_select", ""},
            {"mms.catalog.main.control.499", "", "mms.property.model.physics_enabled"},
            {"mms.catalog.main.control.505", "", "mms.property.model.morph_lane_0.weight"},
            {"mms.catalog.main.control.32902", "mms.command.model.open_morph_curve_editor_eyebrow", ""},
            // Camera
            {"mms.catalog.main.control.402", "mms.command.camera.view_front", ""},
            {"mms.catalog.main.control.446", "", "mms.property.camera.perspective"},
            {"mms.catalog.main.control.447", "", "mms.property.camera.fov"},
            {"mms.catalog.main.control.535", "", "mms.property.camera.follow"},
            {"mms.catalog.main.control.580", "", "mms.property.camera.pan_orbit"},
            // Light & self-shadow
            {"mms.catalog.main.control.458", "", "mms.property.light.direction.x"},
            {"mms.catalog.main.control.468", "mms.command.light.register", ""},
            {"mms.catalog.main.control.560", "", "mms.property.light.self_shadow_range"},
            {"mms.catalog.main.control.578", "", "mms.property.light.adaptive_shadow_resolution"},
            {"mms.catalog.main.control.579", "", "mms.property.light.shadow_filtering"},
            // Accessory
            {"mms.catalog.main.control.471", "", "mms.property.accessory.selected"},
            {"mms.catalog.main.control.472", "mms.command.accessory.load", ""},
            {"mms.catalog.main.control.478", "", "mms.property.accessory.position.x"},
            {"mms.catalog.main.control.487", "mms.command.accessory.register", ""},
            {"mms.catalog.main.control.32900", "mms.command.accessory.open_curve_editor", ""},
            // Viewport toolbar
            {"mms.catalog.main.control.536", "mms.command.viewport.toggle_model_edit", ""},
            {"mms.catalog.main.control.544", "", "mms.property.viewport.readout_pos_x"},
            {"mms.catalog.main.control.551", "", "mms.property.viewport.info_visible"},
            {"mms.catalog.main.control.553", "mms.command.viewport.goto_frame", ""},
            {"mms.catalog.main.control.557", "", "mms.property.viewport.coord_axis_visible"},
            {"mms.catalog.main.control.572", "", "mms.property.viewport.readout_scale_x"},
        };
        for (const auto& expected : kExpectedRegions) {
            const auto& entry = Entry(initial.value, expected.id);
            Require(entry.origin == MMS_UI_CATALOG_NATIVE_OBSERVATION && entry.target.instanceGeneration &&
                (entry.knownFields & (MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_BOUNDS | MMS_UI_CATALOG_PRESENTATION)) ==
                    (MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_BOUNDS | MMS_UI_CATALOG_PRESENTATION) &&
                entry.label.bytes > 0 && Is(entry.commandId, expected.commandId) && Is(entry.propertyId, expected.propertyId),
                "P1 core main-window control carries non-empty label, bounds, presentation, and semantic command/property ID");
        }
        unsigned nativeControlCount = 0;
        for (uint64_t i = 0; i < initial.value.elements.count; ++i) {
            const auto& e = At<MmsUiCatalogEntryV1>(initial.value.elements, i);
            const auto idText = Text(e.id);
            if (idText.rfind("mms.catalog.main.control.", 0) == 0) {
                ++nativeControlCount;
                Require(e.label.bytes > 0 && (e.commandId.bytes > 0 || e.propertyId.bytes > 0),
                    "every declared main-window control carries a non-empty semantic label and command/property association");
            }
        }
        Require(nativeControlCount >= 170, "all declared main-window controls across the 7 core regions are enumerated");
        // UI-02 C2-a: verify native checkable controls expose CHECKED state accurately
        // without triggering WM_COMMAND or scene mutations.
        for (int checkId : {446, 499, 551, 557, 563}) {
            const std::string cid = "mms.catalog.main.control." + std::to_string(checkId);
            const auto& entry = Entry(initial.value, cid.c_str());
            const bool liveChecked = SendMessageW(GetDlgItem(app.MainWindow(), checkId), BM_GETCHECK, 0, 0) == BST_CHECKED;
            Require((entry.knownFields & MMS_UI_CATALOG_CHECKED) != 0 &&
                bool(entry.state & MMS_UI_CATALOG_STATE_CHECKED) == liveChecked,
                "native checkable control exposes accurate CHECKED state in catalog");
        }
        // UI-02 C2-a: verify core native main-menu items carry canonical mms.command.menu.* IDs
        // without inventing client bounds.
        const char* kExpectedMenuCommands[] = {
            "mms.command.menu.file.new",
            "mms.command.menu.file.open",
            "mms.command.menu.file.exit",
            "mms.command.menu.edit.force_paste",
            "mms.command.menu.view.info_display",
            "mms.command.menu.view.coord_axis",
            "mms.command.menu.background.black_background",
            "mms.command.menu.facial.reset_all_facial_values",
            "mms.command.menu.physics.gravity_setting",
            "mms.command.menu.mocap.kinect",
            "mms.command.menu.help.about",
        };
        std::set<std::string> observedMenuCommands;
        for (uint64_t i = 0; i < initial.value.elements.count; ++i) {
            const auto& e = At<MmsUiCatalogEntryV1>(initial.value.elements, i);
            if (e.origin == MMS_UI_CATALOG_NATIVE_OBSERVATION && (e.scope & MMS_UI_CATALOG_MAIN_MENU) && e.commandId.bytes > 0) {
                Require(!(e.knownFields & MMS_UI_CATALOG_BOUNDS), "semantic native menu item never invents bounds");
                observedMenuCommands.insert(Text(e.commandId));
            }
        }
        for (const char* cmdId : kExpectedMenuCommands) {
            Require(observedMenuCommands.count(cmdId) == 1, "core native main-menu command has semantic mms.command.menu.* ID");
        }
        Require(observedMenuCommands.size() >= 60, "broad native main-menu command set is semantically mapped");
        // UI-06 C2-ext: verify timeline and viewport HUD custom-drawn hotspots are
        // enumerated with positive DIP bounds, labels, and semantic command/property IDs.
        Entry(initial.value, "mms.catalog.windows");
        Entry(initial.value, "mms.catalog.main.hotspots");
        struct ExpectedHotspot { const char* id; const char* commandId; const char* propertyId; };
        constexpr ExpectedHotspot kExpectedHotspots[] = {
            {"mms.catalog.main.hotspot.timeline.ruler", "mms.command.timeline.scrub_playhead", "mms.property.timeline.current_frame"},
            {"mms.catalog.main.hotspot.timeline.grid", "mms.command.timeline.select_keyframe", ""},
            {"mms.catalog.main.hotspot.interpolation.curve", "mms.command.bottom.edit_interpolation_curve", ""},
            {"mms.catalog.main.hotspot.timeline.tracks", "mms.command.timeline.select_track", ""},
            {"mms.catalog.main.hotspot.layout.sidebar_divider", "mms.command.layout.resize_sidebar", ""},
            {"mms.catalog.main.hotspot.viewport.hud.coord_strip", "mms.command.viewport.hud.toggle_coord_space", ""},
            {"mms.catalog.main.hotspot.viewport.hud.rotate_x", "mms.command.viewport.rotate_x", ""},
            {"mms.catalog.main.hotspot.viewport.hud.rotate_y", "mms.command.viewport.rotate_y", ""},
            {"mms.catalog.main.hotspot.viewport.hud.rotate_z", "mms.command.viewport.rotate_z", ""},
            {"mms.catalog.main.hotspot.viewport.hud.move_x", "mms.command.viewport.move_x", ""},
            {"mms.catalog.main.hotspot.viewport.hud.move_y", "mms.command.viewport.move_y", ""},
            {"mms.catalog.main.hotspot.viewport.hud.move_z", "mms.command.viewport.move_z", ""},
            {"mms.catalog.main.hotspot.viewport.hud.scale_uniform", "mms.command.viewport.scale_uniform", ""},
            {"mms.catalog.main.hotspot.viewport.hud.scale_x", "mms.command.viewport.scale_x", ""},
            {"mms.catalog.main.hotspot.viewport.hud.scale_y", "mms.command.viewport.scale_y", ""},
            {"mms.catalog.main.hotspot.viewport.hud.scale_z", "mms.command.viewport.scale_z", ""},
        };
        for (const auto& expected : kExpectedHotspots) {
            const auto& h = Entry(initial.value, expected.id);
            Require(h.origin == MMS_UI_CATALOG_NATIVE_OBSERVATION && h.target.instanceGeneration &&
                (h.knownFields & (MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_BOUNDS | MMS_UI_CATALOG_PRESENTATION)) ==
                    (MMS_UI_CATALOG_LABEL | MMS_UI_CATALOG_BOUNDS | MMS_UI_CATALOG_PRESENTATION) &&
                h.label.bytes > 0 && h.bounds.width > 0.0f && h.bounds.height > 0.0f &&
                Is(h.commandId, expected.commandId) && Is(h.propertyId, expected.propertyId),
                "timeline and viewport HUD custom-drawn hotspots expose valid bounds and semantics");
        }
    }
    const auto& button=Entry(initial.value,"org.mms.test.uicatalog.button");const auto& menu=Entry(initial.value,"org.mms.test.uicatalog.menu");
    Require(button.element==state.button&&menu.element==state.menu&&button.origin==MMS_UI_CATALOG_REGISTERED&&menu.origin==MMS_UI_CATALOG_REGISTERED&&
        button.target.element==state.button&&menu.target.element==state.menu&&button.target.instanceGeneration&&menu.target.instanceGeneration,
        "toolbar and menu presentations reuse their original public registration handles");
    std::set<MmsHandle> handles;unsigned actualNativeMenuRows=0,originalButtonCount=0,originalMenuCount=0,commandCount=0;
    for(uint64_t i=0;i<initial.value.elements.count;++i){const auto& e=At<MmsUiCatalogEntryV1>(initial.value.elements,i);
        Require(e.element&&handles.insert(e.element).second,"merged catalog never duplicates a handle for native aliases or registered objects");
        if(e.element==state.button)++originalButtonCount;if(e.element==state.menu)++originalMenuCount;
        if(e.origin==MMS_UI_CATALOG_NATIVE_OBSERVATION&&(e.scope&MMS_UI_CATALOG_MAIN_MENU)){
            ++actualNativeMenuRows;Require(!(e.knownFields&MMS_UI_CATALOG_BOUNDS),"native menus never invent client rectangles");}}
    for(uint64_t i=0;i<initial.value.registrations.count;++i){const auto& r=At<MmsUiCatalogRegistrationV1>(initial.value.registrations,i);
        if(r.handle==state.command){++commandCount;Require(r.kind==MMS_UI_CATALOG_COMMAND&&Is(r.id,"org.mms.test.uicatalog.invoke")&&Is(r.ownerPlugin,"org.mms.test.uicatalog"),
            "command descriptions retain the actual original registered command identity");}}
    Require(originalButtonCount==1&&originalMenuCount==1&&commandCount==1&&actualNativeMenuRows>20,"real base menu and each original fixture registration are present exactly once");
    const auto& leaf=Label(initial.value,u8"Catalog native leaf \u03a9");const auto& nativeRoot=Label(initial.value,"Catalog fixture native root");
    Require(leaf.origin==MMS_UI_CATALOG_NATIVE_OBSERVATION&&leaf.target.instanceGeneration&&!(leaf.knownFields&MMS_UI_CATALOG_BOUNDS),"actual added native menu is observed without fake bounds");
    bool unknownOwnerDraw=false,knownSeparator=false;
    const auto parent=Text(nativeRoot.id);
    for(uint64_t i=0;i<initial.value.elements.count;++i){const auto& e=At<MmsUiCatalogEntryV1>(initial.value.elements,i);
        if(Text(e.parentId)!=parent)continue;
        if(e.ordinal==1)knownSeparator=e.role==MMS_UI_CATALOG_ROLE_SEPARATOR;
        if(e.ordinal==2)unknownOwnerDraw=!(e.knownFields&MMS_UI_CATALOG_LABEL)&&e.label.bytes==0&&!(e.knownFields&MMS_UI_CATALOG_BOUNDS);}
    Require(unknownOwnerDraw&&knownSeparator,"unknown owner-draw label and known separator remain explicitly distinguishable");
    Resolve(probe,slider.target);Resolve(probe,button.target);Resolve(probe,menu.target);Resolve(probe,leaf.target);
    AccessResults access{};access.size=sizeof(access);
    Require(probe.readOnly(&slider,&access)==MMS_OK&&access.refreshGet!=MMS_OK&&access.refreshRequest!=MMS_OK&&access.unregisterNative!=MMS_OK&&
        access.layoutBegin==MMS_OK&&(access.layoutApply!=MMS_OK||access.layoutCommit!=MMS_OK),
        "native discovery grants no refresh, unregister or layout mutation authority");
    first.Check();

    stage="real-plugin-command-and-menu-metadata";
    const auto commandId=FindMenu(GetMenu(app.MainWindow()),L"Catalog fixture plugin menu");
    Require(commandId>=0xa000&&commandId<=0xbfff,"actual adapter maps the registered plugin menu into its ordinary command range");
    const auto beforeInvoke=probe.State();SendMessageW(app.MainWindow(),WM_COMMAND,WPARAM(commandId),0);
    Require(probe.State().invokes==beforeInvoke.invokes+1,"ordinary MMS command dispatch invokes the original DLL callback");
    Settle(app);
    Require(ModifyMenuW(native.popup,0,MF_BYPOSITION|MF_STRING,0x7d10,L"Catalog native renamed \x03a9")!=FALSE,"change only text of own native menu entry");
    Settle(app);
    {
        Invariant read(app,probe,messages);Snapshot changed(probe);
        const auto& renamed=Label(changed.value,u8"Catalog native renamed \u03a9");
        Require(renamed.element==leaf.element&&renamed.target.instanceGeneration==leaf.target.instanceGeneration&&changed.value.revision!=initial.value.revision,
            "native text-only publication updates metadata without inventing another live element or instance");
        MmsUiCatalogEntryV1 resolved{};resolved.h=H<MmsUiCatalogEntryV1>();MmsHandle lease=0;
        Require(probe.resolve(&leaf.target,&resolved,&lease)==MMS_OK&&Is(resolved.label,u8"Catalog native renamed \u03a9"),"old live native ref resolves to latest text-only metadata");
        Require(probe.release(lease)==MMS_OK,"release text-update resolve lease");
        Require(SnapshotBytes(initial.value)==initialBytes&&Is(leaf.label,u8"Catalog native leaf \u03a9"),"old lease keeps immutable original text after metadata publication");read.Check();
    }

    stage="real-menu-structure-retirement";
    Require(AppendMenuW(native.popup,MF_STRING,0x7d12,L"Catalog structural addition")!=FALSE,"append a structural row only to own native submenu");
    Settle(app);
    {
        Invariant read(app,probe,messages);Stale(probe,leaf.target);Snapshot changed(probe);
        const auto& renamed=Label(changed.value,u8"Catalog native renamed \u03a9");
        Require(renamed.element!=leaf.element&&renamed.target.instanceGeneration!=leaf.target.instanceGeneration,"structural native menu replacement gets a fresh observation identity");
        Require(SnapshotBytes(initial.value)==initialBytes,"old entire catalog lease remains readable after native menu observation retirement");read.Check();
    }

    stage="actual-control-destruction-and-recreation";
    HWND oldControl=GetDlgItem(app.MainWindow(),455);Require(oldControl&&IsWindow(oldControl),"actual original 455 control exists");
    wchar_t controlClass[128]{};Require(GetClassNameW(oldControl,controlClass,128)>0,"read owned control class before replacing it");
    RECT bounds{};Require(GetWindowRect(oldControl,&bounds)!=FALSE,"read actual owned control bounds");
    SetLastError(ERROR_SUCCESS);
    Require(MapWindowPoints(nullptr,app.MainWindow(),reinterpret_cast<POINT*>(&bounds),2)||GetLastError()==ERROR_SUCCESS,"map actual original slider rectangle into its own main client");
    const auto style=DWORD(GetWindowLongPtrW(oldControl,GWL_STYLE)),extended=DWORD(GetWindowLongPtrW(oldControl,GWL_EXSTYLE));
    const auto minimum=SendMessageW(oldControl,TBM_GETRANGEMIN,0,0),maximum=SendMessageW(oldControl,TBM_GETRANGEMAX,0,0),position=SendMessageW(oldControl,TBM_GETPOS,0,0);
    Require(DestroyWindow(oldControl)!=FALSE,"destroy only the fixture's real original light slider");
    {Invariant read(app,probe,messages);Stale(probe,slider.target);Require(SnapshotBytes(initial.value)==initialBytes,"destroyed control does not revoke old immutable snapshot memory");read.Check();}
    HWND replacement=CreateWindowExW(extended,controlClass,L"",style,bounds.left,bounds.top,bounds.right-bounds.left,bounds.bottom-bounds.top,
        app.MainWindow(),reinterpret_cast<HMENU>(INT_PTR(455)),GetModuleHandleW(nullptr),nullptr);
    Require(replacement&&GetDlgItem(app.MainWindow(),455)==replacement,"recreate a real child of the same native class and ID under the owned host");
    SendMessageW(replacement,TBM_SETRANGEMIN,FALSE,minimum);SendMessageW(replacement,TBM_SETRANGEMAX,FALSE,maximum);SendMessageW(replacement,TBM_SETPOS,FALSE,position);
    Settle(app);
    {
        Invariant read(app,probe,messages);Snapshot changed(probe);const auto& replacementEntry=Entry(changed.value,"mms.catalog.main.control.455");
        Require(replacementEntry.target.instanceGeneration&&replacementEntry.target.instanceGeneration!=slider.target.instanceGeneration,"recreated actual child has a new instance even if USER32 reuses the HWND value");
        Stale(probe,slider.target);Resolve(probe,replacementEntry.target);Require(SnapshotBytes(initial.value)==initialBytes,"old lease survives control replacement");read.Check();
    }

    stage="ui01-pure-ui-layout-zero-scene-delta";
    {
        RECT originalWindow{};
        Require(GetWindowRect(app.MainWindow(),&originalWindow)!=FALSE,"capture original hidden main window rect");
        const auto originalWidth=originalWindow.right-originalWindow.left;
        const auto originalHeight=originalWindow.bottom-originalWindow.top;
        Snapshot beforeLayout(probe);
        const auto& infoBefore=Entry(beforeLayout.value,"mms.catalog.main.control.551");
        const auto& buttonBefore=Entry(beforeLayout.value,"org.mms.test.uicatalog.button");
        const auto& hudBefore=Entry(beforeLayout.value,"mms.catalog.main.hotspot.viewport.hud.rotate_x");
        const auto infoTarget=infoBefore.target;
        const auto buttonTarget=buttonBefore.target;
        const auto hudTarget=hudBefore.target;
        const auto infoBoundsBefore=infoBefore.bounds;
        const auto hudBoundsBefore=hudBefore.bounds;
        const auto beforeSceneRev=app.SceneRevision(), beforeSceneGen=app.SceneGeneration();
        const auto beforeFrame=app.CurrentFrame(); const auto beforeModified=app.state.sceneModified;
        auto* history=plugins::NativeHistory(&app);
        uint64_t beforeHistoryRev=0;
        if(history) Require(history->Revision(beforeHistoryRev)==MMS_OK,"capture common history revision before pure UI layout");
        const auto beforeUndo=history?history->UndoCount():0, beforeRedo=history?history->RedoCount():0;
        const auto beforeRetained=history?history->RetainedBytes():0;

        // Pure UI layout resize without calling plugins::Refresh(): NativeUi::Layout()
        // must synchronously publish the new geometry version to mms.ui.catalog with
        // zero scene revision delta and zero element identity recreation.
        Require(SetWindowPos(app.MainWindow(),nullptr,0,0,originalWidth+120,originalHeight+60,
            SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE,"resize hidden main window for pure UI layout pass");
        HandleWindowSize(&app);
        PumpOwn();
        {
            Snapshot resized(probe);
            const auto& infoResized=Entry(resized.value,"mms.catalog.main.control.551");
            const auto& buttonResized=Entry(resized.value,"org.mms.test.uicatalog.button");
            const auto& hudResized=Entry(resized.value,"mms.catalog.main.hotspot.viewport.hud.rotate_x");
            Require(infoResized.element==infoTarget.element&&infoResized.target.instanceGeneration==infoTarget.instanceGeneration&&
                buttonResized.element==buttonTarget.element&&buttonResized.target.instanceGeneration==buttonTarget.instanceGeneration&&
                hudResized.element==hudTarget.element&&hudResized.target.instanceGeneration==hudTarget.instanceGeneration,
                "pure UI layout preserves native, plugin, and HUD hotspot element identities without recreation");
            Require(std::abs(hudResized.bounds.x-hudBoundsBefore.x)>1.0f||std::abs(hudResized.bounds.y-hudBoundsBefore.y)>1.0f,
                "viewport HUD hotspot bounds synchronously track pure UI layout resize");
            RECT liveRect{};
            Require(GetWindowRect(GetDlgItem(app.MainWindow(),551),&liveRect)!=FALSE,"read live HWND rect of control 551 after pure UI layout");
            SetLastError(ERROR_SUCCESS);
            Require(MapWindowPoints(nullptr,app.MainWindow(),reinterpret_cast<POINT*>(&liveRect),2)||GetLastError()==ERROR_SUCCESS,
                "map live HWND rect of control 551 into main client");
            using DpiFn=UINT(WINAPI*)(HWND);
            static const auto getDpi=reinterpret_cast<DpiFn>(GetProcAddress(GetModuleHandleW(L"user32.dll"),"GetDpiForWindow"));
            const UINT dpi=getDpi?getDpi(app.MainWindow()):96;
            const double scale=96.0/(dpi>=48&&dpi<=960?dpi:96);
            const float expectedX=float(double(liveRect.left)*scale), expectedY=float(double(liveRect.top)*scale);
            Require(std::abs(infoResized.bounds.x-expectedX)<1.0f&&std::abs(infoResized.bounds.y-expectedY)<1.0f&&
                (std::abs(infoResized.bounds.x-infoBoundsBefore.x)>1.0f||std::abs(infoResized.bounds.y-infoBoundsBefore.y)>1.0f),
                "catalog bounds synchronously match live HWND draw/hit-test geometry at the same geometry version");
            Resolve(probe,infoTarget); Resolve(probe,buttonTarget);
        }
        Require(SetWindowPos(app.MainWindow(),nullptr,0,0,originalWidth,originalHeight,
            SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE,"restore original hidden main window rect");
        HandleWindowSize(&app);
        PumpOwn();
        {
            Snapshot restored(probe);
            const auto& infoRestored=Entry(restored.value,"mms.catalog.main.control.551");
            const auto& hudRestored=Entry(restored.value,"mms.catalog.main.hotspot.viewport.hud.rotate_x");
            Require(infoRestored.element==infoTarget.element&&infoRestored.target.instanceGeneration==infoTarget.instanceGeneration&&
                hudRestored.element==hudTarget.element&&hudRestored.target.instanceGeneration==hudTarget.instanceGeneration&&
                std::abs(infoRestored.bounds.x-infoBoundsBefore.x)<1.0f&&std::abs(infoRestored.bounds.y-infoBoundsBefore.y)<1.0f&&
                std::abs(hudRestored.bounds.x-hudBoundsBefore.x)<1.0f&&std::abs(hudRestored.bounds.y-hudBoundsBefore.y)<1.0f,
                "restored pure UI layout returns controls and HUD hotspots to original geometry while preserving identity");
        }
        Require(app.SceneRevision()==beforeSceneRev&&app.SceneGeneration()==beforeSceneGen&&
            app.CurrentFrame()==beforeFrame&&app.state.sceneModified==beforeModified,
            "pure UI layout refresh produces zero scene revision/generation delta and preserves playhead/dirty state");
        if(history){
            uint64_t afterHistoryRev=0;
            Require(history->Revision(afterHistoryRev)==MMS_OK&&afterHistoryRev==beforeHistoryRev&&
                history->UndoCount()==beforeUndo&&history->RedoCount()==beforeRedo&&history->RetainedBytes()==beforeRetained,
                "pure UI layout refresh adds no common history steps or retained bytes");
        }
    }

    stage="ui06-floating-viewport-and-core-dialogs-lifecycle";
    {
        const auto beforeSceneRev=app.SceneRevision(), beforeSceneGen=app.SceneGeneration();
        const auto beforeFrame=app.CurrentFrame(); const auto beforeModified=app.state.sceneModified;
        auto* history=plugins::NativeHistory(&app);
        uint64_t beforeHistoryRev=0;
        if(history) Require(history->Revision(beforeHistoryRev)==MMS_OK,"capture common history revision before floating/dialog lifecycle");
        const auto beforeUndo=history?history->UndoCount():0, beforeRedo=history?history->RedoCount():0;
        const auto beforeRetained=history?history->RetainedBytes():0;

        Snapshot dockedSnap(probe);
        const auto dockedHudTarget=Entry(dockedSnap.value,"mms.catalog.main.hotspot.viewport.hud.rotate_x").target;
        const auto createDialog=[&](const wchar_t* title,int idA,int idB) -> HWND {
            HWND dlg=CreateWindowExW(WS_EX_DLGMODALFRAME,L"#32770",title,WS_POPUP|WS_CAPTION,
                60,60,320,200,app.MainWindow(),nullptr,GetModuleHandleW(nullptr),nullptr);
            Require(dlg!=nullptr&&GetWindow(dlg,GW_OWNER)==app.MainWindow(),"create owned hidden core dialog fixture");
            Require(CreateWindowExW(0,L"STATIC",L"",WS_CHILD,4,4,20,16,dlg,reinterpret_cast<HMENU>(INT_PTR(idA)),GetModuleHandleW(nullptr),nullptr)!=nullptr,
                "create first identifying child control in dialog fixture");
            Require(CreateWindowExW(0,L"STATIC",L"",WS_CHILD,4,24,20,16,dlg,reinterpret_cast<HMENU>(INT_PTR(idB)),GetModuleHandleW(nullptr),nullptr)!=nullptr,
                "create second identifying child control in dialog fixture");
            return dlg;
        };
        HWND floating=CreateWindowExW(0,L"MicWindow",L"MMD",WS_POPUP|WS_CAPTION|WS_THICKFRAME,
            40,40,640,480,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        Require(floating!=nullptr,"create hidden floating viewport window fixture");
        HWND settingsDlg=createDialog(L"Settings Center",601,606);
        HWND cacheDlg=createDialog(L"Cache management",9201,9202);
        HWND autosaveDlg=createDialog(L"Automatic backup settings",9121,9130);
        Settle(app);

        MmsUiTargetRefV1 floatingTarget{},settingsTarget{},cacheTarget{},autosaveTarget{},floatingHudTarget{};
        {
            Invariant read(app,probe,messages);
            Snapshot openSnap(probe);
            const auto openBytes=SnapshotBytes(openSnap.value);
            const auto& fEntry=Entry(openSnap.value,"mms.catalog.window.floating_viewport");
            const auto& sEntry=Entry(openSnap.value,"mms.catalog.window.dialog.settings_center");
            const auto& cEntry=Entry(openSnap.value,"mms.catalog.window.dialog.cache_manager");
            const auto& aEntry=Entry(openSnap.value,"mms.catalog.window.dialog.autosave");
            const auto& fHud=Entry(openSnap.value,"mms.catalog.main.hotspot.viewport.hud.rotate_x");
            Require(Is(fEntry.commandId,"mms.command.menu.view.separate_window")&&fEntry.bounds.width>0&&fEntry.bounds.height>0&&
                Is(sEntry.commandId,"mms.command.menu.help.settings_center")&&
                Is(cEntry.commandId,"mms.command.menu.help.cache_manager")&&
                Is(aEntry.commandId,"mms.command.menu.help.autosave_settings"),
                "floating viewport and core dialogs appear in catalog with stable IDs, bounds, and semantics");
            Require(Is(fHud.parentId,"mms.catalog.window.floating_viewport")&&
                fHud.target.instanceGeneration==fEntry.target.instanceGeneration&&
                fHud.target.instanceGeneration!=dockedHudTarget.instanceGeneration,
                "viewport HUD hotspot migrates cleanly to floating viewport instance");
            floatingTarget=fEntry.target; settingsTarget=sEntry.target; cacheTarget=cEntry.target;
            autosaveTarget=aEntry.target; floatingHudTarget=fHud.target;
            Resolve(probe,floatingTarget); Resolve(probe,settingsTarget);
            Resolve(probe,cacheTarget); Resolve(probe,autosaveTarget); Resolve(probe,floatingHudTarget);
            read.Check();

            // Destroy all auxiliary windows and verify immediate WM_NCDESTROY retirement
            // BEFORE the next Settle(), while openSnap stays byte-immutable.
            Require(DestroyWindow(autosaveDlg)!=FALSE&&DestroyWindow(cacheDlg)!=FALSE&&
                DestroyWindow(settingsDlg)!=FALSE&&DestroyWindow(floating)!=FALSE,
                "destroy floating viewport and core dialog fixtures");
            Invariant retiredRead(app,probe,messages);
            Stale(probe,floatingTarget); Stale(probe,settingsTarget);
            Stale(probe,cacheTarget); Stale(probe,autosaveTarget); Stale(probe,floatingHudTarget);
            Require(SnapshotBytes(openSnap.value)==openBytes,"closing floating/dialog windows leaves old catalog lease immutable");
            retiredRead.Check();
        }
        Settle(app);
        {
            Invariant read(app,probe,messages);
            Snapshot closedSnap(probe);
            for(uint64_t i=0;i<closedSnap.value.elements.count;++i){
                const auto& e=At<MmsUiCatalogEntryV1>(closedSnap.value.elements,i);
                Require(!Is(e.id,"mms.catalog.window.floating_viewport")&&
                    !Is(e.id,"mms.catalog.window.dialog.settings_center")&&
                    !Is(e.id,"mms.catalog.window.dialog.cache_manager")&&
                    !Is(e.id,"mms.catalog.window.dialog.autosave"),
                    "closed floating viewport and dialogs are removed cleanly with zero identity leak");
            }
            const auto& redockedHud=Entry(closedSnap.value,"mms.catalog.main.hotspot.viewport.hud.rotate_x");
            Require(Is(redockedHud.parentId,"mms.catalog.main.hotspots")&&
                redockedHud.target.instanceGeneration==dockedHudTarget.instanceGeneration,
                "closing floating viewport restores HUD hotspot cleanly to docked main instance");
            read.Check();
        }
        // Reopen floating viewport and verify a fresh instanceGeneration is allocated.
        HWND reopenedFloating=CreateWindowExW(0,L"MicWindow",L"MMD",WS_POPUP|WS_CAPTION|WS_THICKFRAME,
            40,40,640,480,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
        Require(reopenedFloating!=nullptr,"reopen hidden floating viewport window fixture");
        Settle(app);
        {
            Invariant read(app,probe,messages);
            Snapshot reopenedSnap(probe);
            const auto& fReopened=Entry(reopenedSnap.value,"mms.catalog.window.floating_viewport");
            Require(fReopened.target.instanceGeneration&&fReopened.target.instanceGeneration!=floatingTarget.instanceGeneration,
                "reopened floating viewport allocates a fresh instanceGeneration under the same stable catalog ID");
            Stale(probe,floatingTarget); Resolve(probe,fReopened.target);
            read.Check();
        }
        Require(DestroyWindow(reopenedFloating)!=FALSE,"close reopened floating viewport window fixture");
        Settle(app);
        Require(app.SceneRevision()==beforeSceneRev&&app.SceneGeneration()==beforeSceneGen&&
            app.CurrentFrame()==beforeFrame&&app.state.sceneModified==beforeModified,
            "floating viewport and dialog lifecycle produces zero scene revision/generation delta");
        if(history){
            uint64_t afterHistoryRev=0;
            Require(history->Revision(afterHistoryRev)==MMS_OK&&afterHistoryRev==beforeHistoryRev&&
                history->UndoCount()==beforeUndo&&history->RedoCount()==beforeRedo&&history->RetainedBytes()==beforeRetained,
                "floating viewport and dialog lifecycle adds no common history steps or retained bytes");
        }
    }

    stage="production-project-epoch-retirement";
    realShow(app.MainWindow(),SW_SHOWNOACTIVATE);Settle(app);
    const auto live=CurrentGeometry(app,probe,messages);
    const PointerFixture before{app.MainWindow(),probe,live[0]};
    const auto active=before.Add(before.Region(live[0]));
    const auto underlying=before.Pixel(12,12);
    const auto fill=Background(live[0]);
    MmsHandle layer=0;
    Require(probe.paintCreate(&live[0].target,live[0].geometryRevision,&layer)==MMS_OK&&
            before.Submit(layer,&fill,1)==MMS_OK,"draw a layer in the prior project");
    before.ExpectPixel(12,12,kRetained);
    before.Begin(active);
    Snapshot beforeReset(probe);const auto beforeResetBytes=SnapshotBytes(beforeReset.value);
    const auto prior=Entry(beforeReset.value,"org.mms.test.uicatalog.button").target;
    Require(plugins::ResetPluginProject(&app),"use existing production project reset boundary only on the owned empty fixture");
    before.Cancelled(active,MMS_UI_CANCEL_STALE);
    before.ExpectPixel(12,12,underlying);
    Require(before.Submit(layer,&fill,1)==MMS_E_STALE&&probe.paintDestroy(layer)==MMS_OK,
            "old project paint never reappears and its owner can discard the handle");
    before.Send(WM_LBUTTONUP,7,6);
    Require(probe.inputRemove(active)==MMS_OK,"inactive region remains removable after reset");
    for(const auto& g:live)Require(probe.geometryRelease(g.handle)==MMS_OK,"release pre-reset geometry");
    realShow(app.MainWindow(),SW_HIDE);
    Settle(app);
    {
        Invariant read(app,probe,messages);Stale(probe,prior);Snapshot afterReset(probe);
        const auto& newButton=Entry(afterReset.value,"org.mms.test.uicatalog.button");
        Require(afterReset.value.projectEpoch!=beforeReset.value.projectEpoch&&newButton.element==state.button&&newButton.target.projectEpoch==afterReset.value.projectEpoch,
            "project reset advances the original refresh epoch without replacing plugin registration identity");
        Resolve(probe,newButton.target);
        Require(SnapshotBytes(beforeReset.value)==beforeResetBytes&&SnapshotBytes(initial.value)==initialBytes,"old leases remain byte-stable across the actual project epoch change");
        Require(probe.State().editGate == MMS_OK, "ordinary probe queried the production edit service"); read.Check();
    }
    Require(!IsWindowVisible(app.MainWindow()),"host remains hidden after all lifecycle operations");
}
void CheckMorph21(MMDApp& app,const fs::path& directory){
    stage="PMX 2.1 model";
    const auto model=directory/L"morph21.pmx";
    Require(fs::is_regular_file(model),"use the dedicated PMX 2.1 fixture");
    LoadModelFile(&app,model.c_str(),false);
    Settle(app);
    Require(app.ModelSlot(0)!=nullptr,"load PMX 2.1 morphs");
    const auto& record=*mdl::Mdl(app.ModelSlot(0));
    const auto combo=GetDlgItem(app.MainWindow(),panel::kMainComboModel);
    const int index=record.comboSelIndex;
    Require(combo&&SendMessageW(combo,CB_SETCURSEL,index,0)==index,"select the PMX 2.1 model");
    SendMessageW(app.MainWindow(),WM_COMMAND,MAKEWPARAM(panel::kMainComboModel,CBN_SELCHANGE),reinterpret_cast<LPARAM>(combo));
    Settle(app);
    Require(!app.CameraMode()&&app.SelectedModel()==app.ModelSlot(0)&&app.CurrentFrame()==0,"import at the model root");

    // Match the loader's VMD name encoding. Only the host prepares motion.
    const auto motion=directory/L"morph21.vmd";
    const char header[30]="Vocaloid Motion Data 0002",flip[15]="flip",impulse[15]="impulse";
    const uint32_t counts[]={0,2},frame=12,tail[4]{};
    const float choice=.625f,kick=.375f;
    std::ofstream stream(motion,std::ios::binary);
    const auto write=[&](const auto& data){stream.write(reinterpret_cast<const char*>(&data),sizeof(data));};
    write(header);write(record.name);write(counts);
    write(flip);write(frame);write(choice);
    write(impulse);write(frame);write(kick);write(tail);
    stream.close();
    Require(stream&&ImportVmdFile(&app,motion.c_str()),"import nonzero flip and impulse keys through standard VMD history");
    Settle(app);

    stage="PMX 2.1 DLL";
    const auto module=GetModuleHandleW(L"ui_catalog_probe.dll");
    using Verify=MmsResult(MMS_CALL*)();
    const auto verify=module?reinterpret_cast<Verify>(GetProcAddress(module,"UiCheckMorph21")):nullptr;
    Require(verify&&verify()==MMS_OK,"verify PMX 2.1 through public scene and evaluation services in the DLL");
}
void ImportCameraReference(MMDApp& app,const fs::path& directory){
    // Same VMD as the six-channel 9.32 observation. The native root is
    // retained. Standard import selects the single added camera key.
    const auto path=directory/L"curve-channels.vmd";
    Require(!fs::exists(path)&&app.CameraMode()&&app.CurrentFrame()==0&&app.CameraKeys()&&
            !app.CameraKeys()[0].next,"start with an empty camera track at its native root");
    const char header[30]="Vocaloid Motion Data 0002";
    const char name[20]="\x83\x4a\x83\x81\x83\x89\x81\x45\x8f\xc6\x96\xbe";
    const uint32_t countsAndFrame[]={0,0,1,33};
    const float pose[]={-45.f,12.125f,34.875f,56.25f,0.f,0.f,0.f};
    const uint8_t controls[]={13,84,56,109,27,71,14,100,25,88,76,119,14,97,35,116,33,83,46,100,9,88,7,116};
    const uint32_t fov=42;
    const uint8_t perspectiveAndTail[13]{};
    std::ofstream motion(path,std::ios::binary);
    const auto write=[&](const auto& bytes){motion.write(reinterpret_cast<const char*>(&bytes),sizeof(bytes));};
    write(header);write(name);write(countsAndFrame);write(pose);write(controls);write(fov);write(perspectiveAndTail);
    motion.close();
    Require(motion&&ImportVmdFile(&app,path.c_str()),"import the original observation's camera VMD through standard UI history");
    Settle(app);
    const auto* keys=app.CameraKeys();
    Require(keys&&!keys[0].selected&&keys[0].next&&keys[keys[0].next].selected&&
            keys[keys[0].next].frame==33&&!keys[keys[0].next].next,"only the imported camera key is selected");
}

template<class Start,class Unchanged>
void CheckNativeValueGesture(MMDApp& app,const PointerFixture& f,const MmsUiCurveViewV1& value,
                             const Start& start,const Unchanged& unchanged){
    stage="curve-native-pass";
    const auto& probe=f.probe;
    const auto& g=f.grid;
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount();
    const auto authored=[&](){
        std::vector<curve_editor::Channel> channels;
        std::wstring error;
        Require(curve_host::Read(app,curve_host::Kind::Camera,0,channels,error)&&!channels.empty()&&
                channels.front().track.keys.size()==2,"read the two committed X keys from the native editor");
        const auto& keys=channels.front().track.keys;
        const double span=keys[1].frame-keys[0].frame;
        return std::array<double,4>{keys[0].frame+span*keys[0].outWeight,
            keys[0].value+span*keys[0].outWeight*keys[0].outSlope,
            keys[1].frame-span*keys[1].inWeight,keys[1].value-span*keys[1].inWeight*keys[1].inSlope};
    };
    const auto initial=authored();
    const int height=int(std::lround(g.heightDip*g.targetDpi/96.0));
    const auto expectedY=[&](int dy){return initial[1]-dy*127.*(value.yMax-value.yMin)/(95.*(height-1));};
    const auto preview=[&](POINT p,int dy){
        f.Send(WM_MOUSEMOVE,p.x,p.y+dy,MK_LBUTTON);
        probe.Trace(1);
        MmsUiCurveViewV1 moving{H<MmsUiCurveViewV1>()};
        Require(probe.curveRead(&g.target,g.geometryRevision,&moving)==MMS_OK&&
                (moving.flags&MMS_UI_CURVE_PREVIEW)&&!(moving.flags&MMS_UI_CURVE_EDITABLE)&&
                moving.yMin==value.yMin&&moving.yMax==value.yMax&&
                std::abs(moving.controls[0].value.y-expectedY(dy))<1e-7,
                "native drag publishes its draft against the original frozen value range");
        Require(authored()==initial,"native preview has not written the camera track");
        unchanged();
    };
    const auto child=GetDlgItem(f.window,panel::kInterpCurveCombo);
    SetFocus(child);
    Require(GetFocus()==child||IsChild(child,GetFocus()),"a child editor initially has keyboard focus");
    const auto dbl=start(value,false,WM_LBUTTONDBLCLK);
    Require(GetFocus()==f.window,"the native Value drag receives Escape after child focus");
    preview(dbl,8);
    SendMessageW(GetFocus(),WM_KEYDOWN,VK_ESCAPE,0);
    f.Send(WM_LBUTTONUP,dbl.x,dbl.y+8);
    probe.Trace(1);
    Require(!GetCapture()&&authored()==initial,"a passed double-click starts a cancellable native Value drag");
    unchanged();
    const auto restored=ReadCurveView(f,MMS_UI_CURVE_VALUE);
    Require(restored.curveRevision!=value.curveRevision&&!(restored.flags&MMS_UI_CURVE_PREVIEW)&&
            std::abs(restored.controls[0].value.y-initial[1])<1e-7,"Escape restores the original handle, not the stale revision");
    const auto down=start(restored,false,WM_LBUTTONDOWN);
    preview(down,6);
    preview(down,17);
    // Choose an overshoot that needs a value track and a release distinct
    // from the last move, so a stale last-move commit cannot pass.
    const int distance=MulDiv(46,height-1,127);
    f.Send(WM_LBUTTONUP,down.x,down.y+distance);
    Settle(app);
    probe.Trace(1);
    const auto edited=authored();
    Require(!GetCapture()&&edited[1]<0&&std::abs(edited[1]-expectedY(distance))<1e-7&&
            history->UndoCount()==undo+1&&!history->RedoCount()&&history->NextKind(false)==plugins::HistoryKind::GlobalKeys,
            "released Value gesture commits the last position to one ordinary camera history entry");
    SendMessageW(f.window,WM_COMMAND,400,0);Settle(app);
    Require(history->UndoCount()==undo&&history->RedoCount()==1&&authored()==initial,
            "one native undo restores the complete camera interval");
    SendMessageW(f.window,WM_COMMAND,401,0);Settle(app);
    Require(history->UndoCount()==undo+1&&!history->RedoCount()&&authored()==edited,
            "one native redo restores the edited interval");
    std::printf("Curve Value PASS: first handle %.6f -> %.6f, cancel, one undo/redo\n",initial[1],edited[1]);
}

MmsUiCurveRateStateV1 ReadRateState(const Probe& reader,uint32_t drag,bool uniform=true){
    MmsUiCurveRateStateV1 state{H<MmsUiCurveRateStateV1>()};
    Require(!reader.rateState(&state)&&state.h.size==sizeof(state)&&state.h.major==1&&!state.h.minor&&
            !state.reserved&&state.dragHandle==drag&&bool(state.flags&MMS_UI_RATE_UNIFORM)==uniform&&
            !(state.flags&~(MMS_UI_RATE_UNIFORM|MMS_UI_RATE_HAS_COPY)),
            "the rate reader reports native capture independently of the current curve view");
    return state;
}
bool SameRateControls(const MmsUiRateBytesV1& controls,const MmsUiCurveViewV1& view){
    return controls.x1==view.controls[0].value.x&&controls.y1==view.controls[0].value.y&&
           controls.x2==view.controls[1].value.x&&controls.y2==view.controls[1].value.y;
}
template<class Start,class Channel,class Command>
void CheckNativeRateGesture(MMDApp& app,const PointerFixture& f,const Start& start,
                            const Channel& channel,const Command& command){
    stage="curve-native-rate";
    const auto& probe=f.probe;
    const auto& g=f.grid;
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision();
    const auto frame=app.CurrentFrame();
    const auto dirty=app.state.sceneModified;
    const auto authored=curve_host::CameraAuthoringStamp(app);
    Require(authored[1]!=0,"Rate starts with the Value overshoot still authored");
    const auto controls=[&]{
        const auto* keys=app.CameraKeys();
        Require(keys&&!keys[0].selected&&keys[0].next&&keys[keys[0].next].selected&&
                keys[keys[0].next].frame==33&&!keys[keys[0].next].next,"Rate edits only the selected imported key");
        std::array<std::array<std::array<uint8_t,6>,4>,2> result{};
        static_assert(sizeof(result[0])==sizeof(keys[0].interpolation));
        std::memcpy(result[0].data(),keys[0].interpolation,sizeof(result[0]));
        std::memcpy(result[1].data(),keys[keys[0].next].interpolation,sizeof(result[1]));
        return result;
    };
    const auto original=controls();
    const auto unchanged=[&]{
        Require(controls()==original&&curve_host::CameraAuthoringStamp(app)==authored&&
                app.SceneRevision()==scene&&app.CurrentFrame()==frame&&app.state.sceneModified==dirty&&
                history->UndoCount()==undo&&history->RedoCount()==redo,
                "a Rate draft leaves both keys, Value authoring, scene and history untouched");
    };
    const auto resting=[&](const auto& expected){
        const auto view=ReadCurveView(f,MMS_UI_CURVE_RATE);
        Require(!GetCapture()&&app.PendingTimelineSelectionRow()==TimelineSelectionRow::None&&
                !(view.flags&MMS_UI_CURVE_PREVIEW)&&view.channel==0&&view.selectedCount==1&&
                view.controls[0].value.x==expected[1][0][0]&&view.controls[0].value.y==expected[1][1][0]&&
                view.controls[1].value.x==expected[1][2][0]&&view.controls[1].value.y==expected[1][3][0],
                "the idle DLL mapping reflects the committed Rate controls");
        Require(SameRateControls(ReadRateState(probe,MMS_UI_CURVE_NONE).controls,view),
                "the rate snapshot follows cancellations, commit, undo and redo");
        return view;
    };
    const auto begin=[&]{
        app.MessageSeen()=0;
        const auto down=start(resting(original),false);
        Require(!app.MessageSeen(),"a native Rate press does not arm scene evaluation");
        unchanged();
        return down;
    };
    const auto pixel=[&](int x,int y){
        return POINT{MulDiv(x,int(std::lround(g.widthDip*g.targetDpi/96.0))-1,127),
                     MulDiv(127-y,int(std::lround(g.heightDip*g.targetDpi/96.0))-1,127)};
    };
    const auto preview=[&](int x,int y){
        const auto p=pixel(x,y);
        f.Send(WM_MOUSEMOVE,p.x,p.y,MK_LBUTTON);
        probe.Trace(1);
        MmsUiCurveViewV1 moving{H<MmsUiCurveViewV1>()};
        MmsUiCurveHitV1 hit{H<MmsUiCurveHitV1>()};
        Require(GetCapture()==f.window&&probe.curveRead(&g.target,g.geometryRevision,&moving)==MMS_OK&&
                moving.mode==MMS_UI_CURVE_RATE&&moving.channel==0&&moving.selectedCount==1&&
                (moving.flags&MMS_UI_CURVE_PREVIEW)&&(moving.flags&MMS_UI_CURVE_CONTROLS)&&
                !(moving.flags&MMS_UI_CURVE_EDITABLE)&&moving.controls[0].value.x==x&&moving.controls[0].value.y==y&&
                probe.curveHit(&moving,&moving.controls[0].localDip,&hit)==MMS_OK&&
                hit.handle==MMS_UI_CURVE_FIRST&&hit.value.x==x&&hit.value.y==y,
                "the DLL can read and hit the moving Rate grip without acquiring edit access");
        Require(SameRateControls(ReadRateState(probe,MMS_UI_CURVE_FIRST).controls,moving),
                "the rate reader follows the moving grip without writing the selected key");
        Require(GetPixel(app.CurveDC(),x+2,127-y-2)==RGB(255,0,0),
                "the native canvas paints the red cross at the preview position");
        Require(!app.MessageSeen(),"a native Rate preview does not arm scene evaluation");
        unchanged();
    };
    const auto up=[&](POINT p){
        f.Send(WM_LBUTTONUP,p.x,p.y);
        Settle(app);
        probe.Trace(1);
    };
    up(begin());
    unchanged();
    const auto other=GetDlgItem(f.window,panel::kInterpCurveCombo);
    const auto cancel=[&](const auto& interrupt,HWND next=nullptr){
        begin();
        preview(29,66);
        interrupt();
        Require(GetCapture()==next&&app.PendingTimelineSelectionRow()==TimelineSelectionRow::None,
                "Rate cancellation releases only the editor's capture before a late button-up");
        if(next)ReleaseCapture();
        up(pixel(36,79));
        unchanged();
        resting(original);
    };
    cancel([&]{SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);});
    cancel([&]{SendMessageW(f.window,WM_KILLFOCUS,reinterpret_cast<WPARAM>(other),0);});
    cancel([&]{SetCapture(other);},other);
    cancel([&]{channel(1);channel(0);});
    cancel([&]{f.Send(WM_MOUSEMOVE,1,1,0);});
    begin();
    preview(29,66);
    preview(36,79);
    up(pixel(47,58));
    auto expected=original;
    expected[1][0][0]=47;
    expected[1][1][0]=58;
    const auto edited=curve_host::CameraAuthoringStamp(app);
    Require(controls()==expected&&history->UndoCount()==undo+1&&!history->RedoCount(),
            "Rate commits only the released handle to a single history entry");
    resting(expected);
    command(400);
    Require(controls()==original&&curve_host::CameraAuthoringStamp(app)[1]==authored[1]&&
            history->UndoCount()==undo&&history->RedoCount()==1,"undo restores both the raw and authored camera curves");
    resting(original);
    command(401);
    Require(controls()==expected&&curve_host::CameraAuthoringStamp(app)[1]==edited[1]&&
            history->UndoCount()==undo+1&&!history->RedoCount(),"redo restores the released Rate edit in one step");
    resting(expected);
    std::printf("Curve Rate PASS: isolated preview, no-op, five cancellations, final (47,58), one undo/redo\n");
}

LRESULT CALLBACK CancelCurveOnRelease(HWND hwnd,UINT message,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR context){
    if(message==WM_CAPTURECHANGED){
        RemoveWindowSubclass(hwnd,CancelCurveOnRelease,id);
        *reinterpret_cast<bool*>(context)=true;
        SendMessageW(hwnd,WM_CANCELMODE,0,0);
    }
    return DefSubclassProc(hwnd,message,wp,lp);
}

#include "ui_timeline_selection_checks.inc"
#include "ui_registered_morph_checks.inc"
#include "ui_morph_key_batch_checks.inc"
#include "ui_track_state_checks.inc"
#include "ui_local_pose_checks.inc"
#include "ui_member_selection_checks.inc"
#include "ui_model_group_checks.inc"
#include "ui_timeline_scroll_checks.inc"
#include "ui_row_selection_checks.inc"
#include "ui_bone_edit_checks.inc"
#include "ui_display_command_checks.inc"
#include "ui_curve_parameter_checks.inc"
#include "ui_curve_settings_checks.inc"

void CheckDisplayDraftDenied(const Probe& probe){
    Require(probe.displayDraftPlan(0,DraftPlan::Off,nullptr)==MMS_E_UNSUPPORTED,
            "display gestures require input, command and registered-key edit authority together");
    std::puts("Timeline DLL display draft denied PASS");
}

void CheckCurveAccess(MMDApp& app,CurveAccess access){
    stage="curve-settings-permission";
    Settle(app);
    const Probe probe;
    Require(probe.workspaceAccess()==MMS_E_UNSUPPORTED,"canvas takeover needs both replacement and input authority");
    std::puts("Curve DLL workspace denied PASS");
    Require(probe.targetAccess()==MMS_E_UNSUPPORTED,"independent bone edits require the explicit manifest capability");
    CheckDisplayDraftDenied(probe);
    std::puts("Curve DLL target denied PASS");
    const auto history=plugins::NativeHistory(&app);
    Require(history!=nullptr,"ordinary startup supplies the shared history");
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision();
    const auto dirty=app.state.sceneModified;
    const auto selection=ReadTimelineSelection(app,probe);
    SelectionNotifications events{app,probe};
    CheckLocalPoseAccess(probe,access,selection);
    CheckDisplayKeyAccess(probe,access);
    if(access==CurveAccess::Settings){
        MmsDisplayKeyModelEditV1 source{};
        MmsDisplayKeyPreviewV1 preview{H<MmsDisplayKeyPreviewV1>(),31,0,1};
        const auto initial=preview;
        Require(probe.previewDisplayKeys(&source,&preview,nullptr,0,nullptr,0)==MMS_E_UNSUPPORTED&&
                !std::memcmp(&preview,&initial,sizeof(initial)),"display preview requires a pose read permission");
        std::puts("Timeline DLL display preview denied PASS");
    }
    CheckMemberAccess(app,probe,access);
    CheckGroupAccess(probe,access);
    CheckTimelineScrollAccess(app,probe,access);
    CheckRowAccess(probe,access);
    if(access==CurveAccess::NoCommand){
        ChooseTimelineKeys(app,probe,selection,MMS_SELECTION_CLEAR,{},MMS_E_UNSUPPORTED);
        std::puts("Timeline DLL no command PASS: both selection writes refused");
        return;
    }
    Require(probe.marqueeDenied(&selection,access==CurveAccess::NoInput)==MMS_OK,
            "selection commands alone and input access alone cannot start a marquee");
    if(access==CurveAccess::NoInput){
        ChooseTimelineKeys(app,probe,selection,MMS_SELECTION_REPLACE,{CameraSelection(0)});
        const auto root=ExpectTimelineKeys(app,probe,{CameraSelection(0)});
        ChooseTimelineKeys(app,probe,root,MMS_SELECTION_CLEAR,{});
        ExpectTimelineKeys(app,probe,{});
        stage="timeline-native-selection-notifications";
        const auto main=app.MainWindow();
        realShow(main,SW_SHOWNOACTIVATE);
        Settle(app);
        RECT client{};
        Require(GetClientRect(main,&client)&&app.CameraMode()&&app.TimelineStartFrame()==0,
                "the native timeline has its fixed camera row in view");
        PanelPaint(&app);
        events.Start();
        // Only the host fixture supplies native input. The listening DLL has
        // no ui.input capability and cannot register a region or claim it.
        const auto layout=MainPanelLayout(&app,client.bottom);
        const auto key=MAKELPARAM(layout.Pixels(6)+layout.Pixels(100),layout.GridTop()+layout.Pixels(22));
        SendMessageW(main,WM_LBUTTONDOWN,MK_LBUTTON,key);
        Require(app.SelectionBoxDragging()&&app.CameraKeys()[0].selected,"native DOWN selects the fixed camera key");
        events.Silent();
        SendMessageW(main,WM_LBUTTONUP,0,key);
        events.Changed();
        const auto clicked=ExpectTimelineKeys(app,probe,{CameraSelection(0)});
        ChooseTimelineKeys(app,probe,clicked,MMS_SELECTION_CLEAR,{});
        events.Changed();
        for(unsigned id=237;id<=240;++id){
            SendMessageW(main,WM_COMMAND,id,0);
            events.Changed();
            SendMessageW(main,WM_COMMAND,id,0);
            events.Silent();
        }
        Require(app.CameraKeys()[0].selected&&app.LightKeys()[0].selected&&app.ShadowKeys()[0].selected&&
                app.GravityKeys()[0].selected,"native family commands include all four roots");
        ChooseTimelineKeys(app,probe,ReadTimelineSelection(app,probe),MMS_SELECTION_CLEAR,{});
        events.Changed();
        events.Stop();
        Require(!app.SelectionBoxDragging()&&!GetCapture()&&scene==app.SceneRevision()&&
                undo==history->UndoCount()&&redo==history->RedoCount(),
                "observing a native selection leaves the scene, history and capture untouched");
        const auto empty=ExpectTimelineKeys(app,probe,{});
        events.Start();
        RowNotifications rows{probe};
        rows.Start();
        Require(plugins::ResetPluginProject(&app),"advance the owned empty project's epoch");
        events.Changed();
        rows.Changed();
        Require(ReadRowSelection(probe).view.projectEpoch!=empty.projectEpoch,
                "a row observer without input permission follows project replacement");
        Require(ExpectTimelineKeys(app,probe,{}).projectEpoch!=empty.projectEpoch,
                "matching empty selections in distinct projects still invalidate the panel");
        // Leave this observer installed for automatic retirement at shutdown.
        std::puts("Timeline DLL project notification PASS: empty selection in a different epoch");
        std::puts("Timeline DLL native notification PASS: no-input observer receives the released camera root");
        std::puts("Timeline DLL marquee noinput PASS: input query refused, independent selection commands available");
        return;
    }
    events.Start();
    if(access==CurveAccess::Settings)events.Curve(MMS_E_UNSUPPORTED);
    ChooseTimelineKeys(app,probe,selection,MMS_SELECTION_CLEAR,{},MMS_E_UNSUPPORTED);
    Require(ReadTimelineSelection(app,probe).selectionRevision==selection.selectionRevision,
            "timeline edit permission alone does not authorize selection writes");
    std::puts("Timeline DLL selection read-only PASS");
    MmsUiCurveSettingsV1 state{H<MmsUiCurveSettingsV1>()};
    MmsUiCurveParametersV1 params{H<MmsUiCurveParametersV1>()};
    if(access==CurveAccess::Settings){
        const auto saved=params;
        Require(probe.curveSettings(&state)==MMS_OK&&probe.curveParameters(&params)==MMS_E_UNSUPPORTED&&
                !std::memcmp(&saved,&params,sizeof(saved)),"settings permission alone cannot read numeric handles");
        auto options=state.options;
        options.flags^=MMS_UI_CURVE_LINKED;
        Require(probe.settingsCommand(&state,&options,DraftPlan::Submit)==MMS_OK,
                "a settings-only DLL can publish the preference");
        MmsUiCurveSettingsV1 changed{H<MmsUiCurveSettingsV1>()};
        Require(probe.curveSettings(&changed)==MMS_OK&&changed.settingsRevision!=state.settingsRevision&&
                !std::memcmp(&options,&changed.options,sizeof(options))&&
                probe.settingsCommand(&changed,&state.options,DraftPlan::Submit)==MMS_OK,
                "the DLL reads back and restores the setting");
    }else{
        const auto saved=state;
        Require(probe.curveSettings(&state)==MMS_E_UNSUPPORTED&&!std::memcmp(&saved,&state,sizeof(saved))&&
                probe.settingsCommand(&state,&state.options,DraftPlan::Submit)==MMS_E_UNSUPPORTED,
                "parameter and gesture permissions cannot read or change the editor options");
        Require(probe.curveParameters(nullptr)==MMS_E_ARGUMENT,"the parameter entry retains its own authorization");
    }
    events.Silent();
    events.Stop();
    std::puts("Timeline DLL read-only notification PASS: baseline and no notification for refused edits or settings");
    Require(scene==app.SceneRevision()&&dirty==app.state.sceneModified&&undo==history->UndoCount()&&
            redo==history->RedoCount()&&!GetCapture(),"permission checks leave the scene and input untouched");
    std::printf("Curve DLL permission %s PASS\n",access==CurveAccess::Settings?"settings":"handles");
}

template<class Command,class Channel>
void CheckPluginCurveGesture(MMDApp& app,const PointerFixture& f,MmsHandle region,uint32_t mode,
                             const Command& command,const Channel& channel){
    const bool rate=mode==MMS_UI_CURVE_RATE;
    stage=rate?"curve-plugin-rate":"curve-plugin-value";
    const auto& probe=f.probe;
    const unsigned grip=rate?MMS_UI_CURVE_FIRST:MMS_UI_CURVE_SECOND;
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision();
    const auto dirty=app.state.sceneModified;
    const auto frame=app.CurrentFrame();
    const auto author=curve_host::CameraAuthoringStamp(app);
    const auto keys=[&]{
        const auto* camera=app.CameraKeys();
        Require(camera&&!camera[0].selected&&camera[0].next&&camera[camera[0].next].selected&&
                camera[camera[0].next].frame==33&&!camera[camera[0].next].next,"the imported key stays selected");
        std::array<std::array<uint8_t,24>,2> bytes{};
        static_assert(sizeof(bytes[0])==sizeof(camera[0].interpolation));
        std::memcpy(bytes[0].data(),camera[0].interpolation,sizeof(bytes[0]));
        std::memcpy(bytes[1].data(),camera[camera[0].next].interpolation,sizeof(bytes[1]));
        return bytes;
    };
    const auto baseline=keys();
    const auto same=[](MmsUiGeometryPointV1 a,MmsUiGeometryPointV1 b){
        return std::abs(a.x-b.x)<1e-7&&std::abs(a.y-b.y)<1e-7;
    };
    const auto original=ReadCurveView(f,mode);
    const auto originalGrip=original.controls[grip-1].value;
    const auto unchanged=[&]{
        Require(keys()==baseline&&curve_host::CameraAuthoringStamp(app)==author&&app.SceneRevision()==scene&&
                app.state.sceneModified==dirty&&app.CurrentFrame()==frame&&history->UndoCount()==undo&&
                history->RedoCount()==redo,"a plugin draft preserves the native keys, author, scene and journal");
        const auto view=ReadCurveView(f,mode);
        Require(!(view.flags&MMS_UI_CURVE_PREVIEW)&&same(view.controls[0].value,original.controls[0].value)&&
                same(view.controls[1].value,original.controls[1].value),"the public source remains the committed curve");
    };
    // Choose non-grid-aligned pointer positions. The expected data comes
    // from the fixture's domain math, independently of the DLL hit test.
    const auto sample=[&](int x,int y){
        const auto& g=f.grid;
        const POINT pixel{MulDiv(x,int(std::lround(g.widthDip*g.targetDpi/96.0))-1,127),
                          MulDiv(y,int(std::lround(g.heightDip*g.targetDpi/96.0))-1,127)};
        const auto quarter=[](double n){return std::round(n*4.)/4.;};
        const auto snap=[](int n){return double(((n+2)/4)*4);};
        const MmsUiGeometryPointV1 expected=rate?MmsUiGeometryPointV1{snap(x),snap(127-y)}:
            MmsUiGeometryPointV1{quarter(original.xMin+(x-8)*(original.xMax-original.xMin)/111.),
                                 quarter(original.yMin+(116-y)*(original.yMax-original.yMin)/95.)};
        return std::make_pair(pixel,expected);
    };
    const auto first=rate?sample(25,74):sample(97,59);
    const auto second=rate?sample(33,82):sample(93,72);
    const auto last=rate?sample(41,54):sample(77,49);
    const auto redCross=[&](MmsUiGeometryPointV1 value){
        const int x=rate?int(value.x):int(std::lround(8+111*(value.x-original.xMin)/(original.xMax-original.xMin)));
        const int y=rate?127-int(value.y):int(std::lround(116-95*(value.y-original.yMin)/(original.yMax-original.yMin)));
        for(int i=-2;i<=2;++i)for(int j=-2;j<=2;++j)
            if(GetPixel(app.CurveDC(),x+i,y+j)==RGB(255,0,0))return true;
        return false;
    };
    MmsHandle id=0;
    const auto begin=[&](DraftPlan plan){
        const auto down=CurvePixel(f,ReadCurveView(f,mode).controls[grip-1].localDip);
        Require(probe.curveRegion(region,grip)==MMS_OK&&probe.draftPlan(plan)==MMS_OK,"arm the DLL grip editor");
        probe.Plan(region,true);
        app.MessageSeen()=0;
        f.Send(WM_LBUTTONDOWN,down.x,down.y,MK_LBUTTON);
        const auto trace=probe.Trace(1);
        f.CheckPoint(trace.events[0],region,MMS_UI_POINTER_DOWN,down.x,down.y);
        const auto old=id;
        id=probe.draftId();
        Require(id&&id!=old&&trace.capture==MMS_OK&&GetCapture()==f.window&&plugins::UiPointerActive(&app)&&
                app.PendingTimelineSelectionRow()==TimelineSelectionRow::None,"only the DLL owns the captured gesture");
        MmsResult outcome=52;
        if(old)Require(probe.draftResult(old,&outcome)==MMS_E_STALE&&outcome==52,"a later draft retires the previous result");
        Require(probe.draftResult(id,&outcome)==MMS_E_BUSY&&outcome==52,"press has no terminal result");
        unchanged();
    };
    const auto move=[&](const auto& step,unsigned count){
        const auto& point=step.first;
        f.Send(WM_MOUSEMOVE,point.x,point.y,MK_LBUTTON);
        const auto trace=probe.Trace(count);
        f.CheckPoint(trace.events[count-1],region,MMS_UI_POINTER_MOVE,point.x,point.y);
        MmsUiGeometryPointV1 effective{};
        Require(probe.draftRead(id,&effective)==MMS_OK&&same(effective,step.second)&&redCross(effective),
                "effective value and native canvas follow the DLL's snapped preview");
        Require(!app.MessageSeen()&&GetCapture()==f.window,"a plugin preview keeps capture without arming scene evaluation");
        unchanged();
    };
    const auto release=[&](){
        f.Send(WM_LBUTTONUP,last.first.x,last.first.y);
        Settle(app);
    };
    const auto terminal=[&](MmsResult expected){
        MmsResult outcome=53;
        const auto rc=probe.draftResult(id,&outcome);
        if(rc!=MMS_OK||outcome!=expected)std::printf("Draft result: rc=%d outcome=%d expected=%d\n",rc,outcome,expected);
        Require(rc==MMS_OK&&outcome==expected&&!GetCapture()&&!plugins::UiPointerActive(&app),
                "the DLL observes the final outcome after capture retires");
        MmsUiGeometryPointV1 retired{22,34};
        Require(probe.draftRead(id,&retired)==MMS_E_STALE&&retired.x==22&&retired.y==34,
                "a retired draft cannot read or revive its preview");
    };
    begin(DraftPlan::Submit);
    Require(probe.draftGuards(region)==MMS_OK,"off-callback or worker writes cannot take over the live draft");
    Require(history->CheckNativeEdit()==MMS_E_BUSY,"a captured draft locks conflicting history edits");
    uint32_t count=0;
    constexpr unsigned samples=1024;
    Require(probe.inputMeasure(1,&count)==MMS_OK,"begin continuous plugin curve preview");
    const auto t0=std::chrono::steady_clock::now();
    for(unsigned i=0;i<samples;++i){
        const auto& point=(i&1)?second.first:first.first;
        f.Send(WM_MOUSEMOVE,point.x,point.y,MK_LBUTTON);
    }
    const auto us=std::chrono::duration<double,std::micro>(std::chrono::steady_clock::now()-t0).count();
    Require(probe.inputMeasure(0,&count)==MMS_OK&&count==samples,"the DLL processed every preview move");
    MmsUiGeometryPointV1 measured{};
    Require(probe.draftRead(id,&measured)==MMS_OK&&same(measured,second.second)&&redCross(measured),
            "the final captured preview survives a sustained series of updates");
    unchanged();
    std::printf("Curve DLL %s: %u snapped previews, %.2f us/move\n",rate?"Rate":"Value",samples,us/samples);
    move(first,2);
    SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);
    release();
    const auto escaped=probe.Trace(3);
    Require(escaped.events[2].kind==MMS_UI_POINTER_CANCEL&&escaped.events[2].cancelReason==MMS_UI_CANCEL_ESCAPE,
            "Escape cancels the plugin draft exactly once before a late release");
    terminal(MMS_E_CANCELLED);
    unchanged();
    Require(history->CheckNativeEdit()==MMS_OK,"cancellation releases the business edit gate");
    Require(!redCross(first.second)&&redCross(originalGrip),"cancellation repaints the original handle");
    begin(DraftPlan::Submit);
    move(first,2);
    bool interrupted=false;
    Require(SetWindowSubclass(f.window,CancelCurveOnRelease,1,reinterpret_cast<DWORD_PTR>(&interrupted))!=FALSE,
            "simulate a host cancellation inside capture release");
    release();
    RemoveWindowSubclass(f.window,CancelCurveOnRelease,1);
    Require(interrupted&&probe.Trace(4).events[3].cancelReason==MMS_UI_CANCEL_HOST,
            "cancellation during synchronous release overrides the queued UP commit");
    terminal(MMS_E_CANCELLED);
    unchanged();
    begin(DraftPlan::Submit);
    move(first,2);
    channel(1);channel(0);
    release();
    const auto stale=probe.Trace(3);
    Require(stale.events[2].kind==MMS_UI_POINTER_CANCEL&&stale.events[2].cancelReason==MMS_UI_CANCEL_STALE,
            "switching away and back cannot transfer the draft to another curve");
    terminal(MMS_E_CANCELLED);
    unchanged();
    for(const auto plan:{DraftPlan::Cancel,DraftPlan::Omit,DraftPlan::MissingFinal,
                         DraftPlan::FailAfterSubmit,DraftPlan::Unchanged}){
        begin(plan);
        move(first,2);
        release();
        const bool cancel=plan==DraftPlan::Cancel||plan==DraftPlan::FailAfterSubmit;
        const auto trace=probe.Trace(cancel?4:3);
        f.CheckPoint(trace.events[2],region,MMS_UI_POINTER_UP,last.first.x,last.first.y);
        if(cancel)Require(trace.events[3].kind==MMS_UI_POINTER_CANCEL&&trace.events[3].cancelReason==
                          (plan==DraftPlan::Cancel?MMS_UI_CANCEL_RELEASE:MMS_UI_CANCEL_ERROR),
                          "explicit cancellation and callback failure discard even a queued edit");
        terminal(plan==DraftPlan::Unchanged?MMS_OK:MMS_E_CANCELLED);
        unchanged();
    }
    begin(DraftPlan::Submit);
    move(first,2);
    move(second,3);
    release();
    const auto trace=probe.Trace(4);
    f.CheckPoint(trace.events[3],region,MMS_UI_POINTER_UP,last.first.x,last.first.y);
    terminal(MMS_OK);
    const auto edited=keys();
    const auto stamp=curve_host::CameraAuthoringStamp(app);
    const auto final=ReadCurveView(f,mode);
    Require(same(final.controls[grip-1].value,last.second)&&history->UndoCount()==undo+1&&
            !history->RedoCount()&&history->NextKind(false)==plugins::HistoryKind::GlobalKeys,
            "the DLL commits its snapped release value to a single ordinary history entry");
    if(rate){
        auto expected=baseline;
        expected[1][0]=uint8_t(last.second.x);
        expected[1][6]=uint8_t(last.second.y);
        Require(edited==expected,"the DLL Rate edit changes only the outgoing X handle on the selected key");
    }else{
        std::vector<curve_editor::Channel> channels;
        std::wstring error;
        Require(curve_host::Read(app,curve_host::Kind::Camera,0,channels,error)&&!channels.empty()&&
                channels.front().track.keys.size()==2,"read the committed Value curve independently");
        const auto& track=channels.front().track.keys;
        const auto dt=(track.back().frame-track.front().frame)*track.back().inWeight;
        Require(same({track.back().frame-dt,track.back().value-dt*track.back().inSlope},last.second),
                "the DLL Value edit reaches the authored incoming key, including its fractional frame");
    }
    command(400);
    Require(keys()==baseline&&curve_host::CameraAuthoringStamp(app)[1]==author[1]&&
            same(ReadCurveView(f,mode).controls[grip-1].value,originalGrip)&&
            history->UndoCount()==undo&&history->RedoCount()==1,"one undo restores raw and authored handles");
    command(401);
    Require(keys()==edited&&curve_host::CameraAuthoringStamp(app)[1]==stamp[1]&&
            same(ReadCurveView(f,mode).controls[grip-1].value,last.second)&&
            history->UndoCount()==undo+1&&!history->RedoCount(),"one redo restores the plugin's committed edit");
    Require(probe.draftPlan(DraftPlan::Off)==MMS_OK,"disable the probe's draft behavior");
    CheckCurveParameterCommand(app,probe,[&]{return ReadCurveView(f,mode);},[&]{return keys()[1];},command);
    Require(keys()==edited&&curve_host::CameraAuthoringStamp(app)[1]==stamp[1],
            "restore the camera author and both native keys after parameter editing");
    std::printf("Curve DLL %s PASS: preview, cancel, stale, omitted/failed commit, no-op, final (%.3f,%.3f), one undo/redo\n",
                rate?"Rate":"Value",last.second.x,last.second.y);
}

#include "ui_timeline_move_checks.inc"
#include "ui_panel_timeline_checks.inc"
#include "ui_display_viewport_checks.inc"
#include "ui_display_draft_checks.inc"
#include "ui_workspace_canvas_checks.inc"

void CheckCameraCurveRouting(MMDApp& app,const fs::path& directory,bool fallback){
    stage="curve-setup";
    const HWND main=app.MainWindow();
    realShow(main,SW_SHOWNOACTIVATE);Settle(app);
    const Probe probe;
    const auto combo=GetDlgItem(main,panel::kInterpCurveCombo);
    const auto channel=[&](unsigned index){
        Require(combo&&SendMessageW(combo,CB_SETCURSEL,index,0)==index,"select the native camera channel");
        SendMessageW(main,WM_COMMAND,MAKEWPARAM(panel::kInterpCurveCombo,CBN_SELCHANGE),reinterpret_cast<LPARAM>(combo));
        Settle(app);
    };
    const auto command=[&](unsigned id){SendMessageW(main,WM_COMMAND,id,0);Settle(app);};
    const auto mode=[&](bool value){
        command(value?curve_host::kMainValueInterpolationCommand:curve_host::kMainRateInterpolationCommand);
    };
    const auto acquire=[&](){
        Snapshot snapshot(probe);
        MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
        const auto& entry=Entry(snapshot.value,geometryIds[1]);
        Require(probe.geometryAcquire(&entry.target,0,&g)==MMS_OK,"acquire the interpolation plot");
        return g;
    };
    const auto unavailable=[&](){
        const auto g=acquire();
        MmsUiCurveViewV1 empty{H<MmsUiCurveViewV1>()};
        empty.channel=101;
        const auto before=empty;
        Require(probe.curveRead(&g.target,g.geometryRevision,&empty)==MMS_E_NOT_READY&&
                !std::memcmp(&empty,&before,sizeof(empty)),"no curve data fabricated from an unavailable plot");
        const PointerFixture f{main,probe,g};
        f.Reject(f.Region(g),MMS_E_NOT_READY);
        Require(probe.geometryRelease(g.handle)==MMS_OK,"release unavailable curve component");
    };
    channel(0);
    mode(true);unavailable();
    mode(false);
    ImportCameraReference(app,directory);
    {
        auto* keys=app.CameraKeys();
        auto& tail=keys[keys[0].next];
        CheckCurveSettings(app,probe,keys[0],tail,tail.selected,UINT32_MAX);
    }
    CheckPluginTimelineMove(app);
    Require(!probe.displayPanel(2),"mount the DLL curve editor before acquiring the native camera geometry");
    Settle(app);
    const auto g=acquire();
    const PointerFixture f{main,probe,g};
    const auto history=plugins::NativeHistory(&app);
    Require(history&&!plugins::BoundNativePoseHistory(&app),"test camera editing against ordinary shared history");
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    const auto scene=app.SceneRevision();
    const auto unchanged=[&]{
        Require(history->UndoCount()==undo&&history->RedoCount()==redo&&app.SceneRevision()==scene,
                "mapping, routing and cancellation leave the scene and history unchanged");
    };
    const auto stale=[&](const MmsUiCurveViewV1& old){
        MmsUiCurveHitV1 hit{H<MmsUiCurveHitV1>(),98};
        const auto previous=hit;
        MmsUiGeometryPointV1 p{34,56};
        Require(probe.curveHit(&old,&old.controls[0].localDip,&hit)==MMS_E_STALE&&
                !std::memcmp(&hit,&previous,sizeof(hit))&&
                probe.curveLocate(&old,&old.controls[0].value,&p)==MMS_E_STALE&&p.x==34&&p.y==56,
                "a stale curve cannot resolve points or change caller outputs");
    };
    const auto measure=[&](const MmsUiCurveViewV1& view){
        MmsUiCurveHitV1 hit{H<MmsUiCurveHitV1>()};
        constexpr unsigned calls=16384;
        const auto begin=std::chrono::steady_clock::now();
        for(unsigned i=0;i<calls;++i)
            if(probe.curveHit(&view,&view.controls[i%2].localDip,&hit)!=MMS_OK||hit.handle!=1+i%2)
                throw std::runtime_error("curve timing sample missed a handle");
        const auto nanos=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-begin).count();
        std::printf("Curve: mode=%u %u DLL hits, %.1f ns/call\n",view.mode,calls,nanos/calls);
    };
    stage="curve-rate-reference";
    // Observed bitmap positions, independent of the MMS conversion code.
    const POINT stock[6][2]={{{13,71},{84,18}},{{27,113},{71,27}},{{25,51},{88,8}},
                             {{14,92},{97,11}},{{33,81},{83,27}},{{9,120},{88,11}}};
    const Probe observer(fallback?L"ui_catalog_probe.dll":L"ui_canvas_reader.dll");
    const auto checkPointer=[&]{
        MmsUiPointerStateV1 sample{H<MmsUiPointerStateV1>()};
        const auto expected=MmsUiPointerStateV1{sample.h,app.MouseX(),app.MouseY(),
                                               app.PreviousMouseX(),app.PreviousMouseY()};
        Require(observer.pointerState(&sample)==MMS_OK&&!std::memcmp(&sample,&expected,sizeof(sample)),
                "the reader DLL sees both retained editor pairs without an input registration");
    };
    MmsUiRateBytesV1 copied[6]{};
    MmsUiCurveViewV1 first{};
    for(unsigned lane=0;lane<6;++lane){
        channel(lane);
        const auto view=ReadCurveView(f,MMS_UI_CURVE_RATE);
        if(!lane)first=view;
        Require(view.selectedCount==1&&view.channel==lane&&view.axis==UINT32_MAX,"rate channel tracks the native selector");
        CheckCurveHandles(app,f,view,stock[lane]);
        copied[lane]={uint8_t(stock[lane][0].x),uint8_t(127-stock[lane][0].y),
                      uint8_t(stock[lane][1].x),uint8_t(127-stock[lane][1].y)};
        const auto state=ReadRateState(observer,MMS_UI_CURVE_NONE);
        Require(!std::memcmp(&state.controls,&copied[lane],sizeof(state.controls)),
                "the independent rate reader uses upward Y for all six stock camera lanes");
        for(unsigned i=0;i<2;++i){
            const auto& c=view.controls[i];
            Require(c.value.x==stock[lane][i].x&&c.value.y==127-stock[lane][i].y,
                    "rate handle data reproduces the original camera lane");
        }
        std::printf("Curve reference: channel=%u bitmap=(%.0f,%.0f,%.0f,%.0f)\n",lane,
                    view.controls[0].value.x,127-view.controls[0].value.y,
                    view.controls[1].value.x,127-view.controls[1].value.y);
    }
    channel(6);unavailable();
    stage="curve-rate-clipboard";
    command(panel::kCurveCopyButton);
    const auto mixed=ReadRateState(observer,MMS_UI_CURVE_NONE,false);
    Require((mixed.flags&MMS_UI_RATE_HAS_COPY)&&!std::memcmp(mixed.clipboard,copied,sizeof(copied))&&
            !std::memcmp(&mixed.controls,&copied[5],sizeof(mixed.controls)),
            "copy all six channels in control order and retain the last uniform plot independently");
    channel(0);
    const auto selected=ExpectTimelineKeys(app,probe,{CameraSelection(33)});
    ChooseTimelineKeys(app,probe,selected,MMS_SELECTION_CLEAR,{});
    Settle(app);
    const auto empty=ExpectTimelineKeys(app,probe,{});
    const auto retained=ReadRateState(observer,MMS_UI_CURVE_NONE,false);
    Require(retained.flags==MMS_UI_RATE_HAS_COPY&&!std::memcmp(retained.clipboard,copied,sizeof(copied))&&
            !std::memcmp(&retained.controls,&copied[0],sizeof(retained.controls)),
            "clearing the selection preserves both the rate clipboard and the most recent X controls");
    ChooseTimelineKeys(app,probe,empty,MMS_SELECTION_REPLACE,{CameraSelection(33)});
    Settle(app);
    channel(6);unavailable();
    unchanged();
    stage="curve-rate-reference";
    // A mode command from a subclass must reach the public catalog without
    // the fixture forcing a refresh through any internal plugin function.
    SendMessageW(main,WM_COMMAND,curve_host::kMainValueInterpolationCommand,0);
    PumpOwn();
    const auto valueRegion=f.Add(f.Region(g));
    Require(ReadCurveView(f,MMS_UI_CURVE_VALUE).channel==6&&probe.inputRemove(valueRegion)==MMS_OK,
            "mixed Rate to Value enables public input after the normal message pump");
    mode(false);
    channel(0);
    const auto rate=ReadCurveView(f,MMS_UI_CURVE_RATE);
    Require(first.curveRevision!=rate.curveRevision,"return to X does not revive its old selection");
    stale(first);
    measure(rate);
    const auto region=f.Add(f.Region(g));
    Require(probe.curveWorker(&rate,region)==MMS_OK,"curve geometry, rate state and settings reject worker threads atomically");
    {
        const auto p=CurvePixel(f,rate.controls[1].localDip);
        Require(!probe.curveRegion(region,MMS_UI_CURVE_SECOND),"observe the second native handle");
        probe.Plan(0,true);
        f.Send(WM_LBUTTONDOWN,p.x,p.y,MK_LBUTTON);
        f.CheckPoint(probe.Trace(1).events[0],region,MMS_UI_POINTER_DOWN,p.x,p.y);
        Require(GetCapture()==main&&SameRateControls(ReadRateState(observer,MMS_UI_CURVE_SECOND).controls,rate),
                "native capture on the incoming grip is visible to a read-only DLL");
        checkPointer();
        f.Send(WM_LBUTTONUP,p.x,p.y);
        Settle(app);
        Require(!GetCapture()&&SameRateControls(ReadRateState(observer,MMS_UI_CURVE_NONE).controls,rate),
                "release clears the incoming grip without changing the controls");
        checkPointer();
        constexpr unsigned reads=16384;
        const auto before=std::chrono::steady_clock::now();
        for(unsigned i=0;i<reads;++i)checkPointer();
        const auto elapsed=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-before).count();
        std::printf("Curve DLL pointer state PASS: %u reads, %.1f ns/read including comparison\n",reads,elapsed/reads);
        unchanged();
    }
    const auto start=[&](const MmsUiCurveViewV1& view,bool claim,UINT message=WM_LBUTTONDOWN){
        const auto p=CurvePixel(f,view.controls[0].localDip);
        Require(probe.curveRegion(region,MMS_UI_CURVE_FIRST)==MMS_OK,"check the grip and bind in the DLL callback");
        probe.Plan(claim?region:0,true);
        f.Send(message,p.x,p.y,MK_LBUTTON);
        const auto trace=probe.Trace(1);
        f.CheckPoint(trace.events[0],region,MMS_UI_POINTER_DOWN,p.x,p.y);
        Require(trace.capture==MMS_OK&&GetCapture()==main&&plugins::UiPointerActive(&app)==claim&&
                bool(trace.events[0].modifiers&MMS_UI_POINTER_DOUBLE)==(message==WM_LBUTTONDBLCLK),
                "a single real press chooses exactly one pointer owner");
        Require(app.PendingTimelineSelectionRow()==(!claim&&view.mode==MMS_UI_CURVE_RATE?
                TimelineSelectionRow::Bone:TimelineSelectionRow::None),"only native rate input arms the legacy grip");
        checkPointer();
        if(view.mode==MMS_UI_CURVE_RATE)
            Require(SameRateControls(ReadRateState(observer,claim?MMS_UI_CURVE_NONE:MMS_UI_CURVE_FIRST).controls,view),
                    "a captured plugin region cannot impersonate the native outgoing grip");
        return p;
    };
    const auto guard=[&](const MmsUiCurveViewV1& view,const auto& change){
        const auto p=start(view,true);
        change();
        f.Send(WM_MOUSEMOVE,p.x+1,p.y+1,MK_LBUTTON);
        const auto trace=probe.Trace(2);
        Require(trace.events[1].kind==MMS_UI_POINTER_CANCEL&&trace.events[1].cancelReason==MMS_UI_CANCEL_STALE&&
                !GetCapture()&&!plugins::UiPointerActive(&app),"changing the curve cancels its gesture once");
        f.Send(WM_LBUTTONUP,p.x+1,p.y+1);
        probe.Trace(2);
        stale(view);unchanged();
    };
    MmsUiCurveSettingsV1 beforeCapture{H<MmsUiCurveSettingsV1>()};
    Require(probe.curveSettings(&beforeCapture)==MMS_OK,"snapshot settings before pressing a native grip");
    const auto nativeRate=start(rate,false);
    const MmsUiCurveOptionsV1 otherLane{MMS_UI_CURVE_RATE,MMS_UI_CURVE_CHANNEL_Y,MMS_UI_CURVE_AXIS_AUTO,0};
    Require(probe.settingsCommand(&beforeCapture,&otherLane,DraftPlan::Submit)==MMS_E_BUSY&&GetCapture()==main,
            "an independent settings command cannot interrupt the native Rate capture");
    // A catalog refresh while the native handle owns capture must not
    // disable the region forever if the release leaves both grips unchanged.
    plugins::Refresh(&app);
    f.Send(WM_LBUTTONUP,nativeRate.x,nativeRate.y);
    PumpOwn();
    probe.Trace(1);
    Require(!GetCapture()&&app.PendingTimelineSelectionRow()==TimelineSelectionRow::None,"native Rate releases its handle");
    Require(ReadCurveView(f,MMS_UI_CURVE_RATE).curveRevision==rate.curveRevision,
            "same-position release preserves the mapping and restores eligibility");
    const auto interruptNative=[&](const MmsUiCurveViewV1& view,const auto& change){
        const auto down=start(view,false);
        MouseInteractionBegin(&app);
        Require(!app.ViewportInputActive()&&!app.LeftMouseButtonState()&&GetCapture()==main,
                "physical frame polling does not arm a viewport tool during curve capture");
        change();
        Require(!GetCapture()&&app.PendingTimelineSelectionRow()==TimelineSelectionRow::None,
                "a native gesture cannot cross a channel or representation change");
        f.Send(WM_MOUSEMOVE,down.x+2,down.y+3,MK_LBUTTON);
        f.Send(WM_LBUTTONUP,down.x+2,down.y+3);
        probe.Trace(1);
        unchanged();
    };
    interruptNative(rate,[&]{channel(1);channel(0);});
    stale(rate);
    interruptNative(ReadCurveView(f,MMS_UI_CURVE_RATE),[&]{mode(true);});
    interruptNative(ReadCurveView(f,MMS_UI_CURVE_VALUE),[&]{channel(1);channel(0);});
    mode(false);
    guard(ReadCurveView(f,MMS_UI_CURVE_RATE),[&]{channel(1);});
    channel(0);
    guard(ReadCurveView(f,MMS_UI_CURVE_RATE),[&]{mode(true);});
    stage="curve-value-reference";
    const auto value=ReadCurveView(f,MMS_UI_CURVE_VALUE);
    Require(value.channel==0&&value.axis==0&&value.xMin==0&&value.xMax==33&&
            !(value.flags&(MMS_UI_CURVE_LINEAR|MMS_UI_CURVE_STEP|MMS_UI_CURVE_PREVIEW)),
            "Value identifies the actual X interval and curve type");
    const double low=app.CameraKeys()[0].eye[0],span=12.125-low;
    Require(span>0&&std::abs(value.yMin-(low-.14*span))<1e-7&&std::abs(value.yMax-(12.125+.14*span))<1e-7,
            "Value publishes the padded range of the selected segment");
    POINT design[2]{};
    for(unsigned i=0;i<2;++i){
        const double t=stock[0][i].x/127.0,u=(127-stock[0][i].y)/127.0;
        Require(std::abs(value.controls[i].value.x-33*t)<1e-7&&
                std::abs(value.controls[i].value.y-(low+span*u))<1e-7,
                "Value publishes precise fractional frames and absolute authored values");
        design[i]={LONG(std::lround(8+111*t)),LONG(std::lround(116-95*(u+.14)/1.28))};
    }
    CheckCurveHandles(app,f,value,design);
    measure(value);
    // An intercepted drag never enters the native editor, even on double-click.
    Require(probe.paintPreviewRegion(region,kOpaque|kPreview)==MMS_OK,"arm Value overlay");
    const auto p=start(value,true,WM_LBUTTONDBLCLK);
    f.Send(WM_MOUSEMOVE,p.x+10,p.y+3,MK_LBUTTON);
    f.ExpectPixel(p.x+10,p.y+3,kPreview);
    f.Send(WM_LBUTTONUP,p.x+11,p.y+3);
    const auto trace=probe.Trace(3);
    f.CheckPoint(trace.events[1],region,MMS_UI_POINTER_MOVE,p.x+10,p.y+3);
    f.CheckPoint(trace.events[2],region,MMS_UI_POINTER_UP,p.x+11,p.y+3);
    Require(!GetCapture()&&probe.paintPreviewRegion(0,0)==MMS_OK&&
            ReadCurveView(f,MMS_UI_CURVE_VALUE).curveRevision==value.curveRevision,"interception cannot change the authored curve");
    unchanged();
    guard(value,[&]{mode(false);});
    mode(true);stale(value);
    const auto restored=ReadCurveView(f,MMS_UI_CURVE_VALUE);
    CheckNativeValueGesture(app,f,restored,start,unchanged);
    mode(false);
    CheckNativeRateGesture(app,f,start,channel,command);
    std::puts("Curve DLL rate state PASS: six copied lanes, mixed and empty selection, both grips, preview, cancellation, undo/redo");
    if(fallback)CheckWorkspaceFallback(app,f,region);
    else CheckWorkspaceCanvas(app,f,region,command,channel);
    CheckPluginCurveGesture(app,f,region,MMS_UI_CURVE_RATE,command,channel);
    mode(true);
    CheckPluginCurveGesture(app,f,region,MMS_UI_CURVE_VALUE,command,channel);
    mode(false);
    Require(probe.curveRegion(0,0)==MMS_OK&&probe.inputRemove(region)==MMS_OK&&
            probe.geometryRelease(g.handle)==MMS_OK,"retire the DLL's curve region and lease");
    Require(!probe.displayPanel(0),"retire the camera panel before resizing");
    Settle(app);
}

#include "ui_curve_model_checks.inc"

void CheckNarrowTimeline(MMDApp& app){
    stage="timeline-client-clip";
    const auto main=app.MainWindow();
    realShow(main,SW_SHOWNOACTIVATE);Settle(app);
    RECT outer{},client{};
    Require(GetWindowRect(main,&outer)&&GetClientRect(main,&client),"capture the original fixture width");
    const auto resize=[&](int width){
        Require(SetWindowPos(main,nullptr,0,0,width,outer.bottom-outer.top,
                            SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)!=FALSE,"resize only the private fixture window");
        HandleWindowSize(&app);Settle(app);
        Require(GetClientRect(main,&client)!=FALSE,"read resized width");
    };
    const int width=outer.right-outer.left;
    resize(width-client.right+200);
    Probe probe;
    Snapshot snapshot(probe);
    const auto& entry=Entry(snapshot.value,geometryIds[0]);
    MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
    Require(probe.geometryAcquire(&entry.target,0,&g)==MMS_OK,"narrow layout keeps a partial grid");
    MmsUiTimelineViewV1 view{H<MmsUiTimelineViewV1>()};
    const double limit=(client.right-g.originPx.x)/(g.targetDpi/96.0);
    Require(limit>0&&limit<g.widthDip&&probe.timelineRead(&g.target,g.geometryRevision,&view)==MMS_OK,
            "timeline exceeds the narrow client without changing its local origin");
    const MmsUiGeometryPointV1 last{std::nextafter(limit,0.0),0},outside{limit,0};
    MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
    Require(probe.timelineHit(&view,&last,&cell)==MMS_OK&&cell.right==limit&&cell.column+1==view.columnCount,
            "clip the final cell at the client edge");
    const auto saved=cell;
    Require(probe.timelineHit(&view,&outside,&cell)==MMS_E_NOT_FOUND&&
            probe.timelineLocate(&view,saved.frame+1,0,&cell)==MMS_E_NOT_FOUND&&!std::memcmp(&cell,&saved,sizeof(cell)),
            "a captured point outside the narrow client cannot hit a hidden column");
    resize(width);
    Require(probe.timelineHit(&view,&last,&cell)==MMS_E_STALE&&probe.geometryRelease(g.handle)==MMS_OK,
            "restoring the window retires the clipped mapping");
    std::printf("Timeline: narrow client clip %.1f of %.1f DIP, %u columns\n",limit,g.widthDip,view.columnCount);
}
void CheckGlobalRows(MMDApp& app,const Probe& probe){
    stage="timeline-global-rows";
    RowNotifications events{probe};
    events.Start();
    auto previous=ReadRowSelection(probe).view;
    Snapshot snapshot(probe);
    const auto& entry=Entry(snapshot.value,"mms.catalog.main.hotspot.timeline.tracks");
    MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
    MmsUiTimelineViewV1 names{H<MmsUiTimelineViewV1>()};
    Require(probe.geometryAcquire(&entry.target,0,&g)==MMS_OK&&
            probe.timelineRead(&g.target,g.geometryRevision,&names)==MMS_OK&&
            names.part==MMS_UI_TIMELINE_TRACKS&&names.modelSlot==UINT32_MAX&&names.rowCount>=4,
            "acquire the actual global track names through the DLL");
    const PointerFixture f{app.MainWindow(),probe,g};
    SelectedTimelineKeys keys;
    const auto before=ReadTimelineSelection(app,probe,&keys);
    const auto history=plugins::NativeHistory(&app);
    const auto undo=history->UndoCount(),redo=history->RedoCount();
    auto click=[&](unsigned row,WPARAM modifiers,unsigned expected){
        MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
        Require(probe.timelineLocate(&names,0,row,&cell)==MMS_OK&&cell.kind==row,
                "resolve a track name by its public identity");
        const int x=int(std::lround((cell.left+cell.right)*g.targetDpi/192.0));
        const int y=int(std::lround((cell.top+cell.bottom)*g.targetDpi/192.0));
        const auto ctrl=app.CtrlModifierState(),shift=app.ShiftModifierState();
        f.Send(WM_LBUTTONDOWN,x,y,MK_LBUTTON|modifiers);
        f.Send(WM_LBUTTONUP,x,y,modifiers);
        app.CtrlModifierState()=ctrl;
        app.ShiftModifierState()=shift;
        MmsTimelineViewV1 view{H<MmsTimelineViewV1>()};
        const auto result=probe.timelineSparse(&view,nullptr,0);
        if(result||view.globalRowMask!=expected)
            std::printf("Global row %u modifiers=%u rc=%d mask=%u expected=%u\n",row,unsigned(modifiers),result,
                        view.globalRowMask,expected);
        Require(result==MMS_OK&&view.globalRowMask==expected&&view.modelSlot==UINT32_MAX,
                "the metadata-only DLL read follows single, toggle and range selection immediately");
        const auto namesNow=ReadRowSelection(probe).view;
        Require(namesNow.globalRowMask==expected&&namesNow.modelSlot==UINT32_MAX&&!namesNow.accessoryCount&&
                namesNow.anchor.kind==((modifiers&MK_SHIFT)?previous.anchor.kind:row),
                "ordinary track clicks update the plugin's mask and range anchor");
        if(namesNow.selectionRevision!=previous.selectionRevision)events.Changed();
        else events.Silent();
        previous=namesNow;
        const auto after=ReadTimelineSelection(app,probe);
        Require(after.selectionRevision==before.selectionRevision&&after.sceneRevision==before.sceneRevision&&
                history->UndoCount()==undo&&history->RedoCount()==redo,
                "track name selection is independent of scene history and key selection");
    };
    for(unsigned row=0;row<4;++row)click(row,0,1u<<row);
    click(1,MK_SHIFT,14);
    click(0,0,1);
    click(0,MK_CONTROL,0);
    // Gray code visits every combination with one native toggle per step.
    for(unsigned i=1;i<=MMS_TIMELINE_GLOBAL_ROW_MASK;++i){
        unsigned row=0;
        while(!(i&(1u<<row)))++row;
        click(row,MK_CONTROL,i^(i>>1));
    }
    click(0,0,1);
    ExpectTimelineKeys(app,probe,keys);
    events.Stop();
    MmsTimelineViewV1 view{H<MmsTimelineViewV1>()};
    constexpr unsigned samples=16384;
    const auto start=std::chrono::steady_clock::now();
    for(unsigned i=0;i<samples;++i)
        Require(probe.timelineSparse(&view,nullptr,0)==MMS_OK&&view.globalRowMask==1,"stable row mask");
    const auto elapsed=std::chrono::duration<double,std::nano>(std::chrono::steady_clock::now()-start).count();
    Require(probe.geometryRelease(g.handle)==MMS_OK,"release the track-name geometry");
    std::printf("Timeline DLL global rows PASS: 16 masks, Shift range, %.1f ns/metadata read\n",elapsed/samples);
}
void CheckAccessoryRows(MMDApp& app,const fs::path& directory){
    stage="timeline-accessory-scroll";
    const auto main=app.MainWindow();
    realShow(main,SW_SHOWNOACTIVATE);
    Probe probe;
    Require(probe.accessoryRow(0)==MMS_E_NOT_READY,"the empty accessory combo has no current row");
    CheckGlobalRows(app,probe);
    CheckGroupAccess(probe,CurveAccess::Full);
    CheckTimelineScrollAccess(app,probe,CurveAccess::Full);
    stage="timeline-accessory-scroll";
    for(unsigned slot=0;slot<2;++slot){
        const auto file=directory/(slot?L"timeline-b.x":L"timeline-a.x");
        Require(!fs::exists(file),"generate accessories only inside the new fixture directory");
        std::ofstream mesh(file);
        mesh<<"xof 0303txt 0032\nMesh tri {3;-5;5;0;,0;15;0;,5;5;0;;1;3;0,1,2;;"
              "MeshMaterialList {1;1;0;;Material {0.8;0.3;0.1;1.0;;1.0;0;0;0;;0;0;0;;}}}";
        mesh.close();
        Require(bool(mesh),"finish the test accessory mesh");
        // Use the editor transaction so the numeric inputs are bound and
        // enabled just as they are after an interactive import.
        accessory_import::LoadFromEditor(file.c_str());
        Settle(app);
        Require(app.AccessorySlot(slot)&&app.AccessoryKeys(slot),"load an accessory with native timeline keys");
    }
    Settle(app);
    PostLanguageSweep(&app);
    const auto combo=GetDlgItem(main,panel::kAccessoryCombo);
    for(unsigned row:{0u,1u}){
        Require(SendMessageW(combo,CB_SETCURSEL,row,0)==row,"choose a real accessory row");
        SendMessageW(main,WM_COMMAND,MAKEWPARAM(panel::kAccessoryCombo,CBN_SELCHANGE),reinterpret_cast<LPARAM>(combo));
        Require(app.SelectedAccessorySlot()==row&&probe.accessoryRow(row)==MMS_OK,
                "the catalog accessory binding reads the selected combo row");
        MmsTimelineViewV1 marks{H<MmsTimelineViewV1>()};
        Require(probe.timelineSparse(&marks,nullptr,0)==MMS_OK&&!marks.globalRowMask,
                "choosing an accessory clears the four global marks");
    }
    const auto owners=CheckJointRows(app,probe);
    CheckTimelineScrollCommands(app);
    stage="timeline-accessory-scroll";
    Snapshot snapshot(probe);
    const auto& entry=Entry(snapshot.value,geometryIds[0]);
    MmsUiGeometrySnapshotV1 g{H<MmsUiGeometrySnapshotV1>()};
    const auto scroll=GetDlgItem(main,panel::kTimelineVScroll);
    Require(scroll&&probe.geometryAcquire(&entry.target,0,&g)==MMS_OK,"the accessory list has a live grid and scrollbar");
    CheckAccessoryMarqueeMove(app,{main,probe,g},scroll);
    stage="timeline-accessory-scroll";
    const auto check=[&](int position){
        MmsUiTimelineViewV1 view{H<MmsUiTimelineViewV1>()};
        MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
        Require(probe.timelineRead(&g.target,g.geometryRevision,&view)==MMS_OK&&view.listScroll==position&&
                view.rowCount>4&&probe.timelineLocate(&view,view.firstFrame,4,&cell)==MMS_OK&&
                cell.kind==MMS_TIMELINE_ACCESSORY&&cell.ownerSlot==uint32_t(position)&&cell.index==UINT32_MAX,
                "row four identifies the visible accessory slot after the four fixed tracks");
        uint32_t keyFlags=0;
        Require(probe.timelineKey(&view,0,4,&keyFlags)==MMS_OK&&(keyFlags&MMS_UI_TIMELINE_KEY_FIXED),
                "a scrolled accessory row resolves its own fixed key");
        const MmsUiGeometryPointV1 local{(cell.left+cell.right)/2,(cell.top+cell.bottom)/2};
        MmsUiTimelineCellV1 hit{H<MmsUiTimelineCellV1>()};
        Require(probe.timelineHit(&view,&local,&hit)==MMS_OK&&!std::memcmp(&cell,&hit,sizeof(hit)),
                "the accessory slot and bounds agree for hit and locate");
        return view;
    };
    const auto start=check(0);
    ChooseRows(app,probe,ReadRowSelection(probe).view,MMS_SELECTION_REPLACE,{{owners[0],MMS_TIMELINE_ACCESSORY}});
    const auto previousRows=ReadRowSelection(probe).view;
    PostLanguageSweep(&app);
    Require(check(0).rowsRevision==start.rowsRevision,"repainting the same rows preserves their revision");
    SendMessageW(main,WM_VSCROLL,SB_LINEDOWN,reinterpret_cast<LPARAM>(scroll));
    const auto moved=check(1);
    Require(moved.rowsRevision!=start.rowsRevision&&moved.scrollRevision==start.scrollRevision,
            "vertical scroll changes only the row mapping");
    CheckScrolledRows(app,probe,previousRows,owners);
    SelectedTimelineKeys oldKeys;
    const auto oldSelection=ReadTimelineSelection(app,probe,&oldKeys);
    const MmsSelectionKeyV1 hidden{MMS_TIMELINE_ACCESSORY,0,UINT32_MAX,0,0};
    ChooseTimelineKeys(app,probe,oldSelection,MMS_SELECTION_REPLACE,{hidden});
    const auto offscreen=ExpectTimelineKeys(app,probe,{hidden});
    Require(app.AccessoryKeys(0)[0].selected&&!app.AccessoryKeys(1)[0].selected,
            "selecting a hidden accessory by slot does not affect the newly visible row");
    SendMessageW(main,WM_VSCROLL,SB_LINEUP,reinterpret_cast<LPARAM>(scroll));
    const auto restored=check(0);
    Require(ExpectTimelineKeys(app,probe,{hidden}).selectionRevision==offscreen.selectionRevision,
            "the same accessory remains selected when scrolled into view");
    ChooseTimelineKeys(app,probe,offscreen,oldKeys.empty()?MMS_SELECTION_CLEAR:MMS_SELECTION_REPLACE,oldKeys);
    const auto restoredSelection=ExpectTimelineKeys(app,probe,oldKeys);
    std::puts("Timeline DLL selection accessory PASS: hidden owner, scroll and restore");
    MmsUiTimelineCellV1 stale{H<MmsUiTimelineCellV1>()};
    const auto before=stale;
    Require(restored.rowsRevision!=moved.rowsRevision&&restored.rowsRevision!=start.rowsRevision&&
            probe.timelineLocate(&start,start.firstFrame,4,&stale)==MMS_E_STALE&&!std::memcmp(&before,&stale,sizeof(stale)),
            "restoring accessory order cannot revive an obsolete row mapping");
    const auto removal=plugins::SceneObjectIdentity(app.AccessorySlot(0));
    const auto beforeRemoval=ReadRowSelection(probe).view;
    Require(plugins::RemoveAccessoryFromPlugin(app,removal)==MMS_OK&&plugins::NativeObjectUiPending(&app),
            "remove an accessory before the deferred UI publication");
    Require(probe.accessoryRow(1)==MMS_E_BUSY,"pending removal cannot publish an obsolete combo row");
    auto pendingRows=beforeRemoval;
    Require(probe.rowsRead(&pendingRows,nullptr,0)==MMS_E_BUSY&&!std::memcmp(&beforeRemoval,&pendingRows,sizeof(pendingRows)),
            "deferred accessory removal cannot expose an obsolete row selection");
    auto pendingSelection=restoredSelection;
    Require(probe.selectionRead(&pendingSelection,nullptr,0)==MMS_E_BUSY&&
            !std::memcmp(&pendingSelection,&restoredSelection,sizeof(restoredSelection)),
            "selection reads cannot reveal a retired owner before UI publication");
    const auto pending=probe.timelineLocate(&restored,restored.firstFrame,4,&stale);
    if(pending!=MMS_E_BUSY)std::printf("Timeline: pending removal returned %d, kind=%u slot=%u\n",pending,stale.kind,stale.ownerSlot);
    Require(pending==MMS_E_BUSY&&!std::memcmp(&before,&stale,sizeof(stale)),
            "never return a removed slot during deferred list refresh");
    Settle(app);
    Require(!plugins::NativeObjectUiPending(&app)&&
            probe.timelineLocate(&restored,restored.firstFrame,4,&stale)==MMS_E_STALE&&
            !std::memcmp(&before,&stale,sizeof(stale)),"the refreshed accessory list retires the old view");
    Require(app.SelectedAccessorySlot()==1&&SendMessageW(combo,CB_GETCURSEL,0,0)==0&&probe.accessoryRow(0)==MMS_OK,
            "the remaining accessory has slot one and combo row zero");
    CheckRetiredRow(app,probe,beforeRemoval,owners);
    std::puts("Timeline DLL accessory selector PASS: empty, switch, pending removal and renumbering");
    ChooseTimelineKeys(app,probe,restoredSelection,MMS_SELECTION_REPLACE,{hidden},MMS_E_STALE);
    const auto refreshed=ReadTimelineSelection(app,probe);
    Require(refreshed.selectionRevision!=restoredSelection.selectionRevision,
            "an unselected accessory removal also invalidates the old identity set");
    Require(probe.geometryRelease(g.handle)==MMS_OK,"release the grid after accessory scroll");
    std::puts("Timeline: accessory row 4 identified slots 0, 1, 0 across native vertical scrolling");
}
void CaptureAtStop(MMDApp& app){
    stage="input-stop";
    Probe probe;
    Messages messages(app.MainWindow());
    realShow(app.MainWindow(),SW_SHOWNOACTIVATE);Settle(app);
    const auto pair=CurrentGeometry(app,probe,messages);
    const PointerFixture f{app.MainWindow(),probe,pair[0]};
    const auto region=f.Add(f.Region(pair[0]));
    Require(probe.paintPreviewRegion(region,kOpaque|kPreview)==MMS_OK,"enable a transient layer before plugin stop");
    for(const auto& g:pair)Require(probe.geometryRelease(g.handle)==MMS_OK,"release shutdown fixture geometry");
    probe.Plan(region,true,false,false,0,true);
    f.Send(WM_LBUTTONDOWN,7,6,MK_LBUTTON);
    Require(probe.Trace(1).capture==MMS_OK&&GetCapture()==app.MainWindow(),"active input at plugin shutdown");
    f.ExpectPixel(7,6,kPreview);
}
#endif
}

int wmain(int argc,wchar_t** argv){
    std::setvbuf(stdout,nullptr,_IONBF,0);
    // Preserve the one-argument runner. Only the verified child may display
    // its own main window for the visible component geometry checks.
    constexpr size_t prefix=_countof(isolated_test_desktop::childOption)-1;
    const bool safeUi=argc>=3&&!std::wcscmp(argv[argc-1],L"--safe-ui");
    const bool disabled=argc>=3&&!std::wcscmp(argv[argc-1],L"--workspace-disabled");
    const int policyArgs=safeUi||disabled?1:0;
    const bool child=argc-policyArgs==3&&!std::wcsncmp(argv[1],isolated_test_desktop::childOption,prefix);
    if(argc-policyArgs==2||child){
        // Keep the policy option on the private child process command line.
        const auto start=isolated_test_desktop::Start(child?argv[1]+prefix:nullptr,argc,argv);
        if(!start.runHere)return static_cast<int>(start.exitCode);
        --argc;++argv;
    }
    if(!VerifyHostFixtureDesktop(argc-policyArgs,argv)){std::fprintf(stderr,"usage: ui_catalog_host_tests <absolute-ui_catalog_probe.dll> [--test-ui=isolated --test-desktop=NAME] [--safe-ui|--workspace-disabled]\n");return 2;}
#if MMD_ORIGINAL_PROFILE
    std::puts("SKIP actual UI catalog host: original product deliberately closes plugin runtime");return 0;
#else
    SetProcessDPIAware();auto app=std::make_unique<MMDApp>();bool initialized=false,hooks=false;
    try{
        CurveAccess access=CurveAccess::Full;
        wchar_t profile[16]{};
        if(GetEnvironmentVariableW(L"MMS_TEST_CURVE_ACCESS",profile,_countof(profile))){
            if(!std::wcscmp(profile,L"settings"))access=CurveAccess::Settings;
            else if(!std::wcscmp(profile,L"handles"))access=CurveAccess::Handles;
            else if(!std::wcscmp(profile,L"noinput"))access=CurveAccess::NoInput;
            else if(!std::wcscmp(profile,L"nocommand"))access=CurveAccess::NoCommand;
            else throw std::runtime_error("unknown curve access profile");
        }
        wchar_t fixture[24]{};
        const bool modelFixture=GetEnvironmentVariableW(L"MMS_TEST_MEMBER_MODEL",fixture,_countof(fixture))!=0;
        const bool morph21=!std::wcscmp(fixture,L"morph21");
        const bool trackReader=!std::wcscmp(fixture,L"tracks");
        const bool panelTimeline=!std::wcscmp(fixture,L"panel");
        const bool panelAccess=access==CurveAccess::Full&&(!modelFixture||panelTimeline||!std::wcscmp(fixture,L"edits"));
        Require(!policyArgs||(!modelFixture&&access==CurveAccess::Full),"test fallback only with a fully authorized camera plugin");
        const bool canvasReader=!modelFixture&&access==CurveAccess::Full&&!policyArgs;
        const auto directory=PreparePackage(argv[1],access,morph21,trackReader,panelAccess,panelTimeline,!modelFixture,canvasReader);
        if(safeUi)plugins::RequestSafeUi();
        if(disabled)DisableWorkspaceInFixture(directory);
        Require(SetEnvironmentVariableW(L"MMS_UI_METRICS",(directory/L"ui-paint.jsonl").c_str())!=FALSE,
                "enable paint counters in this isolated fixture only");
        Require(MH_Initialize()==MH_OK,"initialize own hidden-host guard hooks");hooks=true;
        Hook(reinterpret_cast<void*>(&ShowWindow),reinterpret_cast<void*>(Hidden),reinterpret_cast<void**>(&realShow));
        Hook(reinterpret_cast<void*>(&SetWindowPos),reinterpret_cast<void*>(HiddenPosition),reinterpret_cast<void**>(&realPosition));
        Hook(reinterpret_cast<void*>(&MessageBoxA),reinterpret_cast<void*>(UnexpectedA));Hook(reinterpret_cast<void*>(&MessageBoxW),reinterpret_cast<void*>(UnexpectedW));
        g_Block=app.get();std::memset(&app->state,0,sizeof(app->state));app->InitDefaults();
        Require(InitMainWindowAndD3D(app.get(),GetModuleHandleW(nullptr),SW_HIDE),"initialize real hidden MMS window, D3D9 and production plugin runtime");initialized=true;
        if(access!=CurveAccess::Full)CheckCurveAccess(*app,access);
        else if(panelTimeline)CheckPanelTimeline(*app,directory);
        else if(modelFixture){
            if(morph21)CheckMorph21(*app,directory);
            else if(trackReader||!std::wcscmp(fixture,L"edits")){
                CheckBoneEdits(*app,directory,trackReader);
                CheckDisplayKeyCommands(*app,trackReader);
                CheckDisplayDrafts(*app,trackReader,directory);
            }
            else {
                CheckMixedModelMembers(*app,directory);
                CheckModelGroupCommands(*app);
                CheckTimelineScrollCommands(*app);
            }
            if(!std::wcscmp(fixture,L"members")){
                CheckRowsInModelMode(*app);
                CheckTwoModelBoneKeys(*app);
            }
        }
        else {
            Run(*app);
            CheckCameraCurveRouting(*app,directory,safeUi||disabled);
            CheckNarrowTimeline(*app);
            CheckAccessoryRows(*app,directory);
            wchar_t kind[8]{};
            if(const auto n=GetEnvironmentVariableW(L"MMS_UI_CURVE_MODEL",kind,_countof(kind))){
                Require(n==3&&(!std::wcscmp(kind,L"pmx")||!std::wcscmp(kind,L"pmd")),"known curve model fixture");
                const auto model=directory/(std::wstring(L"curve-model.")+kind);
                Require(fs::is_regular_file(model),"use only the model in the copied host directory");
                CheckPluginBoneCurve(*app,model.c_str());
            }else CaptureAtStop(*app);
        }
        ShutdownCleanup(app.get());initialized=false;g_Block=nullptr;MH_Uninitialize();hooks=false;
        Require(!GetCapture(),"plugin shutdown released the active gesture");
        Require(!display_preview::source&&!display_preview::drawing,
                "a retired display gesture cannot leave a render source or a frame behind");
        Require(GetModuleHandleW(L"ui_catalog_probe.dll")==nullptr,"production shutdown unloads the original DLL after every catalog lease was released");
        if(panelTimeline)Require(!GetModuleHandleW(L"ui_second_probe.dll"),"production shutdown unloads the second panel owner");
        if(canvasReader)Require(!GetModuleHandleW(L"ui_canvas_reader.dll"),"production shutdown unloads the independent canvas reader");
        Require(fs::is_directory(directory/L"data")&&fs::is_regular_file(directory/L"PLUGINS/ui-catalog-probe/ui_catalog_probe.dll"),"fixture data and original package stay in the owned executable directory");
        std::printf("PASS actual UI catalog host: %u checks\n",checks);return 0;
    }catch(const std::exception& error){
        std::fprintf(stderr,"FAIL actual UI catalog host [%s]: %s\n",stage,error.what());
        if(initialized)ShutdownCleanup(app.get());g_Block=nullptr;if(hooks)MH_Uninitialize();return 1;
    }
#endif
}
