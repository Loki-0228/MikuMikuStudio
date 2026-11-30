#include "mikumikustudio/model_motion_bake.hpp"
#include "mikumikustudio/bone_evaluation.hpp"
#include "mikumikustudio/bone_scene_evaluation.hpp"
#include "mikumikustudio/bone_transform_context.hpp"
#include <fstream>
#include "../third_party/ufbx/ufbx.h"
#include "mikumikustudio/display_motion_snapshot.hpp"
#include "mikumikustudio/bake_ui_lock.hpp"

namespace model_motion_bake_checks {
namespace bake = model_motion_bake;
struct Scene : PoseNumericFixture {
    std::array<mdl::BoneRecord, 3> records{};
    std::array<unsigned char, 3> physics{}, selection{};
    std::array<unsigned, 3> cursors{0,1,2};
    std::array<unsigned char, 3> active{1,1,1};
    mdl::BoneOrderEntry modelParent{};
    mdl::IkChain chain{};
    std::uint16_t link = 0;
    Scene() {
        app->ModelSlot(1) = nullptr;
        app->EnglishUI() = 1;
        app->CurrentFrame() = 3;
        app->LastRegisteredFrame() = 8;
        auto& m = *first.m;
        m.maxFrame = 8;
        m.searchCursor = 3;
        m.boneTable = records.data();
        m.boneCount = unsigned(records.size());
        m.bonePhysicsState = physics.data();
        m.boneSelection = selection.data();
        m.boneKeyCursors = cursors.data();
        m.boneTrackActive = active.data();
        modelParent.boneIndex = modelParent.linkedModel = -1;
        m.boneOrderTable = &modelParent;
        m.ikChainCount = 0;
        m.physicsMode = 2;
        for (unsigned i = 0; i < records.size(); ++i) {
            auto& bone = records[i];
            std::snprintf(bone.name, sizeof bone.name, "bone-%u", i);
            bone.parent = bone.slotIndex = bone.tailIdx = bone.tailBone = -1;
            bone.flags = mdl::kBoneFlagVisible;
            bone.rotQuat[3] = 1;
            m.boneKeys[i].rotation[3] = 1;
            for (unsigned j = 0; j < 16; ++j)
                m.boneKeys[i].interpolation[j] = j < 8 ? 20 : 107;
        }
        for (unsigned i=0; i<4; ++i) {
            m.displayKeys[i].selectorStates[0] = {-1,0};
            m.displayKeys[i].visible = 1;
            m.displayKeys[i].ikStates[0] = 0;
        }
        std::strcpy(m.name, "bake-test");
    }
    ~Scene() {
        history.Reset();
        history.Collect();
        bone_curve::Forget(first.raw());
        first.m->boneTable = first.bones.data();
        first.m->boneCount = unsigned(first.bones.size());
        first.m->boneKeyCursors = nullptr;
        first.m->boneTrackActive = nullptr;
        first.m->bonePhysicsState = first.dirty.data();
        first.m->boneSelection = first.selected.data();
        first.m->ikChains = nullptr;
        first.m->ikChainCount = 0;
        first.m->boneOrderTable = nullptr;
        first.m->boneOrderCount = 0;
    }
    void SeedDense() {
        auto* keys = first.m->boneKeys;
        unsigned previous = 0;
        for (unsigned frame = 1; frame <= 8; ++frame) {
            const auto slot = frame + 2;
            keys[slot] = keys[0];
            keys[slot].previous = previous;
            keys[slot].next = 0;
            keys[slot].frame = frame;
            keys[slot].position[0] = float(frame);
            keys[previous].next = slot;
            previous = slot;
        }
        bone_curve::Tracks tracks;
        for (unsigned lane = 0; lane < tracks.size(); ++lane) {
            for (int frame = 0; frame <= 8; ++frame) {
                animation_curve::Key key;
                key.frame = frame;
                key.value = lane >= 6 ? 1 : lane == 4 ? 4.0 * frame : lane == 2 ? double(frame) : 0;
                key.interpolation = animation_curve::Interpolation::Linear;
                tracks[lane].keys.push_back(key);
            }
        }
        std::string error;
        Check(bone_curve::Write(first.raw(), 1, tracks, error) &&
              bone_curve::SetQuaternionInterpolation(first.raw(), 1, true), "install quaternion free tracks");
    }
    void SeedChain() {
        chain.boneIndex = 2;
        chain.targetBone = 1;
        chain.linkCount = 1;
        chain.links = &link;
        chain.iterations = 10;
        chain.maxAngle = .3f;
        first.m->ikChainCount = 1;
        first.m->ikChains = &chain;
        records[0].type = mdl::BoneType::UnderIk;
        records[1].type = mdl::BoneType::Effector;
        records[1].parent = 0;
        records[2].type = mdl::BoneType::Ik;
        records[1].position[1] = records[2].position[1] = 1;
    }
    bake::Result Apply(bake::Request request) {
        auto result = bake::Run(*app, request);
        if (!result.success) std::fprintf(stderr, "motion bake: %ls\n", result.message.c_str());
        Check(result.success, "run complete motion bake");
        return result;
    }
    bool Enabled(int frame) {
        const auto snapshot = DisplayMotionSnapshot::Capture(first.raw());
        unsigned char value = 0;
        Check(snapshot->SampleIk(0, frame, value) == DisplayMotionStatus::Ok, "read baked IK switch");
        return value != 0;
    }
};

// Compare ufbx's decoded world transforms against the independent MMS
// evaluator. No expectation is computed from the FBX writer's decomposition.
void FbxWorldTransforms(bool leafOnly, bool collapseZ=false, bake::Mode mode=bake::Mode::FbxFile) {
    Scene f;
    plugins::NativePoseTestBinding bound(*f.app, f.history);
    auto* model = f.first.raw();
    f.records[1].parent = 0;
    f.records[2].parent = 1;
    f.records[1].position[0] = 2;
    f.records[2].position[0] = 3;
    f.records[2].position[1] = 1;
    auto& keys = f.first.m->boneKeys;
    for (unsigned i = 0; i < 2; ++i) {
        keys[3+i] = keys[i];
        keys[3+i].frame = 4;
        keys[3+i].previous = i;
        keys[3+i].next = 0;
        keys[i].next = 3+i;
    }
    keys[3].position[0] = 3;
    keys[3].position[1] = -2;
    keys[4].rotation[2] = std::sin(.58f);
    keys[4].rotation[3] = std::cos(.58f);
    if (mode == bake::Mode::FbxSourceCurves) {
        keys[3].rotation[1] = std::sin(.35f);
        keys[3].rotation[3] = std::cos(.35f);
    }
    bone_scale::Matrix initial, final;
    initial.v[0] = 1.6f;
    initial.v[4] = .8f;
    final.v[0] = 2.2f;
    final.v[4] = .55f;
    final.v[8] = 1.3f;
    if (collapseZ) initial.v[8]=final.v[8]=0;
    bone_scale::SetKey(model,0,initial);
    bone_scale::SetKey(model,3,final);
    const auto source = BoneEvaluationSource::Capture(model);
    const auto context = BoneTransformContext::Create();
    Check(source && context, "capture the independent MMS skeleton and animation evaluator");
    const auto before = RegistrationKeys(f.first);
    recording_output_path::Selection destination;
    const auto path = std::filesystem::current_path() /
        (L"motion-scale-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".fbx");
    Check(recording_output_path::ReadSelection(path.c_str(),destination) == ERROR_SUCCESS && !destination.existing,
          "select a fresh FBX destination");
    bake::Request request;
    request.mode = mode;
    request.first = leafOnly ? 2 : 0;
    request.last = 4;
    request.bones = leafOnly ? std::vector<int>{2} : std::vector<int>{0,1,2};
    request.destination = &destination;
    const auto result = f.Apply(request);
    if (mode == bake::Mode::FbxSourceCurves)
        Check(result.fbxBakedChannels > 0, "report evaluated channels for a rotating child of a nonuniformly scaled parent");
    Check(f.history.UndoCount()==0 && SameRegistrationKeys(f.first,before) && f.app->CurrentFrame()==3,
          "FBX export preserves the live pose, key records and timeline");
    std::ifstream input(path,std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(input)),{});
    ufbx_error error{};
    using ScenePtr = std::unique_ptr<ufbx_scene,decltype(&ufbx_free_scene)>;
    ScenePtr file(ufbx_load_memory(bytes.data(),bytes.size(),nullptr,&error),ufbx_free_scene);
    Check(file && file->anim_stacks.count == 1, "ufbx independently parses one animation stack");
    const ufbx_anim* anim = file->anim_stacks.data[0]->anim;
    double peakError = 0;
    for (int frame=request.first; frame<=request.last; ++frame) {
        const auto reference = source->Evaluate(frame,*context);
        ScenePtr decoded(ufbx_evaluate_scene(file.get(),anim,(frame-request.first)/30.0,nullptr,&error),ufbx_free_scene);
        Check(reference && decoded,"sample FBX and MMS at the same timeline position");
        for (int index=0; index<3; ++index) {
            const ufbx_node* node = ufbx_find_node(decoded.get(),f.records[index].name);
            BoneEvaluationPose expected{};
            Check(node && reference->BoneAt(index,expected),"resolve the named joint in both skeletons");
            if (index>0 && frame==request.first) {
                const ufbx_node* parent=ufbx_find_node(decoded.get(),f.records[index-1].name);
                const ufbx_node* ancestor=node->parent;
                while (ancestor && ancestor!=parent) ancestor=ancestor->parent;
                Check(parent && ancestor==parent,"FBX skeleton preserves ancestry through affine helper nodes");
            }
            for (int col=0; col<4; ++col) for (int row=0; row<3; ++row) {
                const double want = col==3 ? expected.jointPosition[row] : expected.scaled[col*4+row];
                const double actual = node->node_to_world.cols[col].v[row];
                const double delta = std::abs(actual-want);
                if (!(delta<2e-4)) std::fprintf(stderr,"FBX frame=%d bone=%d col=%d row=%d expected=%g actual=%g\n",frame,index,col,row,want,actual);
                Check(delta<2e-4,"decoded FBX world matrix matches native rotation, scale and joint position");
                peakError = (std::max)(peakError,delta);
            }
            if (mode == bake::Mode::FbxFile && !collapseZ && frame==4 && index==1) {
                const auto& m = expected.scaled;
                // MMS applies inherited scale before local rotation. With a diagonal parent world
                // matrix, the FBX child local linear block must be childWorld * inverse(parentWorld).
                // A simple TRS decomposition loses this local shear even though each world basis is orthogonal.
                BoneEvaluationPose parent{};
                Check(reference->BoneAt(0,parent),"read native parent scale for the shear check");
                double localDot=0;
                for (int axis=0; axis<3; ++axis) {
                    const double scale=parent.scaled[axis*5];
                    localDot += double(m[axis])*m[4+axis]/(scale*scale);
                }
                Check(std::abs(localDot)>.05,"nonuniform parent and rotated child require local shear with normal inheritance");
            }
        }
    }
    std::printf("FBX round trip: frames %d..%d, leaf only=%d, 3 joints, max world matrix error %.8g\n",
                request.first,request.last,leafOnly,peakError);
    input.close();
    Check(std::filesystem::remove(path),"remove the owned FBX regression output");
}

#include "model_motion_fbx_curve_checks.inc"
#include "model_motion_fbx_publication_checks.inc"

void LegacyScaleChoice() {
    Scene f;
    auto& key=f.first.m->boneKeys[0];
    key.position[0]=4;key.rotation[2]=std::sin(.3f);key.rotation[3]=std::cos(.3f);
    bone_scale::Matrix scaled;scaled.v[0]=1.5f;scaled.v[1]=.25f;
    bone_scale::SetKey(f.first.raw(),0,scaled);
    const auto path=std::filesystem::current_path()/(L"legacy-scale-"+std::to_wstring(GetCurrentProcessId())+
        L"-"+std::to_wstring(GetTickCount64())+L".vmd");
    recording_output_path::Selection dest;
    Check(recording_output_path::ReadSelection(path.c_str(),dest)==ERROR_SUCCESS&&!dest.existing,"fresh VMD path");
    bake::Request request;request.mode=bake::Mode::LegacyFile;request.bones={0};request.last=2;request.destination=&dest;
    const auto strict=bake::Run(*f.app,request);
    Check(!strict.success&&!strict.cancelled&&!strict.message.empty()&&!std::filesystem::exists(path),
          "standard export asks before omitting scale or shear");
    request.omitLegacyScale=true;
    f.Apply(request);
    std::ifstream input(path,std::ios::binary);
    std::array<unsigned char,101> prefix{};
    input.read(reinterpret_cast<char*>(prefix.data()),prefix.size());
    Check(input.good()&&!std::memcmp(prefix.data(),"Vocaloid Motion Data 0002",24)&&
          !std::memcmp(prefix.data()+73,key.position,12)&&!std::memcmp(prefix.data()+85,key.rotation,16),
          "accepted scale omission exports original local translation and rotation");
    input.close();
    Check(bone_scale::Key(f.first.raw(),0)==scaled&&std::filesystem::remove(path),
          "lossy VMD export leaves the original scale basis intact");
}

void OrdinaryHistory() {
    Scene f;
    f.SeedChain();
    struct Runtime { ~Runtime() { plugins::Shutdown(); } } runtime;
    plugins::Initialize(f.app.get());
    auto* history=plugins::NativeHistory(f.app.get());
    Check(history&&!plugins::BoundNativePoseHistory(f.app.get()),"ordinary editor history is active");
    bake::Request request;
    request.mode=bake::Mode::FkToIk;request.first=2;request.last=4;request.bones={2};
    const auto original=RegistrationKeys(f.first);
    auto lock=std::make_unique<mikumikustudio::bake::ScopedUiLock>(nullptr);
    unsigned samples=0;
    const auto result=bake::Run(*f.app,request,[&](int,int){
        ++samples;
        Check(mikumikustudio::bake::UiLocked(),"keep the editor locked during sampling");
        return true;
    },[&]{lock.reset();});
    if(!result.success)std::fprintf(stderr,"ordinary motion bake: %ls\n",result.message.c_str());
    Check(result.success&&samples>0&&!lock&&history->UndoCount()==1&&f.Enabled(3)&&!f.Enabled(5),
          "release the bake lock and publish one ordinary history entry");
    Check(plugins::TryOrdinaryLegacySceneHistory(f.app.get(),false)&&history->RedoCount()==1&&
          !f.Enabled(3)&&SameRegistrationKeys(f.first,original),
          "ordinary undo restores the bones and switches");
    Check(plugins::TryOrdinaryLegacySceneHistory(f.app.get(),true)&&history->UndoCount()==1&&f.Enabled(3)&&!f.Enabled(5),
          "ordinary redo restores the converted interval");
}

void Run() {
    LegacyScaleChoice();
    FbxWorldTransforms(false);
    FbxWorldTransforms(true);
    FbxWorldTransforms(false,true);
    FbxWorldTransforms(false,false,bake::Mode::FbxSourceCurves);
    FbxSourceKeyframes();
    FbxSourcePublication();
    FbxExternalParent();
    {
        Scene f;
        plugins::NativePoseTestBinding bound(*f.app, f.history);
        f.SeedDense();
        const auto original = RegistrationKeys(f.first);
        const auto originalAuthor = bone_curve::AuthoringState::Capture(f.first.raw());
        bake::Request request;
        request.first = 0;
        request.last = 8;
        request.bones = {0, 1};
        const auto cancelled = bake::Run(*f.app, request, [](int, int){ return false; });
        Check(cancelled.cancelled && !cancelled.success && !f.history.UndoCount() &&
              SameRegistrationKeys(f.first, original), "cancel is read-only");
        const auto completed = f.Apply(request);
        Check(completed.after < completed.before && f.history.UndoCount() == 1 &&
              bone_curve::QuaternionInterpolation(f.first.raw(), 1), "mixed format reduction retains quaternion mode");
        const auto reduced = RegistrationKeys(f.first);
        Check(f.history.History(false) == MMS_OK && SameRegistrationKeys(f.first, original) &&
              originalAuthor->Equals(*bone_curve::AuthoringState::Capture(f.first.raw())), "undo restores both formats");
        Check(f.history.History(true) == MMS_OK && SameRegistrationKeys(f.first, reduced) &&
              bone_curve::QuaternionInterpolation(f.first.raw(), 1), "redo restores both reduced tracks");

        recording_output_path::Selection dest;
        const auto path = std::filesystem::current_path() / (L"model-bake-" + std::to_wstring(GetCurrentProcessId()) +
                                                             L"-" + std::to_wstring(GetTickCount64()) + L".vmd");
        Check(recording_output_path::ReadSelection(path.c_str(), dest) == ERROR_SUCCESS && !dest.existing,
              "fresh export path");
        request.mode = bake::Mode::LegacyFile;
        request.first = 2;
        request.last = 6;
        request.destination = &dest;
        request.morphs = {0};
        const auto savedAuthor = bone_curve::AuthoringState::Capture(f.first.raw());
        f.Apply(request);
        Check(std::filesystem::file_size(path) > 74 && std::filesystem::remove(path), "legacy clip was published");
        Check(f.history.UndoCount() == 1 && SameRegistrationKeys(f.first, reduced) && f.app->CurrentFrame() == 3 &&
              savedAuthor->Equals(*bone_curve::AuthoringState::Capture(f.first.raw())), "legacy export leaves project intact");
    }
    for (bool toIk : {true, false}) {
        Scene f;
        plugins::NativePoseTestBinding bound(*f.app, f.history);
        f.SeedChain();
        f.first.m->displayKeys[0].ikStates[0] = !toIk;
        bake::Request request;
        request.mode = toIk ? bake::Mode::FkToIk : bake::Mode::IkToFk;
        request.first = 2;
        request.last = 4;
        request.bones = {2};
        const auto original = RegistrationKeys(f.first);
        f.Apply(request);
        Check(f.Enabled(1) == !toIk && f.Enabled(2) == toIk && f.Enabled(4) == toIk && f.Enabled(5) == !toIk,
              "conversion toggles only the closed bake interval");
        Check(f.history.UndoCount() == 1 && f.history.History(false) == MMS_OK &&
              f.Enabled(3) == !toIk && SameRegistrationKeys(f.first, original), "undo restores IK switches with bone keys");
        Check(f.history.History(true) == MMS_OK && f.Enabled(3) == toIk && f.Enabled(5) == !toIk,
              "redo restores converted switches and range boundary");
    }
}
}
