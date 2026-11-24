#include "mikumikustudio/kinematic_bake.hpp"
#if !MMD_ORIGINAL_PROFILE
#include "kinematic_bake_probe.hpp"
#include "mikumikustudio/bone_scene_evaluation.hpp"
#include "mikumikustudio/bone_transform_context.hpp"
#include "mikumikustudio/mmd_app.hpp"
#include "mikumikustudio/model.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace mikumikustudio::kinematic_bake {
namespace {
using Position = std::array<float, 3>;
using Rotation = std::array<float, 4>;
using Matrix = bone_scale::Transform;
constexpr Rotation identity{0, 0, 0, 1};

Position Joint(const float* rest, const float* matrix) {
    Position p{};
    for (int i = 0; i < 3; ++i)
        p[i] = float(double(rest[0]) * matrix[i] + double(rest[1]) * matrix[4+i] +
                     double(rest[2]) * matrix[8+i] + matrix[12+i]);
    return p;
}

bool Close(float a, float b, float epsilon) {
    return std::abs(a - b) <= epsilon + 8 * std::numeric_limits<float>::epsilon() *
            (std::max)(std::abs(a), std::abs(b));
}

bool ClosePosition(const Position& a, const Position& b, float epsilon) {
    for (int i = 0; i < 3; ++i) if (!Close(a[i], b[i], epsilon)) return false;
    return true;
}

struct Observed {
    BoneMotionSample authored;
    Rotation morph = identity;
    Matrix parent{}, local{}, world{};
    Position joint{}, localJoint{};
};

bool SamePose(const Observed& a, const Observed& b) {
    if (!ClosePosition(a.joint, b.joint, 0.0005f)) return false;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 3; ++col)
            if (!Close(a.world[4*row+col], b.world[4*row+col], 0.0002f)) return false;
    return true;
}

Rotation Unit(Rotation q) {
    double length = 0;
    for (float x : q) length += double(x)*x;
    if (!std::isfinite(length) || length < 1.e-12) throw std::domain_error("invalid bake rotation");
    for (float& x : q) x = float(x/std::sqrt(length));
    return q;
}

Rotation Inverse(const Rotation& q) { return {-q[0], -q[1], -q[2], q[3]}; }
Rotation Product(const BoneTransformContext& math, const Rotation& a, const Rotation& b) {
    Rotation result;
    math.MultiplyQuaternion(result.data(), a.data(), b.data());
    return Unit(result);
}

Rotation LocalRotation(const BoneTransformContext& math, const Matrix& matrix) {
    Rotation result;
    math.QuaternionFromMatrix(result.data(), matrix.data());
    return Unit(result);
}

struct Chain {
    int controller, effector;
};
}

struct Sampler::Impl {
    Direction direction{};
    std::unique_ptr<BoneSceneSource> scene;
    std::shared_ptr<const BoneTransformContext> math;
    unsigned modelIndex = 0;
    std::vector<int> chains, bones, watched, check;
    std::vector<int> observedIndex;
    std::vector<Chain> endpoints;

    std::vector<Observed> Evaluate(const EvaluationTime& time, int enable,
                                   const std::vector<BoneMotionSample>& keys) const {
        std::vector<Observed> result(watched.size());
        detail::KinematicBakeProbe probe{};
        probe.modelIndex = modelIndex;
        probe.prepare = [&](mdl::ModelRecord& m) {
            if (enable >= 0)
                for (int chain : chains) m.ikChains[chain].enabled = static_cast<unsigned char>(enable);
            for (std::size_t i = 0; i < keys.size(); ++i) {
                auto& bone = m.boneTable[bones[i]];
                std::copy(keys[i].position.begin(), keys[i].position.end(), bone.trans);
                std::copy(keys[i].rotation.begin(), keys[i].rotation.end(), bone.rotQuat);
            }
        };
        probe.read = [&](const mdl::ModelRecord& m, const bone_scale::Values& scales) {
            for (std::size_t i = 0; i < watched.size(); ++i) {
                const int index = watched[i];
                const auto& b = m.boneTable[index];
                auto& pose = result[i];
                std::copy_n(b.trans, 3, pose.authored.position.begin());
                std::copy_n(b.rotQuat, 4, pose.authored.rotation.begin());
                pose.authored.physicsDisabled = b.physicsDisabled != 0;
                if (auto scale = scales.find(index); scale != scales.end()) pose.authored.scale = scale->second;
                std::copy_n(b.matWorld, 16, pose.parent.begin());
                std::copy_n(b.matLocal, 16, pose.local.begin());
                std::copy_n(b.matInit, 16, pose.world.begin());
                pose.joint = Joint(b.position, b.matInit);
                pose.localJoint = Joint(b.position, b.matLocal);
            }
            for (int i = 0; i < m.boneMorphCount; ++i) {
                const auto& offset = m.boneMorphTable[i];
                if (offset.boneIndex < 0 || unsigned(offset.boneIndex) >= m.boneCount) continue;
                const int index = observedIndex[offset.boneIndex];
                if (index < 0) continue;
                Rotation rotation;
                std::copy_n(offset.rotation, 4, rotation.begin());
                result[index].morph = Product(*math, result[index].morph, rotation);
            }
        };
        scene->EvaluateKinematicAt(time, *math, probe);
        return result;
    }

    bool SameChainPose(const std::vector<Observed>& reference, const std::vector<Observed>& candidate) const {
        return std::all_of(check.begin(), check.end(), [&](int i) {
            return SamePose(reference[observedIndex[i]], candidate[observedIndex[i]]);
        });
    }

    bool PlaceControllers(const EvaluationTime& time, const std::vector<Observed>& source,
                          std::vector<BoneMotionSample>& keys) const {
        auto current = source;
        // Correct simultaneous goals in the actual parent bases. A moved foot
        // controller can itself parent a toe controller, so re-evaluate after
        // each correction until the complete hierarchy is aligned.
        for (std::size_t pass = 0; pass <= endpoints.size(); ++pass) {
            bool aligned = true;
            for (const auto& chain : endpoints) {
                const auto& control = current[observedIndex[chain.controller]];
                const auto& end = source[observedIndex[chain.effector]].joint;
                if (ClosePosition(end, control.joint, 0.00001f)) continue;
                aligned = false;
                Matrix inverse;
                if (!math->InvertMatrix(inverse.data(), control.parent.data())) return false;
                const auto i = std::lower_bound(bones.begin(), bones.end(), chain.controller) - bones.begin();
                for (int col = 0; col < 3; ++col) {
                    double delta = 0;
                    for (int row = 0; row < 3; ++row)
                        delta += double(end[row] - control.joint[row]) * inverse[4*row+col];
                    keys[i].position[col] += float(delta);
                }
            }
            if (aligned) return SameChainPose(source, Evaluate(time, 1, keys));
            current = Evaluate(time, 0, keys);
        }
        return false;
    }

    bool PlaceLinks(const EvaluationTime& time, const std::vector<Observed>& source,
                    std::vector<BoneMotionSample>& keys) const {
        // Resolve local key values against the no-IK pose, including native
        // rotation grants and the bone morph that will also run on playback.
        // Further passes accommodate a grant that reads another converted link.
        for (std::size_t pass = 0; pass <= bones.size(); ++pass) {
            auto current = Evaluate(time, 0, keys);
            if (SameChainPose(source, current)) return true;
            for (std::size_t i = 0; i < bones.size(); ++i) {
                const auto index = observedIndex[bones[i]];
                const auto& wanted = source[index];
                const auto& now = current[index];
                auto& key = keys[i];
                for (int axis = 0; axis < 3; ++axis)
                    key.position[axis] += wanted.localJoint[axis] - now.localJoint[axis];
                // Native row rotations are grant * key * morph. Cancel the
                // current final rotation between key*morph and the desired one.
                auto q = Product(*math, key.rotation, now.morph);
                q = Product(*math, q, Inverse(LocalRotation(*math, now.local)));
                q = Product(*math, q, LocalRotation(*math, wanted.local));
                key.rotation = Product(*math, q, Inverse(now.morph));
            }
        }
        return false;
    }
};

Sampler::Sampler(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Sampler::~Sampler() = default;
const std::vector<int>& Sampler::Chains() const noexcept { return impl_->chains; }
const std::vector<int>& Sampler::Bones() const noexcept { return impl_->bones; }

Error Sampler::Create(MMDApp& app, Direction direction, const std::vector<int>& selectedBones,
                      std::unique_ptr<Sampler>& out) {
    try {
        const auto* raw = app.SelectedModel();
        if (!raw) return Error::InvalidRig;
        const auto& model = *mdl::Mdl(raw);
        if (model.ikChainCount && !model.ikChains) return Error::InvalidRig;
        const std::set<int> selected(selectedBones.begin(), selectedBones.end());
        if (!selected.empty() && (*selected.begin() < 0 || unsigned(*selected.rbegin()) >= model.boneCount))
            return Error::InvalidRig;
        auto impl = std::make_unique<Impl>();
        impl->direction = direction;
        std::set<int> controllers, links, check, watched;
        for (unsigned i = 0; i < model.ikChainCount; ++i) {
            const auto& chain = model.ikChains[i];
            if (!chain.linkCount) continue;
            if (!chain.links || unsigned(chain.boneIndex) >= model.boneCount ||
                unsigned(chain.targetBone) >= model.boneCount) return Error::InvalidRig;
            bool use = selected.count(chain.boneIndex) || selected.count(chain.targetBone);
            for (unsigned j = 0; j < chain.linkCount; ++j) {
                if (chain.links[j] >= model.boneCount) return Error::InvalidRig;
                use |= selected.count(chain.links[j]) != 0;
            }
            if (!use) continue;
            if (!controllers.insert(chain.boneIndex).second && direction == Direction::FkToIk)
                return Error::Unrepresentable;
            links.insert(chain.links, chain.links + chain.linkCount);
            check.insert(chain.targetBone);
            impl->chains.push_back(int(i));
            impl->endpoints.push_back({chain.boneIndex, chain.targetBone});
        }
        if (impl->chains.empty()) return Error::NoChains;
        check.insert(links.begin(), links.end());
        watched = check;
        watched.insert(controllers.begin(), controllers.end());
        const auto& targets = direction == Direction::FkToIk ? controllers : links;
        impl->bones.assign(targets.begin(), targets.end());
        impl->check.assign(check.begin(), check.end());
        impl->watched.assign(watched.begin(), watched.end());
        impl->observedIndex.assign(model.boneCount, -1);
        for (std::size_t i = 0; i < impl->watched.size(); ++i) impl->observedIndex[impl->watched[i]] = int(i);
        std::vector<BoneSceneModelInput> inputs;
        for (unsigned i = 0; i < kModelSlotCount; ++i) if (auto* m = app.ModelSlot(i)) {
            if (m == raw) impl->modelIndex = unsigned(inputs.size());
            // These private capture-local identities live only until the bake
            // ends; no public object references or physics seeds are exported.
            inputs.push_back({i, {i+1u, 0, 1}, m, &app});
        }
        impl->math = BoneTransformContext::Create();
        if (!impl->math) return Error::InvalidRig;
        impl->scene = BoneSceneSource::Capture(inputs.data(), unsigned(inputs.size()));
        out.reset(new Sampler(std::move(impl)));
        return Error::None;
    } catch (const std::bad_alloc&) { throw; }
    catch (const std::exception&) { return Error::InvalidRig; }
}

Error Sampler::Sample(int frame, std::vector<BoneMotionSample>& out) const {
    try {
        EvaluationTime time;
        if (!EvaluationTime::FromFrame(frame, time)) return Error::InvalidRig;
        const bool toIk = impl_->direction == Direction::FkToIk;
        const auto source = impl_->Evaluate(time, toIk ? 0 : -1, {});
        std::vector<BoneMotionSample> keys;
        keys.reserve(Bones().size());
        for (int bone : Bones()) keys.push_back(source[impl_->observedIndex[bone]].authored);
        const bool matched = toIk ? impl_->PlaceControllers(time, source, keys) :
                                    impl_->PlaceLinks(time, source, keys);
        if (!matched) return Error::Unrepresentable;
        out.swap(keys);
        return Error::None;
    } catch (const std::bad_alloc&) { throw; }
    catch (const std::exception&) { return Error::InvalidRig; }
}
}
#endif
