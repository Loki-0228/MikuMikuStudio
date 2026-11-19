#ifndef MMS_SOFTWARE_BVH_COMMON
#define MMS_SOFTWARE_BVH_COMMON
struct BvhBounds
{
    float3 minimum, maximum;
};

struct BvhTriangle
{
    float3 a; uint material;
    float3 edge1; uint primitive;
    float3 edge2; uint pad;
};

static const uint bvhLeafSize = 4;
#endif
