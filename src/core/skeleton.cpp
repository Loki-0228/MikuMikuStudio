#include "skeleton.hpp"
#include "mikumikustudio/affine_skinning.hpp"
#include "mikumikustudio/bone_morph_math.hpp"
#include "mikumikustudio/motion_math.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace mikumikustudio::core {
void RowRotation(float out[4], const float matrix[16]) {
    const float linear[9] = {matrix[0],matrix[1],matrix[2], matrix[4],matrix[5],matrix[6],
                             matrix[8],matrix[9],matrix[10]};
    affine::QuaternionFromRotationMatrix(linear, out);
}

namespace {
constexpr Quat identity{0,0,0,1};
constexpr Matrix unit{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};

Quat Product(const Quat& a, const Quat& b) {
    Quat q;
    bone_morph_math::QuatMul(q.data(), a.data(), b.data());
    return q;
}

Quat Normalized(Quat q) {
    float norm = 0;
    for (float v : q) norm += v*v;
    if (!std::isfinite(norm)) throw std::invalid_argument("non-finite rotation");
    if (norm < 1.e-16f) return identity;
    const float scale = 1.f / std::sqrt(norm);
    for (auto& v : q) v *= scale;
    return q;
}

Vec3 Position(const Matrix& m, const Vec3& p) {
    Vec3 result;
    affine::TransformPosition(result.data(), p.data(), m.data());
    return result;
}

Vec3 Direction(const Matrix& m, const Vec3& from, const Vec3& to) {
    // The link basis is orthonormal. Its rows take a world-space vector
    // back into the link's current local frame.
    Vec3 d{};
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) d[i] += m[4*i+j] * (to[j] - from[j]);
    affine::Normalize3(d.data());
    return d;
}

Vec3 Cross(const Vec3& a, const Vec3& b) {
    return {a[1]*b[2] - a[2]*b[1], a[2]*b[0] - a[0]*b[2], a[0]*b[1] - a[1]*b[0]};
}

float Dot(const Vec3& a, const Vec3& b) {
    return a[0]*b[0] + a[1]*b[1] + a[2]*b[2];
}

Quat Limited(Quat q, const Bone::IkLink& link) {
    if (!link.limited) return q;
    const auto& [x,y,z,w] = q;
    Vec3 angle{std::atan2(2*(w*x+y*z), 1-2*(x*x+y*y)),
               std::asin(std::clamp(2*(w*y-z*x), -1.f, 1.f)),
               std::atan2(2*(w*z+x*y), 1-2*(y*y+z*z))};
    Quat result = identity;
    for (int i = 0; i < 3; ++i) {
        const float half = .5f * std::clamp(angle[i], link.lower[i], link.upper[i]);
        Quat turn{0,0,0,std::cos(half)};
        turn[i] = std::sin(half);
        result = Product(turn, result);
    }
    return result;
}

struct Node {
    Local local;
    Quat world = identity;
    Vec3 pivot{};
    std::vector<std::size_t> children;
    std::size_t order = 0;
    unsigned pending = 0;
    bool dirty = false;
};

class Skeleton {
    const std::vector<Bone>& bones_;
    std::vector<Local>& animated_;
    const std::vector<Matrix>& overrides_;
    const std::vector<std::uint8_t>& mask_;
    const std::vector<std::uint8_t>& physics_;
    std::vector<Matrix>& skin_;
    std::vector<Node> nodes_;
    std::vector<std::size_t> work_;

    unsigned Mode(std::size_t i) const { return mask_.empty() || !physics_[i] ? 0 : mask_[i]; }

    void Update(std::size_t i) {
        const auto& b = bones_[i];
        auto& n = nodes_[i];
        auto& m = skin_[i];
        n.local = animated_[i];
        const auto& parent = b.parent < 0 ? unit : skin_[b.parent];
        const auto& parentRotation = b.parent < 0 ? identity : nodes_[b.parent].world;
        const auto mode = Mode(i);
        if (mode) {
            m = overrides_[i];
            RowRotation(n.world.data(), m.data());
            n.pivot = Position(mode == 2 ? parent : m, b.position);
            const auto& p = parentRotation;
            n.local.rotation = Product({-p[0],-p[1],-p[2],p[3]}, n.world);
            const auto bind = Position(parent, b.position);
            n.local.translation = {};
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c)
                    n.local.translation[r] += (n.pivot[c] - bind[c]) * parent[4*r+c];
        } else {
            if (b.flags & 0x300) {
                const auto& source = nodes_[b.appendParent].local;
                if (b.flags & 0x100) {
                    Quat inherited;
                    motion_math::SeekSlerp(identity.data(), source.rotation.data(), b.appendWeight, inherited.data());
                    n.local.rotation = Product(inherited, n.local.rotation);
                }
                if (b.flags & 0x200)
                    for (int c = 0; c < 3; ++c) n.local.translation[c] += source.translation[c] * b.appendWeight;
            }
            n.local.rotation = Normalized(n.local.rotation);
            n.world = Normalized(Product(parentRotation, n.local.rotation));
            affine::DefaultMatrixFromQuaternion(m.data(), n.world.data());
            Vec3 pivot = b.position;
            for (int c = 0; c < 3; ++c) pivot[c] += n.local.translation[c];
            n.pivot = Position(parent, pivot);
        }
        if (mode != 1) {
            Vec3 rotated;
            affine::TransformNormal(rotated.data(), b.position.data(), m.data());
            for (int c = 0; c < 3; ++c) m[12+c] = n.pivot[c] - rotated[c];
        }
        for (float v : m)
            if (!std::isfinite(v)) throw std::invalid_argument("non-finite bone matrix");
    }

    // A link may affect descendants through both parenting and inheritance.
    // Rebuild each affected node once, in the original topological order.
    void Refresh(std::size_t link) {
        work_.clear();
        work_.push_back(link);
        for (std::size_t j = 0; j < work_.size(); ++j)
            for (auto child : nodes_[work_[j]].children) {
                if (nodes_[child].dirty) continue;
                nodes_[child].dirty = true;
                work_.push_back(child);
            }
        std::sort(work_.begin(), work_.end(), [&](auto a, auto b) { return nodes_[a].order < nodes_[b].order; });
        for (auto i : work_) {
            Update(i);
            nodes_[i].dirty = false;
        }
    }

    void Ik(std::size_t i) {
        const auto& chain = bones_[i];
        const auto target = nodes_[i].pivot;
        if (chain.links.empty() || chain.limit == 0) return;
        for (unsigned pass = 0; pass < chain.iterations; ++pass) {
            bool changed = false;
            for (const auto& link : chain.links) {
                const auto id = link.bone;
                if (Mode(id)) continue;
                const auto& origin = nodes_[id].pivot;
                const auto& effector = nodes_[chain.ikTarget].pivot;
                const auto a = Direction(skin_[id], origin, effector);
                const auto b = Direction(skin_[id], origin, target);
                if (Dot(a,a) < .5f || Dot(b,b) < .5f) continue;
                const auto cosine = std::clamp(Dot(a,b), -1.f, 1.f);
                if (cosine > .9999999f) continue;
                auto axis = Cross(a,b);
                if (Dot(axis,axis) < 1.e-12f) {
                    axis = Cross(a, std::abs(a[0]) < .9f ? Vec3{1,0,0} : Vec3{0,1,0});
                    if (link.limited) {
                        for (int c = 0; c < 3; ++c) if (link.lower[c] != link.upper[c]) {
                            axis = {};
                            axis[c] = link.upper[c] > 0 ? 1.f : -1.f;
                            break;
                        }
                    }
                }
                affine::Normalize3(axis.data());
                const float half = .5f * std::min(chain.limit, std::acos(cosine));
                const float s = std::sin(half);
                auto& rotation = animated_[id].rotation;
                const auto next = Limited(Normalized(Product(rotation,
                    {s*axis[0], s*axis[1], s*axis[2], std::cos(half)})), link);
                if (rotation == next) continue;
                rotation = next;
                Refresh(id);
                changed = true;
            }
            if (!changed) break;
        }
    }
public:
    Skeleton(const Model& model, std::vector<Local>& locals, const std::vector<Matrix>& overrides,
             const std::vector<std::uint8_t>& mask, const std::vector<std::uint8_t>& physics,
             std::vector<Matrix>& skin)
        : bones_(model.bones), animated_(locals), overrides_(overrides), mask_(mask),
          physics_(physics), skin_(skin), nodes_(bones_.size()) {}

    void Solve() {
        std::vector<std::size_t> controllers;
        skin_.resize(bones_.size());
        for (std::size_t i = 0; i < bones_.size(); ++i) {
            const auto& b = bones_[i];
            const auto depend = [&](int source) {
                if (source < 0 || std::size_t(source) >= bones_.size())
                    throw std::invalid_argument("invalid bone dependency");
                nodes_[source].children.push_back(i);
                ++nodes_[i].pending;
            };
            if (b.parent != -1) depend(b.parent);
            if (b.flags & 0x300) depend(b.appendParent);
            if (!nodes_[i].pending) work_.push_back(i);
            if (!(b.flags & 0x20)) continue;
            if (b.ikTarget < 0 || std::size_t(b.ikTarget) >= nodes_.size() ||
                b.iterations > 65535 || !std::isfinite(b.limit) || b.limit < 0)
                throw std::invalid_argument("invalid IK chain");
            for (const auto& link : b.links) {
                if (link.bone >= nodes_.size()) throw std::invalid_argument("invalid IK link");
                if (link.limited) for (int c = 0; c < 3; ++c)
                    if (!(link.lower[c] <= link.upper[c])) throw std::invalid_argument("invalid IK limits");
            }
            if (animated_[i].ik) controllers.push_back(i);
        }
        for (std::size_t j = 0; j < work_.size(); ++j) {
            const auto i = work_[j];
            nodes_[i].order = j;
            Update(i);
            for (auto child : nodes_[i].children)
                if (!--nodes_[child].pending) work_.push_back(child);
        }
        if (work_.size() != bones_.size()) throw std::invalid_argument("bone dependency cycle");
        std::stable_sort(controllers.begin(), controllers.end(),
            [&](auto a, auto b) { return bones_[a].layer < bones_[b].layer; });
        for (auto id : controllers) Ik(id);
    }
};
} // namespace

void SolveSkeleton(const Model& model, std::vector<Local>& locals, const std::vector<Matrix>& overrides,
                   const std::vector<std::uint8_t>& mask, const std::vector<std::uint8_t>& physics,
                   std::vector<Matrix>& skin) {
    Skeleton(model, locals, overrides, mask, physics, skin).Solve();
}
} // namespace mikumikustudio::core
