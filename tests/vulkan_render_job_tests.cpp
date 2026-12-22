#ifdef MMS_METAL_OFFSCREEN
#include "metal/render_job.hpp"
#else
#include "vulkan/render_job.hpp"
#include "vulkan/skinning.hpp"
#endif

#include <cmath>
#include <iostream>
#include <stdexcept>

using namespace mikumikustudio;

namespace {
void Check(bool ok, const char* what) {
    if (!ok) throw std::runtime_error(what);
}

template<class F> void Reject(F action) {
    try { action(); } catch (const std::invalid_argument&) { return; }
    throw std::runtime_error("invalid scene accepted");
}

void CheckCenter(const core::Image& image, int r, int g, int b, int a, float z) {
    const auto pixel = (image.height / 2) * image.width + image.width / 2;
    const int expected[]{r, g, b, a};
    for (int c = 0; c < 4; ++c)
        Check(std::abs(int(image.rgba[pixel * 4 + c]) - expected[c]) <= 1, "unexpected blended diffuse color");
    Check(std::abs(image.depth[pixel] - z) < 1e-6f, "unexpected opaque depth");
}
}

int main() try {
#ifdef MMS_METAL_OFFSCREEN
    auto makeJob = [](const core::Model& model, unsigned width, unsigned height) {
        return metal::RenderJob(model, width, height);
    };
#else
    vulkan::Skinning backend({}, true, true);
    auto makeJob = [&](const core::Model& model, unsigned width, unsigned height) {
        return vulkan::RenderJob(backend.Device().View(), model, width, height);
    };
#endif
    core::Model model;
    core::Pose pose;
    auto add = [&](float z, std::array<float, 4> color) {
        core::Material material;
        material.flags = 1;
        material.firstIndex = model.indices.size();
        material.indexCount = 3;
        material.diffuse = color;
        model.materials.push_back(material);
        for (core::Vec3 p : {core::Vec3{-1, -1, z}, core::Vec3{1, -1, z}, core::Vec3{0, 1, z}}) {
            model.indices.push_back(model.vertices.size());
            model.vertices.emplace_back();
            pose.positions.push_back(p);
            pose.normals.push_back({0, 0, -1});
        }
    };
    add(-1, {0, 0, 1, .5f});
    add(1, {1, 0, 0, .5f});
    add(-2, {1, 1, 0, 0});
    core::CameraPose camera;
    camera.focus = {0, 0, 0};
    camera.distance = -5;
    auto translucent = makeJob(model, 83, 51);
    const auto first = translucent.Render(pose, camera);
    CheckCenter(first, 64, 0, 128, 191, 1);
    camera.yaw = 3.14159265f;
    CheckCenter(translucent.Render(pose, camera), 128, 0, 64, 191, 1);
    camera.yaw = 0;
    Check(first.rgba == translucent.Render(pose, camera).rgba, "replay after camera change");
    add(0, {0, 1, 0, 1});
    auto combined = makeJob(model, 83, 51);
    camera.orthographic = true;
    CheckCenter(combined.Render(pose, camera), 0, 127, 128, 255, .0065f);
    camera.focus[0] = 3;
    CheckCenter(combined.Render(pose, camera), 0, 0, 0, 0, 1);
    camera.focus[0] = 0;

    // Two materials on the same three vertices must keep their own colors.
    model.materials.resize(2);
    model.indices = {0, 1, 2, 0, 1, 2};
    auto shared = makeJob(model, 51, 51);
    CheckCenter(shared.Render(pose, camera), 128, 0, 64, 191, 1);
    camera.distance = 0;
    Reject([&] { shared.Render(pose, camera); });
    Reject([&] { shared.Render({}, {}); });
    model.indices.back() = 100;
    Reject([&] { makeJob(model, 32, 32); });
    model.indices.back() = 2;
    model.materials.back().firstIndex = 0;
    Reject([&] { makeJob(model, 32, 32); });
    model.materials.pop_back();
    Reject([&] { makeJob(model, 32, 32); });

    // A front face masks its back-facing shell. Reverse the camera to
    // expose the shell alone, then verify that the PMX edge flag gates it.
    camera.distance = -5;
    model.indices = {0, 2, 1};
    auto& face = model.materials.front();
    face.diffuse = {0, 1, 0, 1};
    face.edgeColor = {1, 0, 0, .5f};
    face.edgeSize = 1;
    face.flags = 0x10;
    for (auto& vertex : model.vertices) {
        vertex.edgeScale = 1;
        vertex.materialIndex = 0;
        vertex.hasPmxEdgeData = 1;
    }
    auto outlined = makeJob(model, 51, 51);
    CheckCenter(outlined.Render(pose, camera), 0, 255, 0, 255, .0052f);
    camera.yaw = 3.14159265f;
    CheckCenter(outlined.Render(pose, camera), 127, 0, 0, 127, 1);
    face.flags = 0;
    auto singleSided = makeJob(model, 51, 51);
    CheckCenter(singleSided.Render(pose, camera), 0, 0, 0, 0, 1);
    face.flags = 0x11;
    face.diffuse[3] = .5f;
    auto glass = makeJob(model, 51, 51);
    CheckCenter(glass.Render(pose, camera), 63, 128, 0, 191, 1);
    std::cout << "PASS render camera, transparency, material partition and replay\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
