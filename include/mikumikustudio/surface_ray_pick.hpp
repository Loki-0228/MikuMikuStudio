#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>

namespace mikumikustudio::surface_pick {

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

struct Ray {
    Vec3 origin{};
    Vec3 direction{};  // need not be unit length; normalized internally
};

struct SurfaceHit {
    bool hit = false;
    float distance = std::numeric_limits<float>::infinity();
    Vec3 position{};
    Vec3 normal{};  // unit normal oriented toward the ray origin when possible
    uint32_t triangleIndex = UINT32_MAX;
    float u = 0.0f;
    float v = 0.0f;
};

inline Vec3 Sub(const Vec3& a, const Vec3& b) noexcept {
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

inline Vec3 Add(const Vec3& a, const Vec3& b) noexcept {
    return {a.x + b.x, a.y + b.y, a.z + b.z};
}

inline Vec3 Scale(const Vec3& v, float s) noexcept {
    return {v.x * s, v.y * s, v.z * s};
}

inline float Dot(const Vec3& a, const Vec3& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

inline Vec3 Cross(const Vec3& a, const Vec3& b) noexcept {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

inline bool Finite(const Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

inline bool Normalize(const Vec3& in, Vec3& out) noexcept {
    if (!Finite(in)) return false;
    const double n2 = double(in.x) * in.x + double(in.y) * in.y + double(in.z) * in.z;
    if (!(n2 > 1e-12) || !std::isfinite(n2)) return false;
    const double inv = 1.0 / std::sqrt(n2);
    out = {static_cast<float>(in.x * inv), static_cast<float>(in.y * inv), static_cast<float>(in.z * inv)};
    return true;
}

// Moller-Trumbore ray-triangle intersection.
// Returns true and writes distance t (>= minDistance), barycentric (u, v), and
// normalized triangle normal (flipped to face the ray when doubleSided == true).
inline bool IntersectTriangle(const Ray& normalizedRay,
                              const Vec3& v0, const Vec3& v1, const Vec3& v2,
                              bool doubleSided, float minDistance, float maxDistance,
                              float& outT, float& outU, float& outV, Vec3& outNormal) noexcept {
    constexpr float kEps = 1e-6f;
    const Vec3 edge1 = Sub(v1, v0);
    const Vec3 edge2 = Sub(v2, v0);
    const Vec3 pvec = Cross(normalizedRay.direction, edge2);
    const float det = Dot(edge1, pvec);
    if (doubleSided) {
        if (std::fabs(det) < kEps) return false;
    } else {
        if (det < kEps) return false;
    }
    const float invDet = 1.0f / det;
    const Vec3 tvec = Sub(normalizedRay.origin, v0);
    const float u = Dot(tvec, pvec) * invDet;
    if (u < -kEps || u > 1.0f + kEps) return false;
    const Vec3 qvec = Cross(tvec, edge1);
    const float v = Dot(normalizedRay.direction, qvec) * invDet;
    if (v < -kEps || u + v > 1.0f + kEps) return false;
    const float t = Dot(edge2, qvec) * invDet;
    if (!(t >= minDistance && t <= maxDistance) || !std::isfinite(t)) return false;
    Vec3 normal{};
    if (!Normalize(Cross(edge1, edge2), normal)) return false;
    if (doubleSided && Dot(normal, normalizedRay.direction) > 0.0f) {
        normal = Scale(normal, -1.0f);
    }
    outT = t;
    outU = u;
    outV = v;
    outNormal = normal;
    return true;
}

// Finds the closest ray-mesh hit against an indexed triangle buffer.
inline SurfaceHit PickIndexedMesh(const Ray& ray,
                                  const Vec3* positions, size_t vertexCount,
                                  const uint32_t* indices, size_t indexCount,
                                  bool doubleSided = true,
                                  float minDistance = 1e-4f) noexcept {
    SurfaceHit best{};
    if (!positions || !indices || vertexCount < 3 || indexCount < 3) return best;
    if (!Finite(ray.origin)) return best;
    Vec3 dir{};
    if (!Normalize(ray.direction, dir)) return best;
    const Ray normRay{ray.origin, dir};
    const size_t triCount = indexCount / 3;
    for (size_t i = 0; i < triCount; ++i) {
        const uint32_t i0 = indices[i * 3 + 0];
        const uint32_t i1 = indices[i * 3 + 1];
        const uint32_t i2 = indices[i * 3 + 2];
        if (i0 >= vertexCount || i1 >= vertexCount || i2 >= vertexCount) continue;
        float t = 0.0f, u = 0.0f, v = 0.0f;
        Vec3 normal{};
        if (IntersectTriangle(normRay, positions[i0], positions[i1], positions[i2],
                              doubleSided, minDistance, best.distance, t, u, v, normal)) {
            best.hit = true;
            best.distance = t;
            best.position = Add(normRay.origin, Scale(normRay.direction, t));
            best.normal = normal;
            best.triangleIndex = static_cast<uint32_t>(i);
            best.u = u;
            best.v = v;
        }
    }
    return best;
}

// Computes world position for attaching a bone onto a picked surface point,
// offset along the surface normal to prevent clipping/interpenetration.
inline Vec3 ComputeSurfaceAttachPoint(const SurfaceHit& hit, float normalOffset = 0.0f) noexcept {
    if (!hit.hit || !std::isfinite(normalOffset)) return hit.position;
    return Add(hit.position, Scale(hit.normal, normalOffset));
}

}  // namespace mikumikustudio::surface_pick
