#include "physics_simulation.hpp"
#include <btBulletDynamicsCommon.h>
#include <BulletDynamics/ConstraintSolver/btGeneric6DofSpringConstraint.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <numeric>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace mikumikustudio::physics_simulation {
namespace {
constexpr uint32_t kMaxWorlds = 8, kMaxBodies = 2048, kMaxJoints = 4096, kMaxImpulses = 65536;
constexpr uint32_t kMaxTotalWorlds = 64;
constexpr uint32_t kMaxClientJobs = 4, kMaxTotalJobs = 32, kMaxBakeTicks = 30000, kMaxBakeKeys = 32768;
constexpr uint64_t kCapabilities = MMS_PHYSICS_CAP_SPHERE | MMS_PHYSICS_CAP_BOX |
    MMS_PHYSICS_CAP_CAPSULE_Y | MMS_PHYSICS_CAP_PLANE | MMS_PHYSICS_CAP_KINEMATIC |
    MMS_PHYSICS_CAP_SPRING_6DOF;

template<class T> constexpr MmsHeader Header() { return {sizeof(T), 1, 0}; }
template<class T> bool V1(const T* value) {
    return value && value->h.size >= sizeof(T) && value->h.major == 1 && value->h.minor == 0;
}

MmsResult ExactTick(MmsTime time, uint32_t rate, int64_t& out) {
    EvaluationTime checked;
    if (!EvaluationTime::FromSignedSeconds(time.numerator, time.denominator, checked)) return MMS_E_ARGUMENT;
    // Reduce first, including INT64_MIN. The validated timeline range and
    // the domain's 1000 Hz ceiling bound the reduced product well below 2^63.
    const auto magnitude = time.numerator < 0 ? uint64_t(0) - uint64_t(time.numerator) : uint64_t(time.numerator);
    const auto divisor = std::gcd(magnitude, time.denominator);
    const auto denominator = time.denominator / divisor;
    if (rate % denominator) return MMS_E_UNSUPPORTED;
    const auto ticks = int64_t((magnitude / divisor) * (rate / denominator));
    out = time.numerator < 0 ? -ticks : ticks;
    return MMS_OK;
}

template<size_t N> bool Finite(const float (&values)[N]) {
    return std::all_of(values, values + N, [](float value) { return std::isfinite(value); });
}

float Dot(const float* a, const float* b) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

bool Rigid(const float (&world)[16]) {
    constexpr float tolerance = .002f;
    if (!Finite(world) || world[3] != 0 || world[7] != 0 || world[11] != 0 || world[15] != 1) return false;
    const float* x = world;
    const float* y = world + 4;
    const float* z = world + 8;
    const float cross[]{x[1]*y[2] - x[2]*y[1], x[2]*y[0] - x[0]*y[2], x[0]*y[1] - x[1]*y[0]};
    return std::abs(Dot(x,x) - 1) <= tolerance && std::abs(Dot(y,y) - 1) <= tolerance &&
        std::abs(Dot(z,z) - 1) <= tolerance && std::abs(Dot(x,y)) <= tolerance &&
        std::abs(Dot(y,z)) <= tolerance && std::abs(Dot(z,x)) <= tolerance &&
        std::abs(Dot(cross,z) - 1) <= 3 * tolerance;
}

void MultiplyPose(float (&out)[16], const std::array<float, 16>& left, const float (&right)[16]) {
    for (int row = 0; row < 4; ++row)
        for (int col = 0; col < 4; ++col) {
            float sum = 0;
            for (int axis = 0; axis < 4; ++axis)
                sum += left[4 * row + axis] * right[4 * axis + col];
            out[4 * row + col] = sum;
        }
}

bool ValidState(const MmsPhysicsStateV1& state) {
    return Rigid(state.world) && Finite(state.linearVelocity) && Finite(state.angularVelocity) &&
        Finite(state.force) && Finite(state.torque);
}

bool ValidBody(const MmsPhysicsBodyV1& b) {
    if (!b.id || !Finite(b.size) || !Finite(b.inertia) || !std::isfinite(b.margin) || b.margin < 0 ||
        !std::isfinite(b.mass) || b.motion > MMS_PHYSICS_MOTION_KINEMATIC ||
        !std::isfinite(b.linearDamping) || b.linearDamping < 0 || b.linearDamping > 1 ||
        !std::isfinite(b.angularDamping) || b.angularDamping < 0 || b.angularDamping > 1 ||
        !std::isfinite(b.friction) || b.friction < 0 || !std::isfinite(b.restitution) || b.restitution < 0)
        return false;
    if (b.motion == MMS_PHYSICS_MOTION_DYNAMIC) {
        if (b.mass <= 0 || !std::isfinite(1.f / b.mass)) return false;
    } else if (b.mass != 0) return false;
    for (float axis : b.inertia)
        if (axis < 0 || (axis && !std::isfinite(1.f / axis))) return false;
    switch (b.shape) {
    case MMS_PHYSICS_SHAPE_SPHERE: return b.size[0] > 0;
    case MMS_PHYSICS_SHAPE_BOX: return b.size[0] > b.margin && b.size[1] > b.margin && b.size[2] > b.margin;
    case MMS_PHYSICS_SHAPE_CAPSULE_Y: return b.size[0] > 0 && b.size[1] >= 0;
    case MMS_PHYSICS_SHAPE_PLANE:
        return b.motion == MMS_PHYSICS_MOTION_STATIC && Finite(b.plane) && std::abs(Dot(b.plane, b.plane) - 1) <= .002f;
    default: return false;
    }
}

bool ValidJoint(const MmsPhysicsJointV1& j, uint32_t count) {
    return j.bodyA < count && j.bodyB < count && j.bodyA != j.bodyB &&
        j.disableLinkedCollision <= 1 && j.useLinearReferenceFrameA <= 1 &&
        Rigid(j.frameA) && Rigid(j.frameB) && Finite(j.linearLower) && Finite(j.linearUpper) &&
        Finite(j.angularLower) && Finite(j.angularUpper) && Finite(j.stiffness) &&
        Finite(j.damping) && Finite(j.equilibrium) &&
        std::all_of(j.springEnabled, j.springEnabled + 6, [](uint32_t enabled) { return enabled <= 1; });
}

struct Frame {
    uint64_t tick = 0;
    std::vector<MmsPhysicsStateV1> bodies;
};

using BodyKey = std::array<uint64_t, 4>;
BodyKey BindingKey(MmsObjectRef model, uint32_t rigid) {
    return {model.id.lo, model.id.hi, model.generation, rigid};
}

struct ProjectBindings {
    MmsPhysicsSimulationProjectV1 info{};
    std::vector<MmsPhysicsSimulationBindingV1> records;
    std::map<BodyKey, uint64_t> ids;
    std::vector<KinematicAttachment> kinematics;
    std::vector<DynamicAttachment> dynamics;
    std::map<BodyKey, std::size_t> boneSeeds;
};

void ApplyImpulse(const MmsPhysicsBodyV1& body, MmsPhysicsStateV1& state, const MmsPhysicsSimulationImpulseV1& impulse) {
    if (!impulse.weight || body.motion != MMS_PHYSICS_MOTION_DYNAMIC) return;
    if (impulse.flags & MMS_PHYSICS_SIMULATION_IMPULSE_RESET) {
        std::fill_n(state.linearVelocity, 3, 0.f);
        std::fill_n(state.angularVelocity, 3, 0.f);
        std::fill_n(state.force, 3, 0.f);
        std::fill_n(state.torque, 3, 0.f);
        return;
    }
    const bool local = (impulse.flags & MMS_PHYSICS_SIMULATION_IMPULSE_LOCAL) != 0;
    float linear[3]{}, localAngular[3]{};
    for (int axis = 0; axis < 3; ++axis) {
        const float basis[]{state.world[axis], state.world[4 + axis], state.world[8 + axis]};
        linear[axis] = (local ? Dot(basis, impulse.linearImpulse) : impulse.linearImpulse[axis]) * impulse.weight;
        const float angular = local ? impulse.angularImpulse[axis] : Dot(&state.world[4 * axis], impulse.angularImpulse);
        localAngular[axis] = body.inertia[axis] ? angular * impulse.weight / body.inertia[axis] : 0.f;
    }
    for (int axis = 0; axis < 3; ++axis) {
        const float basis[]{state.world[axis], state.world[4 + axis], state.world[8 + axis]};
        state.linearVelocity[axis] += linear[axis] / body.mass;
        state.angularVelocity[axis] += Dot(basis, localAngular);
    }
}

}

struct Store::EvaluationLease {
    plugins::EvaluationStore& evaluation;
    plugins::EvaluationStore::Client& client;
    MmsHandle handle = 0;
    ~EvaluationLease() { Reset(); }
    void Reset() {
        if (handle) evaluation.Release(client, std::exchange(handle, 0));
    }
};

struct Store::Domain {
    const void* owner;
    MmsPhysicsSimulationConfigV1 config{};
    std::vector<MmsPhysicsBodyV1> bodies;
    std::vector<MmsPhysicsJointV1> joints;
    std::map<uint64_t, uint32_t> bodyIndices;
    Frame initial, committed;
    std::optional<Frame> staged;
    std::shared_ptr<const ProjectBindings> project;

    const Frame* State(uint32_t state) const noexcept {
        if (state == MMS_PHYSICS_SIMULATION_COMMITTED) return &committed;
        return staged ? &*staged : nullptr;
    }
    MmsResult CopyPoseInputs(uint32_t state, PoseInputs&) const;
    MmsResult TickFromFrame(const MmsPhysicsSimulationTickV1*, bool driveBones, const ReadFrame&);
    MmsResult Tick(const MmsPhysicsSimulationTickV1*);
    MmsResult Commit();
    std::unique_ptr<Domain> CloneForJob(uint32_t state) const {
        auto copy = std::make_unique<Domain>(*this);
        if (state == MMS_PHYSICS_SIMULATION_STAGED) copy->committed = std::move(*copy->staged);
        copy->staged.reset();
        return copy;
    }

    // Run only on a detached clone. Baking streams keys and drops each frame,
    // while a sparse replay retains only its requested complete poses.
    template<class Cancel, class Sample, class Consume, class Progress>
    MmsResult Replay(plugins::EvaluationStore& evaluation, plugins::EvaluationStore::Client& client,
        MmsEvaluationFrameQueryV1 query, uint32_t ticks, Cancel cancelled, Sample requested,
        Consume consume, Progress progress) {
        const auto firstTick = query.time.numerator;
        for (uint32_t tick = 0; tick <= ticks; ++tick) {
            if (cancelled()) return MMS_E_CANCELLED;
            query.time.numerator = firstTick + tick;
            if (tick) if (auto result = Store::AdvanceDetached(*this, evaluation, client, query)) return result;
            const bool sample = requested(tick);
            if (sample) {
                PoseInputs inputs;
                if (auto result = CopyPoseInputs(MMS_PHYSICS_SIMULATION_COMMITTED, inputs)) return result;
                EvaluationLease frame{evaluation, client};
                if (auto result = evaluation.EvaluatePhysicsFrame(client, &query, &frame.handle, inputs)) return result;
                if (auto result = consume(frame)) return result;
            }
            progress(tick, sample);
        }
        return MMS_OK;
    }
};

MmsResult Store::AdvanceDetached(Domain& domain, plugins::EvaluationStore& evaluation,
    plugins::EvaluationStore::Client& client, const MmsEvaluationFrameQueryV1& query) {
    EvaluationLease frame{evaluation, client};
    if (auto result = evaluation.EvaluateFrame(client, &query, &frame.handle, query.time.numerator < 0))
        return result;
    const auto read = [&](uint64_t gen, uint64_t rev, const FrameVisitor& visit) {
        return evaluation.UsePhysicsFrame(client, frame.handle, gen, rev, visit);
    };
    const MmsPhysicsSimulationTickV1 drives{Header<MmsPhysicsSimulationTickV1>(), 0, 0, nullptr, nullptr};
    if (auto result = domain.TickFromFrame(&drives, true, read)) return result;
    return domain.Commit();
}

MmsResult Store::ReplayPoseFrames(plugins::EvaluationStore::Client& client, MmsHandle domain,
    uint32_t initialState, const MmsEvaluationFrameQueryV1& origin, const std::vector<MmsTime>& times,
    uint32_t maxTicks, MmsHandle* out, const std::atomic_bool* cancelled) const try {
    if (!out || !V1(&origin) || origin.flags || origin.reserved || times.empty() ||
        initialState > MMS_PHYSICS_SIMULATION_STAGED || !client.owner) return MMS_E_ARGUMENT;
    auto& evaluation = *client.owner;
    if (GetCurrentThreadId() != evaluation.thread_) return MMS_E_THREAD;
    if (client.simulation != this || !client.simulationOwner) return MMS_E_NOT_FOUND;
    const auto* value = Find(client.simulationOwner, domain);
    if (!value) return MMS_E_NOT_FOUND;
    if (!value->project) return MMS_E_UNSUPPORTED;
    const auto* initial = value->State(initialState);
    if (!initial) return MMS_E_NOT_READY;
    constexpr size_t maxSamples = 64;
    if (times.size() > maxSamples) return MMS_E_MEMORY;
    const auto stop = [&] { return cancelled && cancelled->load(std::memory_order_relaxed); };
    if (stop()) return MMS_E_CANCELLED;

    const auto rate = value->config.ticksPerSecond;
    int64_t firstTick;
    if (auto result = ExactTick(origin.time, rate, firstTick)) return result;
    std::vector<std::pair<uint32_t, size_t>> order;
    order.reserve(times.size());
    for (size_t i = 0; i < times.size(); ++i) {
        int64_t target;
        if (auto result = ExactTick(times[i], rate, target)) return result;
        if (target < firstTick) return MMS_E_NOT_READY;
        const auto offset = uint64_t(target - firstTick);
        if (offset > maxTicks || offset > kMaxBakeTicks ||
            initial->tick > (std::numeric_limits<uint64_t>::max)() - offset) return MMS_E_MEMORY;
        order.emplace_back(uint32_t(offset), i);
    }
    std::sort(order.begin(), order.end());
    const auto& project = value->project->info;
    std::shared_ptr<const plugins::EvaluationSceneModels> models;
    if (auto result = evaluation.InspectPhysicsBakeSource(client, origin.source, project.sceneGeneration,
        project.sceneRevision, firstTick < 0, models)) return result;
    EvaluationLease source{evaluation, client};
    if (auto result = evaluation.Retain(client, origin.source, &source.handle)) return result;
    auto query = origin;
    query.time = {firstTick, rate};
    query.source = source.handle;
    auto copy = value->CloneForJob(initialState);

    struct Pending {
        plugins::EvaluationStore& evaluation;
        plugins::EvaluationStore::Client& client;
        std::vector<MmsHandle> handles;
        ~Pending() {
            for (auto handle : handles) if (handle) evaluation.Release(client, handle);
        }
    } pending{evaluation, client, std::vector<MmsHandle>(times.size())};
    size_t next = 0;
    const auto requested = [&](uint32_t tick) { return next < order.size() && order[next].first == tick; };
    const auto consume = [&](EvaluationLease& frame) -> MmsResult {
        const auto [tick, index] = order[next++];
        pending.handles[index] = std::exchange(frame.handle, 0);
        while (requested(tick)) {
            auto& duplicate = pending.handles[order[next++].second];
            if (auto result = evaluation.Retain(client, pending.handles[index], &duplicate)) return result;
        }
        return MMS_OK;
    };
    if (auto result = copy->Replay(evaluation, client, query, order.back().first, stop,
                                   requested, consume, [](uint32_t, bool) {})) return result;
    if (stop()) return MMS_E_CANCELLED;
    std::copy(pending.handles.begin(), pending.handles.end(), out);
    pending.handles.clear();
    return MMS_OK;
} catch (const std::bad_alloc&) { return MMS_E_MEMORY; }
catch (...) { return MMS_E_FAILED; }

Store::MeshSimulation::~MeshSimulation() = default;

const MmsPhysicsSimulationProjectV1& Store::MeshSimulation::Project() const noexcept {
    return domain_->project->info;
}

MmsResult Store::MeshSimulation::Advance(plugins::EvaluationStore& evaluation,
    plugins::EvaluationStore::Client& client, MmsHandle source) {
    const MmsEvaluationFrameQueryV1 query{Header<MmsEvaluationFrameQueryV1>(), source,
        {firstTick_ + tick_ + 1, domain_->config.ticksPerSecond}};
    if (auto result = Store::AdvanceDetached(*domain_, evaluation, client, query)) return result;
    ++tick_;
    return MMS_OK;
}

MmsResult Store::MeshSimulation::CopyPoseInputs(PoseInputs& inputs) const {
    return domain_->CopyPoseInputs(MMS_PHYSICS_SIMULATION_COMMITTED, inputs);
}

struct Store::BakeQueue {
    using Evaluation = plugins::EvaluationStore;

    struct Job {
        const void* owner;
        EvaluationLease source;
        std::unique_ptr<Domain> domain;
        int64_t startTick = 0;
        uint32_t tickRate = 0, ticksPerFrame = 0, preRollTicks = 0;
        MmsPhysicsBakeJobInfoV1 info{Header<MmsPhysicsBakeJobInfoV1>(), MMS_PHYSICS_BAKE_QUEUED,
            0, 0, 0, 0, 0, 0, 0, MMS_E_BUSY, 0};
        std::vector<MmsPhysicsBakeTargetV1> targets;
        std::vector<MmsPhysicsBakeTrackV1> tracks;
        std::vector<MmsBoneMotionKeyV1> keys;

        Job(const void* plugin, Evaluation& store, Evaluation::Client& client) : owner(plugin), source{store, client} {}
    };

    std::mutex mutex;
    std::condition_variable wake;
    std::map<MmsHandle, std::unique_ptr<Job>> jobs;
    MmsHandle next = UINT64_C(0x2000000000000000);
    std::thread worker;
    bool stopping = false;

    ~BakeQueue() {
        if (!worker.joinable()) return;
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        wake.notify_all();
        worker.join();
    }

    Job* Find(const void* owner, MmsHandle handle) {
        const auto found = jobs.find(handle);
        return found != jobs.end() && found->second->owner == owner ? found->second.get() : nullptr;
    }

    template<class Record>
    MmsResult Read(const void* owner, MmsHandle handle, uint32_t first, uint32_t count, Record* out,
        const std::vector<Record> Job::* rows) {
        if (count && !out) return MMS_E_ARGUMENT;
        std::lock_guard<std::mutex> lock(mutex);
        const auto* job = Find(owner, handle);
        if (!job) return MMS_E_NOT_FOUND;
        if (job->info.state != MMS_PHYSICS_BAKE_SUCCEEDED) return MMS_E_NOT_READY;
        const auto& data = job->*rows;
        if (first > data.size() || count > data.size() - first) return MMS_E_ARGUMENT;
        if (count) std::copy_n(data.begin() + first, count, out);
        return MMS_OK;
    }

    MmsResult Solve(Job& job) {
        auto& evaluation = job.source.evaluation;
        auto& client = job.source.client;
        const MmsEvaluationFrameQueryV1 query{Header<MmsEvaluationFrameQueryV1>(), job.source.handle,
            {job.startTick, job.tickRate}};
        const auto cancel = [&] {
            std::lock_guard<std::mutex> lock(mutex);
            return stopping || (job.info.flags & MMS_PHYSICS_BAKE_CANCEL_REQUESTED);
        };
        const auto sample = [&](uint32_t tick) {
            return tick >= job.preRollTicks && (tick - job.preRollTicks) % job.ticksPerFrame == 0;
        };
        const auto consume = [&](EvaluationLease& frame) -> MmsResult {
            for (size_t i = 0; i < job.tracks.size(); ++i) {
                const auto& target = job.targets[i];
                auto& track = job.tracks[i];
                auto& key = job.keys[i * job.info.totalFrames + track.keyCount];
                const auto result = evaluation.ReadBakedBoneKey(client, frame.handle,
                    target.modelIndex, target.boneIndex, &key);
                if (result == MMS_E_NOT_FOUND) continue;
                if (result != MMS_OK) return result;
                ++track.keyCount;
            }
            return MMS_OK;
        };
        const auto progress = [&](uint32_t tick, bool sampled) {
            std::lock_guard<std::mutex> lock(mutex);
            job.info.completedTicks = tick;
            if (sampled) ++job.info.completedFrames;
        };
        if (auto result = job.domain->Replay(evaluation, client, query, job.info.totalTicks,
                                             cancel, sample, consume, progress)) return result;
        uint32_t count = 0;
        for (size_t i = 0; i < job.tracks.size(); ++i) {
            auto& track = job.tracks[i];
            const auto first = i * job.info.totalFrames;
            if (track.keyCount && first != count)
                std::memmove(job.keys.data() + count, job.keys.data() + first, track.keyCount * sizeof(job.keys[0]));
            track.firstKey = count;
            count += track.keyCount;
        }
        job.keys.resize(count);
        return MMS_OK;
    }

    void Run() noexcept {
        for (;;) {
            Job* job = nullptr;
            {
                std::unique_lock<std::mutex> lock(mutex);
                wake.wait(lock, [&] {
                    if (stopping) return true;
                    const auto next = std::find_if(jobs.begin(), jobs.end(), [](const auto& pair) {
                        return pair.second->info.state == MMS_PHYSICS_BAKE_QUEUED;
                    });
                    if (next == jobs.end()) return false;
                    job = next->second.get();
                    return true;
                });
                if (stopping) return;
                job->info.state = MMS_PHYSICS_BAKE_RUNNING;
            }
            MmsResult result;
            try { result = Solve(*job); }
            catch (const std::bad_alloc&) { result = MMS_E_MEMORY; }
            catch (...) { result = MMS_E_FAILED; }
            job->source.Reset();
            job->domain.reset();
            std::vector<MmsPhysicsBakeTargetV1>{}.swap(job->targets);
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (stopping || job->info.flags & MMS_PHYSICS_BAKE_CANCEL_REQUESTED) result = MMS_E_CANCELLED;
                if (result == MMS_OK) {
                    job->info.trackCount = static_cast<uint32_t>(job->tracks.size());
                    job->info.keyCount = static_cast<uint32_t>(job->keys.size());
                } else {
                    std::vector<MmsPhysicsBakeTrackV1>{}.swap(job->tracks);
                    std::vector<MmsBoneMotionKeyV1>{}.swap(job->keys);
                }
                job->info.result = result;
                job->info.state = result == MMS_OK ? MMS_PHYSICS_BAKE_SUCCEEDED :
                    result == MMS_E_CANCELLED ? MMS_PHYSICS_BAKE_CANCELLED : MMS_PHYSICS_BAKE_FAILED;
            }
            wake.notify_all();
        }
    }
};

Store::Store() = default;
Store::~Store() = default;

Store::Domain* Store::Find(const void* owner, MmsHandle handle) const {
    const auto found = domains_.find(handle);
    return found != domains_.end() && found->second->owner == owner ? found->second.get() : nullptr;
}

MmsResult Store::Capabilities(const void*, MmsPhysicsSimulationCapsV1* out) const {
    if (!out) return MMS_E_ARGUMENT;
    *out = {Header<MmsPhysicsSimulationCapsV1>(), kCapabilities, MMS_COMPUTE_CPU,
        kMaxWorlds, kMaxBodies, kMaxJoints, kMaxImpulses, 0};
    return MMS_OK;
}

MmsResult Store::Create(const void* owner, const MmsPhysicsSceneV1* scene,
    const MmsPhysicsSimulationConfigV1* config, MmsHandle* out) {
    if (!out || !V1(scene) || !V1(config) || !scene->bodyCount || !scene->bodies || !scene->initialStates ||
        (scene->jointCount && !scene->joints) || config->reserved || !config->ticksPerSecond ||
        config->ticksPerSecond > 1000 || !config->solverIterations || config->solverIterations > 256 ||
        !Finite(config->gravity) || !(config->erp >= 0 && config->erp <= 1) ||
        !(config->cfm >= 0 && config->cfm <= 1)) return MMS_E_ARGUMENT;
    if (scene->bodyCount > kMaxBodies || scene->jointCount > kMaxJoints) return MMS_E_MEMORY;
    const auto owned = std::count_if(domains_.begin(), domains_.end(), [owner](const auto& pair) {
        return pair.second->owner == owner;
    });
    if (owned >= kMaxWorlds || domains_.size() >= kMaxTotalWorlds ||
        next_ == (std::numeric_limits<MmsHandle>::max)()) return MMS_E_BUSY;

    auto value = std::make_unique<Domain>();
    value->owner = owner;
    value->config = *config;
    for (uint32_t index = 0; index < scene->bodyCount; ++index) {
        const auto& body = scene->bodies[index];
        const auto& state = scene->initialStates[index];
        if (body.shape > MMS_PHYSICS_SHAPE_PLANE || body.motion > MMS_PHYSICS_MOTION_KINEMATIC) return MMS_E_UNSUPPORTED;
        if (!ValidBody(body) || state.id != body.id || !ValidState(state) ||
            !value->bodyIndices.try_emplace(body.id, index).second) return MMS_E_ARGUMENT;
    }
    for (uint32_t index = 0; index < scene->jointCount; ++index)
        if (!ValidJoint(scene->joints[index], scene->bodyCount)) return MMS_E_ARGUMENT;
    value->bodies.assign(scene->bodies, scene->bodies + scene->bodyCount);
    if (scene->jointCount) value->joints.assign(scene->joints, scene->joints + scene->jointCount);
    value->initial.bodies.assign(scene->initialStates, scene->initialStates + scene->bodyCount);
    value->committed = value->initial;
    const auto handle = next_;
    domains_.emplace(handle, std::move(value));
    ++next_;
    *out = handle;
    return MMS_OK;
}

MmsResult Store::CreateFromProject(const void* owner, const MmsPhysicsSimulationConfigV1* config,
    MmsHandle* out, const Capture& capture) {
    if (!out || !V1(config)) return MMS_E_ARGUMENT;
    if (!capture) return MMS_E_NOT_READY;
    ProjectCapture data;
    if (const auto result = capture(kMaxBodies, kMaxJoints, data); result != MMS_OK) return result;
    if (data.bodies.size() != data.states.size() ||
        data.bodies.size() != data.bindings.size()) return MMS_E_FAILED;
    if (data.bodies.empty()) return MMS_E_NOT_FOUND;
    if (data.bodies.size() > kMaxBodies || data.joints.size() > kMaxJoints) return MMS_E_MEMORY;
    auto project = std::make_shared<ProjectBindings>();
    project->info = data.info;
    project->records = std::move(data.bindings);
    project->kinematics = std::move(data.kinematics);
    for (const auto& binding : project->records) {
        if (binding.rigidIndex == UINT32_MAX) continue;
        if (!project->ids.try_emplace(BindingKey(binding.model, binding.rigidIndex), binding.bodyId).second)
            return MMS_E_FAILED;
    }
    project->dynamics = std::move(data.dynamics);
    for (std::size_t index = 0; index < project->dynamics.size(); ++index) {
        const auto& binding = project->dynamics[index];
        const auto key = BindingKey(binding.model, binding.boneIndex);
        auto [found, inserted] = project->boneSeeds.try_emplace(key, index);
        if (!inserted && project->dynamics[found->second].rigidIndex < binding.rigidIndex)
            found->second = index;
    }
    const MmsPhysicsSceneV1 scene{Header<MmsPhysicsSceneV1>(),
        static_cast<uint32_t>(data.bodies.size()), static_cast<uint32_t>(data.joints.size()),
        data.bodies.data(), data.states.data(), data.joints.data()};
    MmsHandle handle{};
    const auto result = Create(owner, &scene, config, &handle);
    if (result != MMS_OK) return result;
    Find(owner, handle)->project = std::move(project);
    *out = handle;
    return MMS_OK;
}

MmsResult Store::DescribeProject(const void* owner, MmsHandle handle, MmsPhysicsSimulationProjectV1* out) const {
    if (!out) return MMS_E_ARGUMENT;
    const auto* value = Find(owner, handle);
    if (!value) return MMS_E_NOT_FOUND;
    if (!value->project) return MMS_E_UNSUPPORTED;
    *out = value->project->info;
    return MMS_OK;
}

MmsResult Store::ReadBinding(const void* owner, MmsHandle handle, uint32_t body,
    MmsPhysicsSimulationBindingV1* out) const {
    if (!out) return MMS_E_ARGUMENT;
    const auto* value = Find(owner, handle);
    if (!value) return MMS_E_NOT_FOUND;
    if (!value->project) return MMS_E_UNSUPPORTED;
    if (body >= value->project->records.size()) return MMS_E_NOT_FOUND;
    *out = value->project->records[body];
    return MMS_OK;
}

MmsResult Store::ReadBoneSeed(const void* owner, MmsHandle handle, uint32_t state, uint32_t model,
    uint32_t bone, MmsPhysicsSimulationBoneSeedV1* out, const ReadFrame& read) const {
    if (!out || state > MMS_PHYSICS_SIMULATION_STAGED) return MMS_E_ARGUMENT;
    const auto* value = Find(owner, handle);
    if (!value) return MMS_E_NOT_FOUND;
    if (!value->project) return MMS_E_UNSUPPORTED;
    const auto* simulated = value->State(state);
    if (!simulated) return MMS_E_NOT_READY;
    const auto& project = *value->project;
    return read(project.info.sceneGeneration, project.info.sceneRevision,
        [&](const plugins::EvaluationSceneFrameData& frame) -> MmsResult {
            const auto& models = *frame.models;
            if (model >= models.size() || bone >= models[model].bones.size()) return MMS_E_NOT_FOUND;
            const auto found = project.boneSeeds.find(BindingKey(models[model].object, bone));
            if (found == project.boneSeeds.end()) return MMS_E_NOT_FOUND;
            const auto& attachment = project.dynamics[found->second];
            if (attachment.bodyIndex >= simulated->bodies.size()) return MMS_E_FAILED;
            if (!frame.physicsDisabled) return MMS_E_UNSUPPORTED;
            bool disabled = false;
            if (!frame.physicsDisabled(model, bone, disabled)) return MMS_E_FAILED;

            const auto& body = simulated->bodies[attachment.bodyIndex];
            MmsPhysicsSimulationBoneSeedV1 result{};
            result.h = Header<MmsPhysicsSimulationBoneSeedV1>();
            result.bone = models[model].bones[bone];
            result.bodyId = body.id;
            result.rigidMode = attachment.mode;
            result.flags = disabled ? MMS_PHYSICS_SIMULATION_BONE_PHYSICS_DISABLED : 0;
            MultiplyPose(result.world, attachment.inverseBind, body.world);
            if (!Rigid(result.world)) return MMS_E_FAILED;
            *out = result;
            return MMS_OK;
        });
}

MmsResult Store::CopyPoseInputs(const void* owner, MmsHandle handle, uint32_t state, PoseInputs& out) const {
    if (state > MMS_PHYSICS_SIMULATION_STAGED) return MMS_E_ARGUMENT;
    const auto* value = Find(owner, handle);
    return value ? value->CopyPoseInputs(state, out) : MMS_E_NOT_FOUND;
}

MmsResult Store::Domain::CopyPoseInputs(uint32_t state, PoseInputs& out) const {
    if (!project) return MMS_E_UNSUPPORTED;
    const auto* simulated = State(state);
    if (!simulated) return MMS_E_NOT_READY;
    const auto& bindings = *project;
    PoseInputs pose{bindings.info.sceneGeneration, bindings.info.sceneRevision, {}};
    pose.seeds.reserve(bindings.dynamics.size());
    for (const auto& attachment : bindings.dynamics) {
        if (attachment.bodyIndex >= simulated->bodies.size()) return MMS_E_FAILED;
        const auto& body = simulated->bodies[attachment.bodyIndex];
        float matrix[16];
        MultiplyPose(matrix, attachment.inverseBind, body.world);
        if (!Rigid(matrix)) return MMS_E_FAILED;
        BoneScenePhysicsSeed seed{{attachment.model.id.lo, attachment.model.id.hi, attachment.model.generation},
                                  attachment.boneIndex, attachment.mode};
        std::copy_n(matrix, 16, seed.world.begin());
        pose.seeds.push_back(seed);
    }
    out = std::move(pose);
    return MMS_OK;
}

MmsResult Store::TickFromFrame(const void* owner, MmsHandle handle,
    const MmsPhysicsSimulationTickV1* drives, bool driveBones, const ReadFrame& read) {
    auto* value = Find(owner, handle);
    return value ? value->TickFromFrame(drives, driveBones, read) : MMS_E_NOT_FOUND;
}

MmsResult Store::Domain::TickFromFrame(const MmsPhysicsSimulationTickV1* drives, bool driveBones,
    const ReadFrame& read) {
    if (!project) return MMS_E_UNSUPPORTED;
    if (staged) return MMS_E_BUSY;
    if (!V1(drives) || drives->impulseCount || drives->impulses ||
        drives->driveCount > bodies.size() || (drives->driveCount && !drives->drives))
        return MMS_E_ARGUMENT;
    const auto& bindings = *project;
    std::vector<MmsPhysicsSimulationImpulseV1> impulseInputs;
    std::vector<MmsPhysicsSimulationDriveV1> poseInputs;
    static_assert(MMS_EVALUATION_IMPULSE_LOCAL == MMS_PHYSICS_SIMULATION_IMPULSE_LOCAL &&
        MMS_EVALUATION_IMPULSE_RESET == MMS_PHYSICS_SIMULATION_IMPULSE_RESET);
    const auto sampled = read(bindings.info.sceneGeneration, bindings.info.sceneRevision,
        [&](const plugins::EvaluationSceneFrameData& frame) -> MmsResult {
            const auto& models = *frame.models;
            for (uint32_t model = 0; model < models.size(); ++model) {
                uint32_t count{};
                if (const auto result = frame.readImpulse(model, 0, nullptr, &count); result != MMS_OK)
                    return result;
                if (count > kMaxImpulses - impulseInputs.size()) return MMS_E_MEMORY;
                for (uint32_t index = 0; index < count; ++index) {
                    MmsEvaluationImpulseV1 impulse{};
                    if (const auto result = frame.readImpulse(model, index, &impulse, nullptr); result != MMS_OK)
                        return result;
                    const auto body = bindings.ids.find(BindingKey(models[model].object, impulse.rigidIndex));
                    if (body == bindings.ids.end()) return MMS_E_NOT_FOUND;
                    MmsPhysicsSimulationImpulseV1 input{};
                    input.bodyId = body->second;
                    input.flags = impulse.flags;
                    input.weight = impulse.weight;
                    std::copy_n(impulse.linearImpulse, 3, input.linearImpulse);
                    std::copy_n(impulse.angularImpulse, 3, input.angularImpulse);
                    impulseInputs.push_back(input);
                }
            }
            if (!driveBones) return MMS_OK;
            std::vector<bool> driven(bodies.size());
            for (uint32_t i = 0; i < drives->driveCount; ++i) {
                const auto index = bodyIndices.find(drives->drives[i].bodyId);
                if (index == bodyIndices.end() || driven[index->second]) return MMS_E_ARGUMENT;
                driven[index->second] = true;
                poseInputs.push_back(drives->drives[i]);
            }
            for (const auto& attachment : bindings.kinematics) {
                if (driven[bodyIndices.at(attachment.bodyId)]) continue;
                const auto key = BindingKey(attachment.model, 0);
                const auto model = std::find_if(models.begin(), models.end(),
                    [&](const auto& entry) { return BindingKey(entry.object, 0) == key; });
                if (model == models.end() || attachment.boneIndex >= model->bones.size()) return MMS_E_NOT_FOUND;
                MmsEvaluationScenePoseV1 pose{};
                if (const auto result = frame.sample(static_cast<uint32_t>(model - models.begin()),
                    attachment.boneIndex, pose); result != MMS_OK) return result;
                // The domain's collision shapes and joint frames are fixed.
                // A rigid basis with a translated pivot can be used as-is.
                for (int row = 0; row < 3; ++row)
                    for (int col = 0; col < 3; ++col)
                        if (std::abs(pose.scaled[4 * row + col] - pose.rigid[4 * row + col]) > 2e-5f)
                            return MMS_E_UNSUPPORTED;
                MmsPhysicsSimulationDriveV1 drive{};
                drive.bodyId = attachment.bodyId;
                drive.flags = MMS_PHYSICS_SIMULATION_DRIVE_POSE;
                MultiplyPose(drive.world, attachment.rest, pose.scaled);
                if (!Rigid(drive.world)) return MMS_E_FAILED;
                poseInputs.push_back(drive);
            }
            return MMS_OK;
        });
    if (sampled != MMS_OK) return sampled;
    auto request = *drives;
    if (driveBones) {
        request.driveCount = static_cast<uint32_t>(poseInputs.size());
        request.drives = poseInputs.data();
    }
    request.impulseCount = static_cast<uint32_t>(impulseInputs.size());
    request.impulses = impulseInputs.data();
    return Tick(&request);
}

MmsResult Store::Tick(const void* owner, MmsHandle handle, const MmsPhysicsSimulationTickV1* request) {
    auto* value = Find(owner, handle);
    return value ? value->Tick(request) : MMS_E_NOT_FOUND;
}

MmsResult Store::Domain::Tick(const MmsPhysicsSimulationTickV1* request) {
    if (staged) return MMS_E_BUSY;
    if (!V1(request) || request->driveCount > bodies.size() ||
        (request->driveCount && !request->drives) || (request->impulseCount && !request->impulses))
        return MMS_E_ARGUMENT;
    if (request->impulseCount > kMaxImpulses || committed.tick == (std::numeric_limits<uint64_t>::max)())
        return MMS_E_MEMORY;

    auto input = committed.bodies;
    for (size_t i = 0; i < input.size(); ++i) {
        const auto& body = bodies[i];
        for (int axis = 0; axis < 3; ++axis)
            input[i].force[axis] += body.mass * config.gravity[axis];
    }
    std::vector<bool> driven(input.size());
    for (uint32_t i = 0; i < request->driveCount; ++i) {
        const auto& drive = request->drives[i];
        const auto found = bodyIndices.find(drive.bodyId);
        if (found == bodyIndices.end() || drive.reserved || driven[found->second]) return MMS_E_ARGUMENT;
        const auto index = found->second;
        driven[index] = true;
        const auto motion = bodies[index].motion;
        auto& state = input[index];
        if (drive.flags == MMS_PHYSICS_SIMULATION_DRIVE_FORCE && motion == MMS_PHYSICS_MOTION_DYNAMIC) {
            if (!Finite(drive.force) || !Finite(drive.torque)) return MMS_E_ARGUMENT;
            for (int axis = 0; axis < 3; ++axis) {
                state.force[axis] += drive.force[axis];
                state.torque[axis] += drive.torque[axis];
            }
        } else if (drive.flags == MMS_PHYSICS_SIMULATION_DRIVE_POSE && motion == MMS_PHYSICS_MOTION_KINEMATIC) {
            if (!Rigid(drive.world)) return MMS_E_ARGUMENT;
            std::copy_n(drive.world, 16, state.world);
        } else return MMS_E_ARGUMENT;
    }
    for (uint32_t i = 0; i < request->impulseCount; ++i) {
        const auto& impulse = request->impulses[i];
        const auto found = bodyIndices.find(impulse.bodyId);
        constexpr auto usableFlags = MMS_PHYSICS_SIMULATION_IMPULSE_LOCAL | MMS_PHYSICS_SIMULATION_IMPULSE_RESET;
        if (found == bodyIndices.end() || (impulse.flags & ~usableFlags) ||
            !std::isfinite(impulse.weight) || !Finite(impulse.linearImpulse) || !Finite(impulse.angularImpulse))
            return MMS_E_ARGUMENT;
        const auto index = found->second;
        ApplyImpulse(bodies[index], input[index], impulse);
    }
    if (!std::all_of(input.begin(), input.end(), ValidState)) return MMS_E_FAILED;

    // Build the candidate from the accepted state. A failed or discarded solve
    // cannot mutate broadphase contacts, solver caches or the committed frame.
    const auto bodyCount = static_cast<uint32_t>(input.size());
    struct DomainBody {
        std::unique_ptr<btCollisionShape> shape;
        std::unique_ptr<btDefaultMotionState> motion;
        std::unique_ptr<btRigidBody> rigid;
        uint32_t motionType = MMS_PHYSICS_MOTION_STATIC;
    };
    class DomainSpringConstraint final : public btGeneric6DofSpringConstraint {
    public:
        using btGeneric6DofSpringConstraint::btGeneric6DofSpringConstraint;
        void Configure(const MmsPhysicsJointV1& src, float erp) {
            setLinearLowerLimit({src.linearLower[0], src.linearLower[1], src.linearLower[2]});
            setLinearUpperLimit({src.linearUpper[0], src.linearUpper[1], src.linearUpper[2]});
            setAngularLowerLimit({src.angularLower[0], src.angularLower[1], src.angularLower[2]});
            setAngularUpperLimit({src.angularUpper[0], src.angularUpper[1], src.angularUpper[2]});
            getTranslationalLimitMotor()->m_restitution = erp;
            for (int axis = 0; axis < 3; ++axis)
                getRotationalLimitMotor(axis)->m_ERP = erp;
            for (int axis = 0; axis < 6; ++axis) {
                if (src.springEnabled[axis]) {
                    enableSpring(axis, true);
                    setStiffness(axis, src.stiffness[axis]);
                    setDamping(axis, src.damping[axis]);
                }
                m_equilibriumPoint[axis] = src.equilibrium[axis];
            }
        }
    };
    const auto toTransform = [](const float* matrix) {
        btTransform transform;
        transform.setFromOpenGLMatrix(matrix);
        transform.setRotation(transform.getRotation().normalized());
        return transform;
    };
    Frame next{committed.tick + 1, input};
    try {
        class DomainWorld final : public btDiscreteDynamicsWorld {
        public:
            using btDiscreteDynamicsWorld::btDiscreteDynamicsWorld;
            void ResetLocalTime() { m_localTime = btScalar(0); }
        };
        btDefaultCollisionConfiguration collisionConfig;
        btCollisionDispatcher dispatcher(&collisionConfig);
        btDbvtBroadphase broadphase;
        btSequentialImpulseConstraintSolver solver;
        DomainWorld dynamics(&dispatcher, &broadphase, &solver, &collisionConfig);
        dynamics.ResetLocalTime();
        dynamics.setGravity(btVector3(0, 0, 0));
        auto& info = dynamics.getSolverInfo();
        info.m_splitImpulse = false;
        info.m_splitImpulsePenetrationThreshold = -.02f;
        info.m_solverMode = SOLVER_USE_WARMSTARTING | SOLVER_SIMD;
        info.m_numIterations = static_cast<int>(config.solverIterations);
        info.m_erp = config.erp;
        info.m_globalCfm = config.cfm;

        std::vector<DomainBody> worldBodies;
        worldBodies.reserve(bodyCount);
        std::vector<std::unique_ptr<DomainSpringConstraint>> worldJoints;
        worldJoints.reserve(joints.size());
        struct WorldCleanup {
            btDiscreteDynamicsWorld& dynamics;
            std::vector<DomainBody>& bodies;
            std::vector<std::unique_ptr<DomainSpringConstraint>>& joints;
            ~WorldCleanup() {
                for (const auto& j : joints) dynamics.removeConstraint(j.get());
                for (const auto& b : bodies) dynamics.removeRigidBody(b.rigid.get());
            }
        } cleanup{dynamics, worldBodies, worldJoints};

        for (uint32_t i = 0; i < bodyCount; ++i) {
            const auto& src = bodies[i];
            const auto& state = committed.bodies[i];
            DomainBody item;
            item.motionType = src.motion;
            switch (src.shape) {
            case MMS_PHYSICS_SHAPE_SPHERE:
                item.shape = std::make_unique<btSphereShape>(src.size[0]);
                break;
            case MMS_PHYSICS_SHAPE_BOX:
                item.shape = std::make_unique<btBoxShape>(btVector3(src.size[0], src.size[1], src.size[2]));
                item.shape->setMargin(src.margin);
                break;
            case MMS_PHYSICS_SHAPE_CAPSULE_Y:
                item.shape = std::make_unique<btCapsuleShape>(src.size[0], src.size[1]);
                break;
            case MMS_PHYSICS_SHAPE_PLANE:
                item.shape = std::make_unique<btStaticPlaneShape>(btVector3(src.plane[0], src.plane[1], src.plane[2]), src.plane[3]);
                break;
            default:
                return MMS_E_FAILED;
            }
            item.motion = std::make_unique<btDefaultMotionState>(toTransform(state.world));
            btRigidBody::btRigidBodyConstructionInfo init(
                src.motion == MMS_PHYSICS_MOTION_DYNAMIC ? src.mass : 0.f,
                item.motion.get(), item.shape.get(),
                btVector3(src.inertia[0], src.inertia[1], src.inertia[2]));
            item.rigid = std::make_unique<btRigidBody>(init);
            auto& rigid = *item.rigid;
            rigid.setDamping(std::clamp(src.linearDamping, 0.f, 1.f), std::clamp(src.angularDamping, 0.f, 1.f));
            rigid.setFriction(src.friction);
            rigid.setRestitution(src.restitution);
            rigid.setActivationState(DISABLE_DEACTIVATION);
            if (src.motion == MMS_PHYSICS_MOTION_KINEMATIC) {
                rigid.setCollisionFlags((rigid.getCollisionFlags() & ~btCollisionObject::CF_STATIC_OBJECT) |
                                        btCollisionObject::CF_KINEMATIC_OBJECT);
            } else if (src.motion == MMS_PHYSICS_MOTION_DYNAMIC) {
                rigid.setLinearVelocity(btVector3(state.linearVelocity[0], state.linearVelocity[1], state.linearVelocity[2]));
                rigid.setAngularVelocity(btVector3(state.angularVelocity[0], state.angularVelocity[1], state.angularVelocity[2]));
            }
            dynamics.addRigidBody(&rigid, src.collisionGroup, src.collisionMask);
            worldBodies.push_back(std::move(item));
        }

        for (const auto& src : joints) {
            if (src.bodyA >= worldBodies.size() || src.bodyB >= worldBodies.size()) return MMS_E_FAILED;
            auto joint = std::make_unique<DomainSpringConstraint>(
                *worldBodies[src.bodyA].rigid, *worldBodies[src.bodyB].rigid,
                toTransform(src.frameA), toTransform(src.frameB), src.useLinearReferenceFrameA != 0);
            joint->Configure(src, config.erp);
            dynamics.addConstraint(joint.get(), src.disableLinkedCollision != 0);
            worldJoints.push_back(std::move(joint));
        }

        const float dt = 1.f / config.ticksPerSecond;
        for (uint32_t i = 0; i < bodyCount; ++i) {
            const auto& state = input[i];
            auto& item = worldBodies[i];
            const auto pose = toTransform(state.world);
            if (item.motionType == MMS_PHYSICS_MOTION_KINEMATIC) {
                item.motion->setWorldTransform(pose);
                continue;
            }
            if (item.motionType == MMS_PHYSICS_MOTION_STATIC) {
                item.rigid->setWorldTransform(pose);
                dynamics.updateSingleAabb(item.rigid.get());
                continue;
            }
            auto& rigid = *item.rigid;
            const auto& before = rigid.getCenterOfMassTransform();
            if ((pose.getOrigin() - before.getOrigin()).length2() > 1e-12f ||
                btFabs(pose.getRotation().dot(before.getRotation())) < 1.f - 1e-6f) {
                rigid.setCenterOfMassTransform(pose);
                item.motion->setWorldTransform(pose);
            }
            rigid.setLinearVelocity(btVector3(state.linearVelocity[0], state.linearVelocity[1], state.linearVelocity[2]));
            rigid.setAngularVelocity(btVector3(state.angularVelocity[0], state.angularVelocity[1], state.angularVelocity[2]));
            rigid.applyCentralForce(btVector3(state.force[0], state.force[1], state.force[2]));
            rigid.applyTorque(btVector3(state.torque[0], state.torque[1], state.torque[2]));
            rigid.integrateVelocities(dt);
            rigid.clearForces();
        }
        if (dynamics.stepSimulation(dt, 1, dt) != 1) return MMS_E_FAILED;
        for (uint32_t i = 0; i < bodyCount; ++i) {
            auto& outBody = next.bodies[i];
            auto& rigid = *worldBodies[i].rigid;
            rigid.getWorldTransform().getOpenGLMatrix(outBody.world);
            const auto lv = rigid.getLinearVelocity();
            const auto av = rigid.getAngularVelocity();
            for (int axis = 0; axis < 3; ++axis) {
                outBody.linearVelocity[axis] = lv[axis];
                outBody.angularVelocity[axis] = av[axis];
            }
        }
    } catch (...) {
        return MMS_E_FAILED;
    }
    for (uint32_t i = 0; i < bodyCount; ++i) {
        auto& body = next.bodies[i];
        if (bodies[i].motion != MMS_PHYSICS_MOTION_DYNAMIC)
            std::copy_n(input[i].world, 16, body.world);
        if (!ValidState(body)) return MMS_E_FAILED;
        std::fill_n(body.force, 3, 0.f);
        std::fill_n(body.torque, 3, 0.f);
    }
    staged.emplace(std::move(next));
    return MMS_OK;
}

MmsResult Store::Reset(const void* owner, MmsHandle handle) {
    auto* value = Find(owner, handle);
    if (!value) return MMS_E_NOT_FOUND;
    if (value->staged) return MMS_E_BUSY;
    value->staged.emplace(value->initial);
    return MMS_OK;
}

MmsResult Store::Commit(const void* owner, MmsHandle handle) {
    auto* value = Find(owner, handle);
    return value ? value->Commit() : MMS_E_NOT_FOUND;
}

MmsResult Store::Domain::Commit() {
    if (!staged) return MMS_E_NOT_READY;
    committed = std::move(*staged);
    staged.reset();
    return MMS_OK;
}

MmsResult Store::Discard(const void* owner, MmsHandle handle) {
    auto* value = Find(owner, handle);
    if (!value) return MMS_E_NOT_FOUND;
    if (!value->staged) return MMS_E_NOT_READY;
    value->staged.reset();
    return MMS_OK;
}

MmsResult Store::Describe(const void* owner, MmsHandle handle, uint32_t state, MmsPhysicsSimulationStateV1* out) const {
    if (!out || state > MMS_PHYSICS_SIMULATION_STAGED) return MMS_E_ARGUMENT;
    const auto* value = Find(owner, handle);
    if (!value) return MMS_E_NOT_FOUND;
    const auto* frame = value->State(state);
    if (!frame) return MMS_E_NOT_READY;
    *out = {Header<MmsPhysicsSimulationStateV1>(), frame->tick, static_cast<uint32_t>(frame->bodies.size()), 0};
    return MMS_OK;
}

MmsResult Store::Read(const void* owner, MmsHandle handle, uint32_t state, uint32_t first,
    uint32_t count, MmsPhysicsStateV1* out) const {
    if ((count && !out) || state > MMS_PHYSICS_SIMULATION_STAGED) return MMS_E_ARGUMENT;
    const auto* value = Find(owner, handle);
    if (!value) return MMS_E_NOT_FOUND;
    const auto* frame = value->State(state);
    if (!frame) return MMS_E_NOT_READY;
    if (first > frame->bodies.size() || count > frame->bodies.size() - first) return MMS_E_NOT_FOUND;
    if (count) std::copy_n(frame->bodies.data() + first, count, out);
    return MMS_OK;
}

MmsResult Store::Destroy(const void* owner, MmsHandle handle) {
    if (!Find(owner, handle)) return MMS_E_NOT_FOUND;
    domains_.erase(handle);
    return MMS_OK;
}

MmsResult Store::BakeCapabilities(const void*, MmsPhysicsBakeCapsV1* out) const {
    if (!out) return MMS_E_ARGUMENT;
    *out = {Header<MmsPhysicsBakeCapsV1>(), kMaxClientJobs, kMaxTotalJobs, kMaxBakeTicks, kMaxBakeKeys};
    return MMS_OK;
}

MmsResult Store::FreezeMeshSimulation(const void* owner, const MmsSimulatedAlembicExportV1& query,
    std::unique_ptr<MeshSimulation>& out) const {
    const auto& request = query.exportRequest;
    if (query.initialState > MMS_PHYSICS_SIMULATION_STAGED || !request.sampleCount || !request.samplesPerSecond)
        return MMS_E_ARGUMENT;
    const auto* domain = Find(owner, query.domain);
    if (!domain) return MMS_E_NOT_FOUND;
    const auto rate = domain->config.ticksPerSecond;
    if (!domain->project || rate % 30 || rate % request.samplesPerSecond) return MMS_E_UNSUPPORTED;
    const auto* initial = domain->State(query.initialState);
    if (!initial) return MMS_E_NOT_READY;
    const auto start = int64_t(request.firstFrame) - query.preRollFrames;
    EvaluationTime time;
    if (!EvaluationTime::FromSignedSeconds(start, 30, time)) return MMS_E_ARGUMENT;
    const auto preRoll = uint64_t(query.preRollFrames) * (rate / 30);
    const auto sampleTicks = rate / request.samplesPerSecond;
    const auto ticks = preRoll + uint64_t(request.sampleCount - 1) * sampleTicks;
    if (ticks > kMaxBakeTicks || initial->tick > (std::numeric_limits<uint64_t>::max)() - ticks)
        return MMS_E_MEMORY;
    auto result = std::make_unique<MeshSimulation>();
    result->domain_ = domain->CloneForJob(query.initialState);
    result->firstTick_ = start * (rate / 30);
    result->preRoll_ = static_cast<uint32_t>(preRoll);
    result->sampleTicks_ = sampleTicks;
    out = std::move(result);
    return MMS_OK;
}

MmsResult Store::SubmitBake(const void* owner, MmsHandle domain, const MmsPhysicsBakeRequestV1* request, MmsHandle* out,
    plugins::EvaluationStore& evaluation, plugins::EvaluationStore::Client& client) {
    if (!out || !V1(request) || !request->frameCount || request->initialState > MMS_PHYSICS_SIMULATION_STAGED ||
        request->targets.stride != sizeof(MmsPhysicsBakeTargetV1) || request->targets.recordVersion != 1 ||
        request->targets.count > kMaxBodies || (request->targets.count && !request->targets.data)) return MMS_E_ARGUMENT;
    const auto* value = Find(owner, domain);
    if (!value) return MMS_E_NOT_FOUND;
    if (!value->project || value->config.ticksPerSecond % 30) return MMS_E_UNSUPPORTED;
    const auto* initial = value->State(request->initialState);
    if (!initial) return MMS_E_NOT_READY;
    const auto rate = value->config.ticksPerSecond;
    const auto perFrame = rate / 30;
    const auto start = int64_t(request->firstFrame) - request->preRollFrames;
    const auto end = int64_t(request->firstFrame) + request->frameCount - 1;
    EvaluationTime time;
    if (!EvaluationTime::FromSignedSeconds(start, 30, time) || !EvaluationTime::FromSignedSeconds(end, 30, time))
        return MMS_E_ARGUMENT;
    const auto ticks = (end - start) * perFrame;
    if (ticks > kMaxBakeTicks || initial->tick > (std::numeric_limits<uint64_t>::max)() - ticks)
        return MMS_E_MEMORY;

    if (!baking_) baking_ = std::make_unique<BakeQueue>();
    auto& queue = *baking_;
    std::lock_guard<std::mutex> lock(queue.mutex);
    if (queue.jobs.size() >= kMaxTotalJobs || queue.next == (std::numeric_limits<MmsHandle>::max)())
        return MMS_E_BUSY;
    uint32_t owned = 0;
    for (const auto& entry : queue.jobs) if (entry.second->owner == owner) {
        if (entry.second->info.state < MMS_PHYSICS_BAKE_SUCCEEDED) return MMS_E_BUSY;
        ++owned;
    }
    if (owned >= kMaxClientJobs) return MMS_E_BUSY;

    const auto& project = *value->project;
    std::shared_ptr<const plugins::EvaluationSceneModels> models;
    if (auto result = evaluation.InspectPhysicsBakeSource(client, request->source, project.info.sceneGeneration,
        project.info.sceneRevision, start < 0, models)) return result;
    std::set<std::pair<uint32_t, uint32_t>> targets;
    if (request->targets.count) {
        const auto* data = static_cast<const unsigned char*>(request->targets.data);
        for (size_t i = 0; i < request->targets.count; ++i) {
            MmsPhysicsBakeTargetV1 target;
            std::memcpy(&target, data + i * sizeof(target), sizeof(target));
            if (target.modelIndex >= models->size()) return MMS_E_ARGUMENT;
            const auto& model = (*models)[target.modelIndex];
            if (target.boneIndex >= model.bones.size() || !targets.emplace(target.modelIndex, target.boneIndex).second)
                return MMS_E_ARGUMENT;
            if (!project.boneSeeds.count(BindingKey(model.object, target.boneIndex))) return MMS_E_NOT_FOUND;
        }
    } else {
        std::map<BodyKey, uint32_t> modelIndices;
        for (uint32_t i = 0; i < models->size(); ++i) modelIndices.emplace(BindingKey((*models)[i].object, 0), i);
        for (const auto& attachment : project.dynamics) {
            const auto model = modelIndices.find(BindingKey(attachment.model, 0));
            if (model == modelIndices.end() || attachment.boneIndex >= (*models)[model->second].bones.size())
                return MMS_E_STALE;
            targets.emplace(model->second, attachment.boneIndex);
        }
    }
    if (targets.empty()) return MMS_E_NOT_FOUND;
    if (request->frameCount > kMaxBakeKeys / targets.size()) return MMS_E_MEMORY;

    auto job = std::make_unique<BakeQueue::Job>(owner, evaluation, client);
    if (auto result = evaluation.Retain(client, request->source, &job->source.handle)) return result;
    job->domain = value->CloneForJob(request->initialState);
    job->tickRate = rate;
    job->ticksPerFrame = perFrame;
    job->startTick = start * perFrame;
    job->preRollTicks = request->preRollFrames * perFrame;
    job->info.totalFrames = request->frameCount;
    job->info.totalTicks = static_cast<uint32_t>(ticks);
    job->targets.reserve(targets.size());
    job->tracks.reserve(targets.size());
    for (const auto& [index, bone] : targets) {
        const auto& model = (*models)[index];
        job->targets.push_back({index, bone});
        job->tracks.push_back({Header<MmsPhysicsBakeTrackV1>(), model.object, model.bones[bone], 0, 0});
    }
    job->keys.resize(targets.size() * request->frameCount);
    if (!queue.worker.joinable()) queue.worker = std::thread([&queue] { queue.Run(); });
    queue.jobs.emplace(queue.next, std::move(job));
    *out = queue.next++;
    queue.wake.notify_one();
    return MMS_OK;
}

MmsResult Store::QueryBake(const void* owner, MmsHandle handle, MmsPhysicsBakeJobInfoV1* out) {
    if (!out) return MMS_E_ARGUMENT;
    if (!baking_) return MMS_E_NOT_FOUND;
    std::lock_guard<std::mutex> lock(baking_->mutex);
    const auto* job = baking_->Find(owner, handle);
    if (!job) return MMS_E_NOT_FOUND;
    *out = job->info;
    return MMS_OK;
}

MmsResult Store::CancelBake(const void* owner, MmsHandle handle) {
    if (!baking_) return MMS_E_NOT_FOUND;
    std::lock_guard<std::mutex> lock(baking_->mutex);
    auto* job = baking_->Find(owner, handle);
    if (!job) return MMS_E_NOT_FOUND;
    if (job->info.state == MMS_PHYSICS_BAKE_CANCELLED) return MMS_OK;
    if (job->info.state >= MMS_PHYSICS_BAKE_SUCCEEDED) return MMS_E_CONFLICT;
    job->info.flags |= MMS_PHYSICS_BAKE_CANCEL_REQUESTED;
    if (job->info.state == MMS_PHYSICS_BAKE_QUEUED) {
        job->source.Reset();
        job->domain.reset();
        std::vector<MmsPhysicsBakeTargetV1>{}.swap(job->targets);
        std::vector<MmsPhysicsBakeTrackV1>{}.swap(job->tracks);
        std::vector<MmsBoneMotionKeyV1>{}.swap(job->keys);
        job->info.state = MMS_PHYSICS_BAKE_CANCELLED;
        job->info.result = MMS_E_CANCELLED;
    }
    return MMS_OK;
}

MmsResult Store::ReadBakeTracks(const void* owner, MmsHandle handle, uint32_t first, uint32_t count,
    MmsPhysicsBakeTrackV1* out) {
    return baking_ ? baking_->Read(owner, handle, first, count, out, &BakeQueue::Job::tracks) : MMS_E_NOT_FOUND;
}

MmsResult Store::ReadBakeKeys(const void* owner, MmsHandle handle, uint32_t first, uint32_t count,
    MmsBoneMotionKeyV1* out) {
    return baking_ ? baking_->Read(owner, handle, first, count, out, &BakeQueue::Job::keys) : MMS_E_NOT_FOUND;
}

MmsResult Store::ReleaseBake(const void* owner, MmsHandle handle) {
    if (!baking_) return MMS_E_NOT_FOUND;
    std::lock_guard<std::mutex> lock(baking_->mutex);
    const auto* job = baking_->Find(owner, handle);
    if (!job) return MMS_E_NOT_FOUND;
    if (job->info.state < MMS_PHYSICS_BAKE_SUCCEEDED) return MMS_E_BUSY;
    baking_->jobs.erase(handle);
    return MMS_OK;
}

void Store::DropOwner(const void* owner) noexcept {
    if (baking_) {
        auto& queue = *baking_;
        std::unique_lock<std::mutex> lock(queue.mutex);
        BakeQueue::Job* running = nullptr;
        for (auto i = queue.jobs.begin(); i != queue.jobs.end();) {
            auto& job = *i->second;
            if (job.owner != owner) { ++i; continue; }
            if (job.info.state != MMS_PHYSICS_BAKE_RUNNING) { i = queue.jobs.erase(i); continue; }
            job.info.flags |= MMS_PHYSICS_BAKE_CANCEL_REQUESTED;
            running = &job;
            ++i;
        }
        if (running) queue.wake.wait(lock, [&] { return running->info.state != MMS_PHYSICS_BAKE_RUNNING; });
        for (auto i = queue.jobs.begin(); i != queue.jobs.end();) {
            if (i->second->owner == owner) i = queue.jobs.erase(i);
            else ++i;
        }
    }
    for (auto i = domains_.begin(); i != domains_.end();) {
        if (i->second->owner == owner) i = domains_.erase(i);
        else ++i;
    }
}
}
