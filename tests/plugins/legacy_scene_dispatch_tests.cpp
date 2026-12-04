#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/legacy_mmd_plugin.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/plugin_scene.hpp"
#include "mikumikustudio/plugin_runtime.hpp"
#include "mikumikustudio/panel_controls.hpp"
#include "mikumikustudio/negative_frames.hpp"
#include "mikumikustudio/ported_funcs.hpp"
#include "native_pose_scope.hpp"
#include "history_runtime.hpp"
#include "native_history_commands.hpp"
#include "native_global_key_delete.hpp"
#include "native_display_keys.hpp"
#include "native_bone_registration.hpp"
#include "native_morph_keys.hpp"
#include "native_model_keys.hpp"
#include "native_signed_key_delete.hpp"
#include "../../src/legacy_mmhack/tests/device_probe_base.hpp"
#include <MinHook.h>
#include <array>
#include <cstdio>
#include <cwchar>
#include <cstring>
#include <iostream>
#include <d3dx9.h>
#include <thread>
#include <commctrl.h>

using namespace mikumikustudio;
using namespace mikumikustudio::plugins;
namespace {
constexpr UINT probe = WM_APP + 0x511, command = WM_APP + 0x512;
constexpr UINT installEffect = WM_APP + 0x513;
int originalDescriptions = 0;
HRESULT WINAPI OriginalDescription(ID3DXEffect*, D3DXEFFECT_DESC* description) {
    ++originalDescriptions;
    if (description) description->Techniques = 9;
    return S_OK;
}
void* const effectTable[] = {nullptr, nullptr, nullptr, reinterpret_cast<void*>(OriginalDescription)};
struct Effect {
    void* const* table = effectTable;
    ID3DXEffect* Get() { return reinterpret_cast<ID3DXEffect*>(this); }
};
void DrainEffectRetirement(HWND window) {
    MSG message{};
    while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
}
std::array<int, 60> events{};
MMDApp* live = nullptr;
int errors = 0;
bool nestedStayedPrivate = false, stoppedFrameAlive = false;
bool stopInTitle = false;
bool probeUiRefresh = false;
bool routeTimelineMessages = false;
ID3DXEffect* refreshEffect = nullptr;
int refreshMessages = 0;
LRESULT CALLBACK Window(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    if (routeTimelineMessages && live && window == live->MainWindow() &&
        (message == WM_CANCELMODE || message == WM_CAPTURECHANGED || message == WM_KEYDOWN || message == WM_MOUSEMOVE || message == WM_LBUTTONDOWN || message == WM_LBUTTONUP))
        return MainWndProc(window, message, wp, lp);
    if (message == WM_ENABLE && wp && probeUiRefresh && GetParent(window)) {
        ++refreshMessages;
        if (refreshEffect) { D3DXEFFECT_DESC description{}; refreshEffect->GetDesc(&description); }
        else SendMessageW(GetParent(window), probe, 1, 0);
    }
    return DefWindowProcW(window, message, wp, lp);
}
void Check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
int WINAPI Message(HWND, LPCWSTR text, LPCWSTR, UINT) { ++errors; std::wcerr << (text ? text : L"") << '\n'; return IDOK; }
struct Device : mme_re::mmhack::test::DeviceProbeBase {
    D3DLIGHT9 lastLight{};
    unsigned lightCalls = 0;
    HRESULT STDMETHODCALLTYPE BeginScene() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE SetLight(DWORD index, const D3DLIGHT9* light) override {
        if (index || !light) return D3DERR_INVALIDCALL;
        ++lightCalls; lastLight = *light; return S_OK;
    }
};
struct Environment {
    std::unique_ptr<MMDApp> app = std::make_unique<MMDApp>();
    std::unique_ptr<D3DRenderer> renderer = std::make_unique<D3DRenderer>();
    std::unique_ptr<mdl::ModelRecord> model = std::make_unique<mdl::ModelRecord>();
    mdl::BoneRecord bones[2]{};
    mdl::MorphRecord morphs[3]{};
    unsigned char dirty[2]{}, selected[2]{};
    mdl::IkChain displayIk{};
    mdl::BoneOrderEntry displayParent{};
    unsigned char displayFlags[2]{1,0};
    mdl::BoneReference displayParents[2]{{-1,0},{1,0}};
    Device device;
    HWND window = nullptr;
    StorageStore storage;
    SharedHistory history{storage};
    NativePoseTestBinding binding{*app, history};
    Environment() {
        std::memset(&app->state, 0, sizeof(app->state));
        const auto instance = GetModuleHandleW(nullptr);
        WNDCLASSW cls{}; cls.hInstance = instance; cls.lpfnWndProc = Window; cls.lpszClassName = L"MMSLegacySceneDispatchTest";
        Check(RegisterClassW(&cls) != 0, "register hidden scene host class");
        window = CreateWindowW(cls.lpszClassName, L"scene dispatch fixture", WS_OVERLAPPEDWINDOW,
            0, 0, 320, 240, nullptr, nullptr, instance, nullptr);
        Check(window != nullptr, "hidden scene host window");
        app->MainWindow() = window; app->Renderer() = renderer.get(); renderer->device = &device;
        app->CameraMode() = 1; app->CameraParentModel() = -1; app->CameraPositionX() = 1; app->CameraDistance() = -20;
        app->CameraKeys() = mdl::KeyPoolCreate<mdl::CameraKey>(4);
        app->LightKeys() = mdl::KeyPoolCreate<mdl::LightKey>(4);
        app->SceneLight() = {}; app->SceneLight().Type = D3DLIGHT_DIRECTIONAL;
        app->LightDirection()[0] = -.5f; app->LightDirection()[1] = -1.f; app->LightDirection()[2] = .5f;
        for (unsigned i = 0; i < 3; ++i) app->LightColor()[i] = .602f;
        app->ApplyTimelineLightState();
        model->boneCount = 2; model->boneTable = bones; model->boneKeys = mdl::BoneKeyPoolCreate(4);
        model->bonePhysicsState = dirty; model->boneSelection = selected;
        model->morphs = morphs; model->morphCount = 3; model->morphKeys = mdl::MorphKeyPoolCreate(4);
        for (auto& morph : morphs) { morph.type = 1; morph.panel = mdl::MorphPanel::mouth; }
        for (auto& bone : bones) { bone.parent = -1; bone.tailBone = -1; bone.rotQuat[3] = 1; }
        app->ModelSlot(1) = reinterpret_cast<unsigned char*>(model.get());
        Check(MH_Initialize() == MH_OK && MH_CreateHook(reinterpret_cast<void*>(&MessageBoxW),
            reinterpret_cast<void*>(&Message), nullptr) == MH_OK && MH_EnableHook(reinterpret_cast<void*>(&MessageBoxW)) == MH_OK,
            "capture unexpected startup dialogs");
        live = app.get();
        // This fixture supplies synthetic scene storage, but its Facade uses
        // the same native service client lifecycle as the ordinary host.
        app->WindowLayoutReady() = 1;
        plugins::Initialize(app.get());
        Check(plugins::NativeHistory(app.get()) != nullptr, "initialize native services for the legacy fixture");
    }
    ~Environment() {
        legacy_mmd_plugin::Stop(); plugins::Shutdown(); live = nullptr; history.Reset();
        app->ModelSlot(1) = nullptr; ForgetSceneObject(model.get()); mdl::BoneKeyPoolDestroy(model->boneKeys);
        mdl::MorphKeyPoolDestroy(model->morphKeys);mdl::KeyPoolDestroy(model->displayKeys);
        mdl::KeyPoolDestroy(app->LightKeys()); app->LightKeys() = nullptr;
        mdl::KeyPoolDestroy(app->CameraKeys()); app->CameraKeys() = nullptr;
        renderer->device = nullptr; app->Renderer() = nullptr; app->MainWindow() = nullptr;
        if (window) DestroyWindow(window);
        MH_DisableHook(reinterpret_cast<void*>(&MessageBoxW)); MH_RemoveHook(reinterpret_cast<void*>(&MessageBoxW)); MH_Uninitialize();
    }
};
}
extern "C" __declspec(dllexport) void __cdecl MMSSceneDispatchEvent(int event, const void* pointer) {
    if (event >= 0 && event < int(events.size())) ++events[event];
    if (event == 9) nestedStayedPrivate = live && live->CameraPositionX() == 1;
    if (event == 50) legacy_mmd_plugin::Stop();
    if (event == 3 && stopInTitle) legacy_mmd_plugin::Stop();
    if (event == 51) stoppedFrameAlive = pointer && GetModuleHandleW(L"candidate.dll") && !events[4] && !events[5];
}
int wmain(int argc, wchar_t** argv) {
    try {
        const std::wstring mode = argc > 1 ? argv[1] : L"normal";
        if (argc > 2 && std::wcscmp(argv[2], L"--expect-private-desktop") == 0) {
            Check(argc == 4, "missing expected desktop name");
            const auto desktop = GetThreadDesktop(GetCurrentThreadId());
            wchar_t name[256]{};
            BOOL receivesInput = TRUE;
            Check(desktop && GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), nullptr) &&
                  GetUserObjectInformationW(desktop, UOI_IO, &receivesInput, sizeof(receivesInput), nullptr) &&
                  !receivesInput && std::wcscmp(name, argv[3]) == 0, "scene test is not on its requested non-input desktop");
            std::printf("Verified non-input desktop: %ls\n", name);
            std::fflush(stdout);
        }
        Environment f;
        if (mode == L"factory-write" || mode == L"factory-throw") SetEnvironmentVariableW(L"MMS_TEST_SCENE_FACTORY_WRITE", L"1");
        if (mode == L"factory-throw") SetEnvironmentVariableW(L"MMS_TEST_SCENE_FACTORY_THROW", L"1");
        legacy_mmd_plugin::Start(f.app.get());
        if (mode == L"factory-throw") {
            Check(errors == 1 && events[0] == 1 && events[1] == 1 && !events[2] && !GetModuleHandleW(L"candidate.dll") &&
                  f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 && f.morphs[1].value == 0 && f.history.UndoCount() == 0,
                  "throwing factory published state or retained module");
            std::cout << "PASS real manifestless throwing factory leaves scene unchanged\n"; return 0;
        }
        Check(!errors && events[0] == 1 && events[1] == 1 && events[2] == 1, "real automatic load/factory/start getter");
        const auto find = reinterpret_cast<void*(__cdecl*)(const char*)>(GetProcAddress(GetModuleHandleW(nullptr), "MMSLegacyMmdFindPlugin"));
        if (mode == L"title-refresh" || mode == L"effect-refresh") {
            Effect effect;
            if (mode == L"effect-refresh") {
                Check(SendMessageW(f.window, installEffect, 1, reinterpret_cast<LPARAM>(effect.Get())) == 0x702,
                    "UI effect hook installation");
                refreshEffect = effect.Get();
            }
            for (const auto id : {panel::kUndoButton, panel::kRedoButton})
                Check(CreateWindowW(L"MMSLegacySceneDispatchTest", L"", WS_CHILD | WS_DISABLED,
                    0, 0, 50, 20, f.window, reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr) != nullptr,
                    "history refresh probe control");
            probeUiRefresh = true;
            SetEnvironmentVariableW(L"MMS_TEST_SCENE_TITLE_WRITE", L"1");
            Check(find && find("scene getter fixture") && refreshMessages == 1 && !events[7] &&
                  f.app->CameraPositionX() == 4 && f.bones[0].trans[0] == 2 && f.history.UndoCount() == 1 &&
                  f.app->SceneModified() && f.app->RecordedFrameCountByte1(),
                  "title publication allowed plugin reentry during synchronous UI refresh");
            if (refreshEffect) Check(!events[10] && originalDescriptions == 1, "UI refresh reentered scene Effect hook");
            probeUiRefresh = false;
            refreshEffect = nullptr;
            std::cout << "PASS real manifestless title publication gates synchronous UI reentry\n"; return 0;
        }
        if (mode == L"title-stop") {
            stopInTitle = true;
            Check(find && !find("scene getter fixture") && events[3] == 1 && events[4] == 1 && events[5] == 1 &&
                  !GetModuleHandleW(L"candidate.dll") && f.app->CameraPositionX() == 1 && !f.history.UndoCount(),
                  "title callback stop escaped lifetime boundary");
            std::cout << "PASS real manifestless title lookup drains before stop\n"; return 0;
        }
        Check(find && find("scene getter fixture") && events[3], "title getter dispatch");
        if (mode == L"factory-write") {
            Check(f.app->CameraPositionX() == 4 && f.bones[0].trans[0] == 2 && f.morphs[1].value == .25f && f.dirty[0] == 1 && f.history.UndoCount() == 1 &&
                  SendMessageW(f.window, probe, 0, 0) == 400, "factory write did not reach start and window callbacks");
            legacy_mmd_plugin::Stop();
            Check(f.app->CameraPositionX() == 4 && !GetModuleHandleW(L"candidate.dll") && f.history.History(false) == MMS_OK &&
                  f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 && f.morphs[1].value == 0, "factory write history did not survive unload");
            std::cout << "PASS real manifestless factory write uses common history\n"; return 0;
        }
        Check(f.history.UndoCount() == 0 && f.app->CameraPositionX() == 1, "read-only startup wrote scene");
        if (mode == L"model-key-move" || mode == L"signed-key-move") {
            const bool signedMove=mode==L"signed-key-move";
            struct Owner {
                MMDApp* app;MMDApp* previous=g_Block;
                explicit Owner(MMDApp* value):app(value){g_Block=app;}
                ~Owner(){negative_frames::Reset(app);g_Block=previous;}
            } owner(f.app.get());
            auto* bones=f.model->boneKeys;auto* morphs=f.model->morphKeys;
            for(unsigned i=0;i<2;++i){bones[i].rotation[3]=1;f.bones[i].slotIndex=-1;f.bones[i].type=mdl::BoneType::RotateMove;}
            bones[0].next=2;bones[2].frame=10;bones[2].rotation[3]=2;bones[2].position[0]=8;
            bones[2].allocated=3;bones[2].physicsDisabled=1;bones[2].reserved[0]=77;
            morphs[1].next=3;morphs[3].frame=10;morphs[3].previous=1;morphs[3].value=.8f;
            morphs[3].allocated=4;morphs[3].reserved[1]=78;
            f.model->displayKeys=mdl::KeyPoolCreate<mdl::DisplayKey>(2);auto* displays=f.model->displayKeys;
            displays[0].next=1;displays[0].visible=1;displays[1].frame=10;displays[1].allocated=5;
            displays[1].visible=0;displays[1].reserved0[0]=79;f.model->loadComplete=1;
            f.model->maxFrame=10;f.model->searchCursor=17;f.app->state.lastRegisteredFrame=5;
            if(signedMove) {
                f.app->CameraMode()=0;f.app->SelectedModelSlot()=1;
                Check(negative_frames::RegisterMorph(f.app->ModelSlot(1),1,-10,.6f),"seed negative morph before actual plugin edit");
                negative_frames::SelectRange(f.app.get(),-10,-10);
                Check(f.history.Reset()==MMS_OK,"separate negative setup from plugin history");f.history.Collect();
                f.app->CurrentFrame()=-5;SeekModelFrame(f.app->ModelSlot(1),-5,0);
                f.model->searchCursor=17;f.app->state.lastRegisteredFrame=5;
            }
            const float sourceMorph=f.morphs[1].value,pluginMorph=sourceMorph+.25f;
            // The fixture edits the camera too; that legacy write currently
            // requires camera mode. The user then selects the model timeline.
            if(signedMove)f.app->CameraMode()=1;
            const auto oldBone=bones[2];const auto oldMorph=morphs[3];const auto oldDisplay=displays[1];
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before model move");
            if(signedMove)f.app->CameraMode()=0;
            std::shared_ptr<HistoryChange> move;
            if(signedMove)Check(PlanSignedKeyMove(*f.app,f.history,3,move)==MMS_OK&&move,"actual host signed move plan");
            else {
                std::shared_ptr<ModelKeyDeletion> modelMove;
                Check(PlanSignedModelKeyMove(*f.app,1,3,modelMove)==MMS_OK&&modelMove,"actual host model move plan");
                move=std::move(modelMove);
            }
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move model keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2,"model movement was not a single history entry");
            auto newBone=oldBone;newBone.frame=13;auto newMorph=oldMorph;newMorph.frame=13;auto newDisplay=oldDisplay;newDisplay.frame=13;
            const auto payload=[&](bool forward){return !std::memcmp(&bones[2],forward?&newBone:&oldBone,sizeof(oldBone))&&
                !std::memcmp(&morphs[3],forward?&newMorph:&oldMorph,sizeof(oldMorph))&&
                !std::memcmp(&displays[1],forward?&newDisplay:&oldDisplay,sizeof(oldDisplay));};
            Check(payload(true)&&f.model->maxFrame==13&&f.app->state.lastRegisteredFrame==13&&f.model->searchCursor==17&&
                  f.bones[0].trans[0]==2&&f.morphs[1].value==pluginMorph,"model move lost payload, metadata or plugin draft");
            if(signedMove)Check(negative_frames::Earliest(f.app.get())==-7&&f.app->CurrentFrame()==-5,"signed move missed negative key or moved playhead");
            Check(f.history.History(false)==MMS_OK&&payload(false)&&f.model->maxFrame==10&&f.app->state.lastRegisteredFrame==5&&
                  f.app->CameraPositionX()==4&&f.morphs[1].value==pluginMorph,"model undo consumed prior plugin edit or left partial metadata");
            if(signedMove)Check(negative_frames::Earliest(f.app.get())==-10,"signed undo missed negative source");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==sourceMorph,
                  "plugin undo lost after aggregate model movement");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&payload(true)&&f.model->maxFrame==13&&
                  f.app->state.lastRegisteredFrame==13&&f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==pluginMorph,
                  "aggregate model movement redo ordering");
            if(signedMove)Check(negative_frames::Earliest(f.app.get())==-7,"signed redo missed moved negative key");
            std::cout << "PASS real manifestless plugin and detached aggregate model key move history\n";return 0;
        }
        if (mode == L"morph-key-move") {
            auto* keys=f.model->morphKeys;
            keys[1].next=3;keys[3].frame=10;keys[3].previous=1;keys[3].value=.8f;
            keys[3].allocated=3;keys[3].reserved[1]=77;const auto source=keys[3];
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before morph move");
            std::shared_ptr<MorphKeyDeletion> move;
            Check(PlanSignedMorphKeyMove(*f.app,1,3,move)==MMS_OK&&move,"actual host morph move plan");
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move morph keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2&&keys[3].frame==13,
                  "morph move did not join actual plugin history");
            auto target=source;target.frame=13;
            Check(!std::memcmp(&target,&keys[3],sizeof(target))&&f.morphs[1].value==.25f,"morph move changed payload or plugin draft");
            Check(f.history.History(false)==MMS_OK&&!std::memcmp(&source,&keys[3],sizeof(source))&&f.app->CameraPositionX()==4,
                  "morph key undo consumed plugin edit");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==0,
                  "prior plugin edit lost undo after morph move");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&!std::memcmp(&target,&keys[3],sizeof(target))&&
                  f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==.25f,"morph move redo ordering");
            std::cout << "PASS real manifestless plugin and detached morph key move history\n";return 0;
        }
        if (mode == L"bone-key-move") {
            auto* keys=f.model->boneKeys;
            for(unsigned i=0;i<2;++i){keys[i].rotation[3]=1;f.bones[i].slotIndex=-1;f.bones[i].type=mdl::BoneType::RotateMove;}
            keys[0].next=2;keys[2].frame=10;keys[2].rotation[3]=2;keys[2].position[0]=8;
            keys[2].allocated=3;keys[2].physicsDisabled=1;keys[2].reserved[0]=77;
            const auto source=keys[2];
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before bone move");
            std::shared_ptr<BoneKeyDeletion> move;
            Check(PlanSignedBoneKeyMove(*f.app,1,3,move)==MMS_OK&&move,"actual host bone move plan");
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move bone keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2&&keys[2].frame==13,
                  "bone move did not join actual plugin history");
            auto target=source;target.frame=13;
            Check(!std::memcmp(&target,&keys[2],sizeof(target))&&f.bones[0].trans[0]==2,"bone move changed payload or plugin draft");
            Check(f.history.History(false)==MMS_OK&&!std::memcmp(&source,&keys[2],sizeof(source))&&f.app->CameraPositionX()==4,
                  "bone key undo consumed plugin edit");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==0,
                  "prior plugin edit lost undo after bone move");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&!std::memcmp(&target,&keys[2],sizeof(target))&&
                  f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==.25f,"bone move redo ordering");
            std::cout << "PASS real manifestless plugin and detached bone key move history\n";return 0;
        }
        if (mode == L"display-key-move") {
            f.model->displayKeys=mdl::KeyPoolCreate<mdl::DisplayKey>(2);
            auto* keys=f.model->displayKeys;keys[0].next=1;keys[1].frame=10;keys[1].visible=1;keys[1].allocated=3;
            f.model->ikChains=&f.displayIk;f.model->ikChainCount=1;
            f.model->boneOrderTable=&f.displayParent;f.model->boneOrderCount=1;
            for(unsigned i=0;i<2;++i){keys[i].ikStates=&f.displayFlags[i];keys[i].selectorStates=&f.displayParents[i];}
            f.app->CurrentFrame()=12;f.model->loadComplete=1;f.displayIk.enabled=0;
            f.displayParent.linkedModel=1;f.displayParent.linkedBone=0;f.displayParent.windowStart=10;
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before display move");
            std::shared_ptr<DisplayKeyDeletion> move;
            Check(PlanSignedDisplayKeyMove(*f.app,1,5,move)==MMS_OK&&move,"actual host display move plan");
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move display keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2&&keys[1].frame==15&&
                  !f.model->loadComplete&&f.displayIk.enabled==1&&f.displayParent.linkedModel==-1&&f.displayParent.windowEnd==15,
                  "display move did not publish keys and parent windows in actual plugin history");
            Check(f.history.History(false)==MMS_OK&&keys[1].frame==10&&f.model->loadComplete==1&&f.displayIk.enabled==0&&
                  f.displayParent.linkedModel==1&&f.displayParent.windowStart==10&&f.app->CameraPositionX()==4,
                  "display key undo consumed plugin edit or failed parent restoration");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==0,
                  "prior plugin edit lost undo after display move");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&keys[1].frame==15&&keys[1].allocated==3&&
                  f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==.25f&&
                  !f.model->loadComplete&&f.displayIk.enabled==1&&f.displayParent.windowEnd==15,
                  "display move redo ordering or payload");
            std::cout << "PASS real manifestless plugin and detached display key move history\n";return 0;
        }
        if (mode == L"global-key-move") {
            auto* camera=f.app->CameraKeys();camera[0].parentModel=-1;camera[0].fov=45;camera[0].distance=-20;
            camera[1]=camera[0];camera[0].next=1;camera[1].frame=12;camera[1].selected=1;
            auto* light=f.app->LightKeys();light[1]=light[0];light[0].next=1;light[1].frame=12;light[1].selected=1;
            Check(SendMessageW(f.window,probe,1,0)==0x701&&f.history.UndoCount()==1,"actual plugin before global move");
            std::shared_ptr<GlobalKeyDeletion> move;
            Check(PlanSignedGlobalKeyMove(*f.app,3,move)==MMS_OK&&move,"actual host global move plan");
            std::unique_ptr<SharedHistory::NativeTransaction> token;
            Check(f.history.PrepareNative("Move global keys",move,token,SharedHistory::NativeIntent::ExplicitCommit)==MMS_OK&&
                  f.history.CommitNative(std::move(token))==MMS_OK&&f.history.UndoCount()==2&&camera[1].frame==15&&light[1].frame==15,
                  "global move did not join actual plugin history");
            Check(f.history.History(false)==MMS_OK&&camera[1].frame==12&&light[1].frame==12&&f.app->CameraPositionX()==4,
                  "global key undo consumed plugin edit");
            Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1&&f.bones[0].trans[0]==0&&f.morphs[1].value==0,
                  "prior plugin edit lost undo");
            Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&camera[1].frame==15&&light[1].frame==15&&
                  f.app->CameraPositionX()==4&&f.bones[0].trans[0]==2&&f.morphs[1].value==.25f,"global move redo ordering");
            std::cout << "PASS real manifestless plugin and detached global key move history\n";return 0;
        }
        if (mode == L"timeline-history-gap" || mode == L"timeline-ui" || mode == L"timeline-signed-ui") {
            // The gesture now validates its native zero-frame dependencies.
            f.app->CameraKeys()[0].parentModel = -1; f.app->CameraKeys()[0].fov = 45;
            struct Cleanup {
                MMDApp* app;
                ~Cleanup() { negative_frames::Reset(app); }
            } cleanup{f.app.get()};
            // Seed the old negative timeline before enabling this app's common
            // journal. This is the same stored representation a project load
            // supplies; the actual drag below runs with the binding restored.
            {
                auto other = std::make_unique<MMDApp>();
                NativePoseTestBinding seedBinding(*other, f.history);
                Check(negative_frames::RegisterGlobal(f.app.get(), negative_frames::Global::Camera, -10),
                    "seed negative camera timeline");
            }
            Check(negative_frames::SelectCell(f.app.get(), -10, 0, false), "select negative camera key");
            Check(SendMessageW(f.window, probe, 1, 0) == 0x701 && f.history.UndoCount() == 1 &&
                  f.app->CameraPositionX() == 4, "seed actual legacy plugin transaction");
            if(mode==L"timeline-signed-ui") {
                struct Route {
                    MMDApp* previous=g_Block;
                    explicit Route(MMDApp* app){g_Block=app;routeTimelineMessages=true;}
                    ~Route(){routeTimelineMessages=false;ReleaseCapture();g_Block=previous;}
                } route(f.app.get());
                SetWindowPos(f.window,nullptr,0,0,900,900,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
                f.app->SidebarWidth()=600;f.renderer->screenWidth=900;f.renderer->screenHeight=700;
                f.app->state.timelineStartFrame=-20;
                auto* keys=f.app->CameraKeys();keys[0].next=1;keys[1]=keys[0];
                keys[1].frame=12;keys[1].previous=0;keys[1].next=2;keys[1].selected=1;
                keys[2]=keys[0];keys[2].frame=31;keys[2].previous=1;keys[2].next=0;
                const auto press=[&] {
                    PanelPaint(f.app.get());f.app->SceneModified()=0;
                    SendMessageW(f.window,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(232,165));
                    Check(GetCapture()==f.window&&negative_frames::BoundDragActive(f.app.get()),"real signed press did not own the gesture");
                    for(unsigned band=0;band<8;++band)
                        Check(!f.app->TimelineSelectionRecords(static_cast<TimelineSelectionBand>(band)),"signed press allocated legacy selection records");
                    SendMessageW(f.window,WM_MOUSEMOVE,MK_LBUTTON,MAKELPARAM(271,165));
                    Check(keys[1].frame==12&&negative_frames::CellSelected(f.app.get(),-7,0)&&
                        negative_frames::NativeDragOffset(f.app.get())==3&&!f.app->SceneModified()&&f.history.UndoCount()==1,
                        "real signed mouse preview wrote native keys/history or omitted negative half");
                    Check(f.app->state.rowHitBand0[35]==1&&f.app->state.rowHitBand0[32]!=1,
                        "native marker hit map did not follow private preview");
                };
                for(unsigned reason=0;reason<3;++reason) {
                    press();
                    if(reason==0)SendMessageW(f.window,WM_KEYDOWN,VK_ESCAPE,0);
                    else if(reason==1)SendMessageW(f.window,WM_CANCELMODE,0,0);
                    else ReleaseCapture();
                    Check(keys[1].frame==12&&negative_frames::CellSelected(f.app.get(),-10,0)&&f.history.UndoCount()==1&&!GetCapture(),
                        "real signed cancellation wrote one storage half");
                }
                press();SendMessageW(f.window,WM_LBUTTONUP,0,MAKELPARAM(284,165));
                Check(keys[1].frame==16&&negative_frames::CellSelected(f.app.get(),-6,0)&&f.history.UndoCount()==2&&!GetCapture()&&
                    f.app->CameraPositionX()==4,"signed release failed atomic publication or overwrote plugin draft");
                Check(f.history.History(false)==MMS_OK&&keys[1].frame==12&&negative_frames::CellSelected(f.app.get(),-10,0)&&
                    f.app->CameraPositionX()==4,"signed HWND undo consumed the preceding plugin operation");
                Check(f.history.History(false)==MMS_OK&&f.app->CameraPositionX()==1,"plugin edit lost after signed HWND move");
                Check(f.history.History(true)==MMS_OK&&f.history.History(true)==MMS_OK&&keys[1].frame==16&&
                    negative_frames::CellSelected(f.app.get(),-6,0),"signed HWND and plugin redo ordering");
                std::cout<<"PASS real manifestless mixed signed HWND press, private hit map, cancellation and atomic release\n";return 0;
            }
            if (mode == L"timeline-ui") {
                struct Route {
                    MMDApp* previous = g_Block;
                    explicit Route(MMDApp* app) { g_Block = app; routeTimelineMessages = true; }
                    ~Route() { routeTimelineMessages = false; ReleaseCapture(); g_Block = previous; }
                } route(f.app.get());
                const auto begin = [&] {
                    f.app->SelectionBoxDragging() = 1; f.app->TimelineSelectionChanged() = 1;
                    f.app->SelectionBoxAnchorX() = 0; f.app->MouseX() = 6; f.app->MouseY() = 20;
                    f.app->SceneModified() = 0;
                    negative_frames::BeginDrag(f.app.get());
                    SendMessageW(f.window, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(45, 20));
                    Check(!f.app->SceneModified() && f.history.UndoCount() == 1,
                          "mouse preview marked dirty or committed before release");
                };
                for (unsigned reason = 0; reason < 3; ++reason) {
                    SetCapture(f.window);
                    Check(GetCapture() == f.window, "capture timeline host");
                    begin();
                    Check(negative_frames::CellSelected(f.app.get(), -7, 0), "timeline preview");
                    if (reason == 0) SendMessageW(f.window, WM_KEYDOWN, VK_ESCAPE, 0);
                    else if (reason == 1) SendMessageW(f.window, WM_CANCELMODE, 0, 0);
                    else ReleaseCapture();
                    Check(!negative_frames::BoundDragActive(f.app.get()) && !GetCapture() &&
                          negative_frames::CellSelected(f.app.get(), -10, 0) && f.history.UndoCount() == 1,
                          "window cancellation committed preview or retained capture");
                }
                SetCapture(f.window);
                begin();
                SendMessageW(f.window, WM_LBUTTONUP, 0, MAKELPARAM(58, 20));
                Check(!GetCapture() && !negative_frames::BoundDragActive(f.app.get()) &&
                      negative_frames::CellSelected(f.app.get(), -6, 0) && f.history.UndoCount() == 2,
                      "normal mouse release did not commit before capture loss");
                Check(f.history.History(false) == MMS_OK && negative_frames::CellSelected(f.app.get(), -10, 0) &&
                      f.app->CameraPositionX() == 4, "window drag undo consumed plugin edit");
                Check(f.history.History(false) == MMS_OK && f.app->CameraPositionX() == 1,
                      "plugin edit no longer undoable after window drag");
                Check(f.history.History(true) == MMS_OK && f.history.History(true) == MMS_OK &&
                      f.app->CameraPositionX() == 4 && negative_frames::CellSelected(f.app.get(), -6, 0),
                      "plugin and window drag redo ordering");
                std::cout << "PASS real manifestless plugin with HWND motion, Escape, cancel, capture loss and release history\n";
                return 0;
            }
            const auto before = f.history.UndoCount();
            negative_frames::BeginDrag(f.app.get());
            negative_frames::Drag(f.app.get(), 3);
            negative_frames::EndDrag(f.app.get());
            const bool moved = negative_frames::CellSelected(f.app.get(), -7, 0);
            const auto after = f.history.UndoCount();
            const auto undo = f.history.History(false);
            const bool restored = negative_frames::CellSelected(f.app.get(), -10, 0);
            std::cout << "{\"probe\":\"timeline-history-gap\",\"dragMoved\":" << (moved ? "true" : "false")
                      << ",\"historyBefore\":" << before << ",\"historyAfter\":" << after
                      << ",\"undoResult\":" << undo << ",\"undoRestoredDraggedKey\":" << (restored ? "true" : "false")
                      << ",\"cameraAfterUndo\":" << f.app->CameraPositionX() << "}\n";
            Check(moved && after == before + 1 && undo == MMS_OK && restored && f.app->CameraPositionX() == 4,
                "timeline drag bypassed the common journal; undo consumed the preceding plugin edit");
            std::cout << "PASS real manifestless plugin and native timeline history ordering\n"; return 0;
        }
        if (mode == L"light-ui") {
            INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
            Check(InitCommonControlsEx(&controls) != FALSE, "light trackbar initialization");
            HWND edit[2]{}, slider[2]{};
            for (unsigned i = 0; i < 2; ++i) {
                edit[i] = CreateWindowW(L"EDIT", L"0", WS_CHILD, 0, 0, 90, 20, f.window,
                    reinterpret_cast<HMENU>(INT_PTR(461 + 3 * i)), GetModuleHandleW(nullptr), nullptr);
                slider[i] = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD, 0, 0, 90, 20, f.window,
                    reinterpret_cast<HMENU>(INT_PTR(455 + 3 * i)), GetModuleHandleW(nullptr), nullptr);
                Check(edit[i] && slider[i], "light readout controls");
                SendMessageW(slider[i], TBM_SETRANGEMIN, FALSE, i ? -100 : 0);
                SendMessageW(slider[i], TBM_SETRANGEMAX, FALSE, i ? 100 : 256);
            }
            Check(SendMessageW(f.window, WM_APP + 0x515, 0, 0) == 0x704 && f.history.UndoCount() == 1 &&
                !f.app->PhysicsResetPending(), "actual light callback publication");
            const auto check = [&](bool applied) {
                char text[64]{}; GetWindowTextA(edit[0], text, sizeof(text));
                Check(std::strcmp(text, applied ? "192" : "154") == 0 &&
                    SendMessageW(slider[0], TBM_GETPOS, 0, 0) == (applied ? 192 : 154) &&
                    SendMessageW(slider[1], TBM_GETPOS, 0, 0) == (applied ? -27 : -50), "light readout did not follow exact authored values");
                Check(f.device.lightCalls && f.device.lastLight.Ambient.r == (applied ? .75f : .602f) &&
                    f.device.lastLight.Direction.y == (applied ? -2.f : -1.f) &&
                    f.device.lastLight.Direction.x == -.5f && f.device.lastLight.Diffuse.b == (applied ? 10.f : 0.f),
                    "device light publication lost independent fields");
            };
            check(true);
            for (bool redo : {false, true}) {
                Check(f.history.History(redo) == MMS_OK, "light history replay");
                PublishBoundHistoryEffects(*f.app, f.history, f.history.LastPublicationEffects(),
                    f.history.LastPublicationRequiresPhysicsReset());
                check(redo);
            }
            SetWindowTextA(edit[0], "pending input"); SendMessageW(edit[0], EM_SETMODIFY, TRUE, 0);
            RefreshBoundPoseReadout(*f.app); char text[64]{}; GetWindowTextA(edit[0], text, sizeof(text));
            Check(std::strcmp(text, "pending input") == 0, "history readout overwrote pending light text");
            std::cout << "PASS real manifestless light callback, device fields, UI and history replay\n"; return 0;
        }
        if (mode == L"morph-ui") {
            INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_BAR_CLASSES};
            Check(InitCommonControlsEx(&controls) != FALSE, "morph trackbar initialization");
            f.app->CameraMode() = 0; f.app->SelectedModelSlot() = 1; f.model->selectedBone = -1;
            for (auto& selected : f.model->selectedMorphs) selected = -1;
            f.model->selectedMorphs[0] = 1;
            const auto edit = CreateWindowW(L"EDIT", L"0", WS_CHILD, 0, 0, 90, 20, f.window,
                reinterpret_cast<HMENU>(INT_PTR(506)), GetModuleHandleW(nullptr), nullptr);
            const auto slider = CreateWindowW(TRACKBAR_CLASSW, L"", WS_CHILD, 0, 0, 90, 20, f.window,
                reinterpret_cast<HMENU>(INT_PTR(505)), GetModuleHandleW(nullptr), nullptr);
            Check(edit && slider, "morph readout controls");
            SendMessageW(slider, TBM_SETRANGE, FALSE, MAKELPARAM(0, 100));
            Check(SendMessageW(f.window, WM_APP + 0x514, 0, 0) == 0x703 && f.morphs[1].value == .53f &&
                  f.history.UndoCount() == 1 && !f.app->PhysicsResetPending(), "weight-only actual callback publication");
            char text[64]{}; GetWindowTextA(edit, text, sizeof(text));
            Check(std::strcmp(text, "0.5300") == 0 && SendMessageW(slider, TBM_GETPOS, 0, 0) == 53,
                "callback did not refresh morph text and exact slider tick");
            for (bool redo : {false, true}) {
                Check(f.history.History(redo) == MMS_OK, "morph readout history replay");
                PublishBoundHistoryEffects(*f.app, f.history, f.history.LastPublicationEffects(),
                    f.history.LastPublicationRequiresPhysicsReset());
                GetWindowTextA(edit, text, sizeof(text));
                Check(std::strcmp(text, redo ? "0.5300" : "0.0000") == 0 &&
                      SendMessageW(slider, TBM_GETPOS, 0, 0) == (redo ? 53 : 0), "replayed morph readout is stale");
            }
            SetWindowTextA(edit, "pending input"); SendMessageW(edit, EM_SETMODIFY, TRUE, 0);
            RefreshBoundPoseReadout(*f.app); GetWindowTextA(edit, text, sizeof(text));
            Check(std::strcmp(text, "pending input") == 0, "history readout overwrote uncommitted morph text");
            std::cout << "PASS real manifestless morph callback, exact slider tick and history readout\n"; return 0;
        }
        if (mode.rfind(L"effect-", 0) == 0) {
            Effect effect;
            const int callbackMode = mode == L"effect-throw" ? 2 : mode == L"effect-window" ? 3 :
                mode == L"effect-unsupported" ? 4 : mode == L"effect-stop" ? 5 : mode == L"effect-recursive" ? 7 :
                mode == L"effect-window-stop" ? 9 : 1;
            Check(SendMessageW(f.window, installEffect, callbackMode, reinterpret_cast<LPARAM>(effect.Get())) == 0x702,
                "reference HookEffectGetDesc installation");
            D3DXEFFECT_DESC description{};
            HRESULT result = E_FAIL;
            if (mode == L"effect-worker") {
                std::thread worker([&] { result = effect.Get()->GetDesc(&description); }); worker.join();
            } else {
                if (mode == L"effect-busy") f.app->sceneRecoveryPending = true;
                result = effect.Get()->GetDesc(&description);
                f.app->sceneRecoveryPending = false;
            }
            Check(result == (mode == L"effect-throw" ? E_FAIL : S_OK), "effect native return preserved");
            if (mode == L"effect-worker") {
                Check(events[10] == 1 && !events[4] && originalDescriptions == 1 && description.Techniques == 9 &&
                      f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 && f.dirty[0] == 0 &&
                      f.morphs[1].value == 0 && !f.app->SceneModified() && !f.history.UndoCount() && !f.history.RedoCount(),
                      "worker effect edit reached the private callback but escaped into live scene/history");
                DrainEffectRetirement(f.window);
                Check(events[4] == 1 && events[5] == 1 && !GetModuleHandleW(L"candidate.dll") &&
                      effect.Get()->GetDesc(&description) == S_OK && originalDescriptions == 2 && events[10] == 1,
                      "rejected worker write did not retire the plugin and restore the native method");
            } else if (mode == L"effect-busy") {
                Check(!events[10] && !events[4] && originalDescriptions == 1 && description.Techniques == 9 &&
                      f.app->CameraPositionX() == 1 && !f.history.UndoCount(), "unavailable scene did not forward original effect body");
                Check(effect.Get()->GetDesc(&description) == S_OK && events[10] == 1 && f.app->CameraPositionX() == 4 &&
                      f.history.UndoCount() == 1, "transient scene refusal incorrectly retired plugin");
            } else if (mode == L"effect-throw" || mode == L"effect-unsupported" || mode == L"effect-stop" || mode == L"effect-window-stop") {
                Check(events[10] == 1 && !events[4] && f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 &&
                      f.morphs[1].value == 0 && !f.history.UndoCount(), "failed effect call published scene or destroyed its executing object");
                if (mode == L"effect-stop" || mode == L"effect-window-stop") Check(stoppedFrameAlive, "stop destroyed active effect frame");
                DrainEffectRetirement(f.window);
                Check(events[4] == 1 && events[5] == 1 && !GetModuleHandleW(L"candidate.dll") &&
                      effect.Get()->GetDesc(&description) == S_OK, "effect frame failed to drain and restore native vtable");
            } else {
                const bool nested = mode == L"effect-window" || mode == L"effect-recursive";
                Check(events[10] == (mode == L"effect-recursive" ? 2 : 1) && description.Techniques == 9 &&
                      f.app->CameraPositionX() == (nested ? 7.f : 4.f) && f.bones[0].trans[0] == (nested ? 4.f : 2.f) &&
                      f.morphs[1].value == (nested ? .5f : .25f) && f.history.UndoCount() == 1, "effect scene did not publish one atomic mixed edit");
                if (nested) Check(nestedStayedPrivate, "nested effect scene published before outer return");
                legacy_mmd_plugin::Stop();
                Check(!GetModuleHandleW(L"candidate.dll") && effect.Get()->GetDesc(&description) == S_OK &&
                      f.history.History(false) == MMS_OK && f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 &&
                      f.morphs[1].value == 0 && f.history.History(true) == MMS_OK && f.app->CameraPositionX() == (nested ? 7.f : 4.f) &&
                      f.morphs[1].value == (nested ? .5f : .25f),
                      "effect history did not survive unload");
            }
            std::cout << "PASS real manifestless HookEffect scene boundary and lifetime\n"; return 0;
        }
        if (mode == L"normal" || mode == L"nested" || mode == L"explicit" || mode == L"stop-throw" || mode == L"reload" || mode == L"cached") {
            if (mode == L"explicit") Check(f.history.SetMode(SharedHistory::RecordingMode::ExplicitOnly) == MMS_OK, "explicit-only host history");
            const auto result = mode == L"explicit" ? SendMessageW(f.window, WM_COMMAND, command, 0) :
                SendMessageW(f.window, probe, mode == L"nested" ? 3 : mode == L"cached" ? 6 : 1, 0);
            float x = mode == L"nested" ? 7.f : 4.f, bone = mode == L"nested" ? 4.f : 2.f;
            Check(result == 0x701 && f.app->CameraPositionX() == x && f.bones[0].trans[0] == bone && f.dirty[0] == 1 &&
                  f.history.UndoCount() == 1, "host callback did not commit a single mixed edit");
            Check(f.morphs[1].value == (mode == L"cached" ? 0.f : mode == L"nested" ? .5f : .25f), "window morph weight did not join mixed edit");
            if (mode == L"nested") Check(nestedStayedPrivate, "nested callback published before outer return");
            Check(f.history.History(false) == MMS_OK && f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 &&
                  f.dirty[0] == 0 && f.morphs[1].value == 0 && SendMessageW(f.window, probe, 0, 0) == 100 && f.history.RedoCount() == 1,
                  "actual getter did not reconcile undo without losing redo");
            Check(f.history.History(true) == MMS_OK && SendMessageW(f.window, probe, 0, 0) == LRESULT(x * 100), "getter redo refresh");
            float undoX = 1;
            if (mode == L"reload") {
                // Project replacement resets the old journal before publishing
                // a new scene generation; it must not replay old-scene deltas.
                Check(f.history.Reset() == MMS_OK, "scene replacement journal reset");
                f.app->AdvanceSceneGeneration();
                Check(SendMessageW(f.window, probe, 0, 0) == LRESULT(x * 100), "getter scene replacement refresh");
                undoX = x; x += 3;
                Check(SendMessageW(f.window, probe, 1, 0) == 0x701 && f.app->CameraPositionX() == x && f.history.UndoCount() == 1,
                      "new scene edit did not use replacement journal");
            }
            if (mode == L"stop-throw") SetEnvironmentVariableW(L"MMS_TEST_SCENE_STOP_THROW", L"1");
            legacy_mmd_plugin::Stop();
            Check(events[4] == 1 && events[5] == (mode == L"stop-throw" ? 0 : 1) && f.app->CameraPositionX() == x,
                  "stop/destructor private writes escaped cancellation");
            if (mode == L"stop-throw") {
                const auto module = GetModuleHandleW(L"candidate.dll");
                const auto read = reinterpret_cast<float(*)()>(GetProcAddress(module, "CachedSceneValue"));
                Check(module && read && read() == x, "failed teardown did not retain cached owned storage");
            } else Check(!GetModuleHandleW(L"candidate.dll"), "drained module remained loaded");
            Check(f.history.History(false) == MMS_OK && f.app->CameraPositionX() == undoX, "plugin unload invalidated undo");
        } else if (mode == L"throw" || mode == L"unsupported" || mode == L"stop") {
            SendMessageW(f.window, probe, mode == L"throw" ? 2 : mode == L"unsupported" ? 4 : 5, 0);
            Check(f.app->CameraPositionX() == 1 && f.bones[0].trans[0] == 0 && f.dirty[0] == 0 &&
                  f.morphs[1].value == 0 && f.history.UndoCount() == 0 && events[4] == 1 && events[5] == 1 && !GetModuleHandleW(L"candidate.dll"),
                  "failed/stopped callback published partial state or unloaded before draining");
            if (mode == L"stop") Check(stoppedFrameAlive, "nested stop destroyed executing plugin");
        } else if (mode == L"device") {
            Check(legacy_mmd_plugin::BeginScene(&f.device) == S_OK && events[8] == 1 && f.app->CameraPositionX() == 6 &&
                  f.history.UndoCount() == 1, "device callback getter transaction");
            Check(f.history.History(false) == MMS_OK && f.app->CameraPositionX() == 1, "device callback undo");
        } else throw std::runtime_error("unknown mode");
        Check(!errors, "unexpected load error dialog");
        std::cout << "PASS real manifestless scene getter dispatch, common history and lifecycle\n";
        return 0;
    } catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
