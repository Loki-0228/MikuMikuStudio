#include "soft.hpp"
#include "physics/soft_body_topology.hpp"

#include <BulletSoftBody/btSoftRigidDynamicsWorld.h>
#include <BulletDynamics/Dynamics/btRigidBody.h>
#include <LinearMath/btMotionState.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <unordered_map>

namespace mikumikustudio::core {
namespace {
namespace topology = pmx21::topology;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

btVector3 Position(const Pose& pose, std::uint32_t vertex) {
    const auto& p = pose.positions[vertex];
    Check(std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]), "invalid animated soft vertex");
    return {p[0], p[1], p[2]};
}

Vec3 Vector(const btVector3& v) {
    Vec3 result{float(v.x()), float(v.y()), float(v.z())};
    for (auto c : result) Check(std::isfinite(c), "non-finite soft body output");
    return result;
}

void Configure(btSoftBody& body, const SoftBody& definition) {
    // PMX stores Bullet 2.75's order. Bullet 3 added two lift/drag
    // variants in the middle of that enumeration.
    using Aero = btSoftBody::eAeroModel;
    constexpr Aero::_ modes[]{Aero::V_Point, Aero::V_TwoSided, Aero::V_OneSided,
                              Aero::F_TwoSided, Aero::F_OneSided};
    using C = btSoftBody::Config;
    constexpr btScalar C::*fields[] = {
        &C::kVCF, &C::kDP, &C::kDG, &C::kLF, &C::kPR, &C::kVC, &C::kDF, &C::kMT,
        &C::kCHR, &C::kKHR, &C::kSHR, &C::kAHR, &C::kSRHR_CL, &C::kSKHR_CL,
        &C::kSSHR_CL, &C::kSR_SPLT_CL, &C::kSK_SPLT_CL, &C::kSS_SPLT_CL};
    auto& cfg = body.m_cfg;
    cfg.aeromodel = modes[definition.aero];
    for (std::size_t i = 0; i < definition.config.size(); ++i) {
        Check(std::isfinite(definition.config[i]), "invalid soft body coefficient");
        cfg.*fields[i] = definition.config[i];
    }
    for (auto count : definition.iterations)
        Check(count >= 0 && count <= 8192, "invalid soft body iteration count");
    cfg.viterations = definition.iterations[0];
    cfg.piterations = definition.iterations[1];
    cfg.diterations = definition.iterations[2];
    cfg.citerations = definition.iterations[3];
    body.setTotalMass(definition.mass == 0 ? 1 : definition.mass);
    body.getCollisionShape()->setMargin(definition.margin);
    using Collision = btSoftBody::fCollision;
    cfg.collisions = Collision::SDF_RS | Collision::VF_SS;
    if (definition.flags & 2) {
        // Bullet indexes its cluster connectivity table with signed ints.
        const int clusters = definition.clusters ? std::min(body.m_nodes.size(), definition.clusters)
                                                : body.m_faces.size();
        const auto count = std::int64_t(clusters) + (definition.clusters && clusters > 1 ? 1 : 0);
        Check(count * count <= (std::numeric_limits<int>::max)(), "soft body cluster table too large");
        if (clusters) {
            body.generateClusters(definition.clusters);
            cfg.collisions = Collision::CL_RS | Collision::CL_SS;
        }
    }
    // 3.26 uses a fixed local seed. Never change the process random state.
    if (definition.flags & 4) body.randomizeConstraints();
}

void Finalize(btSoftBody& body) {
    // The 3.26 adjacency-based tree builder cannot merge disconnected
    // islands. Use the dynamic tree already used for the nodes. VF_SS only
    // needs face leaves, built after the final face reorder.
    body.updateConstants();
    if (body.m_cfg.collisions & btSoftBody::fCollision::VF_SS) {
        for (int i = 0; i < body.m_faces.size(); ++i) {
            auto& f = body.m_faces[i];
            const btVector3* points[]{&f.m_n[0]->m_x, &f.m_n[1]->m_x, &f.m_n[2]->m_x};
            f.m_leaf = body.m_fdbvt.insert(btDbvtVolume::FromPoints(points, 3), &f);
        }
    }
    body.m_bUpdateRtCst = false;
    body.updateNormals();
    body.updateBounds();
}
} // namespace

struct SoftWorld::Part {
    struct Endpoint { Vec3 position, normal; };
    struct Follow { int node; btRigidBody* rigid; };
    std::unique_ptr<btSoftBody> body;
    std::vector<std::uint32_t> vertices;
    std::vector<int> pins;
    std::vector<Follow> follow;
    std::vector<Endpoint> lower, upper;

    void Build(btSoftBodyWorldInfo& info, const Model& model, const SoftBody& def,
               const std::vector<btRigidBody*>& rigid, const Pose& initial) {
        Check(def.shape <= 1 && def.group <= 15 && def.flags <= 7 && def.aero >= 0 && def.aero <= 4 &&
              def.bending >= 0 && def.clusters >= 0 && std::isfinite(def.margin) && def.margin >= 0 &&
              std::isfinite(def.mass) && def.mass >= 0, "invalid soft body definition");
        Check(def.firstIndex <= model.indices.size() && def.indexCount <= model.indices.size() - def.firstIndex &&
              def.indexCount % 3 == 0 && def.indexCount <= (std::numeric_limits<int>::max)(),
              "invalid soft material range");
        if (!def.indexCount) {
            Check(def.anchors.empty() && def.pins.empty(), "attachments on empty soft material");
            return;
        }
        std::unordered_map<std::uint32_t, int> nodes;
        std::vector<int> faces;
        faces.reserve(def.indexCount);
        std::vector<btVector3> positions;
        for (std::size_t i = 0; i < def.indexCount; ++i) {
            const auto vertex = model.indices[def.firstIndex + i];
            Check(vertex < model.vertices.size(), "invalid soft material vertex");
            const auto entry = nodes.emplace(vertex, int(vertices.size()));
            if (entry.second) {
                vertices.push_back(vertex);
                positions.push_back(Position(initial, vertex));
            }
            faces.push_back(entry.first->second);
        }
        const auto nodeOf = [&](std::uint32_t vertex) {
            const auto found = nodes.find(vertex);
            Check(found != nodes.end(), "soft attachment outside its material");
            return found->second;
        };
        body = std::make_unique<btSoftBody>(&info, int(positions.size()), positions.data(), nullptr);
        auto* material = body->m_materials[0];
        for (auto k : def.stiffness) Check(std::isfinite(k), "invalid soft stiffness");
        material->m_kLST = def.stiffness[0];
        material->m_kAST = def.stiffness[1];
        material->m_kVST = def.stiffness[2];
        if (def.shape == 1) {
            for (int i = 1; i < body->m_nodes.size(); ++i)
                if (topology::HasRestLength(*body, i-1, i)) body->appendLink(i-1, i, material);
        } else topology::AppendFaces(*body, faces, material);
        if (def.flags & 1) topology::GenerateBending(*body, def.bending, material);
        Configure(*body, def);
        for (auto vertex : def.pins) {
            const int node = nodeOf(vertex);
            pins.push_back(node);
            body->setMass(node, 0);
        }
        for (const auto& anchor : def.anchors) {
            Check(anchor.rigid < rigid.size() && rigid[anchor.rigid], "invalid soft anchor body");
            const int node = nodeOf(anchor.vertex);
            // A pin is already fully constrained. Adding a kinematic anchor
            // to it would make Bullet invert a zero effective mass matrix.
            if (!body->m_nodes[node].m_im) continue;
            auto* target = rigid[anchor.rigid];
            body->appendAnchor(node, target);
            if (anchor.near) follow.push_back({node, target});
        }
        Finalize(*body);
        lower.resize(vertices.size());
        upper.resize(vertices.size());
    }
};

SoftWorld::SoftWorld() = default;
SoftWorld::~SoftWorld() { Clear(); }

void SoftWorld::Clear() noexcept {
    if (world_) {
        for (auto& part : parts_) if (part.body) world_->removeSoftBody(part.body.get());
        world_->getWorldInfo().m_sparsesdf.Reset();
    }
    parts_.clear();
    world_ = nullptr;
    captures_ = 0;
    vertexCount_ = 0;
}

void SoftWorld::Create(btSoftRigidDynamicsWorld& world, const Model& model,
                       const std::vector<btRigidBody*>& rigid, const Pose& initial) {
    Check(!world_ && initial.positions.size() == model.vertices.size(), "invalid initial soft pose");
    std::vector<Part> parts(model.softBodies.size());
    for (std::size_t i = 0; i < parts.size(); ++i)
        parts[i].Build(world.getWorldInfo(), model, model.softBodies[i], rigid, initial);
    // Publish only after every material and attachment has been validated.
    parts_.swap(parts);
    vertexCount_ = model.vertices.size();
    world_ = &world;
    for (std::size_t i = 0; i < parts_.size(); ++i) {
        const auto& def = model.softBodies[i];
        if (parts_[i].body) world.addSoftBody(parts_[i].body.get(), 1 << def.group, ~int(def.mask));
    }
}

void SoftWorld::Sync(const Pose& animated) {
    Check(world_ && animated.positions.size() == vertexCount_, "invalid animated soft pose");
    for (auto& part : parts_) {
        if (!part.body) continue;
        auto& body = *part.body;
        for (const int i : part.pins) {
            auto& node = body.m_nodes[i];
            node.m_x = node.m_q = Position(animated, part.vertices[i]);
            node.m_v.setZero();
            node.m_vn.setZero();
            node.m_f.setZero();
        }
        body.updateNormals();
        body.updateBounds();
        body.activate(true);
        for (const auto& item : part.follow) {
            auto& node = body.m_nodes[item.node];
            auto* motion = item.rigid->getMotionState();
            if (!motion) continue;
            btTransform pose;
            motion->getWorldTransform(pose);
            if (item.rigid->isStaticOrKinematicObject()) node.m_v += pose.getOrigin() - node.m_x;
            else {
                pose.setOrigin(node.m_x);
                motion->setWorldTransform(pose);
            }
        }
    }
}

void SoftWorld::Capture() {
    for (auto& part : parts_) {
        part.lower.swap(part.upper);
        for (std::size_t i = 0; i < part.vertices.size(); ++i) {
            const auto& node = part.body->m_nodes[int(i)];
            part.upper[i] = {Vector(node.m_x), Vector(node.m_n)};
        }
    }
    if (captures_ < 2) ++captures_;
}

void SoftWorld::Apply(Pose& pose, double fraction) const {
    if (!world_) return;
    Check(fraction >= 0 && fraction <= 1 && captures_ >= (fraction ? 2u : 1u) &&
          pose.positions.size() == vertexCount_ && pose.normals.size() == vertexCount_, "invalid soft sample");
    const auto t = btScalar(fraction);
    for (const auto& part : parts_) {
        for (std::size_t i = 0; i < part.vertices.size(); ++i) {
            const auto vertex = part.vertices[i];
            const auto& a = part.lower[i];
            const auto& b = part.upper[i];
            auto& position = pose.positions[vertex];
            if (!fraction) position = b.position;
            else for (int c = 0; c < 3; ++c) position[c] = (1-t)*a.position[c] + t*b.position[c];
            // Ropes and nodes without a usable face keep the output-time
            // skinned normal. Match the host's upper endpoint fallback.
            const btVector3 to(b.normal[0], b.normal[1], b.normal[2]);
            if (to.length2() <= SIMD_EPSILON) continue;
            pose.normals[vertex] = b.normal;
            if (!fraction) continue;
            const btVector3 from(a.normal[0], a.normal[1], a.normal[2]);
            const auto normal = from*(1-t) + to*t;
            if (from.length2() > SIMD_EPSILON && normal.length2() > SIMD_EPSILON)
                pose.normals[vertex] = Vector(normal.normalized());
        }
    }
}
} // namespace mikumikustudio::core
