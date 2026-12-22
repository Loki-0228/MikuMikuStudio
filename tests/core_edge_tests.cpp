#include "core/edge.hpp"
#include "core/draw_list.hpp"
#include "mikumikustudio/camera_projection.hpp"

#include <cmath>
#include <cstring>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace {
using namespace mikumikustudio::core;

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void Near(float actual, float expected) {
    Check(std::abs(actual - expected) <= 1.e-7f, "unexpected PMX edge extrusion");
}

template<class F>
void Reject(F action) {
    try { action(); }
    catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid PMX edge input accepted");
}

// Three PMX materials share a triangle. Both later materials have the
// smallest size. The first of those owns the vertices even with its flag off.
Model SharedTriangle() {
    Bytes bytes{'P', 'M', 'X', ' '};
    const auto put = [&](std::uint32_t n) {
        for (int i = 0; i < 4; ++i) bytes.push_back(std::uint8_t(n >> (8 * i)));
    };
    const auto floats = [&](std::initializer_list<float> values) {
        for (float value : values) {
            std::uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            put(bits);
        }
    };
    floats({2.f});
    bytes.insert(bytes.end(), {8, 1, 0, 1, 1, 1, 1, 1, 1});
    put(0); put(0); put(0); put(0); // names and comments
    put(3);
    for (int i = 0; i < 3; ++i) {
        floats({float(i == 1), float(i == 2), 0, 0, 0, -1, 0, 0});
        bytes.insert(bytes.end(), {0, 0}); // BDEF1, bone 0
        floats({.5f});
    }
    put(9);
    bytes.insert(bytes.end(), {0, 1, 2, 1, 2, 0, 2, 0, 1});
    put(0); // textures
    put(3);
    for (int i = 0; i < 3; ++i) {
        put(0); put(0);
        floats({1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0});
        bytes.push_back(i == 1 ? 0 : 0x10);
        floats({float(i == 1), .5f, .25f, .75f, i ? 3.f : 6.f});
        bytes.insert(bytes.end(), {255, 255, 0, 1, 0});
        put(0); put(3); // memo and index count
    }
    put(1); // bone
    put(0); put(0);
    floats({0, 0, 0});
    bytes.push_back(255);
    put(0);
    bytes.insert(bytes.end(), {0, 0});
    floats({0, 1, 0});
    put(0); put(0); put(0); put(0); // morphs, display frames, rigid bodies, joints
    Model model;
    std::string error;
    if (!DecodePmx(bytes, model, error)) throw std::runtime_error(error);
    return model;
}

Matrix View(const CameraPose& camera) {
    Matrix rotation{}, view{};
    Check(mikumikustudio::camera_projection::OrbitWorldLH(camera.focus.data(), camera.yaw, camera.pitch,
          camera.roll, nullptr, rotation.data(), view.data()), "invalid camera fixture");
    view[14] -= camera.distance;
    return view;
}

void Exercise() {
    auto model = SharedTriangle();
    for (const auto& vertex : model.vertices)
        Check(vertex.materialIndex == 1 && vertex.hasPmxEdgeData && vertex.edgeScale == .5f, "PMX edge owner");
    const auto style = EdgeForVertex(model, 0);
    Check(style.edgeSize == 3 && style.color == std::array<float, 4>{1, 127.f/255, 63.f/255, 191.f/255},
          "edge color must match the ordinary PMX pass before premultiplication");
    Pose pose;
    pose.positions.resize(3);
    pose.normals.resize(3, {1, 0, 0});
    CameraPose camera;
    camera.focus = {};
    camera.distance = -2;
    const auto edge = [&] { return ClassicEdge(model, pose, 0, camera, View(camera)); };
    Near(edge().position[0], .00171f * 1.5f);
    camera.focus[1] = pose.positions[0][1] = 16.f;
    Near(edge().position[0], .00171f * 1.5f);
    camera.distance = -20;
    Near(edge().position[0], .0171f * 1.5f);

    // A posed normal of length two must retain its magnitude. The eye
    // distance is five, even though the vertex's view-space Z is only four.
    camera.distance = -4;
    pose.positions[0][0] = 3;
    pose.normals[0] = {0, 0, -2};
    Near(edge().position[2], -.004275f * 3.f);
    camera.orthographic = true;
    camera.distance = -20;
    camera.fov = 60;
    camera.yaw = .7f;
    camera.focus[0] = 128;
    Near(ClassicEdge(model, pose, 0, camera, View(camera), .25f).position[2], -.008325f * 3.f);
    camera.distance = 20;
    Near(ClassicEdge(style, pose.positions[0], pose.normals[0], camera, View(camera), .25f).position[2],
         -.008325f * 3.f);
    Near(ClassicEdge(model, pose, 0, camera, View(camera), 0).position[2], 0);
    model.vertices[0].hasPmxEdgeData = 0;
    Near(edge().position[2], .01f);
    model = {};
    Near(ClassicEdge(style, {}, {1, 0, 0}, camera, View(camera)).position[0], .0333f * 1.5f);
}

void Rejections() {
    auto model = SharedTriangle();
    Pose pose;
    pose.positions.resize(3);
    pose.normals.resize(3, {1, 0, 0});
    CameraPose camera;
    auto view = View(camera);
    const auto edge = [&] { ClassicEdge(model, pose, 0, camera, view); };
    constexpr auto nan = std::numeric_limits<float>::quiet_NaN();
    constexpr auto inf = std::numeric_limits<float>::infinity();
    Reject([&] { ClassicEdge(model, pose, UINT32_MAX, camera, view); });
    Reject([&] { ClassicEdge(model, {}, 0, camera, view); });
    Reject([&] { ClassicEdge(model, pose, 0, camera, view, inf); });
    model.vertices[0].materialIndex = -1; Reject(edge);
    model.vertices[0].materialIndex = 3; Reject(edge);
    model.vertices[0].materialIndex = 1;
    model.materials[1].edgeColor[0] = std::numeric_limits<float>::max(); Reject(edge);
    model.materials[1].edgeColor[0] = nan; Reject(edge);
    model.materials[1].edgeColor[0] = 1;
    model.materials[1].edgeSize = inf; Reject(edge);
    model.materials[1].edgeSize = 3;
    model.vertices[0].edgeScale = nan; Reject(edge);
    model.vertices[0].edgeScale = .5f;
    pose.normals[0][1] = nan; Reject(edge);
    pose.normals[0][1] = 0;
    pose.positions[0][2] = inf; Reject(edge);
    pose.positions[0][2] = 0;
    camera.fov = nan; Reject(edge);
    camera.fov = 30;
    view[14] = inf; Reject(edge);
}
} // namespace

static void TransparentOrder() {
    using namespace mikumikustudio::core;
    Model model;
    Pose pose;
    for (float z : {-2.f, 2.f, 2.f, 0.f}) {
        Material material;
        material.firstIndex = model.indices.size();
        material.indexCount = 3;
        material.diffuse[3] = z ? .5f : 1.f;
        model.materials.push_back(material);
        for (int i = 0; i < 3; ++i) {
            model.indices.push_back(model.vertices.size());
            model.vertices.emplace_back();
            pose.positions.push_back({float(i == 1), float(i == 2), z});
            pose.normals.push_back({0, 0, 1});
        }
    }
    DrawList list(model, 100, 75);
    CameraPose camera;
    const auto first = list.Prepare(pose, camera);
    const auto expected = std::vector<std::uint32_t>{9,10,11, 3,4,5, 6,7,8, 0,1,2};
    if (list.Indices() != expected || list.OpaqueCount() != 3)
        throw std::runtime_error("CPU sort did not preserve equal-depth order");
    camera.yaw = 3.14159265f;
    list.Prepare(pose, camera);
    if (list.Indices() != std::vector<std::uint32_t>{9,10,11, 0,1,2, 3,4,5, 6,7,8})
        throw std::runtime_error("CPU sort ignored camera reversal");
    camera.yaw = 0;
    if (first != list.Prepare(pose, camera) || list.Indices() != expected)
        throw std::runtime_error("CPU draw list changed on replay");
}

int main() try {
    TransparentOrder();
    Exercise();
    Rejections();
    std::cout << "PASS PMX edge material, packed RGBA, camera distance, posed normal and invalid inputs\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
