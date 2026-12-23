#include "vulkan/cloth.hpp"

#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace {
unsigned g_failures = 0;
void Check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_failures;
    }
}

void CpuStep(std::vector<mikumikustudio::vulkan::ClothNode>& nodes,
             const std::vector<mikumikustudio::vulkan::ClothLink>& links,
             const mikumikustudio::vulkan::ClothParams& params) {
    const auto snapshot = nodes;
    const float dt2 = params.dt * params.dt;
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        const auto& n = snapshot[i];
        if (n.invMass <= 0.0f) {
            nodes[i].previous = n.position;
            continue;
        }
        float pred[3];
        for (int c = 0; c < 3; ++c) {
            pred[c] = n.position[c] + (n.position[c] - n.previous[c]) * (1.0f - params.damping) +
                      params.gravity[c] * dt2;
        }
        float corr[3]{0.0f, 0.0f, 0.0f};
        for (std::uint32_t k = 0; k < n.linkCount; ++k) {
            const auto& l = links[n.linkOffset + k];
            const auto& nb = snapshot[l.target];
            float d[3]{pred[0] - nb.position[0], pred[1] - nb.position[1], pred[2] - nb.position[2]};
            const float dist = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
            if (dist > 1e-6f) {
                const float wSum = n.invMass + std::max(nb.invMass, 0.0f);
                if (wSum > 0.0f) {
                    const float share = n.invMass / wSum;
                    const float diff = (dist - l.restLength) / dist;
                    for (int c = 0; c < 3; ++c) corr[c] -= d[c] * (diff * share * params.stiffness);
                }
            }
        }
        if (n.linkCount > 0) {
            for (int c = 0; c < 3; ++c) pred[c] += corr[c] / static_cast<float>(n.linkCount);
        }
        nodes[i].previous = n.position;
        nodes[i].position = {pred[0], pred[1], pred[2]};
    }
}

void BuildGrid(std::vector<mikumikustudio::vulkan::ClothNode>& nodes,
               std::vector<mikumikustudio::vulkan::ClothLink>& links) {
    constexpr int W = 4, H = 4;
    constexpr float spacing = 0.5f;
    nodes.clear();
    links.clear();
    nodes.resize(W * H);
    for (int y = 0; y < H; ++y) {
        for (int x = 0; x < W; ++x) {
            const std::size_t id = static_cast<std::size_t>(y * W + x);
            auto& n = nodes[id];
            n.position = {x * spacing, -y * spacing, 0.0f};
            n.previous = n.position;
            n.invMass = (y == 0) ? 0.0f : 1.0f;
            n.linkOffset = static_cast<std::uint32_t>(links.size());
            if (x > 0) links.push_back({static_cast<std::uint32_t>(y * W + (x - 1)), spacing});
            if (x + 1 < W) links.push_back({static_cast<std::uint32_t>(y * W + (x + 1)), spacing});
            if (y > 0) links.push_back({static_cast<std::uint32_t>((y - 1) * W + x), spacing});
            if (y + 1 < H) links.push_back({static_cast<std::uint32_t>((y + 1) * W + x), spacing});
            n.linkCount = static_cast<std::uint32_t>(links.size()) - n.linkOffset;
        }
    }
}
} // namespace

int main() {
    mikumikustudio::vulkan::ClothCompute cloth({}, true);
    std::vector<mikumikustudio::vulkan::ClothNode> gpuNodes, cpuNodes;
    std::vector<mikumikustudio::vulkan::ClothLink> links;
    BuildGrid(gpuNodes, links);
    cpuNodes = gpuNodes;

    mikumikustudio::vulkan::ClothParams params{};
    params.gravity = {0.0f, -9.8f, 1.5f};
    params.dt = 1.0f / 60.0f;
    params.damping = 0.02f;
    params.stiffness = 0.85f;

    for (int step = 0; step < 30; ++step) {
        cloth.Step(gpuNodes, links, params);
        CpuStep(cpuNodes, links, params);
    }

    float maxErr = 0.0f;
    for (std::size_t i = 0; i < gpuNodes.size(); ++i) {
        for (int c = 0; c < 3; ++c) {
            const float err = std::fabs(gpuNodes[i].position[c] - cpuNodes[i].position[c]);
            if (err > maxErr) maxErr = err;
        }
    }
    Check(maxErr < 1e-5f, "Vulkan cloth 30-step GPU vs CPU max error < 1e-5");
    Check(gpuNodes[0].position[1] == 0.0f && gpuNodes[3].position[1] == 0.0f,
          "Pinned top-row cloth nodes remain stationary");
    Check(gpuNodes[12].position[1] < -1.5f && gpuNodes[12].position[2] > 0.0f,
          "Free bottom-row cloth nodes move under gravity and wind");

    // Rejection checks must throw without mutating node positions.
    const auto saved = gpuNodes;
    bool threw = false;
    try {
        std::vector<mikumikustudio::vulkan::ClothLink> badLinks = links;
        badLinks[0].target = 9999u;
        cloth.Step(gpuNodes, badLinks, params);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw && gpuNodes[12].position == saved[12].position, "Reject out-of-range link target");

    threw = false;
    try {
        auto badParams = params;
        badParams.dt = -1.0f;
        cloth.Step(gpuNodes, links, badParams);
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    Check(threw, "Reject negative dt");

    if (g_failures == 0) {
        std::printf("PASS vulkan_cloth_tests (30-step GPU vs CPU maxErr=%.3e, device=%s)\n",
                    maxErr, cloth.Device().DeviceName().c_str());
        return 0;
    }
    return 1;
}
