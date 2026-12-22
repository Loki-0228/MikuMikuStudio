#include "mikumikustudio/native_media.hpp"
#include "mikumikustudio/surface_ray_pick.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <vector>

using namespace mikumikustudio;
using namespace mikumikustudio::media;
using namespace mikumikustudio::surface_pick;

namespace {
void Check(bool ok, const char* msg) {
    if (!ok) throw std::runtime_error(msg);
}

bool Near(double a, double b, double eps = 1e-5) {
    return std::fabs(a - b) <= eps;
}

void TestVideoTimingMapping() {
    // Real-time preservation across 30 -> 60 FPS project switch.
    Check(Near(MapVideoSampleSecondsForFps(30.0, 30.0, 24.0, 10.0, false), 1.0), "30fps frame 30 = 1.0s");
    Check(Near(MapVideoSampleSecondsForFps(60.0, 60.0, 24.0, 10.0, false), 1.0), "60fps frame 60 = 1.0s");

    // Frame-count matching (1 timeline frame = 1 video frame).
    Check(Near(MapVideoSampleSecondsForFps(24.0, 60.0, 24.0, 10.0, true), 1.0), "matchFrameCount 24f @ 24fps = 1.0s");

    // Speed scaling & startOffset.
    VideoTimingMap fast{2.0, 0.5, false};
    Check(Near(MapVideoSampleSeconds(2.0, 10.0, fast), 4.5), "2x speed + 0.5s offset");

    // Clamping at bounds.
    Check(Near(MapVideoSampleSeconds(-5.0, 10.0), 0.0), "clamp negative time to 0");
    Check(MapVideoSampleSeconds(25.0, 10.0) < 10.0 && MapVideoSampleSeconds(25.0, 10.0) > 9.9999,
          "clamp past duration to duration-eps");

    // Loop mode.
    VideoTimingMap loop{1.0, 0.0, true};
    Check(Near(MapVideoSampleSeconds(12.5, 10.0, loop), 2.5), "loop forward wrap");
    Check(Near(MapVideoSampleSeconds(-1.5, 10.0, loop), 8.5), "loop negative wrap");

    // NaN & invalid duration/scale guards.
    Check(Near(MapVideoSampleSeconds(std::numeric_limits<double>::quiet_NaN(), 10.0), 0.0), "NaN time");
    Check(Near(MapVideoSampleSeconds(3.0, 0.0), 0.0), "zero duration");
    Check(Near(MapVideoSampleSeconds(3.0, 10.0, {-1.0, 0.0, false}), 3.0), "negative speed falls back to 1.0");
    std::cout << "PASS video FPS & playback speed mapping\n";
}

void TestSurfaceRayPick() {
    // Two parallel quads facing +Z at z=2 and z=5.
    const std::vector<Vec3> verts = {
        {-1, -1, 2}, {1, -1, 2}, {1, 1, 2}, {-1, 1, 2},
        {-2, -2, 5}, {2, -2, 5}, {2, 2, 5}, {-2, 2, 5},
    };
    const std::vector<uint32_t> indices = {
        0, 1, 2,  0, 2, 3,  // closer quad (z=2)
        4, 5, 6,  4, 6, 7,  // farther quad (z=5)
    };

    // Hit closer quad from origin looking along +Z.
    const Ray ray{{0.25f, 0.25f, 0.0f}, {0.0f, 0.0f, 1.0f}};
    const SurfaceHit hit = PickIndexedMesh(ray, verts.data(), verts.size(), indices.data(), indices.size(), true);
    Check(hit.hit, "ray hits indexed mesh");
    Check(Near(hit.distance, 2.0), "selects closest triangle at z=2");
    Check(Near(hit.position.x, 0.25) && Near(hit.position.y, 0.25) && Near(hit.position.z, 2.0), "hit position");
    Check(Near(hit.normal.x, 0.0) && Near(hit.normal.y, 0.0) && Near(hit.normal.z, -1.0), "double-sided normal faces ray");
    Check(hit.triangleIndex == 0 || hit.triangleIndex == 1, "triangle index on front quad");

    // Normal offset pushes attachment point toward ray origin.
    const Vec3 attached = ComputeSurfaceAttachPoint(hit, 0.5f);
    Check(Near(attached.z, 1.5), "normal offset prevents interpenetration");

    // Ray pointing away misses.
    const SurfaceHit miss = PickIndexedMesh({{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f}},
                                            verts.data(), verts.size(), indices.data(), indices.size(), true);
    Check(!miss.hit, "ray pointing away misses");

    // Single-sided backface culling skips a quad whose winding normal points along +Z (away from ray origin).
    const SurfaceHit culled = PickIndexedMesh(ray, verts.data(), verts.size(), indices.data(), indices.size(), false);
    Check(!culled.hit, "single-sided backface culling skips away-facing quad");
    // Reversed winding faces -Z (toward ray origin) and is hit in single-sided mode.
    const std::vector<uint32_t> facingRay = {0, 2, 1, 0, 3, 2};
    const SurfaceHit frontHit = PickIndexedMesh(ray, verts.data(), verts.size(), facingRay.data(), facingRay.size(), false);
    Check(frontHit.hit && Near(frontHit.distance, 2.0), "single-sided front-facing quad hits");

    // Zero direction & NaN origin rejected safely.
    Check(!PickIndexedMesh({{0, 0, 0}, {0, 0, 0}}, verts.data(), verts.size(), indices.data(), indices.size()).hit,
          "zero ray direction rejected");
    Check(!PickIndexedMesh({{std::numeric_limits<float>::quiet_NaN(), 0, 0}, {0, 0, 1}},
                           verts.data(), verts.size(), indices.data(), indices.size()).hit,
          "NaN ray origin rejected");
    std::cout << "PASS viewport surface ray picking\n";
}
}  // namespace

int main() {
    try {
        TestVideoTimingMapping();
        TestSurfaceRayPick();
        std::cout << "PASS surface_and_video_timing_tests\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << '\n';
        return 1;
    }
}
