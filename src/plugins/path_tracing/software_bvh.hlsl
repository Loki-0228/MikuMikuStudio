#include "software_bvh_common.hlsli"

cbuffer Build : register(b0)
{
    uint triangleCount, paddedCount, strideBytes, materialCount;
    uint sortLevel, sortStride, nodeLevel, gridWidth;
    uint materialStride, sparse;
};

ByteAddressBuffer positions : register(t0);
ByteAddressBuffer triangleIndices : register(t1);
ByteAddressBuffer materialStarts : register(t2);
RWStructuredBuffer<uint> bounds : register(u0);
RWStructuredBuffer<uint2> keys : register(u1);
RWStructuredBuffer<BvhBounds> nodes : register(u2);
RWStructuredBuffer<BvhTriangle> triangles : register(u3);

static const uint tileSize = 256;
groupshared uint2 tile[tileSize];
groupshared uint3 tileMin[tileSize], tileMax[tileSize];

uint FloatKey(float value)
{
    uint bits = asuint(value);
    return bits ^ ((bits & 0x80000000u) != 0 ? 0xffffffffu : 0x80000000u);
}

float KeyFloat(uint bits)
{
    return asfloat(bits ^ ((bits & 0x80000000u) != 0 ? 0x80000000u : 0xffffffffu));
}

float3 Position(uint index) { return asfloat(positions.Load3(index * strideBytes)); }

// Build over a dense list of the declared ranges only. Keep absolute primitive
// indices in leaves so all later hit, UV and opacity reads use the host buffer.
uint MaterialAt(uint primitive, uint fieldOffset)
{
    uint index = primitive * 3, low = 0, high = materialCount;
    while (high - low > 1)
    {
        uint mid = low + (high - low) / 2;
        if (materialStarts.Load(mid * materialStride + fieldOffset) <= index) low = mid;
        else high = mid;
    }
    return low;
}

uint SourcePrimitive(uint primitive)
{
    if (!sparse) return primitive;
    uint material = MaterialAt(primitive, 4);
    uint2 starts = materialStarts.Load2(material * materialStride);
    return primitive + (starts.x - starts.y) / 3;
}

void ReadPositions(uint primitive, out float3 a, out float3 b, out float3 c)
{
    uint3 indices = triangleIndices.Load3(primitive * 12u);
    a = Position(indices.x);
    b = Position(indices.y);
    c = Position(indices.z);
}

bool TriangleFinite(float3 a, float3 b, float3 c)
{
    return all(isfinite(a)) && all(isfinite(b)) && all(isfinite(c));
}

uint3 CenterKey(float3 a, float3 b, float3 c)
{
    float3 center = (a + b + c) / 3;
    return uint3(FloatKey(center.x), FloatKey(center.y), FloatKey(center.z));
}

[numthreads(8,1,1)]
void ResetBounds(uint i : SV_GroupIndex)
{
    if (i < 6) bounds[i] = i < 3 ? 0xffffffffu : 0;
}

[numthreads(256,1,1)]
void FindBounds(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint i = (group.y * gridWidth + group.x) * tileSize + lane;
    uint3 lower = 0xffffffffu, upper = 0;
    if (i < triangleCount)
    {
        float3 a, b, c;
        ReadPositions(SourcePrimitive(i), a, b, c);
        if (TriangleFinite(a,b,c)) lower = upper = CenterKey(a,b,c);
    }
    tileMin[lane] = lower;
    tileMax[lane] = upper;
    GroupMemoryBarrierWithGroupSync();
    for (uint step = tileSize / 2; step > 0; step >>= 1)
    {
        if (lane < step)
        {
            tileMin[lane] = min(tileMin[lane], tileMin[lane + step]);
            tileMax[lane] = max(tileMax[lane], tileMax[lane + step]);
        }
        GroupMemoryBarrierWithGroupSync();
    }
    if (lane == 0)
    {
        InterlockedMin(bounds[0], tileMin[0].x);
        InterlockedMin(bounds[1], tileMin[0].y);
        InterlockedMin(bounds[2], tileMin[0].z);
        InterlockedMax(bounds[3], tileMax[0].x);
        InterlockedMax(bounds[4], tileMax[0].y);
        InterlockedMax(bounds[5], tileMax[0].z);
    }
}

uint ExpandMorton(uint v)
{
    v = (v | (v << 16)) & 0x030000ffu;
    v = (v | (v << 8)) & 0x0300f00fu;
    v = (v | (v << 4)) & 0x030c30c3u;
    return (v | (v << 2)) & 0x09249249u;
}

[numthreads(256,1,1)]
void MakeKeys(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint i = (group.y * gridWidth + group.x) * tileSize + lane;
    if (i >= paddedCount) return;
    uint2 key = uint2(0xffffffffu, i);
    if (i < triangleCount)
    {
        float3 a, b, c;
        key.y = SourcePrimitive(i);
        ReadPositions(key.y, a, b, c);
        if (TriangleFinite(a,b,c))
        {
            float3 low = float3(KeyFloat(bounds[0]), KeyFloat(bounds[1]), KeyFloat(bounds[2]));
            float3 high = float3(KeyFloat(bounds[3]), KeyFloat(bounds[4]), KeyFloat(bounds[5]));
            float3 uv = ((a+b+c) / 3 - low) / max(high - low, 1e-8);
            uint3 p = uint3(saturate(uv) * 1023);
            key.x = ExpandMorton(p.x) | (ExpandMorton(p.y) << 1) | (ExpandMorton(p.z) << 2);
        }
    }
    keys[i] = key;
}

bool LessKey(uint2 a, uint2 b) { return a.x < b.x || (a.x == b.x && a.y < b.y); }

[numthreads(256,1,1)]
void SortTile(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint block = (group.y * gridWidth + group.x) * tileSize;
    uint i = block + lane;
    tile[lane] = i < paddedCount ? keys[i] : uint2(0xffffffffu, i);
    GroupMemoryBarrierWithGroupSync();
    uint first = sortLevel == 0 ? 2 : sortLevel;
    uint last = sortLevel == 0 ? tileSize : sortLevel;
    for (uint size = first; size <= last; size <<= 1)
    {
        for (uint step = min(size >> 1, tileSize >> 1); step > 0; step >>= 1)
        {
            uint other = lane ^ step;
            if (lane < other)
            {
                uint2 a = tile[lane], b = tile[other];
                if (LessKey(b, a) == ((i & size) == 0))
                {
                    tile[lane] = b;
                    tile[other] = a;
                }
            }
            GroupMemoryBarrierWithGroupSync();
        }
    }
    if (i < paddedCount) keys[i] = tile[lane];
}

[numthreads(256,1,1)]
void MergeKeys(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint pair = (group.y * gridWidth + group.x) * tileSize + lane;
    if (pair >= paddedCount / 2) return;
    uint i = (pair / sortStride) * (2 * sortStride) + pair % sortStride;
    uint j = i + sortStride;
    uint2 a = keys[i], b = keys[j];
    if (LessKey(b, a) == ((i & sortLevel) == 0))
    {
        keys[i] = b;
        keys[j] = a;
    }
}

[numthreads(256,1,1)]
void MakeLeaves(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint leaf = (group.y * gridWidth + group.x) * tileSize + lane;
    uint leafBase = paddedCount / bvhLeafSize;
    if (leaf >= leafBase) return;
    BvhBounds node;
    node.minimum = 3.402823466e+38f;
    node.maximum = -3.402823466e+38f;
    for (uint i = 0; i < bvhLeafSize; ++i)
    {
        uint sorted = leaf * bvhLeafSize + i;
        uint2 key = keys[sorted];
        BvhTriangle tri = (BvhTriangle)0;
        tri.primitive = 0xffffffffu;
        if (key.x != 0xffffffffu)
        {
            float3 a, b, c;
            ReadPositions(key.y, a, b, c);
            tri.a = a;
            tri.edge1 = b - a;
            tri.edge2 = c - a;
            tri.primitive = key.y;
            tri.material = MaterialAt(key.y, 0);
            node.minimum = min(node.minimum, min(a, min(b,c)));
            node.maximum = max(node.maximum, max(a, max(b,c)));
        }
        triangles[sorted] = tri;
    }
    nodes[leafBase + leaf] = node;
}

[numthreads(256,1,1)]
void MergeNodes(uint3 group : SV_GroupID, uint lane : SV_GroupIndex)
{
    uint i = (group.y * gridWidth + group.x) * tileSize + lane;
    if (i >= nodeLevel) return;
    uint node = nodeLevel + i;
    BvhBounds a = nodes[node * 2], b = nodes[node * 2 + 1];
    BvhBounds result;
    result.minimum = min(a.minimum, b.minimum);
    result.maximum = max(a.maximum, b.maximum);
    nodes[node] = result;
}
