#include "software_bvh_common.hlsli"

// Inlining every leaf test at every visibility call site overwhelms WARP's
// first-dispatch JIT. Hardware compute benefits from the unrolled loop.
#ifdef WARP_TRACE
#define BVH_LEAF_LOOP [loop]
#else
#define BVH_LEAF_LOOP [unroll]
#endif

StructuredBuffer<BvhBounds> softwareNodes : register(t2, space1);
StructuredBuffer<BvhTriangle> softwareTriangles : register(t3, space1);

static const uint softwareNearest = 0;
static const uint softwareStochastic = 1;
static const uint softwareVisibility = 2;
static const uint softwareThickness = 3;

struct SoftwareHit
{
    uint material, primitive;
    float distance;
    float2 bary;
};

bool IntersectBounds(BvhBounds bounds, float3 origin, float3 reciprocal, float nearest, float farthest)
{
    float3 t0 = (bounds.minimum - origin) * reciprocal;
    float3 t1 = (bounds.maximum - origin) * reciprocal;
    float3 lower = min(t0, t1), upper = max(t0, t1);
    float entry = max(nearest, max(lower.x, max(lower.y, lower.z)));
    float exit = min(farthest, min(upper.x, min(upper.y, upper.z)));
    return all(bounds.minimum <= bounds.maximum) && entry <= exit;
}

bool IntersectTriangle(BvhTriangle primitive, float3 origin, float3 direction, float minimum, float maximum,
                       out float distance, out float2 bary)
{
    distance = 0;
    bary = 0;
    float3 p = cross(direction, primitive.edge2);
    float determinant = dot(primitive.edge1, p);
    if (abs(determinant) < 1e-12) return false;
    float inverse = rcp(determinant);
    float3 offset = origin - primitive.a;
    bary.x = dot(offset, p) * inverse;
    float3 q = cross(offset, primitive.edge1);
    bary.y = dot(direction, q) * inverse;
    if (any(bary < 0) || bary.x + bary.y > 1) return false;
    distance = dot(primitive.edge2, q) * inverse;
    return distance >= minimum && distance <= maximum;
}

// With an implicit binary heap, each missed node can skip its entire
// subtree without a per-ray stack or an arbitrary traversal limit.
uint NextSubtree(uint node)
{
    while ((node & 1u) != 0 && node > 1) node >>= 1;
    return node == 1 ? 0 : node + 1;
}

bool TraceBvh(float3 origin, float3 direction, float nearest, float length, uint mode, uint requiredMaterial, ShadowCorrection correction,
              inout uint seed, out SoftwareHit hit, out float transmission)
{
    uint count, stride;
    softwareNodes.GetDimensions(count, stride);
    uint leafBase = count / 2;
    float3 reciprocal = (2 * step(0, direction) - 1) / max(abs(direction), 1e-19);
    transmission = 1;
    hit = (SoftwareHit)0;
    hit.primitive = 0xffffffffu;
    hit.distance = length;
    for (uint node = 1; node != 0;)
    {
        if (!IntersectBounds(softwareNodes[node], origin, reciprocal, nearest, hit.distance))
        {
            node = NextSubtree(node);
            continue;
        }
        if (node < leafBase)
        {
            node *= 2;
            continue;
        }

        uint first = (node - leafBase) * bvhLeafSize;
        BVH_LEAF_LOOP for (uint i = 0; i < bvhLeafSize; ++i)
        {
            BvhTriangle tri = softwareTriangles[first + i];
            if (tri.primitive == 0xffffffffu ||
                (mode == softwareThickness && (tri.material != requiredMaterial || tri.primitive == correction.primitive)))
                continue;
            float distance;
            float2 bary;
            if (!IntersectTriangle(tri, origin, direction, nearest, hit.distance, distance, bary)) continue;
            if (mode == softwareVisibility &&
                SkipSmoothShadowHit(correction, tri.material, tri.primitive, bary, distance, direction))
                continue;
            if (mode == softwareVisibility && !(materials[tri.material].shadowFlags & materialCastsSelfShadow))
                continue;
            float opacity = Opacity(tri.material, tri.primitive, bary);
            if (mode == softwareVisibility)
            {
                transmission *= 1 - opacity;
                if (transmission <= 1.0 / 255.0)
                {
                    transmission = 0;
                    return false;
                }
                continue;
            }
            if (opacity <= 0 || (mode == softwareThickness && opacity < .5) ||
                (mode == softwareStochastic && opacity < 1 && Uniform(seed) >= opacity))
                continue;
            hit.material = tri.material;
            hit.primitive = tri.primitive;
            hit.distance = distance;
            hit.bary = bary;
        }
        node = NextSubtree(node);
    }
    return hit.primitive != 0xffffffffu;
}

void TraceBvhLayers(float3 origin, float3 direction, float length, CoplanarReference reference,
                    inout CoplanarLayers layers)
{
    uint count, stride;
    softwareNodes.GetDimensions(count, stride);
    uint leafBase = count / 2;
    float3 reciprocal = (2 * step(0, direction) - 1) / max(abs(direction), 1e-19);
    for (uint node = 1; node != 0;)
    {
        if (!IntersectBounds(softwareNodes[node], origin, reciprocal, reference.minDistance, length))
        {
            node = NextSubtree(node);
            continue;
        }
        if (node < leafBase)
        {
            node *= 2;
            continue;
        }
        uint first = (node - leafBase) * bvhLeafSize;
        BVH_LEAF_LOOP for (uint i = 0; i < bvhLeafSize; ++i)
        {
            BvhTriangle tri = softwareTriangles[first + i];
            if (tri.primitive == 0xffffffffu || !ShareCameraLayers(reference.material, tri.material)) continue;
            float distance;
            float2 bary;
            if (IntersectTriangle(tri, origin, direction, reference.minDistance, length, distance, bary))
            {
                SurfaceHit hit = {tri.material, tri.primitive, bary, distance};
                AcceptCoplanarHit(reference, hit, layers);
            }
        }
        node = NextSubtree(node);
    }
}

#undef BVH_LEAF_LOOP
