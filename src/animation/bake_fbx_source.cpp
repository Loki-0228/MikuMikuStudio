#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "bake_fbx_source.hpp"
#include "mikumikustudio/animation_curve_comparison.hpp"
#include "mikumikustudio/bone_curve.hpp"
#include "mikumikustudio/bone_key_pool.hpp"
#include "mikumikustudio/frame_limits.hpp"
#include "mikumikustudio/key_pool.hpp"
#include "mikumikustudio/model.hpp"
#include "mikumikustudio/morph_curve.hpp"
#include "ufbx.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace mikumikustudio::model_motion_bake {
namespace {
namespace ac = animation_curve;
using Angles = std::array<double, 3>;
using Channels = bone_curve::Tracks;

// Keep the boundary segment's original endpoints. The writer splits the
// segment in time/value space when the export starts or ends between them.
std::vector<unsigned> NativeSlots(const mdl::ModelRecord& model, int bone, int first, int last) {
    const auto capacity = mdl::BoneKeyCapacity(model);
    std::vector<unsigned> slots;
    unsigned slot = unsigned(bone), previous = 0;
    for (std::size_t hop = 0; hop < capacity && slot < capacity; ++hop) {
        const auto& key = model.boneKeys[slot];
        if (key.frame > unsigned(frame_limits::maximum) || key.previous >= capacity || key.next >= capacity ||
            (hop == 0 && key.frame != 0) ||
            (hop && (slot < model.boneCount || key.previous != previous ||
                     key.frame <= model.boneKeys[previous].frame))) break;
        double norm = 0.;
        for (const auto v : key.rotation) norm += double(v) * v;
        if (!(norm > 1e-20 && norm < 1e20) ||
            !std::all_of(std::begin(key.position), std::end(key.position), [](float v) { return std::isfinite(v); }) ||
            !std::all_of(key.interpolation, key.interpolation + 16, [](auto v) { return v <= 127; }))
            throw std::invalid_argument("invalid FBX source bone key");
        if (int(key.frame) <= first) slots.clear();
        slots.push_back(slot);
        if (!key.next || int(key.frame) >= last) return slots;
        previous = slot;
        slot = key.next;
    }
    throw std::invalid_argument("invalid FBX source bone key chain");
}

bool PositiveDiagonal(const bone_scale::Matrix& scale) {
    if (bone_scale::Identity(scale)) return true;
    if (!bone_scale::Valid(scale)) return false;
    for (unsigned row = 0; row < 3; ++row)
        for (unsigned col = 0; col < 3; ++col)
            if (row == col ? !(scale.v[4 * row] > 0) : scale.v[3 * row + col] != 0) return false;
    return true;
}

bool SameShape(const ac::Track& a, const ac::Track& b) {
    if (a.discrete != b.discrete || a.keys.size() != b.keys.size()) return false;
    for (std::size_t i = 0; i < a.keys.size(); ++i) {
        const auto& x = a.keys[i];
        const auto& y = b.keys[i];
        if (x.frame != y.frame || x.value != y.value || x.interpolation != y.interpolation ||
            x.inWeight != y.inWeight || x.outWeight != y.outWeight ||
            x.inSlope != y.inSlope || x.outSlope != y.outSlope) return false;
    }
    return true;
}

bool UniformParentScales(const unsigned char* raw, int parent, int first, int last) {
    const auto& model = *mdl::Mdl(raw);
    for (unsigned depth = 0; parent >= 0; ++depth) {
        if (unsigned(parent) >= model.boneCount || depth >= model.boneCount)
            throw std::invalid_argument("invalid FBX source bone hierarchy");
        Channels author;
        const bool authored = bone_curve::ReadDetached(raw, parent, author);
        if (authored && (!SameShape(author[6], author[7]) || !SameShape(author[7], author[8]))) return false;
        for (const unsigned slot : NativeSlots(model, parent, first, last)) {
            const auto scale = bone_scale::Key(raw, slot);
            if (!PositiveDiagonal(scale) || (!authored && (scale.v[0] != scale.v[4] || scale.v[4] != scale.v[8]))) return false;
        }
        parent = model.boneTable[parent].parent;
    }
    return true;
}

// The scene evaluator reconstructs this table from the keyed selector pairs,
// including a separate whole-model attachment at slot zero. A bone selector
// changing even between sentinel pairs changes its key interpolation window.
bool ParentDriven(const mdl::ModelRecord& model, int bone, int first, int last) {
    const auto& record = model.boneTable[bone];
    const int own = record.slotIndex;
    const bool root = record.parent == -1;
    const auto* mapping = static_cast<const mdl::BoneOrderEntry*>(model.boneOrderTable);
    if (mapping[0].boneIndex != -1 || own < -1 ||
        (own >= 0 && (unsigned(own) >= model.boneOrderCount || mapping[own].boneIndex != bone)))
        throw std::invalid_argument("invalid FBX source parent selector");
    if (!root && own < 0) return false;
    const auto capacity = mdl::KeyPoolCapacity(model.displayKeys);
    unsigned slot = 0, previous = 0;
    for (std::size_t i = 0; i < capacity && slot < capacity; ++i) {
        const auto& key = model.displayKeys[slot];
        if (key.frame > unsigned(frame_limits::maximum) || (!i && key.frame) || key.next >= capacity || key.previous >= capacity ||
            (i && (key.previous != previous || key.frame <= model.displayKeys[previous].frame)) ||
            !key.selectorStates || (model.ikChainCount && !key.ikStates))
            break;
        const auto* pairs = key.selectorStates;
        const bool overlaps = key.frame <= unsigned(last) &&
            (!key.next || model.displayKeys[key.next].frame > unsigned(first));
        if ((root && overlaps && pairs[0].modelIndex >= 0) ||
            (own >= 0 && (pairs[own].modelIndex != -1 ||
                         pairs[own].boneIndex != model.displayKeys[0].selectorStates[own].boneIndex)))
            return true;
        if (!key.next) return false;
        previous = slot;
        slot = key.next;
    }
    throw std::invalid_argument("invalid FBX source display key chain");
}

bool DerivedLocal(const mdl::ModelRecord& model, int bone, int first, int last) {
    const auto& b = model.boneTable[bone];
    if (b.hasFlag || b.hasRigidBody || b.layer < 0 || b.layer > model.maxBoneLayer ||
        b.type == mdl::BoneType::UnderIk || b.type == mdl::BoneType::RotateGrant ||
        b.type == mdl::BoneType::CoRotate || b.type == mdl::BoneType::InertTip ||
        b.flags & mdl::kBoneFlagInheritMask) return true;
    if (b.parent >= 0) {
        const auto& parent = model.boneTable[b.parent];
        const bool after = (b.flags & mdl::kBoneFlagAfterPhysics) != 0;
        const bool parentAfter = (parent.flags & mdl::kBoneFlagAfterPhysics) != 0;
        if (parentAfter > after || (parentAfter == after &&
            (parent.layer > b.layer || (parent.layer == b.layer && b.parent > bone)))) return true;
    }
    for (unsigned chain = 0; chain < model.ikChainCount; ++chain) {
        const auto& ik = model.ikChains[chain];
        if (ik.linkCount && !ik.links) throw std::invalid_argument("missing FBX source IK links");
        for (unsigned i = 0; i < ik.linkCount; ++i)
            if (ik.links[i] == bone) return true;
    }
    return ParentDriven(model, bone, first, last);
}

ac::Key LinearKey(int frame, double value) {
    ac::Key key;
    key.frame = frame;
    key.value = value;
    key.interpolation = ac::Interpolation::Linear;
    key.tangent = ac::Tangent::Free;
    return key;
}

bool AppendNative(ac::Track& track, int frame, double value, const bone_scale::Curve& timing) {
    if (std::any_of(timing.begin(), timing.end(), [](auto control) { return control > 127; }))
        throw std::invalid_argument("invalid FBX source timing controls");
    auto end = LinearKey(frame, value);
    if (!track.keys.empty() && !bone_scale::Linear(timing) && track.keys.back().value != value) {
        auto& start = track.keys.back();
        // Slopes are value/frame, weights are fractions of the segment's time.
        // FBX stores independent handle lengths. Crossed handles still give
        // an increasing time cubic. A vertical tangent needs an infinite
        // slope; the fully reversed pair has a stationary time at its midpoint.
        if ((!timing[0] && timing[1]) || (timing[2] == 127 && timing[3] != 127) ||
            (timing[0] == 127 && !timing[2])) return false;
        const double secant = (value - start.value) / (frame - start.frame);
        start.outWeight = timing[0] / 127.;
        start.outSlope = timing[0] ? secant * timing[1] / timing[0] : 0.;
        end.inWeight = (127 - timing[2]) / 127.;
        end.inSlope = timing[2] < 127 ? secant * (127 - timing[3]) / (127 - timing[2]) : 0.;
        end.interpolation = ac::Interpolation::Bezier;
    }
    track.keys.push_back(end);
    return true;
}

bone_scale::Curve Controls(const mdl::BoneKey& key, unsigned lane) {
    return {key.interpolation[lane], key.interpolation[lane+4], key.interpolation[lane+8], key.interpolation[lane+12]};
}

struct RotationBuilder {
    bool valid = true;
    Angles previous{};
    ufbx_quat previousQuat{};
    std::array<ac::Track, 3> tracks;
    void Append(int frame, const float* q, const bone_scale::Curve& timing) {
        if (!valid) return;
        const ufbx_quat rotation{q[0], q[1], q[2], q[3]};
        auto angles = bone_curve::EulerNear(q, previous);
        if (!tracks[0].keys.empty()) {
            unsigned moving = 0;
            for (unsigned i = 0; i < 3; ++i)
                moving += std::abs(angles[i] - previous[i]) > 1e-5;
            // A single Euler component varying between poses describes a
            // great-circle arc. Verify its direction at the half turn too.
            ufbx_vec3 mid{};
            for (unsigned i = 0; i < 3; ++i) mid.v[i] = .5 * (angles[i] + previous[i]);
            const auto eulerMid = ufbx_euler_to_quat(mid, UFBX_ROTATION_ORDER_ZXY);
            const auto quatMid = ufbx_quat_slerp(previousQuat, rotation, .5);
            if (moving > 1 || std::abs(ufbx_quat_dot(eulerMid, quatMid)) < 1. - 1e-7) {
                valid = false;
                return;
            }
        }
        for (unsigned i = 0; i < 3; ++i) {
            if (!AppendNative(tracks[i], frame, angles[i], timing)) valid = false;
        }
        previous = angles;
        previousQuat = rotation;
    }
};

void InstallRotations(Channels& channels, RotationBuilder& rotations) {
    for (unsigned i = 0; i < 3; ++i)
        channels[3 + i] = rotations.valid ? std::move(rotations.tracks[i]) : ac::Track{};
}

void ReadNative(const unsigned char* raw, const std::vector<unsigned>& slots, Channels& channels) {
    const auto& model = *mdl::Mdl(raw);
    RotationBuilder rotations;
    std::array<bool, 9> available;
    available.fill(true);
    for (const unsigned slot : slots) {
        const auto& key = model.boneKeys[slot];
        const auto scale = bone_scale::Key(raw, slot);
        const auto timing = bone_scale::KeyCurve(raw, slot);
        for (unsigned axis = 0; axis < 3; ++axis) {
            if (available[axis]) available[axis] = AppendNative(channels[axis], key.frame, key.position[axis], Controls(key, axis));
            if (available[6 + axis]) available[6 + axis] = AppendNative(channels[6 + axis], key.frame, scale.v[4 * axis], timing);
        }
        rotations.Append(key.frame, key.rotation, Controls(key, 3));
    }
    for (unsigned lane = 0; lane < available.size(); ++lane)
        if (!available[lane]) channels[lane].keys.clear();
    InstallRotations(channels, rotations);
}

void ReadQuaternionAuthor(Channels& author, int first, int last) {
    std::vector<int> times;
    for (unsigned lane = 3; lane < 6; ++lane)
        for (const auto& key : author[lane].keys) times.push_back(key.frame);
    std::sort(times.begin(), times.end());
    times.erase(std::unique(times.begin(), times.end()), times.end());
    auto begin = std::upper_bound(times.begin(), times.end(), first);
    if (begin != times.begin()) --begin;
    RotationBuilder rotations;
    for (auto it = begin; it != times.end(); ++it) {
        float q[4];
        bone_curve::SampleQuaternion(author, *it, q);
        rotations.Append(*it, q, bone_scale::LinearCurve());
        if (*it >= last) break;
    }
    InstallRotations(author, rotations);
}

struct WeightRange {
    float low, high;
    bool Active() const { return low != 0 || high != 0; }
    void Include(float w) {
        low = std::min(low, w);
        high = std::max(high, w);
    }
    WeightRange Scaled(float factor) const {
        const float a = low * factor, b = high * factor;
        return {std::min(a, b), std::max(a, b)};
    }
};

WeightRange MorphWeightRange(const ac::Track& track, int first, int last) {
    const float start = float(ac::Evaluate(track, first).value);
    WeightRange result{start, start};
    if (first == last) return result;
    result.Include(float(ac::Evaluate(track, last).value));
    for (std::size_t i = 0; i < track.keys.size(); ++i) {
        const auto& a = track.keys[i];
        if (a.frame >= first && a.frame <= last) result.Include(float(a.value));
        if (i + 1 == track.keys.size() || a.frame >= last) break;
        const auto& b = track.keys[i + 1];
        if (b.frame <= first || b.interpolation != ac::Interpolation::Bezier || track.discrete) continue;
        // The convex hull covers subframe excursions even when both endpoints
        // are zero. On partially intersected curves this bound is conservative.
        const auto span = double(b.frame) - a.frame;
        result.Include(float(a.value + a.outSlope * a.outWeight * span));
        result.Include(float(b.value - b.inSlope * b.inWeight * span));
        result.Include(float(a.value));
        result.Include(float(b.value));
    }
    return result;
}

void ResolveFlipRange(const mdl::MorphRecord& morph, WeightRange drive, std::vector<WeightRange>& weights) {
    const int count = morph.groupCount;
    if (!count || drive.high <= 0) return;
    // Same selection bins and replacement (as opposed to additive) semantics
    // as pmx21::ResolveFlipWeights. A range crossing bins must retain both
    // the assigned and unassigned possibilities for each affected target.
    const auto bin = [count](float w) {
        if (w <= 0) return -1;
        if (w >= 1) return count - 1;
        return int((double(count) + 1) * w) - 1;
    };
    const int from = bin(drive.low), to = bin(drive.high);
    for (int i = std::max(0, from); i <= to; ++i) {
        const auto& entry = morph.groupEntries[i];
        if (entry.morphIndex < 0) continue;
        auto& target = weights[entry.morphIndex];
        if (from == to) target = {entry.weight, entry.weight};
        else target.Include(entry.weight);
    }
}
}

std::vector<bool> ReadFbxMorphInfluences(const unsigned char* raw, int first, int last) {
    if (!raw || first < 0 || last < first || last > frame_limits::maximum)
        throw std::invalid_argument("invalid FBX morph range");
    const auto& model = *mdl::Mdl(raw);
    std::vector<bool> bones(model.boneCount);
    if (model.physicsMode != 2 || !model.morphCount) return bones;
    if (!model.morphs) throw std::invalid_argument("missing FBX source morphs");
    bool hasBoneMorph = false;
    std::vector<int> drivers;
    for (unsigned i = 0; i < model.morphCount; ++i) {
        const auto& m = model.morphs[i];
        if (m.type == 2) {
            if (m.boneCount < 0 || (m.boneCount && !m.boneEntries))
                throw std::invalid_argument("invalid FBX source bone morph entries");
            if (!m.boneCount) continue;
            hasBoneMorph = true;
        } else if (m.type == 0 || m.type == 9) {
            if (m.groupCount < 0 || (m.groupCount && !m.groupEntries))
                throw std::invalid_argument("invalid FBX source morph group");
            for (int j = 0; j < m.groupCount; ++j) {
                const auto& entry = m.groupEntries[j];
                if (entry.morphIndex < -1 || (entry.morphIndex >= 0 && unsigned(entry.morphIndex) >= model.morphCount) ||
                    !std::isfinite(entry.weight)) throw std::invalid_argument("invalid FBX source morph link");
            }
        } else continue;
        drivers.push_back(int(i));
    }
    if (!hasBoneMorph) return bones;
    std::vector<morph_curve::CopyAuthoring> authored;
    std::string error;
    if (!morph_curve::CaptureCopyAuthoring(raw, drivers, authored, error)) throw std::runtime_error(error);
    std::vector<WeightRange> weights(model.morphCount);
    auto author = authored.begin();
    for (int i : drivers) {
        if (author != authored.end() && author->morph == i) {
            weights[i] = MorphWeightRange(author->track, first, last);
            ++author;
        } else {
            ac::Track native;
            if (!morph_curve::ReadNative(raw, i, native, error)) throw std::runtime_error(error);
            weights[i] = MorphWeightRange(native, first, last);
        }
    }
    // PMX resolves flip overrides in model order, including groups driving a
    // flip. Ordinary group contributions to a bone morph are one level deep.
    for (int i : drivers) {
        const auto& m = model.morphs[i];
        const auto drive = weights[i];
        if (m.type == 9) ResolveFlipRange(m, drive, weights);
        if (m.type != 0 || !drive.Active()) continue;
        for (int j = 0; j < m.groupCount; ++j) {
            const auto& entry = m.groupEntries[j];
            if (entry.morphIndex >= 0 && model.morphs[entry.morphIndex].type == 9)
                ResolveFlipRange(model.morphs[entry.morphIndex], drive.Scaled(entry.weight), weights);
        }
    }
    std::vector<bool> active(model.morphCount);
    for (int i : drivers) {
        const auto& m = model.morphs[i];
        if (!weights[i].Active()) continue;
        if (m.type == 2) active[i] = true;
        if (m.type != 0) continue;
        for (int j = 0; j < m.groupCount; ++j) {
            const auto& entry = m.groupEntries[j];
            if (entry.morphIndex >= 0 && entry.weight != 0) active[entry.morphIndex] = true;
        }
    }
    for (int i : drivers) {
        const auto& m = model.morphs[i];
        if (m.type != 2 || !active[i]) continue;
        for (int j = 0; j < m.boneCount; ++j) {
            const auto& e = m.boneEntries[j];
            if (e.boneIndex < 0) continue;
            if (unsigned(e.boneIndex) >= model.boneCount) throw std::invalid_argument("invalid FBX morph target bone");
            if (e.translation[0] || e.translation[1] || e.translation[2] ||
                (std::abs(e.rotation[3]) != 1.f && (e.rotation[0] || e.rotation[1] || e.rotation[2])))
                bones[e.boneIndex] = true;
        }
    }
    return bones;
}

FbxBoneCurves ReadFbxSourceCurves(const unsigned char* raw, int bone, int first, int last, bool morphDriven) {
    FbxBoneCurves out;
    out.bone = bone;
    if (!raw || first < 0 || last < first || last > frame_limits::maximum)
        throw std::invalid_argument("invalid FBX source range");
    const auto& model = *mdl::Mdl(raw);
    if (bone < 0 || unsigned(bone) >= model.boneCount || !model.boneTable || !model.boneKeys ||
        model.boneCount > mdl::BoneKeyCapacity(model) ||
        !model.boneOrderCount || !model.boneOrderTable || !model.displayKeys ||
        (model.ikChainCount && !model.ikChains) || (model.morphCount && !model.morphs))
        throw std::invalid_argument("invalid FBX source model tables");
    const auto& record = model.boneTable[bone];
    if (record.parent < -1 || (record.parent >= 0 && unsigned(record.parent) >= model.boneCount))
        throw std::invalid_argument("invalid FBX source parent");
    if (morphDriven || DerivedLocal(model, bone, first, last)) return out;
    // A parent can change after the ordinary child's world pass (IK, grants
    // or physics). Recover the child's local transform from both evaluated
    // worlds so FBX does not apply that later parent change a second time.
    for (int parent = record.parent, depth = 0; parent >= 0; ++depth) {
        if (unsigned(parent) >= model.boneCount || unsigned(depth) >= model.boneCount)
            throw std::invalid_argument("invalid FBX source ancestor");
        if (DerivedLocal(model, parent, first, last)) return out;
        parent = model.boneTable[parent].parent;
    }
    const auto slots = NativeSlots(model, bone, first, last);
    for (const unsigned slot : slots)
        if (!PositiveDiagonal(bone_scale::Key(raw, slot))) return out;

    auto& channels = out.channels;
    bool quaternion = false;
    if (bone_curve::ReadDetached(raw, bone, channels, &quaternion)) {
        if (quaternion) ReadQuaternionAuthor(channels, first, last);
    } else {
        // D3DX accepts a non-unit key quaternion and can produce a nonrigid
        // matrix from it. An Euler curve would silently normalize the key.
        for (const auto slot : slots) {
            double squared = 0.;
            for (const auto v : model.boneKeys[slot].rotation) squared += double(v) * v;
            if (std::abs(squared - 1.) > 1e-6) return out;
        }
        ReadNative(raw, slots, channels);
    }
    bool rotated = false;
    for (unsigned i = 3; i < 6; ++i) {
        double value = 0;
        if (!curve_comparison::IsConstantOverRange(channels[i], first, last, value) ||
            std::remainder(value, 360.) != 0) rotated = true;
    }
    // MMS applies the cumulative parent scale before the child's rotation.
    // An ordinary FBX child inherits it after rotation; a sheared relative
    // matrix then needs the writer's evaluated two-node factorization.
    if (rotated && !UniformParentScales(raw, record.parent, first, last)) {
        out.channels = {};
        return out;
    }
    out.rotationZXY = !channels[3].keys.empty();
    for (unsigned axis = 0; axis < 3; ++axis) {
        const double rest = double(record.position[axis]) -
            (record.parent >= 0 ? double(model.boneTable[record.parent].position[axis]) : 0.);
        for (auto& key : channels[axis].keys) key.value += rest;
    }
    return out;
}
}
