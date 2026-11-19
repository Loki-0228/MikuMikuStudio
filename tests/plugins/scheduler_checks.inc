#include "mikumikustudio/keyboard_input.hpp"
#include "../../src/render/d3d12_viewport_bones.hpp"
#include "../../src/render/d3d12_viewport_indices.hpp"

namespace scheduler_checks {
bool available=true;
bool rejectRender=false;
decltype(&RenderFrameSceneForOutput) realOutputRender=nullptr;
void OutputRender(MMDApp* app) { if(!rejectRender) realOutputRender(app); }
decltype(&IsWindowVisible) realVisible=nullptr;
BOOL WINAPI Visible(HWND window) {
    if(g_Block && (window==g_Block->MainWindow() || window==g_Block->FloatingWindow())) return available;
    return realVisible(window);
}
uint64_t Count(ui_metrics::Counter counter) { return ui_metrics::counts[counter].load(); }
void Tick(MMDApp* app) { Sleep(3); updates::SafePoint(app); }
void Paint(MMDApp* app,const RECT& area) {
    HDC dc=GetDC(app->MainWindow());previewDC=dc;forcedPaintRect=&area;
    SendMessageW(app->MainWindow(),WM_PAINT,0,0);
    previewDC=nullptr;forcedPaintRect=nullptr;ReleaseDC(app->MainWindow(),dc);
}

HWND WINAPI TimelineForeground() { return g_Block->MainWindow(); }

void CheckFrameKeyRepeat(MMDApp* app) {
    const HWND owner = app->MainWindow();
    const HWND previousFocus = GetFocus();
    SetFocus(owner);
    Check(GetFocus() == owner, "the main timeline owns keyboard focus");
    decltype(&GetForegroundWindow) realForeground = nullptr;
    Hook(&GetForegroundWindow, &TimelineForeground, &realForeground);
    unsigned char keys[256]{};
    SetPolledKeyStateForTests(keys);
    Tick(app);

    const int start = app->CurrentFrame();
    keys[VK_RIGHT] = 0x80;
    SetPolledKeyStateForTests(keys);
    Tick(app);
    Check(app->CurrentFrame() == start + 1, "Right press advances one frame immediately");
    const auto deadline = GetTickCount64() + 1200;
    while (app->CurrentFrame() < start + 4 && app->WindowLayoutReady() && GetTickCount64() < deadline)
        Tick(app);
    Check(app->WindowLayoutReady(), "holding Right keeps the coordinator available after the first repeat");
    Check(app->CurrentFrame() >= start + 4, "holding Right advances through multiple repeats without keyboard messages");

    keys[VK_RIGHT] = 0;
    SetPolledKeyStateForTests(keys);
    const int released = app->CurrentFrame();
    for (int i = 0; i < 4; ++i) Tick(app);
    Check(app->CurrentFrame() == released, "releasing Right stops the repeats");
    keys[VK_LEFT] = 0x80;
    SetPolledKeyStateForTests(keys);
    Tick(app);
    Check(app->CurrentFrame() == released - 1, "Left still moves back exactly one frame on press");
    ClearPolledKeyStateForTests();
    Check(MH_DisableHook(&GetForegroundWindow) == MH_OK &&
          MH_RemoveHook(&GetForegroundWindow) == MH_OK, "restore the foreground query");
    SetFocus(previousFocus);
    std::puts("PASS timeline arrow hold and release through the production coordinator");
}

void CheckViewportBonePreparation(MMDApp* app) {
    using Preparation = ViewportBonePreparation;
    ViewportPreparationWorker worker;
    Preparation preparation(worker);
    const Preparation::Pose* pose = nullptr;
    const int slot = kModelSlotCount - 1;
    auto* saved = app->ModelSlot(slot);
    auto model = std::make_unique<mdl::ModelRecord>();
    model->loadComplete = 1;
    model->vertexCount = model->boneCount = model->materialCount = 1;
    mdl::BoneRecord bone{};
    model->boneTable = &bone;
    bone.matInit[0] = bone.matInit[5] = bone.matInit[10] = bone.matInit[15] = 1.f;
    app->ModelSlot(slot) = reinterpret_cast<unsigned char*>(model.get());

    Check(!preparation.Poll(*app, pose) && !pose, "queue the copied viewport pose without waiting");
    bone.matInit[0] = 1.5f;
    bone.matInit[12] = 3.f;
    const auto deadline = GetTickCount64() + 1500;
    while (!preparation.Poll(*app, pose) && GetTickCount64() < deadline) Sleep(1);
    Check(pose && pose->models[slot].size() == 1, "publish the finished viewport pose");
    const auto& ready = pose->models[slot].front();
    gpu::Bone expected{};
    std::memcpy(expected.matrix, bone.matInit, sizeof(expected.matrix));
    float rotation[4];
    auto& api = d3dx::Get();
    Check(api.Load(), "load the native bone quaternion routine");
    api.quatFromMatrix(rotation, reinterpret_cast<const d3dx::D3DXMATRIXF*>(expected.matrix));
    CompleteGpuBone(expected, rotation);
    Check(std::memcmp(&ready, &expected, sizeof(ready)) == 0,
          "discard the stale pose and match the synchronous affine bone record");
    const Preparation::Pose* cached = nullptr;
    Check(preparation.Poll(*app, cached) && cached == pose, "reuse the current packed bones");

    bone.matInit[12] = 7.f;
    Check(!preparation.Poll(*app, cached), "queue another independent snapshot");
    app->ModelSlot(slot) = saved;
    model.reset();
    std::puts("PASS viewport bone preparation rejects stale poses and survives model removal");
}

void CheckViewportIndexPreparation() {
    ViewportPreparationWorker worker;
    ViewportIndexPreparation preparation(worker);
    std::vector<std::uint16_t> pmd{2, 900, 0, 900, 1, 900};
    std::vector<std::uint32_t> pmx{1, 2, 0};
    constexpr unsigned pmdSlot = 11, pmxSlot = 5;
    std::vector<ViewportModelIndices> ordered{
        {pmdSlot, 3, 3, false, pmd.data()}, {pmxSlot, 3, 3, true, pmx.data()}
    };
    const ViewportIndexPreparation::Topology* mesh = nullptr;
    Check(!preparation.Poll(ordered, mesh) && !mesh, "queue preview model indices without waiting");
    const auto waitForMesh = [&] {
        const auto deadline = GetTickCount64() + 1500;
        while (!preparation.Poll(ordered, mesh) && GetTickCount64() < deadline) Sleep(1);
        Check(mesh != nullptr, "publish prepared preview model indices");
    };
    std::swap(ordered[0], ordered[1]);
    pmx[1] = 0;
    waitForMesh();
    Check(mesh->first[pmxSlot] == 0 && mesh->first[pmdSlot] == 3 &&
          mesh->indices == std::vector<unsigned>{1, 0, 0, 5, 3, 4},
          "reject stale topology and rebase PMD and PMX in the current draw order");
    const auto* cached = mesh;
    Check(preparation.Poll(ordered, mesh) && mesh == cached, "reuse unchanged preview mesh topology");
    pmd[0] = 3;
    bool rejected = false;
    try { waitForMesh(); }
    catch (const std::runtime_error&) { rejected = true; }
    Check(rejected, "reject out-of-range model indices before recording DX12 commands");
}

void Run(MMDApp* app) {
    CheckViewportIndexPreparation();
    CheckViewportBonePreparation(app);
    Hook(&IsWindowVisible,&Visible,&realVisible);
    Hook(&RenderFrameSceneForOutput,&OutputRender,&realOutputRender);
    app->FpsLimit()=1000;app->FrameVolumeControlEnabled()=1;
    Check(updates::Initialize(app),"initialize production update coordinator");
    // Drain startup notifications and the existing two-pass pose gate.
    for(unsigned n=0;n<20;++n) {
        MSG msg{};for(unsigned i=0;i<64 && PeekMessageW(&msg,nullptr,0,0,PM_REMOVE);++i) {TranslateMessage(&msg);DispatchMessageW(&msg);}
        Tick(app);
    }
    Check(app->MessageSeen()==0,"stopped scene reaches a clean render gate");
    auto* world=app->Physics()->world;
    Check(world!=nullptr,"production physics world exists");
    btSphereShape shape(.1f);btVector3 inertia;shape.calculateLocalInertia(1,inertia);
    btRigidBody::btRigidBodyConstructionInfo bodyInfo(1,nullptr,&shape,inertia);
    btRigidBody body(bodyInfo);auto transform=btTransform::getIdentity();transform.setOrigin(btVector3(0,100,0));
    body.setWorldTransform(transform);body.setLinearVelocity(btVector3(1,0,0));world->addRigidBody(&body);
    const auto scene=Count(ui_metrics::Scene), effect=Count(ui_metrics::EffectBegin), present=Count(ui_metrics::Present), reset=Count(ui_metrics::Reset);
    const RECT ui{0,50,app->SidebarWidth()-10,90};
    for(unsigned i=0;i<8;++i) Paint(app,ui);
    for(unsigned i=0;i<8;++i)
        SendMessageW(app->MainWindow(),WM_MOUSEMOVE,0,MAKELPARAM(10+i,80));
    const auto scroll=GetDlgItem(app->MainWindow(),panel::kTimelineVScroll);
    SendMessageW(app->MainWindow(),WM_VSCROLL,SB_LINEDOWN,reinterpret_cast<LPARAM>(scroll));
    NMCUSTOMDRAW draw{};draw.hdr.hwndFrom=GetDlgItem(app->MainWindow(),panel::kPlayButton);
    draw.hdr.idFrom=panel::kPlayButton;draw.hdr.code=NM_CUSTOMDRAW;draw.dwDrawStage=CDDS_PREPAINT;
    draw.hdc=GetDC(draw.hdr.hwndFrom);GetClientRect(draw.hdr.hwndFrom,&draw.rc);
    SendMessageW(app->MainWindow(),WM_NOTIFY,draw.hdr.idFrom,reinterpret_cast<LPARAM>(&draw));ReleaseDC(draw.hdr.hwndFrom,draw.hdc);
    Check(Count(ui_metrics::Scene)==scene,"WM_PAINT never renders synchronously");
    for(unsigned i=0;i<4;++i) Tick(app);
    Check(Count(ui_metrics::Scene)==scene && Count(ui_metrics::EffectBegin)==effect && Count(ui_metrics::Present)==present && Count(ui_metrics::Reset)==reset,
        "pure UI paint, passive pointer motion and timeline row scroll add no scene work");
    updates::ObserveMessage(app,WM_MOUSEMOVE,MK_RBUTTON,0);
    Check(app->MessageSeen()==1,"pressed pointer motion still requests scene work");
    app->MessageSeen()=0;
    const RECT viewport=FramePresentationRect(app);
    const auto physics=Count(ui_metrics::Physics);
    const auto frame=app->CurrentFrame();
    const auto cursor=app->PlaybackCursorSeconds();
    app->state.scrollCbSize = 0;
    for(unsigned i=0;i<8;++i) Paint(app,viewport);
    Check(app->state.scrollCbSize==0,"viewport-only exposure bypasses editor chrome and timeline scrollbar work");
    Paint(app,ui);
    Check(app->state.scrollCbSize==sizeof(SCROLLINFO),"editor damage still refreshes chrome and timeline scrollbar");
    Check(Count(ui_metrics::Scene)==scene,"viewport exposure only queues recovery");
    Tick(app);
    Check(Count(ui_metrics::Scene)==scene+1 && Count(ui_metrics::Present)==present+1,"coalesced exposure renders and presents one valid replacement frame");
    for(unsigned i=0;i<4;++i) Tick(app);
    Check(Count(ui_metrics::Scene)==scene+1,"exposure recovery does not restart the two-pass edit gate");
    Check(Count(ui_metrics::Physics)==physics && app->CurrentFrame()==frame && app->PlaybackCursorSeconds()==cursor,
        "exposure recovery does not enter physics or advance animation time");
    Check(body.getWorldTransform()==transform && body.getLinearVelocity()==btVector3(1,0,0),"exposure preserves a live dynamic rigid body's transform and velocity");
    const auto failedPresent=Count(ui_metrics::Present);
    rejectRender=true;updates::RequestViewport(app);Tick(app);
    Check(Count(ui_metrics::Present)==failedPresent,"failed exposure never presents an invalid discarded backbuffer");
    rejectRender=false;Tick(app);
    Check(Count(ui_metrics::Present)==failedPresent+1,"failed exposure retains its render request for the next safe point");
    auto before=Count(ui_metrics::Scene);
    EnableWindow(app->MainWindow(),FALSE);Paint(app,viewport);Tick(app);
    Check(Count(ui_metrics::Scene)==before,"disabled modal owner retains requests without rendering");
    EnableWindow(app->MainWindow(),TRUE);Tick(app);
    Check(Count(ui_metrics::Scene)==before+1,"modal owner resume consumes retained recovery");
    before=Count(ui_metrics::Scene);available=false;
    updates::RequestViewport(app,true);Tick(app);
    Check(Count(ui_metrics::Scene)==before && updates::WaitMilliseconds(app)>0,"hidden viewport retains work without a busy wait");
    available=true;Tick(app);
    Check(Count(ui_metrics::Scene)==before+1,"restored viewport processes latest geometry");
    before=Count(ui_metrics::Scene);updates::RequestViewport(app);
    { updates::MessageScope dispatch;Tick(app);Check(updates::WaitMilliseconds(app)>0,"nested modal dispatch backs off its timer"); }
    Check(Count(ui_metrics::Scene)==before,"ordinary nested dispatch cannot run a frame");
    Tick(app);Check(Count(ui_metrics::Scene)==before+1,"outer safe point drains deferred work");
    before=Count(ui_metrics::Scene);updates::RequestViewport(app);
    { updates::FrameScope frame;Tick(app);FrameDriver(app);Check(updates::WaitMilliseconds(app)>0,"active frame has a bounded wait"); }
    Check(Count(ui_metrics::Scene)==before,"both scheduler and frame driver reject recursive execution");
    Tick(app);Check(Count(ui_metrics::Scene)==before+1,"reentrant request survives until next safe point");
    before=Count(ui_metrics::Scene);updates::RequestViewport(app);
    { updates::MessageScope loop; updates::ObserveMessage(app,WM_ENTERSIZEMOVE,0,0);Tick(app);updates::ObserveMessage(app,WM_EXITSIZEMOVE,0,0); }
    Check(Count(ui_metrics::Scene)==before+1,"native move-size loop uses the same bounded safe point");
    Tick(app);
    Check(Count(ui_metrics::Reset)==reset,"UI and exposure cases do not reset the device");
    before=Count(ui_metrics::Physics);
    RECT bounds{};GetWindowRect(app->MainWindow(),&bounds);
    SetWindowPos(app->MainWindow(),nullptr,0,0,bounds.right-bounds.left-8,bounds.bottom-bounds.top,
        SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
    Tick(app);
    Check(Count(ui_metrics::Physics)==before && app->CurrentFrame()==frame && app->PlaybackCursorSeconds()==cursor,
        "stopped window resize redraws without physics or animation advance");
    Check(body.getWorldTransform()==transform && body.getLinearVelocity()==btVector3(1,0,0),"window resize preserves the live rigid body");
    before=Count(ui_metrics::Scene);
    { ScopedSceneMutation mutation(*app);updates::RequestViewport(app);Tick(app);
      Check(Count(ui_metrics::Scene)==before && updates::WaitMilliseconds(app)>0,"scene mutation retains requests with a bounded wait"); }
    for(unsigned i=0;i<4;++i) Tick(app);
    before=Count(ui_metrics::Scene);
    { bake::ScopedUiLock lock(nullptr);updates::RequestViewport(app);Tick(app);
      Check(Count(ui_metrics::Scene)==before && updates::WaitMilliseconds(app)>0,"bake lock retains requests with a bounded wait"); }
    Tick(app);Check(Count(ui_metrics::Scene)>before,"unlock resumes pending viewport work");
    SetWindowTextW(GetDlgItem(app->MainWindow(),panel::kPlayStartFrameEdit),L"0");
    SetWindowTextW(GetDlgItem(app->MainWindow(),panel::kPlayStopFrameEdit),L"120");
    app->PlaybackLoopEnabled()=0;app->PlaybackStartsAtCurrentFrame()=0;app->MilliToSec()=.001f;
    CommandDispatch(GetDlgItem(app->MainWindow(),panel::kPlayButton),MAKEWPARAM(408,BN_CLICKED));
    Check(app->PlaybackActive()!=0,"production play command starts playback");
    before=Count(ui_metrics::Scene);
    for(unsigned i=0;i<8;++i){Sleep(20);Tick(app);}
    Check(app->PlaybackCursorSeconds()>0 && Count(ui_metrics::Scene)>before,"unified clock advances playback and renders while no window messages arrive");
    Check(!(body.getWorldTransform()==transform),"playback still advances the dynamic rigid body");
    app->PlaybackActive()=0;StopPlayback(app);world->removeRigidBody(&body);
    CheckFrameKeyRepeat(app);
    std::printf("METRICS paint=%llu scene=%llu effectBegin=%llu reset=%llu present=%llu\n",
        Count(ui_metrics::Paint),Count(ui_metrics::Scene),Count(ui_metrics::EffectBegin),Count(ui_metrics::Reset),Count(ui_metrics::Present));
    updates::Shutdown(app);available=false;
}
}
