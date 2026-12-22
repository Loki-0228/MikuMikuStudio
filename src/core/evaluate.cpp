#include "evaluate.hpp"
#include "skeleton.hpp"
#include "mikumikustudio/bone_morph_math.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/morph_links.hpp"
#include "mikumikustudio/motion_math.hpp"
#include "mikumikustudio/qdef_skinning.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

namespace mikumikustudio::core {
namespace {

template<class Key, class Sample>
void SampleKeys(const std::vector<Key>& keys, double frame, const Key& zero, Sample sample) {
    const auto upper = std::upper_bound(keys.begin(), keys.end(), frame,
        [](double f, const Key& key) { return f < key.frame; });
    const auto& a = upper == keys.begin() ? zero : upper[-1];
    if (upper == keys.end() || a.frame == frame) sample(a, a, 0.f);
    else sample(a, *upper, float(frame - a.frame) / float(upper->frame - a.frame));
}

template<class Key>
class Tracks {
    std::unordered_map<std::u32string_view, const std::vector<Key>*> index_;
public:
    explicit Tracks(const std::vector<Motion::Track<Key>>& tracks) {
        index_.reserve(tracks.size());
        for (const auto& track : tracks) index_.emplace(track.name, &track.keys);
    }

    template<class Sample>
    void At(const std::u32string& name, double frame, const Key& zero, Sample sample) const {
        const auto found = index_.find(name);
        if (found != index_.end()) SampleKeys(*found->second, frame, zero, sample);
    }
};

constexpr BoneKey rest{0, {}, {0,0,0,1}, {20,20,20,20, 20,20,20,20, 107,107,107,107, 107,107,107,107}, true};

void InterpolateBone(const BoneKey& a, const BoneKey& b, float t, Vec3& translation, Quat& rotation) {
    if (!t) {
        translation = a.translation;
        rotation = a.rotation;
        return;
    }
    const auto ease = [&](int c) {
        const auto& p = b.interpolation;
        return motion_math::CurveTime({p[c], p[c+4], p[c+8], p[c+12]}, t);
    };
    for (int j = 0; j < 3; ++j)
        translation[j] = float(double(ease(j)) * (b.translation[j] - a.translation[j]) +
                               double(a.translation[j]));
    motion_math::SeekSlerp(a.rotation.data(), b.rotation.data(), ease(3), rotation.data());
}

void Animate(const Model& model, const Motion& motion, double frame, std::vector<Local>& locals,
             std::vector<std::uint8_t>& physics) {
    const Tracks<BoneKey> bones(motion.bones);
    const Tracks<Motion::IkKey> ik(motion.ik);
    for (std::size_t i = 0; i < locals.size(); ++i) {
        auto& local = locals[i];
        const auto& name = model.bones[i].name;
        bones.At(name, frame, rest, [&](const BoneKey& a, const BoneKey& b, float t) {
            physics[i] = a.physics;
            InterpolateBone(a, b, t, local.translation, local.rotation);
        });
        if (model.bones[i].flags & 0x20)
            ik.At(name, frame, {0,true}, [&](auto a, auto, float) { local.ik = a.enabled; });
    }
}

// Match the editor's two passes: flip replacement followed by one-level
// group contributions in file order. Bone deltas do not commute.
template<class Apply>
void Morphs(const Model& model, const Motion& motion, double frame, Apply apply) {
    if (motion.morphs.empty()) return;
    const Tracks<MorphKey> tracks(motion.morphs);
    const auto& m = model.morphs;
    std::vector<float> weights(m.size());
    for (std::size_t i = 0; i < m.size(); ++i) {
        tracks.At(m[i].name, frame, {0,0}, [&](const auto& a, const auto& b, float t) {
            weights[i] = a.weight + (b.weight - a.weight) * t;
        });
    }
    pmx21::ResolveFlipWeights(weights.data(), static_cast<int>(m.size()),
        [&](int i) { return pmx21::MorphLinks{m[i].type, static_cast<int>(m[i].links.size())}; },
        [&](int i, int j) {
            struct Link { int morphIndex; float weight; };
            const auto& link = m[i].links[j];
            return Link{static_cast<int>(link.morph), link.weight};
        });
    const auto visit = [&](const Morph& morph, float weight, float factor) {
        if (!std::isfinite(weight * factor)) throw std::invalid_argument("non-finite morph weight");
        if (!weight || !factor) return;
        apply(morph, weight, factor);
    };
    for (std::size_t i = 0; i < m.size(); ++i) {
        if (!weights[i]) continue;
        if (!m[i].type) {
            for (const auto& link : m[i].links)
                visit(m.at(link.morph), weights[i], link.weight);
        } else visit(m[i], weights[i], 1.f);
    }
}

void Deform(const Model& model, Pose& pose) {
    using namespace affine;
    using Type = mdl::PmxWeightType;
    std::vector<BoneAux> aux(pose.skin.size());
    for (std::size_t i = 0; i < pose.skin.size(); ++i) {
        float q[4];
        RowRotation(q, pose.skin[i].data());
        PrecomputeBone(pose.skin[i].data(), q, aux[i]);
    }
    const Matrix zero{};
    const BoneAux unused{};
    for (std::size_t i = 0; i < model.vertices.size(); ++i) {
        const auto& v = model.vertices[i];
        const auto* pos = pose.positions[i].data();
        BoneRef bones[4];
        const int lanes = v.weightType == Type::bdef1 ? 1 :
            (v.weightType == Type::bdef2 || v.weightType == Type::sdef) ? 2 : 4;
        for (int lane = 0; lane < lanes; ++lane) {
            const int bone = v.bone[lane];
            if (bone == -1 && v.weight[lane] == 0 && lanes != 1) bones[lane] = {zero.data(), &unused};
            else if (bone < 0 || std::size_t(bone) >= aux.size()) throw std::invalid_argument("invalid vertex bone");
            else bones[lane] = {pose.skin[bone].data(), &aux[bone]};
        }
        Skinned out;
        switch (v.weightType) {
        case Type::bdef1: SkinBdef1(bones[0], pos, v.normal, out); break;
        case Type::bdef2: SkinBdef2(bones[0], bones[1], v.weight[0], pos, v.normal, out); break;
        case Type::bdef4: SkinBdef4(bones, v.weight, pos, v.normal, out); break;
        case Type::sdef:
            SkinSdef(bones[0], bones[1], v.weight[0], pos, v.normal, v.sdef.center,
                     v.sdef.r0Offset, v.sdef.r1Offset, {RowRotation, DefaultMatrixFromQuaternion}, out);
            break;
        case Type::qdef:
            SkinQdef(pos, v.normal, v.bone, v.weight, static_cast<int>(aux.size()),
                     [&](int b) { return pose.skin[b].data(); }, aux.data(), out.position, out.normal);
            break;
        default: throw std::invalid_argument("invalid vertex weight type");
        }
        for (int c = 0; c < 3; ++c) {
            if (!std::isfinite(out.position[c]) || !std::isfinite(out.normal[c]))
                throw std::invalid_argument("non-finite skinned vertex");
            pose.positions[i][c] = out.position[c];
            pose.normals[i][c] = out.normal[c];
        }
    }
}
} // namespace

BoneKey SampleBoneTrack(const std::vector<BoneKey>& keys, std::uint32_t frame) {
    BoneKey sample = rest;
    sample.frame = frame;
    SampleKeys(keys, frame, rest, [&](const BoneKey& a, const BoneKey& b, float t) {
        sample.physics = a.physics;
        sample.interpolation = b.interpolation;
        InterpolateBone(a, b, t, sample.translation, sample.rotation);
    });
    return sample;
}

bool EvaluateBones(const Model& model, const Motion& motion, double frame, const std::vector<Matrix>& overrides,
                   const std::vector<std::uint8_t>& mask, std::vector<Matrix>& skin,
                   std::vector<std::uint8_t>& physics, std::string& error,
                   std::vector<WeightedImpulseMorph>* impulses) try {
    if (!std::isfinite(frame) || frame < frame_limits::minimum || frame > frame_limits::maximum)
        throw std::invalid_argument("invalid author frame");
    if (mask.size() != overrides.size() || (!mask.empty() && mask.size() != model.bones.size()))
        throw std::invalid_argument("mismatched physics override count");
    frame = std::max(0.0, frame);
    std::vector<Local> locals(model.bones.size());
    physics.assign(locals.size(), 1);
    Animate(model, motion, frame, locals, physics);
    if (impulses) impulses->clear();
    Morphs(model, motion, frame, [&](const Morph& morph, float weight, float factor) {
        if (impulses && morph.type == 10 && weight * factor != 0)
            impulses->push_back({&morph, weight * factor});
        if (morph.type != 2) return;
        for (const auto& entry : morph.bones) {
            auto& local = locals.at(entry.bone);
            bone_morph_math::Accumulate(local.rotation.data(), local.translation.data(),
                                        entry.rotation.data(), entry.delta.data(), weight * factor);
        }
    });
    SolveSkeleton(model, locals, overrides, mask, physics, skin);
    error.clear();
    return true;
} catch (const std::exception& e) { error = e.what(); return false; }

bool Skin(const Model& model, const Motion& motion, double frame, Pose& pose, std::string& error,
          VertexSkinner* skinner) try {
    pose.positions.resize(model.vertices.size());
    pose.normals.resize(model.vertices.size());
    for (std::size_t i = 0; i < model.vertices.size(); ++i)
        std::copy_n(model.vertices[i].position, 3, pose.positions[i].begin());
    Morphs(model, motion, std::max(0.0, frame), [&](const Morph& morph, float weight, float factor) {
        if (morph.type != 1) return;
        for (const auto& entry : morph.vertices) {
            auto& position = pose.positions.at(entry.vertex);
            for (int c = 0; c < 3; ++c) position[c] += entry.delta[c] * weight * factor;
        }
    });
    if (skinner) {
        skinner->Deform(model, pose.skin, pose.positions, pose.normals);
        if (pose.positions.size() != model.vertices.size() || pose.normals.size() != model.vertices.size())
            throw std::runtime_error("unexpected skinning output count");
    } else Deform(model, pose);
    error.clear();
    return true;
} catch (const std::exception& e) { error = e.what(); return false; }

bool Evaluate(const Model& model, const Motion& motion, double frame, Pose& output, std::string& error,
              VertexSkinner* skinner) {
    Pose pose;
    std::vector<std::uint8_t> enabled;
    if (!EvaluateBones(model, motion, frame, {}, {}, pose.skin, enabled, error) ||
        !Skin(model, motion, frame, pose, error, skinner)) return false;
    output = std::move(pose);
    return true;
}

} // namespace mikumikustudio::core
