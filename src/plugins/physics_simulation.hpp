#pragma once

#include <mms/physics_simulation.h>
#include "evaluation_store.hpp"
#include "mikumikustudio/bone_scene_evaluation.hpp"
#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <vector>

namespace mikumikustudio { class MMDApp; }
namespace mikumikustudio::plugins { struct EvaluationSceneFrameData; }

namespace mikumikustudio::physics_simulation {
struct KinematicAttachment {
    MmsObjectRef model{};
    uint32_t boneIndex = 0;
    uint64_t bodyId = 0;
    std::array<float, 16> rest{};
};
struct DynamicAttachment {
    MmsObjectRef model{};
    uint32_t boneIndex = 0, rigidIndex = 0, bodyIndex = 0, mode = 0;
    std::array<float, 16> inverseBind{};
};
struct PoseInputs {
    uint64_t sceneGeneration = 0, sceneRevision = 0;
    std::vector<BoneScenePhysicsSeed> seeds;
};
struct ProjectCapture {
    MmsPhysicsSimulationProjectV1 info{};
    std::vector<MmsPhysicsBodyV1> bodies;
    std::vector<MmsPhysicsStateV1> states;
    std::vector<MmsPhysicsJointV1> joints;
    std::vector<MmsPhysicsSimulationBindingV1> bindings;
    std::vector<KinematicAttachment> kinematics;
    std::vector<DynamicAttachment> dynamics;
};
using Capture = std::function<MmsResult(uint32_t maxBodies, uint32_t maxJoints, ProjectCapture&)>;
using FrameVisitor = std::function<MmsResult(const plugins::EvaluationSceneFrameData&)>;
using ReadFrame = std::function<MmsResult(uint64_t generation, uint64_t revision, const FrameVisitor&)>;

// All operations are confined to the owning manager's UI thread.
class Store {
    struct Domain;
public:
    class MeshSimulation {
    public:
        ~MeshSimulation();
        const MmsPhysicsSimulationProjectV1& Project() const noexcept;
        bool NeedsSignedSource() const noexcept { return firstTick_ < 0; }
        bool BeforeSample(uint32_t index) const noexcept { return tick_ < preRoll_ + index * sampleTicks_; }
        MmsResult Advance(plugins::EvaluationStore&, plugins::EvaluationStore::Client&, MmsHandle source);
        MmsResult CopyPoseInputs(PoseInputs&) const;

    private:
        friend class Store;
        std::unique_ptr<Domain> domain_;
        int64_t firstTick_ = 0;
        uint32_t tick_ = 0, preRoll_ = 0, sampleTicks_ = 0;
    };

    Store();
    ~Store();
    MmsResult Capabilities(const void*, MmsPhysicsSimulationCapsV1*) const;
    MmsResult Create(const void*, const MmsPhysicsSceneV1*, const MmsPhysicsSimulationConfigV1*, MmsHandle*);
    MmsResult CreateFromProject(const void*, const MmsPhysicsSimulationConfigV1*, MmsHandle*, const Capture&);
    MmsResult DescribeProject(const void*, MmsHandle, MmsPhysicsSimulationProjectV1*) const;
    MmsResult ReadBinding(const void*, MmsHandle, uint32_t, MmsPhysicsSimulationBindingV1*) const;
    MmsResult ReadBoneSeed(const void*, MmsHandle, uint32_t state, uint32_t model, uint32_t bone,
        MmsPhysicsSimulationBoneSeedV1*, const ReadFrame&) const;
    MmsResult CopyPoseInputs(const void*, MmsHandle, uint32_t state, PoseInputs&) const;
    // The caller assigns the selected private domain state to origin.time.
    // Times must lie on the domain's fixed-step grid. Each successful output
    // owns a separate evaluation lease, even for repeated times. The caller
    // provides times.size() slots and releases each handle via the same client.
    // On failure no slot is written. No editor seek or domain commit occurs.
    MmsResult ReplayPoseFrames(plugins::EvaluationStore::Client&, MmsHandle domain, uint32_t initialState,
        const MmsEvaluationFrameQueryV1& origin, const std::vector<MmsTime>& times, uint32_t maxTicks,
        MmsHandle* out, const std::atomic_bool* cancelled = nullptr) const;
    MmsResult TickFromFrame(const void*, MmsHandle, const MmsPhysicsSimulationTickV1*, bool driveBones,
        const ReadFrame&);
    MmsResult Tick(const void*, MmsHandle, const MmsPhysicsSimulationTickV1*);
    MmsResult Reset(const void*, MmsHandle);
    MmsResult Commit(const void*, MmsHandle);
    MmsResult Discard(const void*, MmsHandle);
    MmsResult Describe(const void*, MmsHandle, uint32_t, MmsPhysicsSimulationStateV1*) const;
    MmsResult Read(const void*, MmsHandle, uint32_t, uint32_t, uint32_t, MmsPhysicsStateV1*) const;
    MmsResult Destroy(const void*, MmsHandle);
    MmsResult BakeCapabilities(const void*, MmsPhysicsBakeCapsV1*) const;
    MmsResult SubmitBake(const void*, MmsHandle, const MmsPhysicsBakeRequestV1*, MmsHandle*,
        plugins::EvaluationStore&, plugins::EvaluationStore::Client&);
    MmsResult QueryBake(const void*, MmsHandle, MmsPhysicsBakeJobInfoV1*);
    MmsResult CancelBake(const void*, MmsHandle);
    MmsResult ReadBakeTracks(const void*, MmsHandle, uint32_t, uint32_t, MmsPhysicsBakeTrackV1*);
    MmsResult ReadBakeKeys(const void*, MmsHandle, uint32_t, uint32_t, MmsBoneMotionKeyV1*);
    MmsResult ReleaseBake(const void*, MmsHandle);
    MmsResult FreezeMeshSimulation(const void*, const MmsSimulatedAlembicExportV1&, std::unique_ptr<MeshSimulation>&) const;
    void DropOwner(const void*) noexcept;

private:
    struct BakeQueue;
    struct EvaluationLease;
    static MmsResult AdvanceDetached(Domain&, plugins::EvaluationStore&, plugins::EvaluationStore::Client&,
        const MmsEvaluationFrameQueryV1&);
    Domain* Find(const void*, MmsHandle) const;
    std::map<MmsHandle, std::unique_ptr<Domain>> domains_;
    MmsHandle next_ = 1;
    std::unique_ptr<BakeQueue> baking_;
};
}

namespace mikumikustudio::plugins {
MmsResult CapturePhysicsProject(MMDApp*, uint32_t maxBodies, uint32_t maxJoints,
    physics_simulation::ProjectCapture&);
}
