#include "vulkan/skinning.hpp"
#include "vulkan/triangle_sort.hpp"

#include <algorithm>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>

using namespace mikumikustudio;

namespace {
using Indices = std::vector<std::uint32_t>;
using Vertices = std::vector<vulkan::DrawVertex>;
using Transform = std::array<float, 4>;
constexpr Transform forward{0, 0, 1, 0};

void Check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void Exercise(vulkan::TriangleSort& sort, std::uint32_t count) {
    Vertices vertices;
    Indices source;
    // Reverse the groups of vertices so a tie broken by vertex ID would
    // fail. The three corners have different depths and winding matters.
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto first = 3 * (count - i - 1);
        source.insert(source.end(), {first + 2, first, first + 1});
        const float x = int(i % 7) - 3, y = int(i % 5) - 2, z = int(i % 11) - 5;
        vertices.push_back({{x, 0, 3*z, 1}, {}, {}});
        vertices.push_back({{2*x, 3*y, -6, 1}, {}, {}});
        vertices.push_back({{0, 0, 3, 1}, {}, {}});
    }
    for (const auto& transform : {forward, Transform{-1, 2, -3, -9}, Transform{0, 0, 0, -3}}) {
        std::vector<float> depth(count);
        for (std::size_t i = 0; i < source.size(); ++i) {
            const auto& p = vertices[source[i]].position;
            depth[i / 3] += (p[0] * transform[0] + p[1] * transform[1] +
                             p[2] * transform[2] + transform[3]) / 3.f;
        }
        Indices order(count), expected;
        std::iota(order.begin(), order.end(), 0);
        std::stable_sort(order.begin(), order.end(), [&](auto a, auto b) { return depth[a] > depth[b]; });
        for (const auto i : order) {
            const auto start = source.begin() + i * 3;
            expected.insert(expected.end(), start, start + 3);
        }
        Check(sort.Sort(vertices, source, transform) == expected, "stable triangle order or winding mismatch");
    }
}

void Rejections(vulkan::TriangleSort& sort) {
    Vertices vertices(3);
    const Indices triangle{0, 2, 1};
    const auto reject = [&](const Indices& source, const Transform& transform) {
        try { sort.Sort(vertices, source, transform); }
        catch (const std::exception&) { return; }
        throw std::runtime_error("malformed sort input accepted");
    };
    reject({0, 1}, forward);
    reject({0, 3, 2}, forward);
    reject(triangle, {0, 0, 1, std::numeric_limits<float>::infinity()});
    vertices[1].position[2] = std::numeric_limits<float>::quiet_NaN();
    reject(triangle, forward);
    vertices[1].position[2] = std::numeric_limits<float>::max();
    reject(triangle, {0, 0, 2, 0});
    vertices[1].position[2] = -1;
    const Indices shared{0, 2, 1, 0, 2, 0, 1, 2, 0};
    Check(sort.Sort(vertices, shared, forward) == Indices{0, 2, 0, 0, 2, 1, 1, 2, 0},
          "reuse after rejection or shared-vertex order failed");
}
} // namespace

int main() try {
    vulkan::Skinning backend({}, true, true);
    std::cout << backend.Device().DeviceName() << " software=" << backend.Device().Software() << std::endl;
    vulkan::TriangleSort sort(backend.Device().View());
    for (auto count : {0u, 1u, 3u, 63u, 64u, 65u, 257u, 4097u, 5u}) Exercise(sort, count);
    Rejections(sort);
    std::cout << "PASS stable Vulkan triangle depth, padding, shared vertices, rejection and reuse\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
