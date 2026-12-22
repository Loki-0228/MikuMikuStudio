// Original integration fixture. All discovery/identity calls cross negotiated
// public C ABI tables. Only mms.ui.surface supplies the parent of a plugin view.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <commctrl.h>
#include <mms/ui_catalog.h>
#include <mms/ui_geometry.h>
#include <mms/ui_input.h>
#include <mms/ui_paint.h>
#include <mms/ui_workspace.h>
#include <mms/ui_shell.h>
#include <mms/ui_timeline.h>
#include <mms/timeline.h>
#include <mms/ui_timeline_edit.h>
#include <mms/ui_display_edit.h>
#include <mms/surface.h>
#include <mms/selection.h>
#include <mms/pose.h>
#include <mms/scene.h>
#include <mms/evaluation.h>
#include <mms/events.h>
#include <mms/ui_curve.h>
#include <mms/ui_pointer.h>
#include <mms/ui_curve_edit.h>
#include <mms/layout.h>
#include <mms/edit.h>
#include <mms/bone_curve_edit.h>
#include <mms/cpp/bone_motion_curve.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

namespace {
template<class T> constexpr MmsHeader H() { return {sizeof(T),1,0}; }
MmsString S(const char* text) { return {text,std::strlen(text)}; }
MmsString S(const std::string& text) { return {text.data(),text.size()}; }
template<class F> MmsResult Guard(F&& f) noexcept {
    try { return f(); } catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
    catch (...) { return MMS_E_FAILED; }
}
// Duplicated in the host fixture; contains no private host pointers.
struct ProbeState {
    uint32_t size,readyEvents,stateCalls,invokes,acquires,resolves,releases;
    MmsResult editGate;
    MmsHandle command,button,menu;
    uint32_t startupScopes,startupEntries;
};
static_assert(sizeof(ProbeState)==64,"catalog probe protocol");
struct AccessResults {
    uint32_t size;
    MmsResult refreshGet,refreshRequest,layoutBegin,layoutApply,layoutCommit,unregisterNative;
    uint32_t reserved;
};
static_assert(sizeof(AccessResults)==32,"catalog access protocol");
struct InputTrace {
    uint32_t size,count;
    MmsResult capture,focus,add,update,remove;
    uint32_t invalid;
    MmsUiPointerEventV1 events[16];
};
static_assert(sizeof(InputTrace)==1696,"pointer trace protocol");
// Shared only with the catalog host fixture.
enum class DraftPlan : uint32_t { Off, Submit, Omit, Cancel, FailAfterSubmit, MissingFinal, Unchanged, Unselected, Select };
struct SelectionRequest {
    MmsTimelineSelectionV1 source{};
    uint32_t operation=0;
    std::vector<MmsSelectionKeyV1> keys;
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct MemberRequest {
    MmsModelSelectionV1 source{};
    uint32_t operation=0;
    std::vector<MmsModelMemberV1> members;
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct GroupRequest {
    MmsModelSelectionV1 source{};
    std::vector<MmsModelGroupStateV1> groups;
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct ScrollRequest {
    MmsUiTimelineViewV1 expected{};
    MmsUiTimelineScrollV1 request{};
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct SeekRequest {
    MmsUiTimelineViewV1 expected{};
    int32_t targetFrame=0;
    uint32_t flags=0;
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct EditModeRequest {
    MmsUiTimelineViewV1 expected{};
    int32_t editMode=0;
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct SelectModelRequest {
    MmsUiTimelineViewV1 expected{};
    MmsObjectRef model{};
    bool hasModel=false;
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct RowRequest {
    MmsRowSelectionV1 source{};
    uint32_t operation=0;
    std::vector<MmsTimelineRowV1> rows;
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct RowEvents {
    MmsHandle token=0;
    uint64_t delivered=0,sequence=0;
    MmsRowSelectionV1 last{};
    std::vector<MmsObjectRef> selected;
    bool invalid=false;
};
struct PoseRequest {
    MmsLocalPoseViewV1 source;
    std::vector<MmsLocalBoneEditV1> edits;
};
struct MemberEvents {
    MmsHandle token=0;
    uint64_t delivered=0,sequence=0;
    MmsModelSelectionV1 last{};
    std::vector<MmsModelMemberV1> members;
    bool invalid=false;
};
struct SelectionEvents {
    MmsEventSubscriptionApiV1 api{};
    MmsHandle token=0;
    uint64_t delivered=0,sequence=0;
    MmsHandle first=0,second=0;
    uint64_t firstSequence=0;
    unsigned phase=0;
    MmsTimelineSelectionV1 last{};
    std::vector<MmsSelectionKeyV1> keys;
    MmsUiCurveParametersV1 curve{};
    MmsResult curveResult=MMS_E_NOT_READY;
    bool invalid=false;
};
struct Marquee {
    MmsHandle region=0,token=0;
    uint32_t operation=0,color=0;
    DraftPlan plan=DraftPlan::Off;
    MmsUiTimelineViewV1 grid{};
    MmsTimelineSelectionV1 source{};
    bool panel=false;
    uint32_t bone=UINT32_MAX;
    bool folded=false;
    std::array<MmsTimelinePanelTrackV1,5> tracks{};
    uint32_t trackCount=0;
    MmsTimelineRangeV1 box{};
    std::array<MmsSelectionKeyV1,8> candidates{};
    uint32_t count=0;
};
struct ParameterRequest {
    MmsUiCurveParametersV1 source{};
    MmsUiGeometryPointV1 point{};
    uint32_t grip=0;
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct PanelCurveGesture {
    MmsHandle region=0;
    DraftPlan plan=DraftPlan::Off;
    uint32_t grip=0;
    MmsUiCurveParametersV1 source{};
    MmsUiGeometryPointV1 effective{};
};
struct WorkspaceRate {
    MmsHandle region=0;
    uint64_t contentRevision=0;
    double width=0,height=0;
    MmsUiCurveParametersV1 source{};
    uint32_t grip=0;
    MmsUiGeometryPointV1 effective{};
};
struct SettingsRequest {
    MmsUiCurveSettingsV1 source{};
    MmsUiCurveOptionsV1 options{};
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false;
};
struct TargetCurve {
    MmsBoneCurveEditApiV1 api{};
    MmsEvaluationApiV1 sampling{};
    MmsEditApiV1 edit{};
    MmsHandle source=0;
    MmsBoneCurveHandleV1 request{};
    uint64_t revision=0;
    DraftPlan plan=DraftPlan::Off;
    bool invoking=false,committed=false;

    MmsResult Apply(){
        if(invoking)return MMS_E_BUSY;
        invoking=true;
        MmsHandle tx{};
        if(const auto r=edit.begin(edit.context,S("Edit independent bone curve"),revision,&tx))
            return committed?MMS_E_FAILED:r; // A stale retry must reach stage.
        struct Cancel {
            MmsEditApiV1& edit;MmsHandle& tx;
            ~Cancel(){if(tx)edit.cancel(edit.context,tx);}
        } cancel{edit,tx};
        auto borrowed=request;
        if(const auto r=api.stage(api.context,tx,source,&borrowed))return r;
        // The staged plan must survive changes to the caller's request.
        borrowed.value=-47;
        if(committed||api.stage(api.context,tx,source,&borrowed)!=MMS_E_CONFLICT)return MMS_E_FAILED;
        if(const auto r=edit.prepare(edit.context,tx))return r;
        if(plan==DraftPlan::Cancel)return MMS_E_CANCELLED;
        if(const auto r=edit.commit(edit.context,tx))return r;
        tx=0;
        committed=true;
        return MMS_OK;
    }
};
struct DisplayGesture {
    MmsUiDisplayEditApiV1 api{};
    MmsDisplayKeySetV1 source{};
    MmsDisplayKeyDeltaV1 visible{};
    MmsRegisteredDisplayKeyV1 other{};
    std::vector<uint8_t> ik;
    std::vector<MmsDisplayParentStateV1> parents;
    MmsHandle region=0,token=0;
    DraftPlan plan=DraftPlan::Off;
    double origin=0;
};
struct PanelMoveGesture {
    MmsTimelineSelectionV1 source{};
    std::vector<MmsSelectionKeyV1> keys;
    MmsHandle region=0;
    DraftPlan plan=DraftPlan::Off;
    bool model=false;
    int32_t anchor=0;
    struct Layout {
        double left=12., step=8.;
        int32_t first=0;
        std::array<unsigned,3> rows{0,1,2};
    } layout;
};
struct Plugin {
    TargetCurve target{};
    mms::sdk::EvaluationBoneMotionSource heldMotion;
    MmsHostV1 host{}; MmsUiApiV1 ui{}; MmsUiCatalogApiV1 catalog{};
    MmsUiRefreshApiV1 refresh{};
    MmsUiGeometryApiV1 geometry{};
    MmsUiInputApiV1 input{};
    MmsUiPaintApiV1 paint{};
    MmsUiWorkspaceApiV1 workspace{};
    MmsUiShellApiV1 shell{};
    MmsResult shellActivateResult=MMS_OK;
    uint32_t shellDeactivateCount=0,shellLastReason=0;
    uintptr_t shellSeenMain=0;
    MmsUiCanvasGeometryApiV1 canvasGeometry{};
    WorkspaceRate workspaceRate{};
    MmsUiTimelineApiV1 timeline{};
    MmsTimelineApiV1 sceneTimeline{};
    MmsHandle timelineRegion=0;
    MmsUiTimelineEditApiV1 timelineEdit{};
    DisplayGesture display{};
    MmsHandle displaySurface=0,displayPanel=0;
    HWND displayView=nullptr;
    bool curveSurface=false;
    bool timelineSurface=false;
    PanelMoveGesture panelMove{};
    uint32_t panelDpi=0;
    MmsSelectionApiV1 selection{};
    MmsPoseApiV1 pose{};
    const PoseRequest* poseRequest=nullptr;
    const MmsPoseBatchV1* poseBatch=nullptr;
    const MmsBoneKeyBatchV1* boneKeyBatch=nullptr;
    const MmsMorphKeyBatchV1* morphKeyBatch=nullptr;
    const MmsDisplayKeyBatchV1* displayKeyBatch=nullptr;
    SelectionEvents observations{};
    SelectionRequest choice{};
    MemberRequest memberRequest{};
    GroupRequest groupRequest{};
    ScrollRequest scrollRequest{};
    SeekRequest seekRequest{};
    EditModeRequest editModeRequest{};
    SelectModelRequest selectModelRequest{};
    MemberEvents memberEvents{};
    RowRequest rowRequest{};
    RowEvents rowEvents{};
    Marquee marquee{};
    int32_t companion=0;
    MmsUiTimelineViewV1 moveView{};
    DraftPlan movePlan=DraftPlan::Off;
    MmsHandle moveRegion=0,move=0;
    int32_t anchor=0;
    uint32_t anchorRow=0;
    MmsUiCurveApiV1 curve{};
    MmsUiPointerApiV1 pointer{};
    MmsUiCurveEditApiV1 curveEdit{};
    ParameterRequest parameter{};
    PanelCurveGesture panelCurve{};
    SettingsRequest settings{};
    MmsUiCurveViewV1 draftView{};
    DraftPlan draftPlan=DraftPlan::Off;
    MmsHandle draft=0;
    MmsHandle curveRegion=0;
    uint32_t curveHandle=0;
    MmsHandle previewRegion=0;
    uint32_t previewColor=0;
    InputTrace trace{};
    MmsHandle handler=0;
    bool capture=false,focus=false,checkNested=false;
    uint32_t failEvent=0;
    bool expectStop=false,stopChecked=false,measuring=false;
    uint32_t moves=0;
    std::string id,commandId,buttonId,menuId;
    DWORD thread=GetCurrentThreadId();
    ProbeState state{sizeof(ProbeState),0,0,0,0,0,0,MMS_E_FAILED,0,0,0,0,0};
    std::vector<MmsHandle> leases;
    std::vector<MmsHandle> geometryLeases;
};
Plugin* current=nullptr;
MmsResult Ready() {
    if(!current)return MMS_E_NOT_READY;
    return GetCurrentThreadId()==current->thread?MMS_OK:MMS_E_THREAD;
}
MmsResult OpenSceneTimeline(){
    if(const auto r=Ready())return r;
    if(current->sceneTimeline.readModelTrackLabels)return MMS_OK;
    MmsTimelineApiV1 api{};
    const auto& host=current->host;
    if(const auto r=host.queryService(host.context,S(MMS_TIMELINE_SERVICE),1,0,sizeof(api),&api))return r;
    if(api.h.size!=sizeof(api)||api.h.major!=1||api.h.minor||!api.readView||!api.readAccessoryTracks||
       !api.readModelTracks||!api.readModelTrackLabels)return MMS_E_VERSION;
    current->sceneTimeline=api;
    return MMS_OK;
}
MmsResult InvokeMembers(Plugin&);
MmsResult InvokeGroups(Plugin&);
MmsResult InvokeScroll(Plugin&);
MmsResult InvokeSeek(Plugin&);
MmsResult InvokeEditMode(Plugin&);
MmsResult InvokeSelectModel(Plugin&);
MmsResult InvokeRows(Plugin&);
MmsResult MMS_CALL CommandState(void* context,MmsObjectRef,MmsCommandStateV1* out) {
    if(!out)return MMS_E_ARGUMENT;
    ++static_cast<Plugin*>(context)->state.stateCalls;
    *out={H<MmsCommandStateV1>(),1,0,1,0,{}};return MMS_OK;
}
MmsResult MMS_CALL Invoke(void* context,MmsObjectRef,MmsSpan,MmsHandle) {
    auto& p=*static_cast<Plugin*>(context);
    ++p.state.invokes;
    if(p.target.plan!=DraftPlan::Off)return p.target.Apply();
    if(p.poseBatch)return p.pose.applyPoseBatch(p.pose.context,p.poseBatch);
    if(p.boneKeyBatch)return p.pose.applyBoneKeys(p.pose.context,p.boneKeyBatch);
    if(p.morphKeyBatch)return p.pose.applyMorphKeys(p.pose.context,p.morphKeyBatch);
    if(p.displayKeyBatch)return p.pose.applyDisplayKeys(p.pose.context,p.displayKeyBatch);
    if(const auto* request=p.poseRequest)
        return p.pose.applyLocalBones(p.pose.context,&request->source,request->edits.data(),uint32_t(request->edits.size()));
    if(p.memberRequest.plan!=DraftPlan::Off)return InvokeMembers(p);
    if(p.groupRequest.plan!=DraftPlan::Off)return InvokeGroups(p);
    if(p.scrollRequest.plan!=DraftPlan::Off)return InvokeScroll(p);
    if(p.seekRequest.plan!=DraftPlan::Off)return InvokeSeek(p);
    if(p.editModeRequest.plan!=DraftPlan::Off)return InvokeEditMode(p);
    if(p.selectModelRequest.plan!=DraftPlan::Off)return InvokeSelectModel(p);
    if(p.rowRequest.plan!=DraftPlan::Off)return InvokeRows(p);
    if(p.choice.plan!=DraftPlan::Off){
        auto& request=p.choice;
        if(request.invoking)return MMS_E_FAILED;
        request.invoking=true;
        const auto& api=p.selection;
        const auto submit=[&]{
            return api.applyTimeline(api.context,&request.source,request.operation,
                request.keys.empty()?nullptr:request.keys.data(),uint32_t(request.keys.size()));
        };
        if(const auto r=submit())return r;
        MmsTimelineSelectionV1 before{H<MmsTimelineSelectionV1>()};
        if(submit()!=MMS_E_CONFLICT||p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY||
           api.readTimeline(api.context,&before,nullptr,0)||std::memcmp(&before,&request.source,sizeof(before)))
            return MMS_E_FAILED;
        request.source.selectionRevision=0;
        for(auto& key:request.keys)key.kind=UINT32_MAX;
        return request.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
    }
    const auto& api=p.curveEdit;
    if(p.settings.plan!=DraftPlan::Off){
        auto& choice=p.settings;
        if(choice.invoking)return MMS_E_FAILED;
        choice.invoking=true;
        const auto submit=[&]{return api.applySettings(api.context,&choice.source,&choice.options);};
        if(const auto r=submit())return r;
        MmsUiCurveSettingsV1 before{H<MmsUiCurveSettingsV1>()};
        if(submit()!=MMS_E_CONFLICT||p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY||
           api.readSettings(api.context,&before)||std::memcmp(&before,&choice.source,sizeof(before)))
            return MMS_E_FAILED;
        // A channel change cannot share a command with a handle write.
        // When there is no interval the settings operation still stands.
        MmsUiCurveParametersV1 handles{H<MmsUiCurveParametersV1>()};
        if(api.readParameters(api.context,&handles)==MMS_OK&&
           api.applyParameter(api.context,&handles,MMS_UI_CURVE_FIRST,&handles.controls[0])!=MMS_E_CONFLICT)
            return MMS_E_FAILED;
        // Invalidate the DLL's request bytes before callback exit. Only
        // the host's copy may be used by the command completion path.
        choice.source.settingsRevision=0;
        choice.options.channel=UINT32_MAX;
        return choice.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
    }
    auto& request=p.parameter;
    if(request.plan==DraftPlan::Off)return MMS_OK;
    if(request.invoking)return MMS_E_FAILED;
    request.invoking=true;
    const auto submit=[&]{return api.applyParameter(api.context,&request.source,request.grip,&request.point);};
    if(const auto r=submit())return r;
    // The queued value belongs to this command alone. It cannot be replaced
    // by another request or published by an invocation nested in the callback.
    if(submit()!=MMS_E_CONFLICT||p.ui.invoke(p.ui.context,S(p.commandId),{},{})!=MMS_E_BUSY)
        return MMS_E_FAILED;
    MmsUiCurveParametersV1 baseline{H<MmsUiCurveParametersV1>()};
    if(api.readParameters(api.context,&baseline)||std::memcmp(&baseline,&request.source,sizeof(baseline)))
        return MMS_E_FAILED;
    MmsUiCurveSettingsV1 settings{H<MmsUiCurveSettingsV1>()};
    if(api.readSettings(api.context,&settings)||
       api.applySettings(api.context,&settings,&settings.options)!=MMS_E_CONFLICT)return MMS_E_FAILED;
    // A failing callback must discard even a valid request. Use a distinct
    // result so a failed guard above cannot satisfy this fixture.
    return request.plan==DraftPlan::FailAfterSubmit?MMS_E_CANCELLED:MMS_OK;
}
MmsResult MMS_CALL Create(const MmsHostV1* host,const MmsCreateInfoV1* info,void** out) {
    if(!host||!info||!out||!host->queryService||current)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        auto p=std::make_unique<Plugin>();p->host=*host;
        p->id.assign(info->pluginId.data,size_t(info->pluginId.bytes));
        p->commandId=p->id+".invoke";p->buttonId=p->id+".button";p->menuId=p->id+".menu";
        p->leases.reserve(16);
        MmsUiGeometryApiV1 rejected{};
        rejected.h=H<MmsUiGeometryApiV1>();
        const auto original=rejected;
        auto r=host->queryService(host->context,S(MMS_UI_GEOMETRY_SERVICE),1,1,sizeof(rejected),&rejected);
        if(r!=MMS_E_VERSION||std::memcmp(&rejected,&original,sizeof(original)))return MMS_E_FAILED;
        r=host->queryService(host->context,S(MMS_UI_GEOMETRY_SERVICE),1,0,sizeof(p->geometry),&p->geometry);if(r)return r;
        const auto& g=p->geometry;
        if(g.h.size!=sizeof(g)||g.h.major!=1||g.h.minor||!g.resolve||!g.acquire||!g.mapPoints||!g.releaseSnapshot)
            return MMS_E_VERSION;
        auto& pointer=p->pointer;
        const auto queryPointer=[&](uint32_t minor,uint32_t size){
            return host->queryService(host->context,S(MMS_UI_POINTER_SERVICE),1,minor,size,&pointer);
        };
        pointer.h=H<MmsUiPointerApiV1>();
        const auto prior=pointer;
        if(queryPointer(1,sizeof(pointer))!=MMS_E_VERSION||std::memcmp(&pointer,&prior,sizeof(pointer))||
           queryPointer(0,sizeof(pointer)-1)!=MMS_E_ARGUMENT||std::memcmp(&pointer,&prior,sizeof(pointer)))
            return MMS_E_FAILED;
        if((r=queryPointer(0,sizeof(pointer))))return r;
        if(pointer.h.size!=sizeof(pointer)||pointer.h.major!=1||pointer.h.minor||!pointer.context||
           !pointer.readState)return MMS_E_VERSION;
        MmsUiInputApiV1 invalid{};invalid.h=H<MmsUiInputApiV1>();
        const auto untouched=invalid;
        r=host->queryService(host->context,S(MMS_UI_INPUT_SERVICE),1,0,sizeof(invalid),&invalid);
        if(r==MMS_E_UNSUPPORTED){
            if(std::memcmp(&invalid,&untouched,sizeof(invalid)))return MMS_E_FAILED;
            // A reader without input or editing authority only needs geometry
            // and the native curve revision. It registers no presentation.
            MmsUiCurveEditApiV1 edit{};
            r=host->queryService(host->context,S(MMS_UI_CURVE_EDIT_SERVICE),1,0,sizeof(edit),&edit);
            if(r==MMS_E_UNSUPPORTED){
                r=host->queryService(host->context,S(MMS_UI_CURVE_SERVICE),1,0,sizeof(p->curve),&p->curve);
                if(r)return r;
                if(p->curve.h.size!=sizeof(p->curve)||p->curve.h.major!=1||p->curve.h.minor||
                   !p->curve.readView||!p->curve.readRateState)return MMS_E_VERSION;
                auto& map=p->canvasGeometry;
                const auto query=[&](uint32_t minor,uint32_t bytes){
                    return host->queryService(host->context,S(MMS_UI_CANVAS_GEOMETRY_SERVICE),1,minor,bytes,&map);
                };
                map.h=H<MmsUiCanvasGeometryApiV1>();
                const auto sentinel=map;
                if(query(0,offsetof(MmsUiCanvasGeometryApiV1,hitTest))!=MMS_E_ARGUMENT||
                   std::memcmp(&map,&sentinel,sizeof(map))||query(1,sizeof(map))!=MMS_E_VERSION||
                   std::memcmp(&map,&sentinel,sizeof(map)))return MMS_E_FAILED;
                if(const auto rc=query(0,sizeof(map)))return rc;
                if(map.h.size!=sizeof(map)||map.h.major!=1||map.h.minor||!map.context||
                   !map.readMap||!map.locate||!map.hitTest)return MMS_E_VERSION;
                *out=p.get();current=p.release();return MMS_OK;
            }
            if(r)return r;
        }else{
            if(r)return r;
            p->input=invalid;
            const auto& input=p->input;
            if(input.h.size!=sizeof(input)||input.h.major!=1||input.h.minor||!input.registerRegion||
               !input.updateRegion||!input.unregisterRegion||!input.capturePointer||!input.releasePointer||
               !input.requestFocus||!input.invalidatePanelMapping)return MMS_E_VERSION;
            invalid=untouched;
            r=host->queryService(host->context,S(MMS_UI_INPUT_SERVICE),1,0,
                                 offsetof(MmsUiInputApiV1,invalidatePanelMapping),&invalid);
            if(r!=MMS_E_ARGUMENT||std::memcmp(&invalid,&untouched,sizeof(invalid)))return MMS_E_FAILED;
            invalid=untouched;
            r=host->queryService(host->context,S(MMS_UI_INPUT_SERVICE),1,1,sizeof(invalid),&invalid);
            if(r!=MMS_E_VERSION||std::memcmp(&invalid,&untouched,sizeof(invalid)))return MMS_E_FAILED;
        }
        r=host->queryService(host->context,S("mms.ui"),1,0,sizeof(p->ui),&p->ui);if(r)return r;
        r=host->queryService(host->context,S("mms.ui.catalog"),1,0,sizeof(p->catalog),&p->catalog);if(r)return r;
        r=host->queryService(host->context,S("mms.ui.refresh"),1,0,sizeof(p->refresh),&p->refresh);if(r)return r;
        MmsUiPaintApiV1 denied{H<MmsUiPaintApiV1>()};
        const auto before=denied;
        r=host->queryService(host->context,S(MMS_UI_PAINT_SERVICE),1,1,sizeof(denied),&denied);
        if(r!=MMS_E_VERSION||std::memcmp(&denied,&before,sizeof(denied)))return MMS_E_FAILED;
        r=host->queryService(host->context,S(MMS_UI_PAINT_SERVICE),1,0,sizeof(p->paint),&p->paint);if(r)return r;
        const auto& paint=p->paint;
        if(paint.h.size!=sizeof(paint)||paint.h.major!=1||paint.h.minor||!paint.createLayer||
           !paint.submit||!paint.destroyLayer||!paint.preview)return MMS_E_VERSION;
        MmsUiTimelineApiV1 future{H<MmsUiTimelineApiV1>()};
        const auto unchanged=future;
        r=host->queryService(host->context,S(MMS_UI_TIMELINE_SERVICE),1,1,sizeof(future),&future);
        if(r!=MMS_E_VERSION||std::memcmp(&future,&unchanged,sizeof(future)))return MMS_E_FAILED;
        r=host->queryService(host->context,S(MMS_UI_TIMELINE_SERVICE),1,0,sizeof(p->timeline),&p->timeline);if(r)return r;
        const auto& timeline=p->timeline;
        if(timeline.h.size!=sizeof(timeline)||timeline.h.major!=1||timeline.h.minor||!timeline.readView||
           !timeline.hitTest||!timeline.locate||!timeline.bindPointer)return MMS_E_VERSION;
        MmsUiTimelineEditApiV1 futureMove{H<MmsUiTimelineEditApiV1>()};
        const auto savedMove=futureMove;
        r=host->queryService(host->context,S(MMS_UI_TIMELINE_EDIT_SERVICE),1,1,sizeof(futureMove),&futureMove);
        if(r!=MMS_E_VERSION||std::memcmp(&futureMove,&savedMove,sizeof(futureMove)))return MMS_E_FAILED;
        auto& motion=p->timelineEdit;
        r=host->queryService(host->context,S(MMS_UI_TIMELINE_EDIT_SERVICE),1,0,
                             offsetof(MmsUiTimelineEditApiV1,readCommittedFrame),&futureMove);
        if(r!=MMS_E_ARGUMENT||std::memcmp(&futureMove,&savedMove,sizeof(futureMove)))return MMS_E_FAILED;
        r=host->queryService(host->context,S(MMS_UI_TIMELINE_EDIT_SERVICE),1,0,sizeof(motion),&motion);if(r)return r;
        if(motion.h.size!=sizeof(motion)||motion.h.major!=1||motion.h.minor||!motion.readKey||!motion.beginDraft||
           !motion.updateDraft||!motion.commitDraft||!motion.cancelDraft||!motion.readDraft||!motion.readResult||
           !motion.readCommittedFrame)
            return MMS_E_VERSION;
        auto& selection=p->selection;
        selection.h=H<MmsSelectionApiV1>();
        const auto untouchedSelection=selection;
        r=host->queryService(host->context,S(MMS_SELECTION_SERVICE),1,1,sizeof(selection),&selection);
        if(r!=MMS_E_VERSION||std::memcmp(&selection,&untouchedSelection,sizeof(selection)))return MMS_E_FAILED;
        for(const auto bytes:{offsetof(MmsSelectionApiV1,beginTimelineMove),
                              offsetof(MmsSelectionApiV1,readTimelineRange),offsetof(MmsSelectionApiV1,readModelMembers),
                              offsetof(MmsSelectionApiV1,readModelMarks),offsetof(MmsSelectionApiV1,readBoneEdits),
                              offsetof(MmsSelectionApiV1,beginPanelMove),offsetof(MmsSelectionApiV1,readPanelRange),
                              offsetof(MmsSelectionApiV1,beginPanelMarquee),offsetof(MmsSelectionApiV1,updatePanelMarquee),
                              offsetof(MmsSelectionApiV1,readRows),offsetof(MmsSelectionApiV1,applyRows),
                              offsetof(MmsSelectionApiV1,applyModelGroups),
                              sizeof(selection)-1}){
            r=host->queryService(host->context,S(MMS_SELECTION_SERVICE),1,0,uint32_t(bytes),&selection);
            if(r!=MMS_E_ARGUMENT||std::memcmp(&selection,&untouchedSelection,sizeof(selection)))return MMS_E_FAILED;
        }
        r=host->queryService(host->context,S(MMS_SELECTION_SERVICE),1,0,sizeof(selection),&selection);if(r)return r;
        if(selection.h.size!=sizeof(selection)||selection.h.major!=1||selection.h.minor||!selection.readTimeline||
           !selection.applyTimeline||!selection.beginTimelineMove||!selection.readTimelineRange||
           !selection.beginMarquee||!selection.readMarquee||!selection.commitMarquee||
           !selection.cancelMarquee||!selection.readMarqueeResult||!selection.readModelMembers||
           !selection.applyModelMembers||!selection.readModelMarks||!selection.readBoneEdits||
           !selection.beginPanelMove||!selection.readPanelRange||!selection.beginPanelMarquee||
           !selection.updatePanelMarquee||!selection.readRows||!selection.applyRows||
           !selection.applyModelGroups)return MMS_E_VERSION;
        auto& events=p->observations.api;
        r=host->queryService(host->context,S("mms.events"),1,0,sizeof(events),&events);if(r)return r;
        if(events.h.size!=sizeof(events)||events.h.major!=1||events.h.minor||!events.getCapabilities||
           !events.subscribe||!events.unsubscribe||!events.query)return MMS_E_VERSION;
        MmsUiCurveApiV1 badCurve{H<MmsUiCurveApiV1>()};
        const auto savedCurve=badCurve;
        r=host->queryService(host->context,S(MMS_UI_CURVE_SERVICE),1,1,sizeof(badCurve),&badCurve);
        if(r!=MMS_E_VERSION||std::memcmp(&badCurve,&savedCurve,sizeof(badCurve)))return MMS_E_FAILED;
        r=host->queryService(host->context,S(MMS_UI_CURVE_SERVICE),1,0,offsetof(MmsUiCurveApiV1,readRateState),&badCurve);
        if(r!=MMS_E_ARGUMENT||std::memcmp(&badCurve,&savedCurve,sizeof(badCurve)))return MMS_E_FAILED;
        r=host->queryService(host->context,S(MMS_UI_CURVE_SERVICE),1,0,sizeof(p->curve),&p->curve);if(r)return r;
        const auto& curve=p->curve;
        if(curve.h.size!=sizeof(curve)||curve.h.major!=1||curve.h.minor||!curve.readView||
           !curve.hitTest||!curve.locate||!curve.bindPointer||!curve.readRateState)return MMS_E_VERSION;
        MmsUiCurveEditApiV1 futureEdit{H<MmsUiCurveEditApiV1>()};
        const auto savedEdit=futureEdit;
        r=host->queryService(host->context,S(MMS_UI_CURVE_EDIT_SERVICE),1,1,sizeof(futureEdit),&futureEdit);
        if(r!=MMS_E_VERSION||std::memcmp(&futureEdit,&savedEdit,sizeof(savedEdit)))return MMS_E_FAILED;
        r=host->queryService(host->context,S(MMS_UI_CURVE_EDIT_SERVICE),1,0,
                             offsetof(MmsUiCurveEditApiV1,readParameters),&futureEdit);
        if(r!=MMS_E_ARGUMENT||std::memcmp(&futureEdit,&savedEdit,sizeof(savedEdit)))return MMS_E_FAILED;
        r=host->queryService(host->context,S(MMS_UI_CURVE_EDIT_SERVICE),1,0,
                             offsetof(MmsUiCurveEditApiV1,readSettings),&futureEdit);
        if(r!=MMS_E_ARGUMENT||std::memcmp(&futureEdit,&savedEdit,sizeof(savedEdit)))return MMS_E_FAILED;
        auto& draft=p->curveEdit;
        r=host->queryService(host->context,S(MMS_UI_CURVE_EDIT_SERVICE),1,0,sizeof(draft),&draft);if(r)return r;
        if(draft.h.size!=sizeof(draft)||draft.h.major!=1||draft.h.minor||!draft.beginDraft||!draft.updateDraft||
           !draft.cancelDraft||!draft.commitDraft||!draft.readDraft||!draft.readResult||
           !draft.readParameters||!draft.previewParameter||!draft.applyParameter||
           !draft.readSettings||!draft.applySettings||!p->ui.invoke)return MMS_E_VERSION;
        auto& edit=p->target.edit;
        p->state.editGate=host->queryService(host->context,S("mms.edit"),1,0,sizeof(edit),&edit);
        // Validate that the host published its own UI before Manager starts
        // loading plugins. Registered fixture presentations are checked only
        // after Start and the host's ordinary safe presentation boundary.
        MmsUiCatalogSnapshotV1 initial{};initial.h=H<MmsUiCatalogSnapshotV1>();
        r=p->catalog.acquireSnapshot(p->catalog.context,MMS_UI_CATALOG_MAIN_MENU|MMS_UI_CATALOG_MAIN_CONTROLS,&initial);if(r)return r;
        p->state.startupScopes=initial.availableScopes;
        p->state.startupEntries=static_cast<uint32_t>(initial.elements.count);
        r=p->catalog.releaseSnapshot(p->catalog.context,initial.handle);if(r)return r;
        *out=p.get();current=p.release();return MMS_OK;
    });
}
MmsResult MMS_CALL Start(void* context) {
    return Guard([&]() -> MmsResult {
        auto& p=*static_cast<Plugin*>(context);
        if(p.canvasGeometry.readMap)return MMS_OK;
        MmsCommandDescV1 command{};command.info.h=H<MmsCommandDescV1>();
        command.info.id=S(p.commandId);command.info.ownerPlugin=S(p.id);
        command.info.label=S("Catalog fixture command");command.info.flags=MMS_COMMAND_INVOKE_ONLY;
        command.context=&p;command.getState=CommandState;command.invoke=Invoke;
        auto r=p.ui.registerCommand(p.ui.context,&command,&p.state.command);if(r)return r;
        MmsUiElementV1 button{};button.h=H<MmsUiElementV1>();
        button.id=S(p.buttonId);button.ownerPlugin=S(p.id);button.parentId=S("mms.toolbar.main.extensions");
        button.label=S("Catalog fixture toolbar button");button.commandId=S(p.commandId);
        button.kind=MMS_UI_BUTTON;button.capabilities=MMS_UI_LAYOUT|MMS_UI_MOVE|MMS_UI_HIDE|MMS_UI_RESIZE;
        r=p.ui.registerElement(p.ui.context,&button,&p.state.button);if(r)return r;
        MmsUiElementV1 menu{};menu.h=H<MmsUiElementV1>();
        menu.id=S(p.menuId);menu.ownerPlugin=S(p.id);menu.parentId=S("mms.menu.plugins");
        menu.label=S("Catalog fixture plugin menu");menu.commandId=S(p.commandId);menu.kind=MMS_UI_MENU_ITEM;
        return p.ui.registerElement(p.ui.context,&menu,&p.state.menu);
    });
}
void MMS_CALL Event(void* context,const MmsEventV1* event) {
    if(event&&event->kind==MMS_EVENT_ROW_SELECTION_CHANGED)
        static_cast<Plugin*>(context)->rowEvents.invalid=true;
    if(event&&event->kind==MMS_EVENT_MODEL_SELECTION_CHANGED)
        static_cast<Plugin*>(context)->memberEvents.invalid=true;
    if(event&&event->kind==MMS_EVENT_TIMELINE_SELECTION_CHANGED)
        static_cast<Plugin*>(context)->observations.invalid=true;
    if(event&&event->kind==MMS_EVENT_UI_READY)++static_cast<Plugin*>(context)->state.readyEvents;
    if(event&&event->kind==MMS_EVENT_UI_CLOSING){
        auto& p=*static_cast<Plugin*>(context);
        p.observations.curveResult=MMS_E_NOT_READY;
        p.stopChecked=p.trace.count==2&&p.trace.events[0].kind==MMS_UI_POINTER_DOWN&&
            p.trace.events[1].kind==MMS_UI_POINTER_CANCEL&&p.trace.events[1].cancelReason==MMS_UI_CANCEL_STOPPING;
        if(p.draftPlan!=DraftPlan::Off||p.panelCurve.plan!=DraftPlan::Off){
            MmsResult outcome=MMS_E_FAILED;
            p.stopChecked=p.trace.count==3&&p.trace.events[0].kind==MMS_UI_POINTER_DOWN&&
                p.trace.events[1].kind==MMS_UI_POINTER_MOVE&&p.trace.events[2].kind==MMS_UI_POINTER_CANCEL&&
                p.trace.events[2].cancelReason==MMS_UI_CANCEL_STOPPING&&
                p.curveEdit.readResult(p.curveEdit.context,p.draft,&outcome)==MMS_OK&&outcome==MMS_E_CANCELLED;
        }
        if(p.expectStop&&p.display.plan!=DraftPlan::Off){
            const auto& d=p.display;
            MmsResult outcome=MMS_E_FAILED;
            p.stopChecked=p.trace.count==3&&p.trace.events[0].kind==MMS_UI_POINTER_DOWN&&
                p.trace.events[1].kind==MMS_UI_POINTER_MOVE&&p.trace.events[2].kind==MMS_UI_POINTER_CANCEL&&
                p.trace.events[2].cancelReason==MMS_UI_CANCEL_STOPPING&&
                d.api.readResult(d.api.context,d.token,&outcome)==MMS_OK&&outcome==MMS_E_CANCELLED;
            if(p.stopChecked)std::puts("Timeline DLL display shutdown PASS: STOPPING before UI_CLOSING");
        }
    }
}
constexpr uint64_t selectionMask=1ull<<MMS_EVENT_TIMELINE_SELECTION_CHANGED;
// Retire both listeners from the first callback. Its replacement must get
// a later asynchronous baseline without notifying existing listeners again.
void MMS_CALL ReplaceSelectionListener(void* context,const MmsEventV1* event){
    auto& w=*static_cast<SelectionEvents*>(context);
    const auto& api=w.api;
    if(!event||event->kind!=MMS_EVENT_TIMELINE_SELECTION_CHANGED||!w.first||
       api.unsubscribe(api.context,w.first)){w.invalid=true;return;}
    w.first=0;
    if(w.phase==1){
        w.firstSequence=event->sequence;
        if(!w.second||api.unsubscribe(api.context,w.second)){w.invalid=true;return;}
        w.second=0;
        const MmsEventSubscriptionDescV1 next{H<MmsEventSubscriptionDescV1>(),selectionMask,0,0,
                                              context,ReplaceSelectionListener};
        if(api.subscribe(api.context,&next,&w.first)||!w.first||w.phase!=1){w.invalid=true;return;}
        w.phase=2;
    }else if(w.phase==2&&event->sequence>w.firstSequence)w.phase=3;
    else w.invalid=true;
}
void MMS_CALL OnSelection(void* context,const MmsEventV1* event){
    auto& p=*static_cast<Plugin*>(context);
    auto& watch=p.observations;
    const auto rc=Guard([&]() -> MmsResult {
        if(Ready()||current!=&p||!watch.token||p.choice.invoking||!event||event->h.size!=sizeof(*event)||
           event->h.major!=1||event->h.minor||event->kind!=MMS_EVENT_TIMELINE_SELECTION_CHANGED||
           event->payloadVersion!=1||!event->payload.data||event->payload.bytes!=sizeof(watch.last)||
           event->sequence<=watch.sequence)return MMS_E_FAILED;
        // Copy the borrowed event, then read the business identities during
        // the callback. The host compares these copies after dispatch.
        std::memcpy(&watch.last,event->payload.data,sizeof(watch.last));
        MmsTimelineSelectionV1 view{H<MmsTimelineSelectionV1>()};
        watch.keys.resize(watch.last.keyCount);
        const auto r=p.selection.readTimeline(p.selection.context,&view,
            watch.keys.empty()?nullptr:watch.keys.data(),watch.last.keyCount);
        if(r||std::memcmp(&view,&watch.last,sizeof(view)))return MMS_E_FAILED;
        // Sample inside this event. An empty selection or a denied curve
        // read is a valid observation and supersedes any preceding success.
        watch.curveResult=MMS_E_NOT_READY;
        watch.curve={H<MmsUiCurveParametersV1>()};
        watch.curveResult=p.curveEdit.readParameters(p.curveEdit.context,&watch.curve);
        watch.sequence=event->sequence;
        ++watch.delivered;
        return MMS_OK;
    });
    if(rc)watch.invalid=true;
}
MmsResult MMS_CALL Stop(void* context) {
    return Guard([&]() -> MmsResult {
        auto& p=*static_cast<Plugin*>(context);
        if((p.expectStop&&!p.stopChecked)||p.observations.invalid||p.heldMotion||p.target.source||
           p.memberEvents.invalid||p.rowEvents.invalid)return MMS_E_FAILED;
        if(p.rowEvents.token){
            MmsEventSubscriptionStateV1 state{H<MmsEventSubscriptionStateV1>()};
            const auto& events=p.observations.api;
            MmsRowSelectionV1 view{H<MmsRowSelectionV1>()};
            const auto before=view;
            if(events.query(events.context,p.rowEvents.token,&state)!=MMS_E_NOT_FOUND||
               p.selection.readRows(p.selection.context,&view,nullptr,0)!=MMS_E_NOT_READY||
               std::memcmp(&before,&view,sizeof(view)))return MMS_E_FAILED;
            std::puts("Timeline DLL row retirement PASS");
        }
        if(p.memberEvents.token){
            MmsEventSubscriptionStateV1 state{H<MmsEventSubscriptionStateV1>()};
            const auto& events=p.observations.api;
            MmsModelSelectionV1 view{H<MmsModelSelectionV1>()};
            if(events.query(events.context,p.memberEvents.token,&state)!=MMS_E_NOT_FOUND||
               p.selection.readModelMembers(p.selection.context,&view,nullptr,0)!=MMS_E_NOT_READY)return MMS_E_FAILED;
            std::puts("Timeline DLL member retirement PASS");
        }
        if(p.observations.token){
            auto& w=p.observations;
            MmsEventSubscriptionStateV1 state{H<MmsEventSubscriptionStateV1>()};
            if(w.api.query(w.api.context,w.token,&state)!=MMS_E_NOT_FOUND)return MMS_E_FAILED;
            MmsEventSubscriptionDescV1 desc{H<MmsEventSubscriptionDescV1>(),selectionMask,0,0,&p,OnSelection};
            MmsHandle out=7;
            if(w.api.subscribe(w.api.context,&desc,&out)!=MMS_E_NOT_READY||out!=7)return MMS_E_FAILED;
            std::puts("Timeline DLL notification retirement PASS");
        }
        for(auto handle:p.geometryLeases){const auto r=p.geometry.releaseSnapshot(p.geometry.context,handle);if(r)return r;}
        p.geometryLeases.clear();
        for(auto handle:p.leases){const auto r=p.catalog.releaseSnapshot(p.catalog.context,handle);if(r)return r;}
        p.leases.clear();
        for(auto* handle:{&p.state.menu,&p.state.button,&p.state.command}){
            if(!*handle)continue;const auto r=p.ui.unregisterItem(p.ui.context,*handle);
            if(r&&r!=MMS_E_NOT_FOUND&&r!=MMS_E_STALE)return r;*handle=0;
        }
        return MMS_OK;
    });
}
void MMS_CALL Destroy(void* context) {auto* p=static_cast<Plugin*>(context);if(current==p)current=nullptr;delete p;}
MmsResult Preview(Plugin& p,const MmsUiPointerEventV1& e){
    if(p.previewRegion!=e.region)return MMS_OK;
    const auto at=e.localDip;
    const MmsUiPaintCommandV1 dot{MMS_UI_PAINT_FILL_RECT,p.previewColor,
        at.x-1.5,at.y-1.5,at.x+1.5,at.y+1.5};
    const MmsUiPaintListV1 list{H<MmsUiPaintListV1>(),e.target,e.geometryRevision,&dot,1};
    const auto r=p.paint.preview(p.paint.context,e.region,&list);
    if(r)++p.trace.invalid;
    return r;
}
MmsResult PanelMarqueePointer(Plugin&,const MmsUiPointerEventV1&);
MmsResult MarqueePointer(Plugin& p,const MmsUiPointerEventV1& event){
    if(p.marquee.panel)return PanelMarqueePointer(p,event);
    if(event.kind==MMS_UI_POINTER_CANCEL)return MMS_OK;
    auto& state=p.marquee;
    const auto& api=p.selection;
    const auto& grid=p.timeline;
    const auto reject=[&](const char* step,MmsResult result=MMS_E_FAILED){
        std::printf("Timeline DLL marquee rejected step=%s event=%u result=%d\n",step,event.kind,result);
        ++p.trace.invalid;
        return MMS_E_FAILED;
    };
    if(event.kind==MMS_UI_POINTER_DOWN){
        state.grid={H<MmsUiTimelineViewV1>()};
        state.source={H<MmsTimelineSelectionV1>()};
        if(grid.readView(grid.context,&event.target,event.geometryRevision,&state.grid)||
           state.grid.part!=MMS_UI_TIMELINE_GRID||
           api.readTimeline(api.context,&state.source,nullptr,0)||
           grid.bindPointer(grid.context,&state.grid,event.region))return reject("bind");
        const auto r=api.beginMarquee(api.context,event.region,&state.source,state.operation,&state.token);
        if(r||!state.token)return reject("begin",r);
    }
    if(event.kind==MMS_UI_POINTER_MOVE&&api.updatePanelMarquee(api.context,state.token,0,0)!=MMS_E_NOT_READY)
        return reject("native token accepted panel cell");
    MmsTimelineRangeV1 range{};
    uint32_t count=0;
    if(const auto r=api.readMarquee(api.context,state.token,&range,nullptr,0,&count))return reject("read",r);
    MmsResult outcome=53;
    if(api.readMarqueeResult(api.context,state.token,&outcome)!=MMS_E_BUSY||outcome!=53)
        return reject("live outcome");
    if(event.kind==MMS_UI_POINTER_MOVE){
        MmsUiTimelineCellV1 a{H<MmsUiTimelineCellV1>()},b{H<MmsUiTimelineCellV1>()};
        if(grid.locate(grid.context,&state.grid,range.firstFrame,range.firstRow,&a)||
           grid.locate(grid.context,&state.grid,range.lastFrame,range.lastRow,&b))return reject("locate");
        // Draw exactly the clipped cells reported by the service.
        const MmsUiPaintCommandV1 box{MMS_UI_PAINT_FILL_RECT,state.color,a.left,a.top,b.right,b.bottom};
        const MmsUiPaintListV1 list{H<MmsUiPaintListV1>(),event.target,event.geometryRevision,&box,1};
        if(const auto r=p.paint.preview(p.paint.context,event.region,&list))return reject("preview",r);
    }
    if(event.kind!=MMS_UI_POINTER_UP||state.plan==DraftPlan::Omit)return MMS_OK;
    if(state.plan==DraftPlan::Cancel)return api.cancelMarquee(api.context,state.token)?reject("cancel"):MMS_OK;
    if(const auto r=api.commitMarquee(api.context,state.token))return reject("commit",r);
    MmsTimelineSelectionV1 before{H<MmsTimelineSelectionV1>()};
    if(api.readTimeline(api.context,&before,nullptr,0)||std::memcmp(&before,&state.source,sizeof(before)))
        return reject("early publication");
    return state.plan==DraftPlan::FailAfterSubmit?MMS_E_FAILED:MMS_OK;
}
// Resolve the logical keys from the same scene sample as the group links.
// The UI range query below independently verifies the bound gesture.
MmsResult FoldedMembers(Plugin& p,const MmsUiTimelineCellV1& cell,std::vector<MmsSelectionKeyV1>& members){
    if(auto r=OpenSceneTimeline())return r;
    const auto& api=p.sceneTimeline;
    MmsModelTracksV1 sample{H<MmsModelTracksV1>()};
    std::vector<MmsModelTrackV1> tracks(32);
    std::vector<MmsModelTimelineKeyV1> keys(32);
    const auto read=[&]{
        return api.readModelTracks(api.context,&sample,tracks.data(),uint32_t(tracks.size()),keys.data(),uint32_t(keys.size()));
    };
    auto r=read();
    if(r==MMS_E_MEMORY&&(sample.count>tracks.size()||sample.view.keyCount>keys.size())){
        tracks.resize(sample.count);
        keys.resize(sample.view.keyCount);
        r=read();
    }
    if(r)return r;
    if(!sample.rowsRevision||sample.rowsRevision!=p.moveView.rowsRevision||sample.view.modelSlot!=cell.ownerSlot||
       sample.view.firstFrame!=p.moveView.firstFrame||sample.view.listScroll!=p.moveView.listScroll||
       sample.count>tracks.size()||sample.view.keyCount>keys.size())return MMS_E_STALE;
    // A replacement panel can pair each label with the exact occurrence
    // under the header without using the displayed text as an identity.
    MmsModelTrackLabelsV1 names{H<MmsModelTrackLabelsV1>(),sample.object,sample.rowsRevision,MMS_TIMELINE_TEXT_UTF8};
    if(auto result=api.readModelTrackLabels(api.context,&names,nullptr,0,nullptr,0))return result;
    if(names.count!=sample.count||names.groupCount!=sample.groupCount||cell.index>=names.groupCount)return MMS_E_STALE;
    std::vector<MmsModelTrackLabelV1> labels(names.count);
    std::vector<char> text(std::max(1u,names.byteCount));
    if(auto result=api.readModelTrackLabels(api.context,&names,labels.data(),uint32_t(labels.size()),
                                            text.data(),uint32_t(text.size())))return result;
    if(names.count!=sample.count||names.groupCount!=sample.groupCount||names.byteCount>text.size()||
       (labels[cell.index].flags&MMS_TIMELINE_LABEL_EXPANDED))return MMS_E_STALE;
    for(uint32_t i=0;i<sample.count;++i){
        const auto& t=tracks[i];
        const auto& label=labels[i];
        if(label.kind!=t.kind||label.index!=t.index||label.group!=t.group||
           uint64_t(label.offset)+label.primaryBytes+label.alternateBytes>names.byteCount)return MMS_E_STALE;
    }
    for(uint32_t i=0;i<sample.view.keyCount;++i){
        const auto& key=keys[i];
        if(key.frame!=cell.frame&&(!p.companion||key.frame!=p.companion))continue;
        if(std::any_of(tracks.begin(),tracks.begin()+sample.count,[&](const auto& t){
               return t.kind==key.kind&&t.index==key.index&&t.group==cell.index&&
                      t.row==cell.row&&(t.flags&MMS_TIMELINE_COLLAPSED);
           }))members.push_back({key.kind,sample.view.modelSlot,key.index,key.frame,0});
    }
    return members.empty()?MMS_E_NOT_FOUND:MMS_OK;
}
MmsResult MovePointer(Plugin& p,const MmsUiPointerEventV1& event){
    if(event.kind==MMS_UI_POINTER_CANCEL)return MMS_OK;
    const auto& timeline=p.timeline;
    const auto& api=p.timelineEdit;
    const auto reject=[&](){++p.trace.invalid;return MMS_E_FAILED;};
    if(event.kind==MMS_UI_POINTER_DOWN){
        p.moveView={H<MmsUiTimelineViewV1>()};
        if(timeline.readView(timeline.context,&event.target,event.geometryRevision,&p.moveView)||
            p.moveView.part!=MMS_UI_TIMELINE_GRID)return reject();
    }
    MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
    if(timeline.hitTest(timeline.context,&p.moveView,&event.localDip,&cell))return reject();
    if(event.kind==MMS_UI_POINTER_DOWN){
        uint32_t flags=0;
        const bool folded=cell.kind==MMS_UI_TIMELINE_GROUP&&(cell.flags&MMS_UI_TIMELINE_COLLAPSED);
        const auto read=api.readKey(api.context,&p.moveView,cell.frame,cell.row,&flags);
        if(folded ? read!=MMS_E_UNSUPPORTED||p.movePlan!=DraftPlan::Select :
           read||(flags&MMS_UI_TIMELINE_KEY_FIXED))return reject();
        if(p.movePlan==DraftPlan::Unselected){
            if(flags||timeline.bindPointer(timeline.context,&p.moveView,event.region))return reject();
            MmsHandle untouched=19;
            if(api.beginDraft(api.context,event.region,&untouched)!=MMS_E_CONFLICT||untouched!=19)return reject();
            return MMS_OK;
        }
        const bool select=p.movePlan==DraftPlan::Select;
        if(!select&&!(flags&MMS_TIMELINE_SELECTED))return reject();
        p.anchor=cell.frame;
        p.anchorRow=cell.row;
        if(timeline.bindPointer(timeline.context,&p.moveView,event.region))return reject();
        if(folded){
            MmsHandle untouched=19;
            if(api.beginDraft(api.context,event.region,&untouched)!=MMS_E_UNSUPPORTED||untouched!=19)return reject();
            const auto& service=p.selection;
            MmsTimelineSelectionV1 source{H<MmsTimelineSelectionV1>()};
            if(service.readTimeline(service.context,&source,nullptr,0))return reject();
            std::vector<MmsSelectionKeyV1> members;
            const auto append=[&](int32_t frame){
                const MmsTimelineRangeV1 range{frame,frame,cell.row,cell.row};
                const auto offset=members.size();
                uint32_t count=0;
                if(service.readTimelineRange(service.context,&source,&p.moveView,&range,nullptr,0,&count)||
                   !count||count>UINT32_MAX-offset)return false;
                members.resize(offset+count);
                return service.readTimelineRange(service.context,&source,&p.moveView,&range,
                           members.data()+offset,count,&count)==MMS_OK&&count==members.size()-offset;
            };
            if(!append(cell.frame)||(p.companion&&!append(p.companion)))return reject();
            std::vector<MmsSelectionKeyV1> fromScene;
            if(FoldedMembers(p,cell,fromScene)||fromScene.size()!=members.size())return reject();
            for(const auto& key:members)
                if(std::count_if(fromScene.begin(),fromScene.end(),[&](const auto& k){
                    return k.kind==key.kind&&k.ownerSlot==key.ownerSlot&&k.index==key.index&&k.frame==key.frame;
                })!=1)return reject();
            if(service.beginTimelineMove(service.context,event.region,&source,MMS_SELECTION_REPLACE,
                                         fromScene.data(),uint32_t(fromScene.size()),&p.move)||!p.move)return reject();
        }else if(select){
            // Resolve both keys against the bound row. No slot numbers or
            // private host records are needed to select a mixed-sign pair.
            const auto& service=p.selection;
            MmsTimelineSelectionV1 source{H<MmsTimelineSelectionV1>()};
            if(flags||service.readTimeline(service.context,&source,nullptr,0))return reject();
            MmsSelectionKeyV1 keys[2]{{cell.kind,cell.ownerSlot,cell.index,cell.frame,0}};
            if(p.companion){
                if(api.readKey(api.context,&p.moveView,p.companion,cell.row,&flags)||
                   (flags&MMS_UI_TIMELINE_KEY_FIXED))return reject();
                keys[1]=keys[0];
                keys[1].frame=p.companion;
            }
            const auto result=service.beginTimelineMove(service.context,event.region,&source,
                MMS_SELECTION_REPLACE,keys,p.companion?2:1,&p.move);
            if(result||!p.move)return reject();
        }else if(api.beginDraft(api.context,event.region,&p.move)||!p.move)return reject();
        MmsHandle sentinel=19;
        if(api.beginDraft(api.context,event.region,&sentinel)!=MMS_E_CONFLICT||sentinel!=19)return reject();
        return MMS_OK;
    }
    if(p.movePlan==DraftPlan::Unselected)return event.kind==MMS_UI_POINTER_UP?MMS_OK:reject();
    if(event.kind==MMS_UI_POINTER_UP&&p.movePlan==DraftPlan::MissingFinal)
        return api.commitDraft(api.context,p.move)==MMS_E_NOT_READY?MMS_OK:reject();
    // Snap odd destination frames away from zero. The original frame is
    // always reachable even when the source key itself lies off the grid.
    int32_t target=cell.frame;
    if(event.kind==MMS_UI_POINTER_UP&&p.movePlan==DraftPlan::Unchanged)target=p.anchor;
    if(target!=p.anchor&&target%2)target+=target<0?-1:1;
    if(api.updateDraft(api.context,p.move,target))return reject();
    if(event.kind!=MMS_UI_POINTER_UP||p.movePlan==DraftPlan::Omit)return MMS_OK;
    if(p.movePlan==DraftPlan::Cancel)return api.cancelDraft(api.context,p.move)?reject():MMS_OK;
    if(api.commitDraft(api.context,p.move))return reject();
    MmsResult outcome=61;
    if(api.readResult(api.context,p.move,&outcome)!=MMS_E_BUSY||outcome!=61)return reject();
    return p.movePlan==DraftPlan::FailAfterSubmit?MMS_E_FAILED:MMS_OK;
}
MmsResult DisplayPointer(Plugin& p,const MmsUiPointerEventV1& event);
MmsResult PanelCurvePointer(Plugin& p,const MmsUiPointerEventV1& event);
MmsResult PanelMovePointer(Plugin& p,const MmsUiPointerEventV1& event);
MmsResult DraftPointer(Plugin& p,const MmsUiPointerEventV1& event){
    const auto& api=p.curveEdit;
    const auto reject=[&](){++p.trace.invalid;return MMS_E_FAILED;};
    if(event.kind==MMS_UI_POINTER_CANCEL)return MMS_OK;
    if(event.kind==MMS_UI_POINTER_DOWN){
        MmsHandle untouched=0xabc;
        const auto other=p.curveHandle==MMS_UI_CURVE_FIRST?MMS_UI_CURVE_SECOND:MMS_UI_CURVE_FIRST;
        if(api.beginDraft(api.context,event.region,other,&untouched)!=MMS_E_NOT_FOUND||untouched!=0xabc)return reject();
        if(api.beginDraft(api.context,event.region,p.curveHandle,&p.draft)||!p.draft)return reject();
        if(api.beginDraft(api.context,event.region,p.curveHandle,&untouched)!=MMS_E_CONFLICT||untouched!=0xabc)return reject();
        return MMS_OK;
    }
    if(event.kind==MMS_UI_POINTER_UP&&p.draftPlan==DraftPlan::MissingFinal){
        if(api.commitDraft(api.context,p.draft)!=MMS_E_NOT_READY)return reject();
        return MMS_OK;
    }
    MmsUiCurveHitV1 hit{H<MmsUiCurveHitV1>()};
    if(p.curve.hitTest(p.curve.context,&p.draftView,&event.localDip,&hit))return reject();
    // Give the plugin its own snapping policy so forwarding the raw pointer
    // to the native editor would produce different keys.
    if(p.draftView.mode==MMS_UI_CURVE_RATE){
        hit.value.x=std::min(127.,4.*std::round(hit.value.x/4.));
        hit.value.y=std::min(127.,4.*std::round(hit.value.y/4.));
    }else{
        hit.value.x=std::round(hit.value.x*4.)/4.;
        hit.value.y=std::round(hit.value.y*4.)/4.;
    }
    if(event.kind==MMS_UI_POINTER_MOVE){
        const MmsUiGeometryPointV1 invalid{p.draftView.xMax+1.,hit.value.y};
        if(api.updateDraft(api.context,p.draft,&invalid)!=MMS_E_ARGUMENT||
           api.commitDraft(api.context,p.draft)!=MMS_E_NOT_READY)return reject();
    }else if(p.draftPlan==DraftPlan::Unchanged){
        hit.value=p.draftView.controls[p.curveHandle-1].value;
    }
    if(api.updateDraft(api.context,p.draft,&hit.value))return reject();
    if(event.kind!=MMS_UI_POINTER_UP||p.draftPlan==DraftPlan::Omit)return MMS_OK;
    if(p.draftPlan==DraftPlan::Cancel)return api.cancelDraft(api.context,p.draft)?reject():MMS_OK;
    if(api.commitDraft(api.context,p.draft))return reject();
    if(api.commitDraft(api.context,p.draft)!=MMS_E_CONFLICT||
       api.updateDraft(api.context,p.draft,&hit.value)!=MMS_E_CONFLICT)return reject();
    MmsResult outcome=61;
    if(api.readResult(api.context,p.draft,&outcome)!=MMS_E_BUSY||outcome!=61)return reject();
    return p.draftPlan==DraftPlan::FailAfterSubmit?MMS_E_FAILED:MMS_OK;
}
// Copy only value fields. The service owns both callback arguments and the
// probe may receive CANCEL before an explicit unregister returns.
MmsResult MMS_CALL Pointer(void* user,const MmsUiPointerEventV1* event,uint32_t* disposition) {
    if(!user||user!=current||!event||!disposition)return MMS_E_ARGUMENT;
    auto& p=*static_cast<Plugin*>(user);auto& t=p.trace;
    if(GetCurrentThreadId()!=p.thread||event->h.size!=sizeof(*event)||event->h.major!=1||
       event->h.minor||event->reserved||!event->region||t.count>=_countof(t.events)){
        ++t.invalid;return MMS_E_FAILED;
    }
    const bool handled=event->region==p.handler;
    *disposition=handled?MMS_UI_INPUT_HANDLED:MMS_UI_INPUT_PASS;
    if(event->kind==MMS_UI_POINTER_MOVE&&p.previewRegion)
        if(const auto r=Preview(p,*event))return r;
    if(p.measuring&&event->kind==MMS_UI_POINTER_MOVE){
        if(!handled||t.count!=1||event->geometryRevision!=t.events[0].geometryRevision||
           event->target.element!=t.events[0].target.element)return MMS_E_FAILED;
        ++p.moves;
        if(event->region==p.panelMove.region)return PanelMovePointer(p,*event);
        if(event->region==p.panelCurve.region)return PanelCurvePointer(p,*event);
        if(event->region==p.display.region)return DisplayPointer(p,*event);
        if(event->region==p.marquee.region)return MarqueePointer(p,*event);
        if(event->region==p.moveRegion)return MovePointer(p,*event);
        if(p.draftPlan!=DraftPlan::Off&&event->region==p.curveRegion)return DraftPointer(p,*event);
        return MMS_OK;
    }
    t.events[t.count++]=*event;
    if(event->kind==p.failEvent)return MMS_E_FAILED;
    if(event->region==p.panelMove.region&&event->kind!=MMS_UI_POINTER_DOWN)return PanelMovePointer(p,*event);
    if(event->region==p.panelCurve.region&&event->kind!=MMS_UI_POINTER_DOWN)return PanelCurvePointer(p,*event);
    if(event->region==p.display.region&&event->kind!=MMS_UI_POINTER_DOWN)return DisplayPointer(p,*event);
    if(event->region==p.marquee.region&&event->kind!=MMS_UI_POINTER_DOWN)return MarqueePointer(p,*event);
    if(event->region==p.moveRegion&&event->kind!=MMS_UI_POINTER_DOWN)return MovePointer(p,*event);
    const bool draft=p.draftPlan!=DraftPlan::Off&&event->region==p.curveRegion;
    if(draft&&event->kind!=MMS_UI_POINTER_DOWN)return DraftPointer(p,*event);
    if(event->kind!=MMS_UI_POINTER_DOWN)return MMS_OK;
    auto& api=p.input;
    if(p.checkNested){
        MmsUiInputRegionV1 nested{H<MmsUiInputRegionV1>(),event->target,event->geometryRevision,
                                 0,0,1,1,&p,Pointer};
        MmsHandle added=0;
        t.add=api.registerRegion(api.context,&nested,&added);
        t.update=api.updateRegion(api.context,event->region,&nested);
        t.remove=api.unregisterRegion(api.context,event->region);
        if(added)++t.invalid;
    }
    if(p.capture)t.capture=api.capturePointer(api.context,event->region);
    if(p.focus)t.focus=api.requestFocus(api.context,event->region);
    if(event->region==p.panelMove.region)return PanelMovePointer(p,*event);
    if(event->region==p.panelCurve.region)return PanelCurvePointer(p,*event);
    if(event->region==p.display.region)return DisplayPointer(p,*event);
    if(event->region==p.marquee.region)return MarqueePointer(p,*event);
    if(event->region==p.moveRegion)return MovePointer(p,*event);
    if(event->region==p.timelineRegion){
        const auto& timeline=p.timeline;
        MmsUiTimelineViewV1 view{H<MmsUiTimelineViewV1>()};
        MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
        if(const auto r=timeline.readView(timeline.context,&event->target,event->geometryRevision,&view))return r;
        if(const auto r=timeline.hitTest(timeline.context,&view,&event->localDip,&cell))return r;
        if(view.part!=MMS_UI_TIMELINE_GRID||cell.kind!=MMS_TIMELINE_CAMERA||cell.frame!=view.firstFrame)
            return MMS_E_FAILED;
        if(const auto r=timeline.bindPointer(timeline.context,&view,event->region))return r;
        if(timeline.bindPointer(timeline.context,&view,event->region)!=MMS_E_CONFLICT)return MMS_E_FAILED;
    }
    if(event->region==p.curveRegion){
        const auto& curve=p.curve;
        MmsUiCurveViewV1 view{H<MmsUiCurveViewV1>()};
        MmsUiCurveHitV1 hit{H<MmsUiCurveHitV1>()};
        if(const auto r=curve.readView(curve.context,&event->target,event->geometryRevision,&view))return r;
        if(const auto r=curve.hitTest(curve.context,&view,&event->localDip,&hit))return r;
        if(hit.handle!=p.curveHandle)return MMS_E_FAILED;
        if(const auto r=curve.bindPointer(curve.context,&view,event->region))return r;
        if(curve.bindPointer(curve.context,&view,event->region)!=MMS_E_CONFLICT)return MMS_E_FAILED;
        if(draft){
            p.draftView=view;
            return DraftPointer(p,*event);
        }
    }
    return Preview(p,*event);
}
MmsResult TrackLease(Plugin& p,MmsHandle handle) {
    try {p.leases.push_back(handle);return MMS_OK;}
    catch(...){p.catalog.releaseSnapshot(p.catalog.context,handle);return MMS_E_MEMORY;}
}
}

extern "C" MmsResult MMS_CALL MMSPluginGetApi(uint32_t major,uint32_t minor,uint32_t bytes,MmsPluginApiV1* out) {
    if(!out||bytes<sizeof(*out))return MMS_E_ARGUMENT;
    if(major!=1||minor)return MMS_E_VERSION;
    *out={H<MmsPluginApiV1>(),Create,Start,Event,Stop,Destroy};return MMS_OK;
}
// Resolve a registration by track and frame without changing the cursor or
// selection. Only the SDK, a copied digest and the public query cross this DLL.
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiBoneValues(uint32_t bone, int32_t frame,
    uint32_t retain, MmsSignedBoneValuesV1* out, MmsBoneMotionInfoV1* info) {
    if(const auto r=Ready())return r;
    if(!out||!info)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        mms::sdk::EvaluationBoneMotionServices service;
        mms::sdk::EvaluationBoneMotionSource source;
        if(const auto r=service.Query(current->host,service))return r;
        if(const auto r=service.Capture(source))return r;
        if(const auto r=source.Info(*info))return r;
        MmsBoneMotionTrackV1 track{};
        if(const auto r=source.TrackAt(bone,track))return r;
        std::vector<MmsBoneMotionKeyV1> keys;
        if(const auto r=source.ReadKeys(track.firstKey,track.keyCount,keys))return r;
        const auto it=std::find_if(keys.begin(),keys.end(),[&](const auto& key){return key.frame==frame;});
        if(it==keys.end())return MMS_E_NOT_FOUND;
        const auto index=track.firstKey+uint32_t(it-keys.begin());
        if(const auto r=mms::sdk::ReadSignedBoneValues(source,index,*out))return r;
        if(out->bone.lo!=track.bone.lo||out->bone.hi!=track.bone.hi||out->frame!=frame)return MMS_E_FAILED;
        if(retain)if(const auto r=source.Retain(current->heldMotion))return r;
        return source.Release();
    });
}
static MmsResult ReadBoneAxis(uint32_t bone, uint32_t axis, MmsBoneCurveInfoV1* info,
    MmsBoneCurvePageV1* out, MmsBoneCurveHandleV1* target) {
    if(const auto r=Ready())return r;
    if(!info||!out)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        using namespace mms::sdk;
        EvaluationBoneMotionServices service;
        EvaluationBoneMotionSource registration;
        if(const auto r=EvaluationBoneMotionServices::Query(current->host,service))return r;
        if(const auto r=service.Capture(registration))return r;
        MmsBoneMotionInfoV1 model{};
        MmsBoneMotionTrackV1 track{};
        if(const auto r=registration.Info(model))return r;
        if(const auto r=registration.TrackAt(bone,track))return r;
        if(const auto r=registration.Release())return r;
        const auto& api=service.api();
        const MmsEvaluationSourceQueryV1 request{H<MmsEvaluationSourceQueryV1>(),model.object};
        MmsHandle sampling{};
        if(const auto r=api.createSource(api.context,&request,&sampling))return r;
        const auto read=[&]() -> MmsResult {
            MmsEvaluationBoneV1 channel{};
            if(const auto r=api.boneAt(api.context,sampling,bone,&channel))return r;
            if(const auto r=ReadBoneCurveInfo(api,sampling,bone,*info))return r;
            if(channel.id.lo!=info->bone.lo||channel.id.hi!=info->bone.hi||
               info->bone.lo!=track.bone.lo||info->bone.hi!=track.bone.hi)return MMS_E_FAILED;
            // The move bone in the model fixture has a parent selector. Its
            // authored channels are readable, but a local-only sample is not.
            MmsBoneChannelsV1 pose{};
            if(!(channel.flags&MMS_EVALUATION_BONE_EXTERNAL_PARENT)||
               api.sampleBone(api.context,sampling,channel.id,{1,30},&pose)!=MMS_E_UNSUPPORTED)return MMS_E_FAILED;
            if(!info->flags){*out={};return MMS_OK;}
            return ReadBoneCurvePage(api,sampling,bone,info->bone,axis,0,*out);
        };
        const auto result=read();
        if(target&&!result&&out->keyCount>=2){
            MmsEvaluationSourceInfoV1 identity{};
            const auto rc=api.describeSource(api.context,sampling,&identity);
            if(rc||!identity.hostRevision){api.release(api.context,sampling);return rc?rc:MMS_E_FAILED;}
            auto& session=current->target;
            session.sampling=api;
            session.source=sampling;
            session.revision=identity.hostRevision;
            session.committed=false;
            *target={H<MmsBoneCurveHandleV1>(),identity.object,track.bone,axis,MMS_BONE_CURVE_OUTGOING,
                     out->keys[0].frame,out->keys[1].frame,double(out->keys[0].frame),out->keys[0].value};
            return MMS_OK;
        }
        const auto released=api.release(api.context,sampling);
        return result?result:target?MMS_E_NOT_FOUND:released;
    });
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiBoneCurveAxis(uint32_t bone, uint32_t axis,
    MmsBoneCurveInfoV1* info, MmsBoneCurvePageV1* out) {
    return ReadBoneAxis(bone,axis,info,out,nullptr);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiTargetCurveAccess(){
    if(const auto r=Ready())return r;
    auto& p=*current;
    MmsBoneCurveEditApiV1 table{H<MmsBoneCurveEditApiV1>()};
    const auto before=table;
    const auto query=[&](uint32_t minor,uint32_t size){
        return p.host.queryService(p.host.context,S(MMS_BONE_CURVE_EDIT_SERVICE),1,minor,size,&table);
    };
    const auto result=query(0,sizeof(table));
    if(result)return !std::memcmp(&before,&table,sizeof(table))?result:MMS_E_FAILED;
    if(table.h.size!=sizeof(table)||table.h.major!=1||table.h.minor||!table.context||
       !table.preview||!table.stage||p.state.editGate)return MMS_E_FAILED;
    p.target.api=table;
    table=before;
    if(query(1,sizeof(table))!=MMS_E_VERSION||std::memcmp(&before,&table,sizeof(table))||
       query(0,sizeof(table)-1)!=MMS_E_ARGUMENT||std::memcmp(&before,&table,sizeof(table)))return MMS_E_FAILED;
    return MMS_OK;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiTargetCurveCapture(uint32_t bone,
        uint32_t axis,MmsBoneCurveHandleV1* out){
    if(const auto r=Ready())return r;
    auto& target=current->target;
    if(!out||!target.api.preview||target.source)return MMS_E_ARGUMENT;
    MmsBoneCurveInfoV1 info{};
    MmsBoneCurvePageV1 page{};
    if(const auto r=ReadBoneAxis(bone,axis,&info,&page,out))return r;
    return Guard([&]() -> MmsResult {
        auto& api=target.api;
        if(api.stage(api.context,0,target.source,out)!=MMS_E_BUSY)return MMS_E_FAILED;
        MmsBoneCurvePreviewV1 value{H<MmsBoneCurvePreviewV1>()};
        value.value=37.;
        const auto before=value;
        MmsResult preview{},stage{};
        std::thread worker([&]{
            preview=api.preview(api.context,target.source,out,&value);
            stage=api.stage(api.context,0,target.source,out);
        });
        worker.join();
        return preview==MMS_E_THREAD&&stage==MMS_E_THREAD&&!std::memcmp(&before,&value,sizeof(value))?
            MMS_OK:MMS_E_FAILED;
    });
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiTargetCurvePreview(const MmsBoneCurveHandleV1* request,
        MmsBoneCurvePreviewV1* out){
    if(const auto r=Ready())return r;
    auto& t=current->target;
    if(!t.source)return MMS_E_NOT_READY;
    return t.api.preview(t.api.context,t.source,request,out);
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiTargetCurveCommand(const MmsBoneCurveHandleV1* request,
        DraftPlan plan){
    if(const auto r=Ready())return r;
    auto& p=*current;
    auto& t=p.target;
    if(!t.source||!request||(plan!=DraftPlan::Submit&&plan!=DraftPlan::Cancel))return MMS_E_ARGUMENT;
    if(t.plan!=DraftPlan::Off)return MMS_E_BUSY;
    if(t.committed){
        // Refresh only the transaction revision. The old sampling source
        // must still be rejected at stage, independent of begin's gate.
        auto& api=t.sampling;
        const MmsEvaluationSourceQueryV1 q{H<MmsEvaluationSourceQueryV1>(),request->model};
        MmsHandle latest{};
        if(const auto r=api.createSource(api.context,&q,&latest))return r;
        MmsEvaluationSourceInfoV1 info{};
        const auto rc=api.describeSource(api.context,latest,&info);
        if(api.release(api.context,latest)||rc)return MMS_E_FAILED;
        t.revision=info.hostRevision;
    }
    t.request=*request;
    t.plan=plan;
    t.invoking=false;
    const auto r=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
    t.plan=DraftPlan::Off;
    return t.invoking?r:MMS_E_FAILED;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiTargetCurveRelease(){
    if(const auto r=Ready())return r;
    auto& t=current->target;
    if(!t.source||t.plan!=DraftPlan::Off)return MMS_E_NOT_READY;
    const auto r=t.sampling.release(t.sampling.context,t.source);
    if(!r)t.source=0;
    return r;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiReadHeldBoneValues(uint32_t index, MmsSignedBoneValuesV1* out) {
    if(const auto r=Ready())return r;
    if(!out||!current->heldMotion)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        auto& source=current->heldMotion;
        const auto api=source.api();
        const auto handle=source.get();
        MmsResult result=MMS_E_FAILED;
        std::thread worker([&]{
            result=mms::sdk::ReadSignedBoneValues(source,index,*out);
            if(result==MMS_OK)result=source.Release();
        });
        worker.join();
        if(result)return result;
        return api.queryData(api.context,handle,index,S(MMS_EVALUATION_DATA_SIGNED_BONE_VALUES),nullptr,0)
            ==MMS_E_NOT_FOUND?MMS_OK:MMS_E_FAILED;
    });
}
static MmsResult CheckSelectorRow(MmsString id,uint32_t expected){
    auto& ui=current->ui;
    MmsValue row{};MmsHandle lease=0;
    if(auto r=ui.readProperty(ui.context,id,{},&row,&lease))return r;
    if(lease)ui.releaseValue(ui.context,lease);
    if(!lease||row.type!=MMS_VALUE_UINT||row.components||row.value.unsignedValue!=expected)return MMS_E_FAILED;
    return ui.stageProperty(ui.context,0,id,{},&row)==MMS_E_ARGUMENT?MMS_OK:MMS_E_FAILED;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiAccessoryRow(uint32_t expected) {
    if(const auto r=Ready())return r;
    return Guard([&] {return CheckSelectorRow(S("mms.property.accessory.selected"),expected);});
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiModelRows(uint32_t selected,uint32_t remembered) {
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        if(auto r=CheckSelectorRow(S("mms.property.model.selected"),selected))return r;
        return CheckSelectorRow(S("mms.property.model.remembered_row"),remembered);
    });
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiCatalogProbeState(ProbeState* out) {
    if(const auto r=Ready())return r;if(!out||out->size!=sizeof(*out))return MMS_E_ARGUMENT;
    *out=current->state;return MMS_OK;
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiCatalogProbeCapabilities(MmsUiCatalogCapabilitiesV1* out) {
    if(const auto r=Ready())return r;
    return Guard([&]{return current->catalog.getCapabilities(current->catalog.context,out);});
}
extern "C" MmsResult MMS_CALL UiInputPlan(MmsHandle handler,uint32_t capture,uint32_t focus,uint32_t checkNested,uint32_t failEvent,uint32_t expectStop){
    if(const auto r=Ready())return r;
    auto& p=*current;
    p.handler=handler;p.capture=capture!=0;p.focus=focus!=0;p.checkNested=checkNested!=0;
    p.failEvent=failEvent;
    p.expectStop=expectStop!=0;
    p.trace={sizeof(InputTrace),0,MMS_E_FAILED,MMS_E_FAILED,MMS_E_FAILED,MMS_E_FAILED,MMS_E_FAILED};
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiInputMeasure(uint32_t start,uint32_t* count){
    if(const auto r=Ready())return r;
    if(!count||start>1)return MMS_E_ARGUMENT;
    if(start)current->moves=0;
    current->measuring=start!=0;
    *count=current->moves;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiInputTrace(InputTrace* out){
    if(const auto r=Ready())return r;
    if(!out||out->size!=sizeof(*out))return MMS_E_ARGUMENT;
    *out=current->trace;return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiInputRegion(MmsHandle existing,const MmsUiInputRegionV1* spec,MmsHandle* out){
    if(const auto r=Ready())return r;
    if(!spec)return MMS_E_ARGUMENT;
    auto region=*spec;region.user=current;region.onPointer=Pointer;
    auto& api=current->input;
    return existing?api.updateRegion(api.context,existing,&region):api.registerRegion(api.context,&region,out);
}
extern "C" MmsResult MMS_CALL UiInputRemove(MmsHandle region){
    if(const auto r=Ready())return r;
    auto& api=current->input;return api.unregisterRegion(api.context,region);
}
extern "C" MmsResult MMS_CALL UiInputRelease(MmsHandle region){
    if(const auto r=Ready())return r;
    auto& api=current->input;return api.releasePointer(api.context,region);
}
extern "C" MmsResult MMS_CALL UiInvalidatePanelMapping(const MmsUiTargetRefV1* target,uint64_t revision){
    if(const auto r=Ready())return r;
    auto& p=*current;
    auto& d=p.panelMove;
    if(!p.displayView||!d.region||d.model)return MMS_E_NOT_READY;
    if(auto r=p.input.invalidatePanelMapping(p.input.context,target,revision))return r;
    // Switch to a compact view with camera last, then scroll it one frame.
    d.layout={10.,5.,d.layout.first+1,{2,0,1}};
    InvalidateRect(p.displayView,nullptr,FALSE);
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiWorkspaceAccess(){
    if(const auto r=Ready())return r;
    const auto& host=current->host;
    const auto query=[&](uint32_t minor,uint32_t bytes,MmsUiWorkspaceApiV1& table){
        return host.queryService(host.context,S(MMS_UI_WORKSPACE_SERVICE),1,minor,bytes,&table);
    };
    MmsUiWorkspaceApiV1 table{H<MmsUiWorkspaceApiV1>()};
    const auto sentinel=table;
    if(const auto r=query(0,sizeof(table),table)){
        if(std::memcmp(&table,&sentinel,sizeof(table)))return MMS_E_FAILED;
        return r;
    }
    if(table.h.size!=sizeof(table)||table.h.major!=1||table.h.minor||!table.context||
       !table.queryCanvas||!table.mountCanvas||!table.presentCanvas||!table.releaseCanvas||
       !table.previewCanvas||!table.queryRegions||!table.acquireRegion||!table.releaseRegion||
       !table.openFloatingWindow||!table.closeFloatingWindow||!table.setFloatingBounds||
       !table.queryFloatingWindow||!table.savePreset||!table.applyPreset||!table.deletePreset||
       !table.listPresets||!table.exportPresetJson||!table.importPresetJson||
       !table.queryDockTree||!table.setDockTree||!table.dockPanel||
       !table.setSplitRatio||!table.setActiveTab)return MMS_E_VERSION;
    auto rejected=sentinel;
    if(query(0,offsetof(MmsUiWorkspaceApiV1,previewCanvas),rejected)!=MMS_E_ARGUMENT||
       std::memcmp(&rejected,&sentinel,sizeof(rejected))||
       query(1,sizeof(rejected),rejected)!=MMS_E_VERSION||
       std::memcmp(&rejected,&sentinel,sizeof(rejected)))return MMS_E_FAILED;
    current->workspace=table;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiCanvasQuery(const MmsUiTargetRefV1* target,uint64_t geometry,MmsUiCanvasStateV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.queryCanvas?api.queryCanvas(api.context,target,geometry,out):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiCanvasMount(const MmsUiPaintListV1* list,uint64_t revision,MmsHandle* out){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    if(!list)return MMS_E_ARGUMENT;
    const MmsUiCanvasFrameV1 frame{H<MmsUiCanvasFrameV1>(),*list,revision};
    return api.mountCanvas?api.mountCanvas(api.context,&frame,current,Pointer,out):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiCanvasPresent(MmsHandle handle,const MmsUiPaintListV1* list,uint64_t revision){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    if(!list)return MMS_E_ARGUMENT;
    const MmsUiCanvasFrameV1 frame{H<MmsUiCanvasFrameV1>(),*list,revision};
    return api.presentCanvas?api.presentCanvas(api.context,handle,&frame):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiCanvasPresentParts(MmsHandle handle,const MmsUiPaintListV1* list,uint64_t revision,
                                                   const MmsUiCanvasPartV1* parts,uint32_t partCount){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    if(!list)return MMS_E_ARGUMENT;
    const MmsUiCanvasFrameV1 frame{H<MmsUiCanvasFrameV1>(),*list,revision,parts,partCount,0};
    return api.presentCanvas?api.presentCanvas(api.context,handle,&frame):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiCanvasRelease(MmsHandle handle){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.releaseCanvas?api.releaseCanvas(api.context,handle):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceQueryRegions(uint32_t* supported,uint32_t* hidden,uint32_t* owned){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.queryRegions?api.queryRegions(api.context,supported,hidden,owned):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceAcquireRegion(uint32_t region,MmsHandle* out){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.acquireRegion?api.acquireRegion(api.context,region,out):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceReleaseRegion(MmsHandle lease){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.releaseRegion?api.releaseRegion(api.context,lease):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceOpenFloating(const MmsUiFloatingWindowDescV1* desc,MmsHandle* out){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.openFloatingWindow?api.openFloatingWindow(api.context,desc,out):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceCloseFloating(MmsHandle window){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.closeFloatingWindow?api.closeFloatingWindow(api.context,window):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceSetFloatingBounds(MmsHandle window,int32_t x,int32_t y,
                                                           uint32_t width,uint32_t height,uint32_t flags){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.setFloatingBounds?api.setFloatingBounds(api.context,window,x,y,width,height,flags):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceQueryFloating(MmsHandle window,MmsUiFloatingWindowStateV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.queryFloatingWindow?api.queryFloatingWindow(api.context,window,out):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceFloatingViewInfo(HWND* outParent,uint32_t* outDpi){
    if(const auto r=Ready())return r;
    if(outParent)*outParent=current->displayView?GetParent(current->displayView):nullptr;
    if(outDpi)*outDpi=current->panelDpi;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiWorkspaceSavePreset(MmsString name){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.savePreset?api.savePreset(api.context,name):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceApplyPreset(MmsString name){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.applyPreset?api.applyPreset(api.context,name):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceDeletePreset(MmsString name){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.deletePreset?api.deletePreset(api.context,name):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceListPresets(MmsUiWorkspacePresetInfoV1* out,uint32_t cap,uint32_t* count){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.listPresets?api.listPresets(api.context,out,cap,count):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceExportPresetJson(MmsString name,char* out,uint32_t cap,uint32_t* written){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.exportPresetJson?api.exportPresetJson(api.context,name,out,cap,written):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceImportPresetJson(MmsString name,MmsString json){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.importPresetJson?api.importPresetJson(api.context,name,json):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceQueryDockTree(MmsUiDockTreeInfoV1* info,MmsUiDockNodeV1* nodes,uint32_t cap,uint32_t* count){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.queryDockTree?api.queryDockTree(api.context,info,nodes,cap,count):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceSetDockTree(const MmsUiDockNodeV1* nodes,uint32_t count,uint64_t expectedRev){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.setDockTree?api.setDockTree(api.context,nodes,count,expectedRev):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceDockPanel(MmsString elementId,uint32_t targetNodeId,uint32_t zone,float splitRatio,uint32_t* outNodeId){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.dockPanel?api.dockPanel(api.context,elementId,targetNodeId,zone,splitRatio,outNodeId):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceSetSplitRatio(uint32_t splitNodeId,float ratio){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.setSplitRatio?api.setSplitRatio(api.context,splitNodeId,ratio):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiWorkspaceSetActiveTab(uint32_t tabGroupNodeId,uint32_t activeIndex,uint32_t flags){
    if(const auto r=Ready())return r;
    const auto& api=current->workspace;
    return api.setActiveTab?api.setActiveTab(api.context,tabGroupNodeId,activeIndex,flags):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellAccess(){
    if(const auto r=Ready())return r;
    const auto& host=current->host;
    MmsUiShellApiV1 table{H<MmsUiShellApiV1>()};
    const auto sentinel=table;
    if(const auto r=host.queryService(host.context,S(MMS_UI_SHELL_SERVICE),1,0,sizeof(table),&table)){
        if(std::memcmp(&table,&sentinel,sizeof(table)))return MMS_E_FAILED;
        return r;
    }
    if(table.h.size!=sizeof(table)||table.h.major!=1||table.h.minor||!table.context||
       !table.registerShell||!table.unregisterShell||!table.activateShell||
       !table.deactivateShell||!table.setViewport||!table.queryState||
       !table.listPanels||!table.mountPanel||!table.unmountPanel||!table.focusPanel||
       !table.queryViewportSurfaceCaps||!table.acquireViewportSurface||!table.releaseViewportSurface)return MMS_E_VERSION;
    current->shell=table;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiShellRegister(uint32_t flags,MmsResult activateResult,MmsHandle* out){
    if(const auto r=Ready())return r;
    auto& api=current->shell;
    if(!api.registerShell)return MMS_E_NOT_READY;
    current->shellActivateResult=activateResult;
    const std::string id=current->id+".shell.probe";
    MmsUiShellDescV1 desc{H<MmsUiShellDescV1>(),S(id.c_str()),current,flags,0};
    desc.onActivate=[](void* u,uintptr_t mw)->MmsResult{
        auto& p=*static_cast<Plugin*>(u);
        p.shellSeenMain=mw;
        return p.shellActivateResult;
    };
    desc.onDeactivate=[](void* u,uint32_t reason){
        auto& p=*static_cast<Plugin*>(u);
        ++p.shellDeactivateCount;p.shellLastReason=reason;
    };
    if(flags&MMS_UI_SHELL_CUSTOM_NCHITTEST){
        desc.onNcHitTest=[](void*,int32_t sx,int32_t sy)->int32_t{
            if(sx==111&&sy==222)return MMS_UI_NCHIT_CAPTION;
            if(sx==333&&sy==444)return MMS_UI_NCHIT_BOTTOMRIGHT;
            if(sx==555&&sy==666)return 999;
            return MMS_UI_NCHIT_DEFAULT;
        };
    }
    if(flags&MMS_UI_SHELL_VIEWPORT_INPUT_POLICY){
        desc.onViewportInput=[](void*,uint32_t msg,int32_t cx,int32_t,uint32_t)->uint32_t{
            return (msg==WM_LBUTTONDOWN&&cx<200)?MMS_UI_SHELL_INPUT_CONSUME:MMS_UI_SHELL_INPUT_PASS_THROUGH;
        };
    }
    return api.registerShell(api.context,&desc,out);
}
extern "C" MmsResult MMS_CALL UiShellSetActivateResult(MmsResult r){
    if(const auto err=Ready())return err;
    current->shellActivateResult=r;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiShellActivate(MmsHandle h){
    if(const auto r=Ready())return r;
    return current->shell.activateShell?current->shell.activateShell(current->shell.context,h):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellDeactivate(MmsHandle h){
    if(const auto r=Ready())return r;
    return current->shell.deactivateShell?current->shell.deactivateShell(current->shell.context,h):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellUnregister(MmsHandle h){
    if(const auto r=Ready())return r;
    return current->shell.unregisterShell?current->shell.unregisterShell(current->shell.context,h):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellSetViewport(MmsHandle h,const MmsUiShellViewportV1* vp){
    if(const auto r=Ready())return r;
    return current->shell.setViewport?current->shell.setViewport(current->shell.context,h,vp):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellQueryState(MmsUiShellStateV1* out){
    if(const auto r=Ready())return r;
    return current->shell.queryState?current->shell.queryState(current->shell.context,out):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellListPanels(MmsHandle h,MmsUiShellPanelInfoV1* out,uint32_t cap,uint32_t* count){
    if(const auto r=Ready())return r;
    return current->shell.listPanels?current->shell.listPanels(current->shell.context,h,out,cap,count):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellMountPanel(MmsHandle h,MmsString id,uintptr_t parent,
                                                const MmsUiRectV1* bounds,uint32_t dpi,uint32_t visible){
    if(const auto r=Ready())return r;
    return current->shell.mountPanel?current->shell.mountPanel(current->shell.context,h,id,parent,bounds,dpi,visible):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellUnmountPanel(MmsHandle h,MmsString id){
    if(const auto r=Ready())return r;
    return current->shell.unmountPanel?current->shell.unmountPanel(current->shell.context,h,id):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiLegacyCoordRawApis(
        const MmsUiGeometryApiV1** outGeo,const MmsUiTimelineApiV1** outTl,
        const MmsUiCurveApiV1** outCurve,const MmsUiCanvasGeometryApiV1** outCanvas){
    if(const auto r=Ready())return r;
    if(outGeo)*outGeo=current->geometry.resolve?&current->geometry:nullptr;
    if(outTl)*outTl=current->timeline.readView?&current->timeline:nullptr;
    if(outCurve)*outCurve=current->curve.readView?&current->curve:nullptr;
    if(outCanvas)*outCanvas=current->canvasGeometry.readMap?&current->canvasGeometry:nullptr;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiShellFocusPanel(MmsHandle h,MmsString id){
    if(const auto r=Ready())return r;
    return current->shell.focusPanel?current->shell.focusPanel(current->shell.context,h,id):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellQueryViewportSurfaceCaps(MmsHandle h,uint32_t* capsMask,uint64_t* devGen){
    if(const auto r=Ready())return r;
    return current->shell.queryViewportSurfaceCaps?current->shell.queryViewportSurfaceCaps(current->shell.context,h,capsMask,devGen):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellAcquireViewportSurface(MmsHandle h,MmsUiShellViewportSurfaceV1* out){
    if(const auto r=Ready())return r;
    return current->shell.acquireViewportSurface?current->shell.acquireViewportSurface(current->shell.context,h,out):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiShellReleaseViewportSurface(MmsHandle h,MmsHandle lease){
    if(const auto r=Ready())return r;
    return current->shell.releaseViewportSurface?current->shell.releaseViewportSurface(current->shell.context,h,lease):MMS_E_NOT_READY;
}
extern "C" MmsResult MMS_CALL UiPaintCreate(const MmsUiTargetRefV1* target,uint64_t revision,MmsHandle* out){
    if(const auto r=Ready())return r;
    auto& api=current->paint;return api.createLayer(api.context,target,revision,out);
}
extern "C" MmsResult MMS_CALL UiPaintSubmit(MmsHandle layer,const MmsUiPaintListV1* list){
    if(const auto r=Ready())return r;
    auto& api=current->paint;return api.submit(api.context,layer,list);
}
extern "C" MmsResult MMS_CALL UiPaintDestroy(MmsHandle layer){
    if(const auto r=Ready())return r;
    auto& api=current->paint;return api.destroyLayer(api.context,layer);
}
extern "C" MmsResult MMS_CALL UiPaintPreviewRegion(MmsHandle region,uint32_t rgba){
    if(const auto r=Ready())return r;
    current->previewRegion=region;current->previewColor=rgba;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiAccessoryTracks(MmsAccessoryTracksV1* out,MmsAccessoryTrackV1* tracks,uint32_t capacity){
    if(const auto r=OpenSceneTimeline())return r;
    const auto& api=current->sceneTimeline;
    return api.readAccessoryTracks(api.context,out,tracks,capacity);
}
extern "C" MmsResult MMS_CALL UiModelTracks(MmsModelTracksV1* out,MmsModelTrackV1* tracks,uint32_t capacity,
                                             MmsModelTimelineKeyV1* keys,uint32_t keyCapacity){
    if(const auto r=OpenSceneTimeline())return r;
    const auto& api=current->sceneTimeline;
    return api.readModelTracks(api.context,out,tracks,capacity,keys,keyCapacity);
}
extern "C" MmsResult MMS_CALL UiModelTrackLabels(MmsModelTrackLabelsV1* out,MmsModelTrackLabelV1* labels,
                                                 uint32_t capacity,char* text,uint32_t textCapacity){
    if(const auto r=OpenSceneTimeline())return r;
    const auto& api=current->sceneTimeline;
    return api.readModelTrackLabels(api.context,out,labels,capacity,text,textCapacity);
}
extern "C" MmsResult MMS_CALL UiTimelineSparse(MmsTimelineViewV1* out,MmsTimelineKeyV1* keys,uint32_t capacity){
    if(const auto r=OpenSceneTimeline())return r;
    const auto& api=current->sceneTimeline;
    return api.readView(api.context,out,keys,capacity);
}
extern "C" MmsResult MMS_CALL UiTimelineRead(const MmsUiTargetRefV1* target,uint64_t revision,MmsUiTimelineViewV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->timeline;return api.readView(api.context,target,revision,out);
}
extern "C" MmsResult MMS_CALL UiTimelineHit(const MmsUiTimelineViewV1* view,const MmsUiGeometryPointV1* local,MmsUiTimelineCellV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->timeline;return api.hitTest(api.context,view,local,out);
}
extern "C" MmsResult MMS_CALL UiTimelineLocate(const MmsUiTimelineViewV1* view,int32_t frame,uint32_t row,MmsUiTimelineCellV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->timeline;return api.locate(api.context,view,frame,row,out);
}
extern "C" MmsResult MMS_CALL UiTimelineRegion(MmsHandle region){
    if(const auto r=Ready())return r;
    current->timelineRegion=region;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiTimelineKey(const MmsUiTimelineViewV1* view,int32_t frame,uint32_t row,uint32_t* flags){
    if(const auto r=Ready())return r;
    const auto& api=current->timelineEdit;
    return api.readKey(api.context,view,frame,row,flags);
}
#include "ui_member_probe.inc"
#include "ui_group_probe.inc"
#include "ui_scroll_probe.inc"
#include "ui_rows_probe.inc"
#include "ui_pose_probe.inc"
#include "ui_panel_move_probe.inc"
#include "ui_panel_marquee_probe.inc"
#include "ui_panel_curve_probe.inc"
#include "ui_workspace_probe.inc"
#include "ui_display_draft_probe.inc"
#include "ui_morph21_probe.inc"
extern "C" MmsResult MMS_CALL UiTimelineSelectionRead(MmsTimelineSelectionV1* out,MmsSelectionKeyV1* keys,uint32_t capacity){
    if(const auto r=Ready())return r;
    const auto& api=current->selection;
    return api.readTimeline(api.context,out,keys,capacity);
}
extern "C" MmsResult MMS_CALL UiTimelineSelectionCurve(MmsUiCurveParametersV1* out){
    if(const auto r=Ready())return r;
    const auto& watch=current->observations;
    if(!watch.token||!watch.delivered)return MMS_E_NOT_READY;
    if(watch.invalid)return MMS_E_FAILED;
    if(watch.curveResult)return watch.curveResult;
    if(!out)return MMS_E_ARGUMENT;
    *out=watch.curve;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiTimelineSelectionListen(uint32_t enable){
    if(const auto r=Ready())return r;
    auto& watch=current->observations;
    const auto& api=watch.api;
    if(enable==2&&watch.token&&!watch.phase){
        watch.phase=1;
        MmsEventSubscriptionDescV1 next{H<MmsEventSubscriptionDescV1>(),selectionMask,0,0,
                                        &watch,ReplaceSelectionListener};
        if(auto r=api.subscribe(api.context,&next,&watch.first))return r;
        next.onEvent=[](void* ctx,const MmsEventV1*){static_cast<SelectionEvents*>(ctx)->invalid=true;};
        if(auto r=api.subscribe(api.context,&next,&watch.second))return r;
        return watch.phase==1?MMS_OK:MMS_E_FAILED;
    }
    if(enable==3)return watch.phase==3&&!watch.invalid&&!watch.first&&!watch.second?MMS_OK:MMS_E_FAILED;
    if(watch.invalid||enable>1||bool(enable)==bool(watch.token))return MMS_E_FAILED;
    if(enable){
        MmsEventCapabilitiesV1 caps{H<MmsEventCapabilitiesV1>()};
        if(api.getCapabilities(api.context,&caps)||!(caps.supportedMask&selectionMask))return MMS_E_UNSUPPORTED;
        const MmsEventSubscriptionDescV1 desc{H<MmsEventSubscriptionDescV1>(),selectionMask,0,0,current,OnSelection};
        watch.delivered=0;
        watch.keys.clear();
        watch.last={};
        watch.curveResult=MMS_E_NOT_READY;
        MmsHandle token=0;
        const auto r=api.subscribe(api.context,&desc,&token);
        if(r)return r;
        watch.token=token;
        return token&&!watch.invalid&&!watch.delivered?MMS_OK:MMS_E_FAILED;
    }
    const auto token=watch.token;
    if(const auto r=api.unsubscribe(api.context,token))return r;
    watch.token=0;
    watch.curveResult=MMS_E_NOT_READY;
    MmsEventSubscriptionStateV1 state{H<MmsEventSubscriptionStateV1>()};
    return api.query(api.context,token,&state)==MMS_E_NOT_FOUND?MMS_OK:MMS_E_FAILED;
}
extern "C" MmsResult MMS_CALL UiTimelineSelectionCheck(uint32_t count,const MmsTimelineSelectionV1* view,
                                                      const MmsSelectionKeyV1* keys){
    if(const auto r=Ready())return r;
    const auto& watch=current->observations;
    if(watch.invalid)return MMS_E_FAILED;
    if(watch.token){
        MmsEventSubscriptionStateV1 state{H<MmsEventSubscriptionStateV1>()};
        if(watch.api.query(watch.api.context,watch.token,&state)||!state.active||state.subscription!=watch.token||
           state.eventMask!=selectionMask||state.droppedCount||state.deliveredCount!=watch.delivered||
           state.lastSequence!=(watch.delivered?watch.sequence:0))return MMS_E_FAILED;
    }
    if(watch.delivered<count)return MMS_E_BUSY;
    if(watch.delivered!=count)return MMS_E_CONFLICT;
    if(!view)return MMS_OK;
    if(std::memcmp(&watch.last,view,sizeof(*view))||watch.keys.size()!=view->keyCount||
       (view->keyCount&&!keys))return MMS_E_STALE;
    for(const auto& seen:watch.keys){
        if(std::count_if(keys,keys+view->keyCount,[&](const auto& key){
            return !std::memcmp(&seen,&key,sizeof(key));
        })!=1)return MMS_E_STALE;
    }
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiTimelineSelectionCommand(const MmsTimelineSelectionV1* source,
        uint32_t operation,const MmsSelectionKeyV1* keys,uint32_t count,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!source||(!keys&&count))return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.selection.applyTimeline(p.selection.context,source,operation,keys,count);
    if(plan!=DraftPlan::Submit&&plan!=DraftPlan::FailAfterSubmit)return MMS_E_ARGUMENT;
    if(p.choice.plan!=DraftPlan::Off||p.parameter.plan!=DraftPlan::Off||p.settings.plan!=DraftPlan::Off)return MMS_E_BUSY;
    return Guard([&]() -> MmsResult {
        SelectionRequest request;
        request.source=*source;
        request.operation=operation;
        request.plan=plan;
        if(count)request.keys.assign(keys,keys+count);
        p.choice=std::move(request);
        const auto result=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
        p.choice={};
        return result;
    });
}
extern "C" MmsResult MMS_CALL UiTimelineRange(const MmsTimelineSelectionV1* source,const MmsUiTimelineViewV1* grid,
        const MmsTimelineRangeV1* range,MmsSelectionKeyV1* keys,uint32_t capacity,uint32_t* count){
    if(const auto r=Ready())return r;
    const auto& api=current->selection;
    return api.readTimelineRange(api.context,source,grid,range,keys,capacity,count);
}
extern "C" MmsResult MMS_CALL UiMarqueePlan(MmsHandle region,uint32_t operation,DraftPlan plan,uint32_t color){
    if(const auto r=Ready())return r;
    if((region==0)!=(plan==DraftPlan::Off))return MMS_E_ARGUMENT;
    current->marquee={region,0,operation,color,plan};
    return MMS_OK;
}
extern "C" MmsHandle MMS_CALL UiMarqueeId(){
    return Ready()==MMS_OK?current->marquee.token:0;
}
extern "C" MmsResult MMS_CALL UiMarqueeRead(MmsHandle token,MmsTimelineRangeV1* range,
        MmsSelectionKeyV1* keys,uint32_t capacity,uint32_t* count){
    if(const auto r=Ready())return r;
    const auto& api=current->selection;
    return api.readMarquee(api.context,token,range,keys,capacity,count);
}
extern "C" MmsResult MMS_CALL UiMarqueeResult(MmsHandle token,MmsResult* result){
    if(const auto r=Ready())return r;
    const auto& api=current->selection;
    return api.readMarqueeResult(api.context,token,result);
}
extern "C" MmsResult MMS_CALL UiMarqueeDenied(const MmsTimelineSelectionV1* source,uint32_t noInput){
    if(const auto r=Ready())return r;
    const auto& api=current->selection;
    MmsHandle sentinel=0xabc;
    const auto rc=api.beginMarquee(api.context,1,source,MMS_SELECTION_REPLACE,&sentinel);
    if(sentinel!=0xabc)return MMS_E_FAILED;
    if(!noInput)return rc==MMS_E_UNSUPPORTED&&current->input.capturePointer?MMS_OK:MMS_E_FAILED;
    if(rc==MMS_OK||current->input.capturePointer)return MMS_E_FAILED;
    MmsUiInputApiV1 table{H<MmsUiInputApiV1>()};
    const auto previous=table;
    const auto& host=current->host;
    return host.queryService(host.context,S(MMS_UI_INPUT_SERVICE),1,0,sizeof(table),&table)==MMS_E_UNSUPPORTED&&
           !std::memcmp(&table,&previous,sizeof(table))?MMS_OK:MMS_E_FAILED;
}
extern "C" MmsResult MMS_CALL UiMarqueeGuards(){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->selection;
        const auto state=current->marquee;
        if(!state.token||!state.region)return MMS_E_ARGUMENT;
        MmsHandle token=0xabc;
        MmsTimelineRangeV1 range{1,2,3,4};
        const auto before=range;
        MmsResult outcome=51;
        uint32_t count=77;
        if(api.commitMarquee(api.context,state.token)==MMS_OK||api.cancelMarquee(api.context,state.token)==MMS_OK)
            return MMS_E_FAILED;
        MmsResult results[6]{};
        std::thread worker([&]{
            results[0]=api.readTimelineRange(api.context,&state.source,&state.grid,&range,nullptr,0,&count);
            results[1]=api.beginMarquee(api.context,state.region,&state.source,state.operation,&token);
            results[2]=api.readMarquee(api.context,state.token,&range,nullptr,0,&count);
            results[3]=api.commitMarquee(api.context,state.token);
            results[4]=api.cancelMarquee(api.context,state.token);
            results[5]=api.readMarqueeResult(api.context,state.token,&outcome);
        });
        worker.join();
        for(const auto r:results)if(r!=MMS_E_THREAD)return MMS_E_FAILED;
        return token==0xabc&&outcome==51&&count==77&&!std::memcmp(&range,&before,sizeof(range))?MMS_OK:MMS_E_FAILED;
    });
}
extern "C" MmsResult MMS_CALL UiTimelineMovePlan(MmsHandle region,DraftPlan plan,int32_t companion){
    if(const auto r=Ready())return r;
    if((region==0)!=(plan==DraftPlan::Off))return MMS_E_ARGUMENT;
    current->moveRegion=region;
    current->movePlan=plan;
    current->companion=companion;
    current->move=0;
    current->moveView={};
    return MMS_OK;
}
extern "C" MmsHandle MMS_CALL UiTimelineMoveId(){
    return Ready()==MMS_OK?current->move:0;
}
extern "C" MmsResult MMS_CALL UiTimelineMoveRead(MmsHandle move,int32_t* out){
    if(const auto r=Ready())return r;
    const auto& api=current->timelineEdit;
    return api.readDraft(api.context,move,out);
}
extern "C" MmsResult MMS_CALL UiTimelineMoveResult(MmsHandle move,MmsResult* out){
    if(const auto r=Ready())return r;
    const auto& api=current->timelineEdit;
    return api.readResult(api.context,move,out);
}
extern "C" MmsResult MMS_CALL UiTimelineMoveGuards(MmsHandle region){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->timelineEdit;
        const auto id=current->move;
        if(!id||!region)return MMS_E_ARGUMENT;
        MmsHandle untouched=0xabc;
        int32_t frame=901;
        uint32_t flags=772;
        MmsResult outcome=42;
        if(api.beginDraft(api.context,region,&untouched)==MMS_OK||untouched!=0xabc||
           api.updateDraft(api.context,id,2)==MMS_OK||api.commitDraft(api.context,id)==MMS_OK)return MMS_E_FAILED;
        const auto selection=current->selection;
        MmsTimelineSelectionV1 source{H<MmsTimelineSelectionV1>()};
        const auto saved=source;
        MmsResult results[15]{};
        std::thread worker([&]{
            results[0]=api.readKey(api.context,&current->moveView,current->anchor,current->anchorRow,&flags);
            results[1]=api.beginDraft(api.context,region,&untouched);
            results[2]=api.updateDraft(api.context,id,2);
            results[3]=api.commitDraft(api.context,id);
            results[4]=api.cancelDraft(api.context,id);
            results[5]=api.readDraft(api.context,id,&frame);
            results[6]=api.readResult(api.context,id,&outcome);
            results[7]=selection.readTimeline(selection.context,&source,nullptr,0);
            results[8]=selection.applyTimeline(selection.context,&source,MMS_SELECTION_CLEAR,nullptr,0);
            results[9]=selection.beginTimelineMove(selection.context,region,&source,MMS_SELECTION_CLEAR,nullptr,0,&untouched);
            results[10]=selection.beginPanelMove(selection.context,region,&source,nullptr,MMS_SELECTION_CLEAR,nullptr,0,&untouched);
            results[11]=api.readCommittedFrame(api.context,id,&frame);
            results[12]=selection.readPanelRange(selection.context,&source,nullptr,0,nullptr,nullptr,0,&flags);
            results[13]=selection.beginPanelMarquee(selection.context,region,&source,nullptr,0,nullptr,0,0,
                                                    MMS_SELECTION_REPLACE,&untouched);
            results[14]=selection.updatePanelMarquee(selection.context,id,0,0);
        });
        worker.join();
        for(const auto r:results)if(r!=MMS_E_THREAD)return MMS_E_FAILED;
        return untouched==0xabc&&flags==772&&frame==901&&outcome==42&&
               !std::memcmp(&source,&saved,sizeof(source))?MMS_OK:MMS_E_FAILED;
    });
}
extern "C" MmsResult MMS_CALL UiTimelineWorker(const MmsUiTimelineViewV1* view,MmsHandle region){
    if(const auto r=Ready())return r;
    if(!view||!region)return MMS_E_ARGUMENT;
    if(view->modelSlot!=UINT32_MAX)if(auto r=OpenSceneTimeline())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->timeline;
        const auto scene=current->sceneTimeline;
        MmsModelTracksV1 model{H<MmsModelTracksV1>()};
        const bool active=view->modelSlot!=UINT32_MAX;
        if(active&&scene.readModelTracks(scene.context,&model,nullptr,0,nullptr,0))return MMS_E_FAILED;
        const auto beforeModel=model;
        MmsModelTrackLabelsV1 labels{H<MmsModelTrackLabelsV1>(),model.object,model.rowsRevision,MMS_TIMELINE_TEXT_UTF8};
        const auto beforeLabels=labels;
        MmsResult results[4]{},modelResult=0,labelResult=0;
        MmsUiTimelineViewV1 out{H<MmsUiTimelineViewV1>()};
        MmsUiTimelineCellV1 cell{H<MmsUiTimelineCellV1>()};
        const auto emptyView=out;
        const auto emptyCell=cell;
        const MmsUiGeometryPointV1 origin{};
        std::thread worker([&]{
            results[0]=api.readView(api.context,&view->target,view->geometryRevision,&out);
            results[1]=api.hitTest(api.context,view,&origin,&cell);
            results[2]=api.locate(api.context,view,view->firstFrame,0,&cell);
            results[3]=api.bindPointer(api.context,view,region);
            if(scene.readModelTracks)modelResult=scene.readModelTracks(scene.context,&model,nullptr,0,nullptr,0);
            if(active)labelResult=scene.readModelTrackLabels(scene.context,&labels,nullptr,0,nullptr,0);
        });
        worker.join();
        for(const auto result:results)if(result!=MMS_E_THREAD)return MMS_E_FAILED;
        if((scene.readModelTracks&&modelResult!=MMS_E_THREAD)||(active&&labelResult!=MMS_E_THREAD))return MMS_E_FAILED;
        return std::memcmp(&emptyView,&out,sizeof(out))||std::memcmp(&emptyCell,&cell,sizeof(cell))||
               std::memcmp(&beforeModel,&model,sizeof(model))||std::memcmp(&beforeLabels,&labels,sizeof(labels))?
               MMS_E_FAILED:MMS_OK;
    });
}
extern "C" MmsResult MMS_CALL UiCurveRead(const MmsUiTargetRefV1* target,uint64_t revision,MmsUiCurveViewV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->curve;return api.readView(api.context,target,revision,out);
}
extern "C" MmsResult MMS_CALL UiPointerState(MmsUiPointerStateV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->pointer;
    return api.readState(api.context,out);
}
extern "C" MmsResult MMS_CALL UiCurveRateState(MmsUiCurveRateStateV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->curve;
    return api.readRateState?api.readRateState(api.context,out):MMS_E_UNSUPPORTED;
}
extern "C" MmsResult MMS_CALL UiCurveParameters(MmsUiCurveParametersV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->curveEdit;
    return api.readParameters(api.context,out);
}
extern "C" MmsResult MMS_CALL UiCurveSettings(MmsUiCurveSettingsV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->curveEdit;
    return api.readSettings(api.context,out);
}
extern "C" MmsResult MMS_CALL UiCurveSettingsCommand(const MmsUiCurveSettingsV1* source,
        const MmsUiCurveOptionsV1* options,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!source||!options)return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.curveEdit.applySettings(p.curveEdit.context,source,options);
    if(plan!=DraftPlan::Submit&&plan!=DraftPlan::FailAfterSubmit)return MMS_E_ARGUMENT;
    if(p.settings.plan!=DraftPlan::Off||p.parameter.plan!=DraftPlan::Off)return MMS_E_BUSY;
    p.settings={*source,*options,plan};
    const auto result=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
    p.settings={};
    return result;
}
extern "C" MmsResult MMS_CALL UiCurveParameterPreview(const MmsUiCurveParametersV1* source,uint32_t grip,
        const MmsUiGeometryPointV1* point,MmsUiGeometryPointV1* effective){
    if(const auto r=Ready())return r;
    const auto& api=current->curveEdit;
    return api.previewParameter(api.context,source,grip,point,effective);
}
extern "C" MmsResult MMS_CALL UiCurveParameterCommand(const MmsUiCurveParametersV1* source,uint32_t grip,
        const MmsUiGeometryPointV1* point,DraftPlan plan){
    if(const auto r=Ready())return r;
    if(!source||!point)return MMS_E_ARGUMENT;
    auto& p=*current;
    if(plan==DraftPlan::Off)return p.curveEdit.applyParameter(p.curveEdit.context,source,grip,point);
    if(plan!=DraftPlan::Submit&&plan!=DraftPlan::FailAfterSubmit)return MMS_E_ARGUMENT;
    if(p.parameter.plan!=DraftPlan::Off||p.settings.plan!=DraftPlan::Off)return MMS_E_BUSY;
    p.parameter={*source,*point,grip,plan};
    const auto result=p.ui.invoke(p.ui.context,S(p.commandId),{},{});
    p.parameter={};
    return result;
}
extern "C" MmsResult MMS_CALL UiCurveHit(const MmsUiCurveViewV1* view,const MmsUiGeometryPointV1* local,MmsUiCurveHitV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->curve;return api.hitTest(api.context,view,local,out);
}
extern "C" MmsResult MMS_CALL UiCurveLocate(const MmsUiCurveViewV1* view,const MmsUiGeometryPointV1* value,MmsUiGeometryPointV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->curve;return api.locate(api.context,view,value,out);
}
extern "C" MmsResult MMS_CALL UiCurveRegion(MmsHandle region,uint32_t handle){
    if(const auto r=Ready())return r;
    current->curveRegion=region;
    current->curveHandle=handle;
    return MMS_OK;
}
extern "C" MmsResult MMS_CALL UiCurveDraftPlan(DraftPlan plan){
    if(const auto r=Ready())return r;
    current->draftPlan=plan;
    current->draft=0;
    current->draftView={};
    return MMS_OK;
}
extern "C" MmsHandle MMS_CALL UiCurveDraftId(){
    return Ready()==MMS_OK?current->draft:0;
}
extern "C" MmsResult MMS_CALL UiCurveDraftRead(MmsHandle draft,MmsUiGeometryPointV1* out){
    if(const auto r=Ready())return r;
    const auto& api=current->curveEdit;return api.readDraft(api.context,draft,out);
}
extern "C" MmsResult MMS_CALL UiCurveDraftResult(MmsHandle draft,MmsResult* out){
    if(const auto r=Ready())return r;
    const auto& api=current->curveEdit;return api.readResult(api.context,draft,out);
}
extern "C" MmsResult MMS_CALL UiCurveDraftGuards(MmsHandle region){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        const auto api=current->curveEdit;
        const auto id=current->draft;
        if(!id||!region)return MMS_E_ARGUMENT;
        MmsHandle untouched=0xabc;
        MmsUiGeometryPointV1 point{22,33};
        MmsResult outcome=42;
        if(api.beginDraft(api.context,region,current->curveHandle,&untouched)==MMS_OK||untouched!=0xabc||
           api.updateDraft(api.context,id,&point)==MMS_OK||api.commitDraft(api.context,id)==MMS_OK)
            return MMS_E_FAILED;
        MmsResult results[6]{};
        std::thread worker([&]{
            results[0]=api.beginDraft(api.context,region,MMS_UI_CURVE_FIRST,&untouched);
            results[1]=api.updateDraft(api.context,id,&point);
            results[2]=api.commitDraft(api.context,id);
            results[3]=api.cancelDraft(api.context,id);
            results[4]=api.readDraft(api.context,id,&point);
            results[5]=api.readResult(api.context,id,&outcome);
        });
        worker.join();
        for(const auto r:results)if(r!=MMS_E_THREAD)return MMS_E_FAILED;
        return untouched==0xabc&&point.x==22&&point.y==33&&outcome==42?MMS_OK:MMS_E_FAILED;
    });
}
extern "C" MmsResult MMS_CALL UiCurveWorker(const MmsUiCurveViewV1* view,MmsHandle region){
    if(const auto r=Ready())return r;
    if(!view||!region)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        const auto api=current->curve;
        const auto edit=current->curveEdit;
        MmsResult results[7]{};
        MmsUiCurveRateStateV1 rate{H<MmsUiCurveRateStateV1>()};
        rate.clipboard[4].x2=71;
        const auto oldRate=rate;
        MmsUiCurveSettingsV1 before{H<MmsUiCurveSettingsV1>()};
        if(edit.readSettings(edit.context,&before))return MMS_E_FAILED;
        MmsUiCurveSettingsV1 settings{H<MmsUiCurveSettingsV1>()};
        settings.axisMask=0xbeef;
        const auto marker=settings;
        MmsUiCurveViewV1 out{H<MmsUiCurveViewV1>()};
        MmsUiCurveHitV1 hit{H<MmsUiCurveHitV1>()};
        MmsUiGeometryPointV1 location{99,42};
        const auto originalView=out;
        const auto originalHit=hit;
        std::thread worker([&]{
            results[0]=api.readView(api.context,&view->target,view->geometryRevision,&out);
            results[1]=api.hitTest(api.context,view,&view->controls[0].localDip,&hit);
            results[2]=api.locate(api.context,view,&view->controls[0].value,&location);
            results[3]=api.bindPointer(api.context,view,region);
            results[4]=edit.readSettings(edit.context,&settings);
            results[5]=edit.applySettings(edit.context,&before,&before.options);
            results[6]=api.readRateState(api.context,&rate);
        });
        worker.join();
        for(const auto result:results)if(result!=MMS_E_THREAD)return MMS_E_FAILED;
        return std::memcmp(&originalView,&out,sizeof(out))||std::memcmp(&originalHit,&hit,sizeof(hit))||
            std::memcmp(&settings,&marker,sizeof(marker))||std::memcmp(&oldRate,&rate,sizeof(rate))||
            location.x!=99||location.y!=42?MMS_E_FAILED:MMS_OK;
    });
}
extern "C" MmsResult MMS_CALL UiInputWorker(MmsHandle region,const MmsUiInputRegionV1* spec){
    if(const auto r=Ready())return r;
    if(!spec||!region)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        const auto api=current->input;
        auto desc=*spec;desc.user=current;desc.onPointer=Pointer;
        MmsHandle added=0;
        MmsResult results[6]{};
        // Call the public table directly on the worker, bypassing the probe's
        // own owner-thread check. The owner waits only for immediate returns.
        std::thread worker([&]{
            results[0]=api.registerRegion(api.context,&desc,&added);
            results[1]=api.updateRegion(api.context,region,&desc);
            results[2]=api.capturePointer(api.context,region);
            results[3]=api.releasePointer(api.context,region);
            results[4]=api.requestFocus(api.context,region);
            results[5]=api.unregisterRegion(api.context,region);
        });
        worker.join();
        for(const auto result:results)if(result!=MMS_E_THREAD)return MMS_E_FAILED;
        return added?MMS_E_FAILED:MMS_OK;
    });
}
extern "C" MmsResult MMS_CALL UiGeometryResolve(MmsString id,MmsUiTargetRefV1* out){
    if(const auto r=Ready())return r;
    return Guard([&]{auto& g=current->geometry;return g.resolve(g.context,id,out);});
}
extern "C" MmsResult MMS_CALL UiGeometryAcquire(const MmsUiTargetRefV1* target,uint64_t revision,MmsUiGeometrySnapshotV1* out){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        auto& g=current->geometry;
        // Reserve before the call so the ABI's error outputs are observable as-is.
        auto& leases=current->geometryLeases;
        leases.reserve(leases.size()+1);
        if(const auto r=g.acquire(g.context,target,revision,out))return r;
        leases.push_back(out->handle);
        return MMS_OK;
    });
}
extern "C" MmsResult MMS_CALL UiGeometryMap(MmsHandle lease,uint32_t from,uint32_t to,
    const MmsUiGeometryPointV1* points,uint32_t count,MmsUiGeometryPointV1* out){
    if(const auto r=Ready())return r;
    return Guard([&]{auto& g=current->geometry;return g.mapPoints(g.context,lease,from,to,points,count,out);});
}
extern "C" MmsResult MMS_CALL UiGeometryRelease(MmsHandle lease){
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        auto& g=current->geometry;
        if(const auto r=g.releaseSnapshot(g.context,lease))return r;
        auto& leases=current->geometryLeases;
        const auto it=std::find(leases.begin(),leases.end(),lease);
        if(it!=leases.end())leases.erase(it);
        return MMS_OK;
    });
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiCatalogProbeAcquire(uint32_t scopes,MmsUiCatalogSnapshotV1* out) {
    if(const auto r=Ready())return r;if(!out)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        MmsUiCatalogSnapshotV1 snapshot{};snapshot.h=out->h;
        auto& p=*current;const auto r=p.catalog.acquireSnapshot(p.catalog.context,scopes,&snapshot);if(r)return r;
        if(const auto tracked=TrackLease(p,snapshot.handle))return tracked;
        ++p.state.acquires;*out=snapshot;return MMS_OK;
    });
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiCatalogProbeResolve(const MmsUiTargetRefV1* expected,MmsUiCatalogEntryV1* out,MmsHandle* lease) {
    if(const auto r=Ready())return r;if(!out||!lease)return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        MmsUiCatalogEntryV1 entry{};entry.h=out->h;MmsHandle handle=0;
        auto& p=*current;const auto r=p.catalog.resolveElement(p.catalog.context,expected,&entry,&handle);if(r)return r;
        if(const auto tracked=TrackLease(p,handle))return tracked;
        ++p.state.resolves;*out=entry;*lease=handle;return MMS_OK;
    });
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiCatalogProbeRelease(MmsHandle lease) {
    if(const auto r=Ready())return r;
    return Guard([&]() -> MmsResult {
        auto& p=*current;const auto r=p.catalog.releaseSnapshot(p.catalog.context,lease);if(r)return r;
        const auto found=std::find(p.leases.begin(),p.leases.end(),lease);
        if(found!=p.leases.end())p.leases.erase(found);++p.state.releases;return MMS_OK;
    });
}
extern "C" __declspec(dllexport) MmsResult MMS_CALL UiCatalogProbeReadOnly(const MmsUiCatalogEntryV1* native,AccessResults* out) {
    if(const auto r=Ready())return r;if(!native||!out||out->size!=sizeof(*out))return MMS_E_ARGUMENT;
    return Guard([&]() -> MmsResult {
        auto& p=*current;AccessResults result{sizeof(AccessResults),MMS_E_FAILED,MMS_E_FAILED,MMS_E_FAILED,MMS_E_FAILED,MMS_E_FAILED,MMS_E_FAILED,0};
        MmsUiRefreshTargetV1 target{};target.h=H<MmsUiRefreshTargetV1>();
        result.refreshGet=p.refresh.getTarget(p.refresh.context,native->element,&target);
        MmsUiRefreshRequestV1 request{};request.h=H<MmsUiRefreshRequestV1>();request.target=native->target;
        request.kinds=MMS_UI_REFRESH_REPAINT;request.scope=MMS_UI_REFRESH_SELF;
        MmsHandle ticket=0;result.refreshRequest=p.refresh.request(p.refresh.context,&request,&ticket);
        if(result.refreshRequest==MMS_OK){p.refresh.cancel(p.refresh.context,ticket);p.refresh.release(p.refresh.context,ticket);}
        MmsUiSnapshotV1 snapshot{};snapshot.h=H<MmsUiSnapshotV1>();
        const auto acquired=p.ui.acquireSnapshot(p.ui.context,0,&snapshot);if(acquired)return acquired;
        const auto revision=snapshot.revision;p.ui.releaseSnapshot(p.ui.context,snapshot.handle);
        MmsHandle transaction=0;result.layoutBegin=p.ui.beginLayout(p.ui.context,revision,&transaction);
        if(result.layoutBegin==MMS_OK){
            MmsLayoutOpV1 op{};op.h=H<MmsLayoutOpV1>();op.operation=MMS_LAYOUT_VISIBLE;
            op.elementId=native->id;op.expectedGeneration=native->descriptionGeneration;op.value.visible=0;
            result.layoutApply=p.ui.applyLayout(p.ui.context,transaction,&op);
            if(result.layoutApply==MMS_OK)result.layoutCommit=p.ui.commitLayout(p.ui.context,transaction);
            else p.ui.cancelLayout(p.ui.context,transaction);
            if(result.layoutCommit!=MMS_OK)p.ui.cancelLayout(p.ui.context,transaction);
        }
        result.unregisterNative=p.ui.unregisterItem(p.ui.context,native->element);
        *out=result;return MMS_OK;
    });
}
