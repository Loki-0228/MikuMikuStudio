#pragma once

#include "mikumikustudio/model_vertex.hpp"
#include <array>
#include <functional>
#include <string>
#include <vector>

namespace mikumikustudio::core {
using Vec3 = std::array<float, 3>;
using Quat = std::array<float, 4>;
using Matrix = std::array<float, 16>;
using Bytes = std::vector<std::uint8_t>;

struct Bone {
    std::u32string name;
    Vec3 position{};
    std::int32_t parent = -1, layer = 0;
    std::uint16_t flags = 0;
    std::int32_t appendParent = -1;
    float appendWeight = 0;
    struct IkLink { std::uint32_t bone; bool limited; Vec3 lower, upper; };
    std::int32_t ikTarget = -1;
    std::uint32_t iterations = 0;
    float limit = 0;
    std::vector<IkLink> links;
};
struct VertexOffset { std::uint32_t vertex; Vec3 delta; };
struct BoneOffset { std::uint32_t bone; Vec3 delta; Quat rotation; };
struct Morph {
    std::u32string name;
    std::uint8_t type = 0;
    std::vector<VertexOffset> vertices;
    std::vector<BoneOffset> bones;
    struct Link { std::uint32_t morph; float weight; };
    std::vector<Link> links;
    struct Impulse { std::uint32_t rigid; bool local; Vec3 velocity, torque; };
    std::vector<Impulse> impulses;
};
struct RigidBody {
    std::int32_t bone = -1;
    std::uint8_t group = 0, shape = 0, mode = 0;
    std::uint16_t mask = 0;
    Vec3 size{}, position{}, rotation{};
    float mass = 0, linearDamping = 0, angularDamping = 0, restitution = 0, friction = 0;
};
struct Joint {
    std::uint8_t type = 0;
    std::int32_t a = -1, b = -1;
    Vec3 position{}, rotation{}, linearMin{}, linearMax{}, angularMin{}, angularMax{}, linearSpring{}, angularSpring{};
};
struct SoftBody {
    std::uint32_t firstIndex = 0, indexCount = 0;
    std::uint8_t shape = 0, group = 0, flags = 0;
    std::uint16_t mask = 0;
    std::int32_t bending = 0, clusters = 0, aero = 0;
    float mass = 0, margin = 0;
    std::array<float,18> config{};
    std::array<std::int32_t,4> iterations{};
    Vec3 stiffness{};
    struct Anchor { std::uint32_t rigid, vertex; bool near; };
    std::vector<Anchor> anchors;
    std::vector<std::uint32_t> pins;
};
struct Material {
    std::uint32_t firstIndex = 0, indexCount = 0;
    std::array<float, 4> diffuse{1, 1, 1, 1};
    std::uint8_t flags = 0;
    std::array<float, 4> edgeColor{0, 0, 0, 1};
    float edgeSize = 0;
    Vec3 specular{}, ambient{};
    float power = 0;
    // A shared toon references the built-in 0..9 bank. Other indices
    // reference Model::textures. A missing texture always uses -1.
    std::int32_t texture = -1, sphereTexture = -1, toonTexture = -1;
    std::uint8_t sphereMode = 0;
    bool sharedToon = false;
    std::u32string name;
};
struct Model {
    std::u32string name;
    std::vector<mdl::PmxVertex> vertices;
    std::vector<std::uint32_t> indices;
    std::vector<Bone> bones;
    std::vector<Morph> morphs;
    std::vector<RigidBody> bodies;
    std::vector<Joint> joints;
    std::vector<SoftBody> softBodies;
    std::vector<Material> materials;
    std::vector<std::u32string> textures;
};
struct BoneKey {
    std::uint32_t frame;
    Vec3 translation;
    Quat rotation;
    std::array<std::uint8_t, 16> interpolation;
    bool physics = true;
};
struct MorphKey { std::uint32_t frame; float weight; };
struct Motion {
    template<class Key> struct Track { std::u32string name; std::vector<Key> keys; };
    std::vector<Track<BoneKey>> bones;
    std::vector<Track<MorphKey>> morphs;
    struct IkKey { std::uint32_t frame; bool enabled; };
    std::vector<Track<IkKey>> ik;
};
struct Pose {
    std::vector<Matrix> skin;
    std::vector<Vec3> positions, normals;
};

// Synchronous final skinning after vertex morphs and before soft-body
// overrides. No backend owns the scene, animation clock or physics world.
struct VertexSkinner {
    virtual ~VertexSkinner() = default;
    virtual void Deform(const Model&, const std::vector<Matrix>& skin,
                        std::vector<Vec3>& positions, std::vector<Vec3>& normals) = 0;
};

// Inputs are immutable. Parsers and evaluators replace the destination only
// on success. Names are Unicode code points, independent of host wchar_t.
bool DecodePmx(const Bytes&, Model&, std::string& error);
bool DecodeVmd(Bytes, Motion&, std::string& error);
bool Evaluate(const Model&, const Motion&, double frame, Pose&, std::string& error,
              VertexSkinner* skinner = nullptr);
// Sample from frame zero using a private fixed-step world. A failed or
// unsupported simulation never replaces an already evaluated pose.
bool Simulate(const Model&, const Motion&, double frame, unsigned rate, Pose&, std::string& error);
// Forward samples share their fixed-step endpoints. A backward seek replays
// from zero. The consumer borrows the pose only for the duration of the call.
bool SimulateSequence(const Model&, const Motion&, const std::vector<double>& frames, unsigned rate,
                      const std::function<bool(double, const Pose&)>& consume, std::string& error,
                      VertexSkinner* skinner = nullptr);
} // namespace mikumikustudio::core
