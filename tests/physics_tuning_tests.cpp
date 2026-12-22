// MAINTENANCE: regression-keep; rate compensation, CFM stability and native settings controls.
#include "../src/window/physics_settings_controls.hpp"
#include "../src/window/physics_dialog_layout.hpp"
#include "slider_readout_spy.hpp"
#include "../src/physics/tuned_constraint_solver.hpp"
#include "../src/physics/playback_constraint.hpp"
#include "mikumikustudio/dynamics_world.hpp"
#include "mikumikustudio/playback_timing.hpp"
#include <btBulletDynamicsCommon.h>
#if !MMD_ORIGINAL_PROFILE
#include <BulletSoftBody/btSoftBodyRigidBodyCollisionConfiguration.h>
#endif
#include <cstdio>
#include <array>
#include <type_traits>
#include <cstdlib>
#include <cstring>
#include <vector>

using namespace mikumikustudio;
namespace {
namespace ui = physics_settings_controls;
int checks = 0;
void Check(bool ok, const char* message) {
    ++checks;
    if (!ok) { std::fprintf(stderr,"FAIL %s\n",message); std::exit(1); }
}
void Parameters() {
    bake::Settings s;
    for (double rate : {15.0,30.0,37.5,60.0,75.0,120.0,240.0,480.0,960.0}) {
        const auto tuned = bake::SolverSettings(s,rate);
        Check(std::abs(std::pow(1.0-tuned.erp,rate/10.0)-std::pow(.8,6))<1e-6,
              "automatic ERP keeps the same error decay per second");
    }
    s.cfm=.01f;
    for (int rate : {30,60,120,240}) {
        const auto tuned=bake::SolverSettings(s,rate);
        Check(std::abs(tuned.erp*rate/tuned.cfm-1200)<.001,
              "compliant ERP/CFM conversion preserves stiffness");
        Check(std::abs((1-tuned.erp)/tuned.cfm-80)<.001,
              "compliant ERP/CFM conversion preserves damping");
    }
    s.parameterReferenceRateHz=960; s.solverIterations=175; s.baseRateHz=960;
    const auto tuned=bake::SolverSettings(s,960);
    Check(tuned.erp==s.erp && tuned.cfm==s.cfm && tuned.solverIterations==175,
          "parameters at their reference rate are unchanged");
    bake::SettingsError error;
    s.cfm=(std::numeric_limits<float>::max)();
    Check(bake::ValidateSettings(s,error),"finite CFM and values beyond sliders accepted");
    s.substeps=(std::numeric_limits<int>::max)();
    Check(!bake::ValidateSettings(s,error),"rate product overflow rejected");
    s.substeps=1; s.solverIterations=0;
    Check(!bake::ValidateSettings(s,error),"zero iterations rejected");
    s.solverIterations=175;
    const auto json=bake::EncodePreset(s); bake::Settings decoded;
    Check(bake::DecodePreset(json,decoded,error) && decoded.parameterReferenceRateHz==960 && decoded.solverIterations==175 && decoded.baseRateHz==960,
          "v2 preserves advanced settings beyond slider ranges");
    auto bad=json; const std::string field="\"parameterReferenceRateHz\": 960";
    const auto at=bad.find(field);
    Check(at!=std::string::npos,"v2 serializes the parameter reference rate");
    bad.replace(at,field.size(),"\"parameterReferenceRateHz\": 0");
    Check(!bake::DecodePreset(bad,decoded,error),"zero reference rate rejected");
    bad=json; const auto last=bad.find(",\n\t\"parameterReferenceRateHz\"");
    bad.erase(last,bad.find("\n}")-last);
    Check(!bake::DecodePreset(bad,decoded,error) && error==bake::SettingsError::MissingField,
          "v2 requires reference rate");

}

template<class Constraint>
std::array<btTransform, 12> JointTrajectory(const bake::Settings& settings, int rate) {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config);
    btDbvtBroadphase broadphase;
    btSequentialImpulseConstraintSolver solver;
    btDiscreteDynamicsWorld world(&dispatcher, &broadphase, &solver, &config);
    const auto parameters = bake::SolverSettings(settings, rate);
    world.getSolverInfo().m_erp = parameters.erp;
    world.setGravity(btVector3(0, 0, 0));
    btSphereShape shape(.1f);
    btVector3 inertia;
    shape.calculateLocalInertia(1, inertia);
    btRigidBody anchor(0, nullptr, &shape), body(1, nullptr, &shape, inertia);
    Constraint joint(anchor, body, btTransform::getIdentity(), btTransform::getIdentity(), true);
    if constexpr (std::is_same_v<Constraint, PlaybackSpringConstraint>)
        joint.SetSolverParameters(parameters.jointErp, parameters.cfm);
    joint.setAngularLowerLimit(btVector3(0, 0, 0));
    joint.setAngularUpperLimit(btVector3(0, 0, 0));
    world.addRigidBody(&anchor);
    world.addRigidBody(&body);
    world.addConstraint(&joint, true);
    body.setCenterOfMassTransform(btTransform(btQuaternion(btVector3(0, 0, 1), .3f), btVector3(1, 0, 0)));
    std::array<btTransform, 12> result;
    for (auto& transform : result) {
        world.stepSimulation(1.f/rate, 0);
        transform = body.getWorldTransform();
    }
    world.removeConstraint(&joint);
    world.removeRigidBody(&body);
    world.removeRigidBody(&anchor);
    return result;
}

void DefaultJointMatchesBullet275() {
    const auto reference = JointTrajectory<btGeneric6DofSpringConstraint>({}, 60);
    const auto playback = JointTrajectory<PlaybackSpringConstraint>({}, 60);
    std::printf("joint frame 1: stock position %.7f rotation %.7f, host position %.7f rotation %.7f\n",
        reference[0].getOrigin().x(), reference[0].getRotation().getAngle(),
        playback[0].getOrigin().x(), playback[0].getRotation().getAngle());
    for (size_t i = 0; i < reference.size(); ++i) {
        Check(reference[i] == playback[i], "default playback joint follows the Bullet 2.75 trajectory");
    }
    const auto faster = JointTrajectory<PlaybackSpringConstraint>({}, 120);
    Check(std::abs(faster[1].getOrigin().x() - reference[0].getOrigin().x()) < 1e-5f,
          "120 Hz joint limits retain their 60 Hz reference error decay");
    bake::Settings custom;
    custom.erp = .1f;
    const auto softer = JointTrajectory<PlaybackSpringConstraint>(custom, 60);
    Check(std::abs(softer[0].getOrigin().x() - .9f) < 1e-5f,
          "an authored ERP still sets the joint limit correction");
    custom.erp = .2f;
    custom.cfm = .01f;
    const auto compliant = bake::SolverSettings(custom, 120);
    Check(compliant.jointErp == compliant.erp, "compliant joint uses authored ERP and CFM together");
}

class Joint final : public btGeneric6DofConstraint {
    float cfm_;
public:
    Joint(btRigidBody& a,btRigidBody& b,float cfm)
        :btGeneric6DofConstraint(a,b,btTransform::getIdentity(),btTransform::getIdentity(),true),cfm_(cfm) {
        setLinearLowerLimit(btVector3(0,0,0)); setLinearUpperLimit(btVector3(0,0,0));
    }
    void getInfo2(btConstraintInfo2* info) override {
        btGeneric6DofConstraint::getInfo2(info);
        btConstraintInfo1 rows{}; getInfo1(&rows);
        for(int i=0;i<rows.m_numConstraintRows;++i)info->cfm[i*info->rowskip]=cfm_;
    }
};
float ConstraintRun(float cfm,bool tuned) {
    btDefaultCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config); btDbvtBroadphase broadphase;
    TunedConstraintSolver solver; btSequentialImpulseConstraintSolver legacy;
    btDiscreteDynamicsWorld world(&dispatcher,&broadphase,tuned?&solver:&legacy,&config);
    world.setGravity(btVector3(0,-10,0)); world.getSolverInfo().m_globalCfm=cfm;
    btSphereShape shape(.1f); btVector3 inertia; shape.calculateLocalInertia(1,inertia);
    btRigidBody fixed(0,nullptr,&shape), body(1,nullptr,&shape,inertia);
    fixed.setWorldTransform(btTransform::getIdentity()); body.setWorldTransform(btTransform::getIdentity());
    body.setActivationState(DISABLE_DEACTIVATION);
    world.addRigidBody(&fixed); world.addRigidBody(&body);
    Joint joint(fixed,body,cfm); world.addConstraint(&joint,true);
    for(int i=0;i<120;++i) {
        world.stepSimulation(1.f/60,0);
        Check(std::isfinite(body.getWorldTransform().getOrigin().y()) && body.getLinearVelocity().length()<30,
              "large joint CFM remains finite and bounded by free fall");
    }
    const float y=body.getWorldTransform().getOrigin().y();
    world.removeConstraint(&joint); world.removeRigidBody(&body); world.removeRigidBody(&fixed);
    return y;
}
#if !MMD_ORIGINAL_PROFILE
float SoftDecay(int rate,bool simple) {
    btSoftBodyRigidBodyCollisionConfiguration config;
    btCollisionDispatcher dispatcher(&config); btDbvtBroadphase broadphase; TunedConstraintSolver solver;
    DynamicsWorld world(&dispatcher,&broadphase,&solver,&config);
    world.setGravity(btVector3(0,0,0)); world.SetRateCompensation(simple?rate:60);
    world.getWorldInfo().m_broadphase=&broadphase; world.getWorldInfo().m_dispatcher=&dispatcher;
    world.getWorldInfo().m_sparsesdf.Initialize();
    const btVector3 point(0,0,0); const btScalar mass=1;
    btSoftBody soft(&world.getWorldInfo(),1,&point,&mass);
    soft.m_cfg.kDP=.1f; soft.m_nodes[0].m_v=btVector3(1,0,0);
    world.addSoftBody(&soft);
    for(int i=0;i<rate/10;++i) {
        world.stepSimulation(1.f/rate,0);
        Check(soft.m_cfg.kDP==.1f,"soft compensation never modifies the authored model damping");
    }
    const float speed=soft.m_nodes[0].m_v.x();
    world.removeSoftBody(&soft); return speed;
}
#endif

physics_dialog_layout::ScrollState scroll;
INT_PTR CALLBACK DialogProc(HWND window,UINT msg,WPARAM wp,LPARAM lp) {
    auto* editor=reinterpret_cast<ui::Editor*>(GetWindowLongPtrW(window,DWLP_USER));
    if(msg==WM_INITDIALOG) {
        editor=reinterpret_cast<ui::Editor*>(lp); SetWindowLongPtrW(window,DWLP_USER,lp);
        editor->Create(window,2,10,10,360,bake::Settings{}); return TRUE;
    }
    return physics_dialog_layout::HandleDialogScroll(window,msg,wp,lp,scroll) || (editor && editor->Handle(msg,wp,lp));
}
void SliderReadouts(HWND window,ui::Editor& editor) {
    bake::Settings values;
    std::wstring error;
    for (int id : {ui::Rate,ui::Erp,ui::Cfm,ui::Iterations}) {
        const auto slider=GetDlgItem(window,id+ui::SliderOffset);
        const auto edit=GetDlgItem(window,id);
        slider_readout_probe::Spy thumb,number;
        Check(thumb.Watch(slider)&&number.Watch(edit),"observe native physics controls");
        auto notify=[&](UINT code) {
            SendMessageW(window,WM_HSCROLL,code,reinterpret_cast<LPARAM>(slider));
        };
        const int tick=id==ui::Erp?53:id==ui::Cfm?1:500;
        SendMessageW(slider,TBM_SETPOS,TRUE,tick);
        thumb.Clear(); number.Clear();
        notify(TB_THUMBTRACK);
        Check(!thumb.counts.positions && SendMessageW(slider,TBM_GETPOS,0,0)==tick,
              "the physics readout never moves the active thumb");
        Check(editor.Read(values,error),"physics values are readable before release");
        Check(number.counts.TextWrites()==1,"a changed physics value writes its readout once");
        Check(id==ui::Rate?values.baseRateHz==248:id==ui::Erp?values.erp==.0424f:
              id==ui::Cfm?values.cfm==1e-6f:values.solverIterations==51,
              "each physics readout reports its live sample without waiting for release");
        number.Clear();
        notify(TB_THUMBPOSITION);
        notify(TB_ENDTRACK);
        Check(!number.counts.TextWrites()&&!thumb.counts.positions,"release does not echo an unchanged physics sample");
#if !MMD_ORIGINAL_PROFILE
        RECT bounds{};
        Check(GetWindowRect(window,&bounds)!=0,"locate the physics dialog in screen coordinates");
        const auto wheel=[&](HWND recipient, bool outside=false) {
            const auto x=outside?bounds.right:(bounds.left+bounds.right)/2;
            const auto point=MAKELPARAM(x,(bounds.top+bounds.bottom)/2);
            SendMessageW(recipient,WM_MOUSEWHEEL,MAKEWPARAM(0,WORD(-WHEEL_DELTA)),point);
            Check(SendMessageW(slider,TBM_GETPOS,0,0)==tick && !number.counts.TextWrites(),
                  "the wheel leaves the physics thumb and text unchanged");
        };
        wheel(slider);
        // Both physics hosts may add a scrollbar after creating the controls.
        scroll.maxPosPx=300;
        SetScrollRange(window,SB_VERT,0,scroll.maxPosPx,FALSE);
        ShowScrollBar(window,SB_VERT,TRUE);
        if (id==ui::Rate) {
            const auto selector=CreateWindowW(WC_COMBOBOXW,L"",WS_CHILD|WS_VISIBLE|CBS_DROPDOWNLIST,
                5,160,100,80,window,nullptr,GetModuleHandleW(nullptr),nullptr);
            Check(mikumikustudio::ui::GuardTrackbarSelector(selector,true),"bind the scrolling page selector");
            SendMessageW(selector,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"First"));
            SendMessageW(selector,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(L"Second"));
            SendMessageW(selector,CB_SETCURSEL,0,0);
            SetFocus(selector);
            RECT track{};
            Check(GetWindowRect(slider,&track)!=0,"locate rate slider under the pointer");
            const auto pt=MAKELPARAM((track.left+track.right)/2,(track.top+track.bottom)/2);
            const auto down=MAKEWPARAM(0,WORD(-WHEEL_DELTA));
            SendMessageW(selector,WM_MOUSEHWHEEL,down,pt);
            SetCapture(slider);
            SendMessageW(selector,WM_MOUSEWHEEL,down,pt);
            Check(GetCapture()==slider && !scroll.posPx && !SendMessageW(selector,CB_GETCURSEL,0,0),
                  "selector cannot scroll the page horizontally or during capture");
            ReleaseCapture();
            SendMessageW(selector,WM_MOUSEWHEEL,down,pt);
            Check(scroll.posPx==2*scroll.linePx && !SendMessageW(selector,CB_GETCURSEL,0,0) &&
                  SendMessageW(slider,TBM_GETPOS,0,0)==tick && !number.counts.TextWrites(),
                  "selector sends exactly one vertical wheel to the page without editing the parameter");
            physics_dialog_layout::ApplyScrollPos(window,scroll,0);

            // Keep the pointer still as the last row moves away from it.
            const auto last=GetDlgItem(window,ui::Iterations+ui::SliderOffset);
            RECT lastRow{};
            Check(GetWindowRect(last,&lastRow)!=0,"locate the last slider in the physics page");
            const POINT stationary{(lastRow.left+lastRow.right)/2,(lastRow.top+lastRow.bottom)/2};
            const auto overLast=MAKELPARAM(stationary.x,stationary.y);
            SendMessageW(selector,WM_MOUSEWHEEL,down,overLast);
            Check(scroll.posPx==2*scroll.linePx && GetWindowRect(last,&lastRow) &&
                  !PtInRect(&lastRow,stationary) && !SendMessageW(selector,CB_GETCURSEL,0,0),
                  "the first wheel step moves the last slider past the pointer");
            SendMessageW(selector,WM_MOUSEWHEEL,down,overLast);
            std::printf("physics page second step: pos=%d expected=%d selected=%lld\n",
                        scroll.posPx,4*scroll.linePx,static_cast<long long>(SendMessageW(selector,CB_GETCURSEL,0,0)));
            Check(!SendMessageW(selector,CB_GETCURSEL,0,0) && GetFocus()==selector && !GetCapture(),
                  "a second wheel step at the same point cannot change the focused selector");
            Check(scroll.posPx==4*scroll.linePx,"the page continues scrolling under a stationary pointer");
            const auto beyond=MAKELPARAM(bounds.right,stationary.y);
            SendMessageW(selector,WM_MOUSEWHEEL,down,beyond);
            SendMessageW(selector,WM_MOUSEHWHEEL,down,overLast);
            Check(scroll.posPx==4*scroll.linePx && !SendMessageW(selector,CB_GETCURSEL,0,0),
                  "outside and horizontal wheels cannot edit the focused selector or scroll the page");
            SendMessageW(selector,WM_MOUSEWHEEL,MAKEWPARAM(0,WHEEL_DELTA),overLast);
            Check(scroll.posPx==2*scroll.linePx && !SendMessageW(selector,CB_GETCURSEL,0,0),
                  "reverse scrolling at the same point moves only the page");
            physics_dialog_layout::ApplyScrollPos(window,scroll,0);

            // A modeless page can retain keyboard focus during a drag in a sibling popup.
            const auto peer=CreateWindowW(L"STATIC",L"",WS_POPUP,0,0,100,100,
                GetWindow(window,GW_OWNER),nullptr,GetModuleHandleW(nullptr),nullptr);
            const auto other=CreateWindowW(TRACKBAR_CLASSW,L"",WS_CHILD|WS_VISIBLE,
                0,0,100,20,peer,nullptr,GetModuleHandleW(nullptr),nullptr);
            RECT combo{};
            Check(peer && other && GetAncestor(other,GA_ROOTOWNER)==GetAncestor(window,GA_ROOTOWNER) &&
                  !IsChild(window,other) && GetWindowRect(selector,&combo) && GetFocus()==selector,
                  "a sibling trackbar and focused physics selector share one host");
            const auto overCombo=MAKELPARAM((combo.left+combo.right)/2,(combo.top+combo.bottom)/2);
            SetCapture(other);
            for (UINT message : {WM_MOUSEWHEEL,WM_MOUSEHWHEEL}) {
                SendMessageW(selector,message,down,overCombo);
                Check(GetCapture()==other && GetFocus()==selector && !SendMessageW(selector,CB_GETCURSEL,0,0),
                      "a drag in a sibling popup protects the focused selector");
            }
            wheel(window);
            Check(GetCapture()==other && !scroll.posPx,"direct wheel cannot move a page during a sibling drag");
            ReleaseCapture();
            SendMessageW(selector,WM_MOUSEWHEEL,down,overCombo);
            Check(SendMessageW(selector,CB_GETCURSEL,0,0)==1 && !scroll.posPx,
                  "the selector accepts one wheel step after sibling capture ends");
            wheel(window);
            Check(scroll.posPx==2*scroll.linePx,"the page resumes scrolling after sibling capture ends");
            physics_dialog_layout::ApplyScrollPos(window,scroll,0);
            DestroyWindow(peer);
            const auto independent=CreateWindowW(L"STATIC",L"",WS_POPUP,0,0,100,100,
                nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
            const auto outside=CreateWindowW(TRACKBAR_CLASSW,L"",WS_CHILD,0,0,100,20,
                independent,nullptr,GetModuleHandleW(nullptr),nullptr);
            SetCapture(outside);
            Check(independent && outside && GetCapture()==outside &&
                  mikumikustudio::ui::HasTrackbarCapture(independent) &&
                  !mikumikustudio::ui::HasTrackbarCapture(window),
                  "the guard does not claim a drag from an unrelated host");
            ReleaseCapture();
            DestroyWindow(independent);
            DestroyWindow(selector);

            const auto vertical=CreateWindowW(TRACKBAR_CLASSW,L"",WS_CHILD|TBS_VERT,
                0,0,20,100,window,nullptr,GetModuleHandleW(nullptr),nullptr);
            SendMessageW(window,WM_VSCROLL,TB_LINEDOWN,reinterpret_cast<LPARAM>(vertical));
            Check(vertical && !scroll.posPx,"a vertical child notification cannot move the page");
            SendMessageW(window,WM_VSCROLL,SB_LINEDOWN,0);
            Check(scroll.posPx==scroll.linePx,"the page scrollbar still moves one line");
            physics_dialog_layout::ApplyScrollPos(window,scroll,0);
            DestroyWindow(vertical);
        }
        wheel(slider,true);
        Check(!scroll.posPx,"a previously focused slider cannot scroll the dialog when the pointer is outside");
        wheel(window,true);
        Check(!scroll.posPx,"a wheel delivered directly outside the dialog leaves it in place");
        SetCapture(window);
        wheel(window);
        Check(GetCapture()==window && !scroll.posPx,"the page cannot scroll while its own thumb is captured");
        ReleaseCapture();
        wheel(slider);
        Check(scroll.posPx==2*scroll.linePx,"one wheel notch scrolls the physics dialog exactly once");
        SetCapture(slider);
        wheel(slider);
        Check(GetCapture()==slider && scroll.posPx==2*scroll.linePx,"wheel during capture keeps the active track in place");
        wheel(window);
        Check(GetCapture()==slider && scroll.posPx==2*scroll.linePx,
              "wheel sent directly to the physics dialog cannot scroll a captured slider");
        ReleaseCapture();
        wheel(window);
        Check(!GetCapture() && scroll.posPx==4*scroll.linePx,
              "the physics dialog resumes scrolling exactly once after slider capture ends");
        physics_dialog_layout::ResetScroll(window,scroll);
        ShowScrollBar(window,SB_VERT,FALSE);
        wheel(slider);
        Check(!scroll.posPx,"the slider stops forwarding when the dialog scrollbar disappears");
        scroll.maxPosPx=0;
#endif
        if (id==ui::Rate || id==ui::Iterations) {
            for (int step=1;step<=12;++step) {
                SendMessageW(slider,WM_KEYDOWN,VK_RIGHT,1);
                Check(SendMessageW(slider,TBM_GETPOS,0,0)==tick+step,
                      "keyboard moves one tick even when the displayed integer stays unchanged");
                if (step==1) Check(!number.counts.TextWrites(),"the same integer does not rewrite the number");
                if (step==12) Check(editor.Read(values,error) &&
                    (id==ui::Rate?values.baseRateHz==253:values.solverIterations==52),
                    "keyboard adjustment updates the value before key release");
                SendMessageW(slider,WM_KEYUP,VK_RIGHT,LPARAM(0xc0000001));
            }
        }
    }
    SetDlgItemTextW(window,ui::Erp,L"0.25");
    SetDlgItemTextW(window,ui::Erp,L"0.0424");
    Check(SendDlgItemMessageW(window,ui::Erp+ui::SliderOffset,TBM_GETPOS,0,0)==53,
          "typed ERP recovers an exact tick despite floating-point roundoff");
}
void Controls() {
    DLGTEMPLATE layout{}; layout.style=WS_POPUP|DS_SETFONT; layout.cx=380; layout.cy=244;
    std::vector<WORD> data((sizeof layout+1)/2); std::memcpy(data.data(),&layout,sizeof layout);
    data.insert(data.end(),{0,0,0,9}); const wchar_t font[]=L"Segoe UI";
    data.insert(data.end(),std::begin(font),std::end(font));
    ui::Editor editor;
    HWND host{};
#if !MMD_ORIGINAL_PROFILE
    host=CreateWindowW(L"STATIC",L"",WS_POPUP,0,0,100,100,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    Check(host!=nullptr,"create a hidden owner for sibling settings windows");
#endif
    HWND window=CreateDialogIndirectParamW(GetModuleHandleW(nullptr),reinterpret_cast<DLGTEMPLATE*>(data.data()),host,DialogProc,reinterpret_cast<LPARAM>(&editor));
    Check(window!=nullptr,"create isolated native settings dialog");
    for(int id:{ui::Rate,ui::Erp,ui::Cfm,ui::Iterations}) {
        Check(GetDlgItem(window,id)&&GetDlgItem(window,id+ui::SliderOffset),"every parameter has a slider and exact input");
        Check(IsWindowEnabled(GetDlgItem(window,id)),"all physical parameters remain editable");
    }
    auto maximum=bake::Settings{}; maximum.cfm=(std::numeric_limits<float>::max)();
    editor.Set(maximum); bake::Settings roundtrip; std::wstring maxError;
    Check(editor.Read(roundtrip,maxError)&&roundtrip.cfm==maximum.cfm,"maximum float survives the editor round trip");
    editor.Set(bake::Settings{});
    SliderReadouts(window,editor);
    SetDlgItemTextW(window,ui::Rate,L"960"); SetDlgItemTextW(window,ui::Cfm,L"1000001");
    SetDlgItemTextW(window,ui::Erp,L"0.9"); SetDlgItemTextW(window,ui::Iterations,L"175");
    bake::Settings s; std::wstring error;
    SendMessageW(window,WM_HSCROLL,TB_ENDTRACK,reinterpret_cast<LPARAM>(GetDlgItem(window,ui::Rate+ui::SliderOffset)));
    Check(editor.Read(s,error) && s.baseRateHz==960 && s.cfm==1000001 && s.erp==.9f && s.solverIterations==175,
          "exact input exceeding sliders survives edit notifications and Apply");
    SetDlgItemTextW(window,ui::Rate,L"120");
    Check(editor.Read(s,error)&&s.erp==.9f&&s.solverIterations==175,"rate changes preserve authored reference parameters");
    Check(!GetDlgItem(window,3700),"automatic compensation adds no mode switch");
    SetDlgItemTextW(window,ui::Erp,L"1.1"); Check(!editor.Read(s,error),"out-of-domain ERP rejected");
    SetDlgItemTextW(window,ui::Erp,L"0.2"); SetDlgItemTextW(window,ui::Cfm,L"nan");
    Check(!editor.Read(s,error),"nonfinite CFM rejected");
    SetDlgItemTextW(window,ui::Cfm,L"0"); SetDlgItemTextW(window,ui::Rate,L"0");
    Check(!editor.Read(s,error),"zero rate rejected");
    auto slider=GetDlgItem(window,ui::Rate+ui::SliderOffset);
    SendMessageW(slider,TBM_SETPOS,TRUE,1000); SendMessageW(window,WM_HSCROLL,TB_THUMBPOSITION,reinterpret_cast<LPARAM>(slider));
    Check(editor.Read(s,error)&&s.baseRateHz==480,"trackbar changes the paired exact rate input");
    DestroyWindow(window);
    if (host) DestroyWindow(host);
}
}
int main() {
    DefaultJointMatchesBullet275();
    Parameters(); Controls();
    const float legacy=ConstraintRun(0,false), unchanged=ConstraintRun(0,true);
    Check(legacy==unchanged,"zero CFM retains the original solver result exactly");
    float last=0;
    for(float cfm:{.001f,.1f,1.f,100.f,1000001.f,(std::numeric_limits<float>::max)()}) {
        const float y=ConstraintRun(cfm,true);
        Check(y<=last+.001f,"increasing CFM softens the joint without reversing stiffness"); last=y;
    }
#if !MMD_ORIGINAL_PROFILE
    const float reference=SoftDecay(60,true);
    for(int rate:{120,240,480})Check(std::abs(SoftDecay(rate,true)-reference)<.0001f,"soft-body velocity decay matches the 60 Hz reference");
    Check(SoftDecay(240,false)<reference*.5f,"uncompensated control shows the old frame-rate-dependent damping");
#endif
    std::printf("physics_tuning_tests: %d checks passed\n",checks);
}
