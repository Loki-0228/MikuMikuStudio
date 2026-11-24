#include "mikumikustudio/model_motion_bake.hpp"
#include <fstream>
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
