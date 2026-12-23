#include "mikumikustudio/camera_projection.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <limits>

#ifdef _WIN32
#include "mikumikustudio/d3dx_dyn.hpp"
#endif

namespace {
namespace projection = mikumikustudio::camera_projection;

void Check(bool pass, const char* message) {
    if (pass) return;
    std::fprintf(stderr, "FAIL %s\n", message);
    std::exit(EXIT_FAILURE);
}

bool Near(float a, float b) {
    return std::fabs(a - b) <= 1e-6f * (1.0f + std::fabs(b));
}

constexpr float quarterTurn = 1.57079632679f;
constexpr float parentZ[16] = {0, 1, 0, 0, -1, 0, 0, 0, 0, 0, 1, 0, 10, -20, 30, 1};

void CheckOrbit() {
    const float focus[]{3, 4, 5}, eye[]{-1.5f, .25f, -45.f};
    float basis[16], world[16], view[16];
    Check(projection::OrbitWorldLH(focus, 0, 0, 0, nullptr, basis, world) &&
          projection::FixedViewLH(eye, view), "unattached camera");
    for (int i = 0; i < 16; ++i) {
        const bool translation = i >= 12 && i < 15;
        Check(basis[i] == float(i % 5 == 0), "neutral basis");
        Check(world[i] == (translation ? -focus[i - 12] : basis[i]), "focus translation");
        Check(view[i] == (translation ? -eye[i - 12] : basis[i]), "eye translation");
    }
    Check(projection::OrbitWorldLH(focus, 0, 0, 0, parentZ, basis, world) &&
          basis[1] == -1 && basis[4] == 1 && world[12] == -4 && world[13] == 3 && world[14] == -5,
          "parent transpose and no duplicate parent translation");
    Check(projection::OrbitWorldLH(focus, 0, 0, quarterTurn, parentZ, basis, world) &&
          Near(basis[0], 1.f) && Near(basis[5], 1.f) && Near(world[12], -3.f) && Near(world[13], -4.f),
          "roll cancels parent basis");
    Check(projection::OrbitWorldLH(focus, quarterTurn, quarterTurn, 0, nullptr, basis, world) &&
          Near(basis[1], 1.f) && Near(basis[6], 1.f) && Near(basis[8], 1.f),
          "yaw precedes pitch for row vectors");
    Check(projection::OrbitWorldLH(focus, quarterTurn, quarterTurn, quarterTurn, parentZ, basis, world) &&
          Near(basis[2], -1.f) && Near(basis[4], -1.f) && Near(basis[9], 1.f),
          "parent precedes yaw, pitch and roll");
    for (int i = 0; i < 3; ++i) {
        Check(Near(focus[0] * world[i] + focus[1] * world[i+4] + focus[2] * world[i+8] + world[i+12], 0.f),
              "pivot maps to the origin");
    }
}

void CheckStandardView() {
    const float focus[]{1.25f, -2.f, .75f};
    const float eye[]{-1.5f, .25f, -45.f};
    for (const float* parent : {static_cast<const float*>(nullptr), parentZ}) {
        float basis[16], world[16], fixed[16], expected[16]{}, actual[16]{};
        Check(projection::OrbitWorldLH(focus, .3f, -.7f, 1.1f, parent, basis, world) &&
              projection::FixedViewLH(eye, fixed) &&
              projection::StandardViewLH(focus, eye, .3f, -.7f, 1.1f, parent, actual),
              "standard view builds");
        for (int r = 0; r < 4; ++r)
            for (int c = 0; c < 4; ++c)
                for (int k = 0; k < 4; ++k) expected[r * 4 + c] += world[r * 4 + k] * fixed[k * 4 + c];
        for (int i = 0; i < 16; ++i) Check(Near(actual[i], expected[i]), "standard view matches W*V");
    }
}

void CheckAnchoredPinch() {
    for (bool ortho : {false, true}) {
        float d = 0.f, ex = 0.f, ey = 0.f;
        const float dist = -20.f, fov = 60.f, aspect = 1.5f;
        // Pure pan moves camera opposite to screen shift.
        Check(projection::ApplyAnchoredPinch(dist, fov, aspect, ortho, 0.f, 0.f, 0.5f, -0.25f, 1.f,
                                             0.05f, 10000.f, d, ex, ey), "pure pan");
        Check(Near(d, dist) && ex < 0.f && ey > 0.f, "pure pan direction and distance");

        // Pure pinch at anchor keeps anchor point fixed at focus plane.
        const float anchorX = 0.4f, anchorY = -0.3f, ratio = 2.0f;
        Check(projection::ApplyAnchoredPinch(dist, fov, aspect, ortho, anchorX, anchorY, 0.f, 0.f, ratio,
                                             0.05f, 10000.f, d, ex, ey), "pure pinch");
        Check(Near(d, dist / ratio), "pinch scales distance");
        float oldUx = 0.f, oldUy = 0.f, newUx = 0.f, newUy = 0.f;
        Check(projection::UnitsPerNdc(dist, fov, aspect, ortho, oldUx, oldUy) &&
              projection::UnitsPerNdc(d, fov, aspect, ortho, newUx, newUy), "units per ndc");
        const float px = anchorX * oldUx, py = anchorY * oldUy;
        Check(Near((px - ex) / newUx, anchorX) && Near((py - ey) / newUy, anchorY),
              "pinch anchor stays fixed at focus plane");

        // Combined pan + pinch maps anchor to anchor + delta.
        const float dx = 0.25f, dy = -0.15f;
        Check(projection::ApplyAnchoredPinch(dist, fov, aspect, ortho, anchorX, anchorY, dx, dy, ratio,
                                             0.05f, 10000.f, d, ex, ey), "combined pan+pinch");
        Check(Near((px - ex) / newUx, anchorX + dx) && Near((py - ey) / newUy, anchorY + dy),
              "combined pan+pinch maps anchor to shifted center");
    }
    // Positive distance sign preserved and clamping applied.
    float d = 0.f, ex = 0.f, ey = 0.f;
    Check(projection::ApplyAnchoredPinch(10.f, 45.f, 1.f, false, 0.f, 0.f, 0.f, 0.f, 1000.f,
                                         0.5f, 50.f, d, ex, ey) && Near(d, 0.5f),
          "positive distance clamp min");
    Check(projection::ApplyAnchoredPinch(-10.f, 45.f, 1.f, false, 0.f, 0.f, 0.f, 0.f, 0.001f,
                                         0.5f, 50.f, d, ex, ey) && Near(d, -50.f),
          "negative distance clamp max");
    const float nan = std::numeric_limits<float>::quiet_NaN();
    Check(!projection::ApplyAnchoredPinch(0.f, 45.f, 1.f, false, 0.f, 0.f, 0.f, 0.f, 1.f, 0.5f, 50.f, d, ex, ey) &&
          !projection::ApplyAnchoredPinch(-10.f, 45.f, 1.f, false, nan, 0.f, 0.f, 0.f, 1.f, 0.5f, 50.f, d, ex, ey) &&
          !projection::ApplyAnchoredPinch(-10.f, 45.f, 1.f, false, 0.f, 0.f, 0.f, 0.f, 0.f, 0.5f, 50.f, d, ex, ey),
          "invalid anchored pinch rejected");
}

void CheckObservation() {
    for (bool perspective : {false, true}) {
        float m[16], original[16];
        Check(perspective ? projection::PerspectiveLH(55.f, 1.75f, m)
                          : projection::OrthographicLH(-12.f, 1.75f, m), "base projection");
        std::copy_n(m, 16, original);
        Check(projection::ApplyObservation(m, 2.f, -.25f, .5f), "pan and zoom");
        for (int i = 0; i < 16; i += 4)
            Check(m[i+2] == original[i+2] && m[i+3] == original[i+3], "unchanged clip depth and w");
        for (float z : {5.f, 40.f}) {
            const float w = z * m[11] + m[15];
            Check(Near((m[0] + z * m[8] + m[12]) / w, 2.f * original[0] / w - .25f) &&
                  Near((m[5] + z * m[9] + m[13]) / w, 2.f * original[5] / w + .5f),
                  "screen offset is independent of depth");
        }
    }
}

void CheckMatrices() {
    float m[16];
    std::fill_n(m, 16, 3.0f);
    Check(projection::PerspectiveLH(90.0f, 2.0f, m), "perspective");
    for (int i = 0; i != 16; ++i) {
        if (i != 0 && i != 5 && i != 10 && i != 11 && i != 14)
            Check(m[i] == 0.0f, "perspective zero entries");
    }
    // For a row vector (x,y,z,1), w' = z. At z=3 the top right corner
    // of this frustum is (6,3,3), and the depth range is [0,1].
    Check(m[11] == 1.0f && Near(6.0f * m[0] / 3.0f, 1.0f) &&
          Near(m[5], 1.0f), "perspective frustum");
    Check(Near(m[10] + m[14], 0.0f) &&
          Near((100000.0f * m[10] + m[14]) / 100000.0f, 1.0f), "LH depth");
    Check(projection::PerspectiveLH(60.0f, 1.0f, m) &&
          Near(m[0], std::sqrt(3.0f)) && m[0] == m[5], "vertical FOV in degrees");

    for (float distance : {-40.0f, 40.0f}) {
        Check(projection::OrthographicLH(distance, 2.0f, m), "orthographic");
        const float x = distance < 0 ? 0.05f : -0.05f;
        Check(m[0] == x && m[5] == x * 2.0f && m[10] == 0.0013f && m[15] == 1.0f,
              "signed orthographic scale and fixed depth");
        for (int i = 0; i != 16; ++i)
            if (i % 5) Check(m[i] == 0.0f, "orthographic zero entries");
    }
}

void CheckInvalidInputs() {
    using Limits = std::numeric_limits<float>;
    const float nan = Limits::quiet_NaN(), inf = Limits::infinity();
    const float tiny = Limits::denorm_min();
    float m[16];
    std::fill_n(m, 16, 7.0f);
    for (float aspect : {0.0f, -1.0f, inf, -inf, nan, tiny}) {
        Check(!projection::PerspectiveLH(45.0f, aspect, m), "invalid perspective aspect");
        Check(!projection::OrthographicLH(-40.0f, aspect, m), "invalid orthographic aspect");
    }
    for (float fov : {0.0f, -1.0f, 180.0f, 270.0f, inf, -inf, nan, tiny})
        Check(!projection::PerspectiveLH(fov, 1.0f, m), "invalid FOV");
    for (float distance : {0.0f, -0.0f, inf, -inf, nan, tiny, -tiny})
        Check(!projection::OrthographicLH(distance, 1.0f, m), "invalid distance");
    Check(!projection::OrthographicLH(-1.0f, (Limits::max)(), m), "scale overflow");
    Check(!projection::PerspectiveLH(45.0f, 1.0f, nullptr) &&
          !projection::OrthographicLH(-40.0f, 1.0f, nullptr), "null output");
    const float focus[]{1, 2, 3}, invalid[]{0, nan, 1}, huge[]{0, 0, (Limits::max)()};
    float world[16], attachment[16]{};
    std::fill_n(world, 16, 9.f);
    attachment[9] = inf;
    Check(!projection::OrbitWorldLH(invalid, 0, 0, 0, nullptr, m, world) &&
          !projection::OrbitWorldLH(focus, nan, 0, 0, nullptr, m, world) &&
          !projection::OrbitWorldLH(focus, 0, inf, 0, nullptr, m, world) &&
          !projection::OrbitWorldLH(focus, 0, 0, -inf, nullptr, m, world) &&
          !projection::OrbitWorldLH(focus, 0, 0, 0, attachment, m, world), "nonfinite orbit");
    attachment[9] = (Limits::max)();
    Check(!projection::OrbitWorldLH(focus, 0, 0, 0, attachment, m, world), "world translation overflow");
    Check(!projection::OrbitWorldLH(nullptr, 0, 0, 0, nullptr, m, world) &&
          !projection::OrbitWorldLH(focus, 0, 0, 0, nullptr, nullptr, world) &&
          !projection::OrbitWorldLH(focus, 0, 0, 0, nullptr, m, nullptr) &&
          !projection::OrbitWorldLH(focus, 0, 0, 0, nullptr, m, m), "invalid orbit buffers");
    Check(!projection::FixedViewLH(invalid, m) && !projection::FixedViewLH(huge, m) &&
          !projection::FixedViewLH(nullptr, m) && !projection::FixedViewLH(focus, nullptr),
          "nonfinite or degenerate view");
    Check(!projection::ApplyObservation(nullptr, 1, 0, 0) && !projection::ApplyObservation(m, 0, 0, 0) &&
          !projection::ApplyObservation(m, -1, 0, 0) && !projection::ApplyObservation(m, 1, inf, 0) &&
          !projection::ApplyObservation(m, 1, 0, nan) && !projection::ApplyObservation(m, (Limits::max)(), 0, 0),
          "invalid observation or clip overflow");
    for (float v : m) Check(v == 7.0f, "invalid inputs preserve previous matrix");
    for (float v : world) Check(v == 9.f, "invalid inputs preserve world");
}

#ifdef _WIN32
void CheckD3DX() {
    namespace d3dx = mikumikustudio::d3dx;
    auto& api = d3dx::Get();
    if (!api.Load()) {
        std::puts("SKIP D3DX comparison (runtime unavailable)");
        return;
    }
    using Matrix = d3dx::D3DXMATRIXF;
    const auto compare = [](const float actual[16], const Matrix& expected, const char* label) {
        for (int i = 0; i < 16; ++i)
            Check(Near(actual[i], expected.m[i / 4][i % 4]), label);
    };
    const float affine[16] = {1.25f,.25f,0,0, 0,.5f,-.125f,0, .75f,0,1.5f,0, -2,3,4,1};
    const float* parents[] = {nullptr, parentZ, affine};
    const float angles[][3] = {{0,0,0}, {quarterTurn,0,0}, {.3f,-.7f,1.1f}, {-1.2f,.5f,-.25f}};
    const float focus[]{1.25f,-2.f,.75f};
    for (const auto* parent : parents) {
        for (const auto& a : angles) {
            Matrix translation{}, x{}, y{}, z{}, attachment{}, rotation{}, world{};
            api.translation(&translation, -focus[0], -focus[1], -focus[2]);
            api.rotY(&y, a[0]);
            api.rotX(&x, a[1]);
            api.multiply(&rotation, &y, &x);
            api.rotZ(&z, a[2]);
            api.multiply(&rotation, &rotation, &z);
            for (int i = 0; i < 4; ++i) attachment.m[i][i] = 1.f;
            if (parent) {
                for (int row = 0; row < 3; ++row)
                    for (int col = 0; col < 3; ++col)
                        attachment.m[row][col] = parent[col * 4 + row];
            }
            api.multiply(&rotation, &attachment, &rotation);
            api.multiply(&world, &translation, &rotation);
            float actualBasis[16], actualWorld[16];
            Check(projection::OrbitWorldLH(focus, a[0], a[1], a[2], parent, actualBasis, actualWorld),
                  "CPU camera world");
            compare(actualBasis, rotation, "D3DX rotation parity");
            compare(actualWorld, world, "D3DX world parity");
        }
    }
    const float eyes[][3] = {{0,0,-45}, {5.5f,-3.f,-12.375f}, {-3.75f,2.f,4.75f}, {0,0,0}};
    for (const auto& eye : eyes) {
        const float at[] = {eye[0], eye[1], eye[2] + 80.f}, up[] = {0,1,0};
        Matrix expected{};
        float actual[16];
        Check(api.lookAtLH(&expected, eye, at, up) && projection::FixedViewLH(eye, actual), "fixed view");
        compare(actual, expected, "D3DX view parity");
    }
    std::puts("PASS D3DX 12 rotation/world pairs and 4 fixed views");
    for (float degrees : {1.0f, 30.0f, 45.125f, 72.0f, 90.0f, 125.0f, 179.0f}) {
        const float radians = static_cast<float>(static_cast<double>(degrees) * 0.01745329238474369);
        Check(projection::FovRadians(degrees) == radians, "timeline angle precision");
        for (float aspect : {9.0f / 16, 1.0f, 4.0f / 3, 16.0f / 9}) {
            d3dx::D3DXMATRIXF expected{};
            Check(api.perspectiveFovLH(&expected, radians, aspect, 1.0f, 100000.0f) != nullptr,
                  "D3DXMatrixPerspectiveFovLH");
            float actual[16];
            Check(projection::PerspectiveLH(degrees, aspect, actual), "CPU projection");
            compare(actual, expected, "D3DX perspective parity");
            Matrix scale{}, pan{};
            api.scaling(&scale, 1.25f, 1.25f, 1.f);
            api.translation(&pan, -.5f, .125f, 0.f);
            api.multiply(&expected, &expected, &scale);
            api.multiply(&expected, &expected, &pan);
            Check(projection::ApplyObservation(actual, 1.25f, -.5f, .125f), "CPU clip observation");
            compare(actual, expected, "D3DX observation parity");
        }
    }
    std::puts("PASS D3DX perspective comparison and observation (28 pairs)");
}
#endif
}  // namespace

int main() {
    CheckMatrices();
    CheckOrbit();
    CheckStandardView();
    CheckAnchoredPinch();
    CheckObservation();
    CheckInvalidInputs();
    std::puts("PASS CPU camera projection");
#ifdef _WIN32
    CheckD3DX();
#endif
}
