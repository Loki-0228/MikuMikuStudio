cbuffer Frame : register(b0)
{
    row_major float4x4 inverseWvp;
    float3 sunDirection;
    uint vertexStride;
    uint2 imageSize;
    uint2 environmentSize;
    float skyMultiplier;
    float skyIntensity;
    float hdrLighting;
    float hdrBackground;
    float hdrRotation;
    float hdrOffsetY;
    float sunIntensity;
    float exposure;
    uint samplesPerPixel;
    uint maxBounces;
    uint denoisePasses;
    uint lightCount;
    uint normalOffset;
    uint uvOffset;
    uint filterAxis;
    uint historyFrames;
    float3 sunColor;
    uint useHistory;
#ifdef RAY_RECONSTRUCTION
    row_major float4x4 currentWvp;
    row_major float4x4 previousWvp;
    float2 rrJitter;
#endif
};

struct Material
{
    uint firstIndex;
    uint packedFirstIndex;
    uint textureIndex;
    uint textureFlags;
    uint mode;
    float4 diffuse;
    float4 tintEmission;
    float4 pbr;
    float2 scattering;
    uint opaque, scatteringColor;
    uint toonTexture, sphereTexture, sphereMode, uv2Offset;
    uint layerGroup, alphaObject;
    // MMS_DX12_VIEWPORT_MATERIAL_*_SELF_SHADOW from the host material flags.
    uint shadowFlags;
    float shadowStrength, indirectStrength;
    uint fxPaths;
    float fxRoughness, fxIor, fxDispersion;
};

static const uint materialReceivesSelfShadow = 1u;
static const uint materialCastsSelfShadow = 2u;

#ifndef SOFTWARE_TRACE
RaytracingAccelerationStructure scene : register(t0);
#endif
ByteAddressBuffer vertices : register(t1);
ByteAddressBuffer indices : register(t2);
StructuredBuffer<float4> environment : register(t3);
StructuredBuffer<Material> materials : register(t4);
Texture2D<float4> baseTextures[] : register(t5);
struct SceneLight
{
    float3 position; uint type;
    float3 axisX; float width;
    float3 axisY; float height;
    float3 axisZ; float range;
    float3 color; float innerCos;
    float outerCos, cdf; uint iesOffset; float rimPower;
};
StructuredBuffer<SceneLight> sceneLights : register(t0, space1);
StructuredBuffer<float> photometry : register(t1, space1);
#ifdef LIGHTING_TAKEOVER
Texture2D<float4> fxRadianceAtlas : register(t4, space1);
static const uint fxRadianceMode = 256u;
static const uint fxTileShift = 9u;
static const uint fxPathsMode = 1u << 12;
static const uint fxReflection = 1u, fxSpecular = 2u, fxTransmission = 4u, fxBacklight = 8u;
#endif
SamplerState textureSampler : register(s0);
SamplerState clampSampler : register(s1);
RWStructuredBuffer<float3> image : register(u0);
RWStructuredBuffer<uint4> guideOutput : register(u1);
RWStructuredBuffer<float3> directOutput : register(u2);
struct HistoryPixel
{
    float3 indirect;
    float3 direct;
};
RWStructuredBuffer<HistoryPixel> history : register(u3);
// Shared across accumulation frames and reused by the converged composite.
RWStructuredBuffer<float2> layerOutput : register(u0, space1);
#ifdef RAY_RECONSTRUCTION
ByteAddressBuffer previousVertices : register(t2, space1);
RWTexture2D<float4> rrColor : register(u4);
RWTexture2D<float4> rrDiffuseAlbedo : register(u5);
RWTexture2D<float4> rrSpecularAlbedo : register(u6);
RWTexture2D<float4> rrNormalRoughness : register(u7);
RWTexture2D<float> rrDepth : register(u8);
RWTexture2D<float2> rrMotion : register(u9);
RWTexture2D<float> rrSpecularHitDistance : register(u10);
Texture2D<float4> rrResolved : register(t0, space2);
#endif
StructuredBuffer<float3> renderedImage : register(t0);
StructuredBuffer<uint4> guides : register(t1);
StructuredBuffer<float3> directImage : register(t1);
StructuredBuffer<float2> layerInfo : register(t2);
static const uint guideMixed = 0x80000000u;
static const uint guideLambert = 0x40000000u;
static const uint guideToon = 0x80000000u; // z, outside the 30-bit normal

uint Random(inout uint state)
{
    state = state * 747796405u + 2891336453u;
    uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
    return ((word >> 22u) ^ word) >> 8u;
}

float Uniform(inout uint state)
{
    return Random(state) / 16777216.0;
}

float2 ScatterSample(uint index, uint2 scramble)
{
    // A digitally shifted 2D Sobol sequence covers the first-bounce lobe
    // progressively, including across frame boundaries.
    uint2 bits = uint2(reversebits(index), 0);
    uint direction = 0x80000000u;
    for (; index != 0; index >>= 1u)
    {
        if (index & 1u) bits.y ^= direction;
        direction ^= direction >> 1u;
    }
    return float2((bits ^ scramble) >> 8u) / 16777216.0;
}

float3 DaylightSky(float3 direction)
{
    // The bridge mirrors the sky below the horizon. Use the Perez luminance
    // distribution for a clear sky (Preetham turbidity 2).
    direction.y = abs(direction.y);
    float cosGamma = clamp(dot(direction, sunDirection), -1, 1);
    float horizon = 1 - 0.7216 * exp(-0.2833 / max(direction.y, 0.001));
    float luminance = horizon * (1 + 5.2797 * exp(-2.3359 * acos(cosGamma)) + 0.2363 * cosGamma * cosGamma);
    // Keep the viewport sky pale and limit the circumsolar peak for diffuse
    // sampling. The direct sun is evaluated separately.
    float3 tint = lerp(float3(1.02, 1.0, 0.97), float3(0.78, 0.96, 1.22), direction.y);
    return tint * min(1.8, 0.95 * luminance);
}

float3 Environment(float3 direction, bool cameraRay)
{
    if (all(environmentSize > 0))
    {
        const float pi = 3.14159265;
        float2 uv = float2(frac(atan2(direction.z, direction.x) / (2 * pi) + 0.5 + hdrRotation),
                           saturate(acos(clamp(direction.y, -1, 1)) / pi * (1 - hdrOffsetY)));
        float2 texel = uv * environmentSize - 0.5;
        int2 base = int2(floor(texel));
        int width = int(environmentSize.x);
        int x0 = (base.x + width) % width;
        int x1 = (x0 + 1) % width;
        int y0 = clamp(base.y, 0, int(environmentSize.y) - 1) * width;
        int y1 = clamp(base.y + 1, 0, int(environmentSize.y) - 1) * width;
        float2 blend = frac(texel);
        return lerp(lerp(environment[y0 + x0].rgb, environment[y0 + x1].rgb, blend.x),
                    lerp(environment[y1 + x0].rgb, environment[y1 + x1].rgb, blend.x), blend.y)
               * (cameraRay ? hdrBackground : hdrLighting);
    }

    return DaylightSky(direction) * (cameraRay ? skyIntensity : skyMultiplier);
}

float3 CosineHemisphere(float3 normal, float2 samplePoint)
{
    float radiusSquared = samplePoint.x;
    float angle = samplePoint.y * 6.28318531;
    float radius = sqrt(radiusSquared);
    float3 reference = abs(normal.y) > 0.99 ? float3(1, 0, 0) : float3(0, 1, 0);
    float3 tangent = normalize(cross(reference, normal));
    float3 bitangent = cross(normal, tangent);
    return radius * (cos(angle) * tangent + sin(angle) * bitangent)
           + sqrt(1 - radiusSquared) * normal;
}

#ifndef SOFTWARE_TRACE
RayDesc Ray(float3 origin, float3 direction, float length)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.001;
    ray.TMax = length;
    return ray;
}
#endif

uint3 Triangle(Material material, uint primitive)
{
#ifdef SOFTWARE_TRACE
    return indices.Load3(primitive * 12);
#else
    return indices.Load3((material.firstIndex + primitive * 3) * 4);
#endif
}

float2 InterpolateUv(uint offset, uint3 index, float2 bary)
{
    float2 a = asfloat(vertices.Load2(index.x * vertexStride + offset));
    float2 b = asfloat(vertices.Load2(index.y * vertexStride + offset));
    float2 c = asfloat(vertices.Load2(index.z * vertexStride + offset));
    return a + (b - a) * bary.x + (c - a) * bary.y;
}

float4 BaseTexture(Material material, uint3 index, float2 bary)
{
    if (material.textureIndex == 0) return 1;
    float2 uv = InterpolateUv(uvOffset, index, bary);
    return baseTextures[NonUniformResourceIndex(material.textureIndex)].SampleLevel(textureSampler, uv, 0);
}

float3 DecodeSrgb(float3 color)
{
    return lerp(color / 12.92, pow((color + 0.055) / 1.055, 2.4), step(0.04045, color));
}

float3 EncodeSrgb(float3 color)
{
    return lerp(color * 12.92, 1.055 * pow(color, 1.0 / 2.4) - 0.055, step(0.0031308, color));
}

float3 MmdTextureColor(float3 color, bool isLinear)
{
    return isLinear ? EncodeSrgb(saturate(color)) : saturate(color);
}

float3 MmdMultiply(float3 color, float3 tint)
{
    return DecodeSrgb(EncodeSrgb(max(0, color)) * tint);
}

float3 MmdAddSphere(float3 radiance, float3 sphere)
{
    // The fixed-function stage adds the RGB texel before decoding. Keep any
    // light above display white available to the HDR exposure and tone curve.
    float3 base = saturate(radiance);
    return radiance + max(0, DecodeSrgb(saturate(EncodeSrgb(base) + sphere)) - base);
}

float3 ScatteringColor(Material material)
{
    uint color = material.scatteringColor;
    return DecodeSrgb(float3(color & 255u, (color >> 8u) & 255u, (color >> 16u) & 255u) / 255);
}

float3 SphereColor(Material material, float2 uv)
{
    float3 color = baseTextures[NonUniformResourceIndex(material.sphereTexture)].SampleLevel(textureSampler, uv, 0).rgb;
    return MmdTextureColor(color, (material.textureFlags & 4u) != 0);
}

float Opacity(uint geometry, uint primitive, float2 bary)
{
    Material material = materials[geometry];
    float a = saturate(material.diffuse.a * BaseTexture(material, Triangle(material, primitive), bary).a);
    return a <= 1.0 / 255.0 ? 0 : a;
}

float3 VertexPosition(uint index)
{
    return asfloat(vertices.Load3(index * vertexStride));
}

bool SamePosition(float3 a, float3 b)
{
    return all(abs(a - b) < 0.0001);
}

bool HasPosition(float3 position, float3 a, float3 b, float3 c)
{
    return SamePosition(position, a) || SamePosition(position, b) || SamePosition(position, c);
}

bool ShareLayerGroup(uint first, uint second)
{
    uint group = materials[first].layerGroup;
    return group != 0 && group == materials[second].layerGroup;
}

bool ShareCameraLayers(uint first, uint second)
{
    uint object = materials[first].alphaObject;
    return (object != 0 && object == materials[second].alphaObject) || ShareLayerGroup(first, second);
}

struct SurfaceHit
{
    uint material, primitive;
    float2 bary;
    float distance;
};

static const uint maxCoplanarLayers = 8;
struct CoplanarLayers
{
    SurfaceHit hits[maxCoplanarLayers];
    uint count;
};

void AddCoplanarHit(inout CoplanarLayers layers, SurfaceHit hit)
{
    uint row = 0;
    while (row < layers.count)
    {
        if (layers.hits[row].material <= hit.material) break;
        ++row;
    }
    if (row == maxCoplanarLayers) return;
    if (row < layers.count && layers.hits[row].material == hit.material)
    {
        if (hit.primitive < layers.hits[row].primitive) layers.hits[row] = hit;
        return;
    }
    layers.count = min(layers.count + 1, maxCoplanarLayers);
    for (uint i = layers.count - 1; i > row; --i) layers.hits[i] = layers.hits[i-1];
    layers.hits[row] = hit;
}

struct CoplanarReference
{
    float3 a, b, c;
    float minDistance;
    uint material;
};

void AcceptCoplanarHit(CoplanarReference reference, SurfaceHit hit, inout CoplanarLayers layers)
{
    if (hit.distance < reference.minDistance || !ShareCameraLayers(reference.material, hit.material)) return;
    uint3 index = Triangle(materials[hit.material], hit.primitive);
    if (!HasPosition(VertexPosition(index.x), reference.a, reference.b, reference.c) ||
        !HasPosition(VertexPosition(index.y), reference.a, reference.b, reference.c) ||
        !HasPosition(VertexPosition(index.z), reference.a, reference.b, reference.c) ||
        Opacity(hit.material, hit.primitive, hit.bary) == 0)
        return;
    AddCoplanarHit(layers, hit);
}

struct ShadowCorrection
{
    float3 normal;
    float range, facing;
    uint geometry, primitive;
    uint3 vertices;
};

bool SkipSmoothShadowHit(ShadowCorrection correction, uint geometry, uint primitive, float2 bary,
                        float distance, float3 direction)
{
    if (correction.range <= 0) return false;
    const bool sameGeometry = geometry == correction.geometry;
    if (!sameGeometry && !ShareLayerGroup(correction.geometry, geometry)) return false;
    if (sameGeometry && primitive == correction.primitive) return true;
    if (distance >= correction.range) return false;

    uint3 index = Triangle(materials[geometry], primitive);
    if (sameGeometry)
    {
        if (!any(index.x == correction.vertices) && !any(index.y == correction.vertices) &&
            !any(index.z == correction.vertices)) return false;
    }
    else
    {
        float3 a = VertexPosition(correction.vertices.x);
        float3 b = VertexPosition(correction.vertices.y);
        float3 c = VertexPosition(correction.vertices.z);
        if (!HasPosition(VertexPosition(index.x), a, b, c) &&
            !HasPosition(VertexPosition(index.y), a, b, c) &&
            !HasPosition(VertexPosition(index.z), a, b, c)) return false;
    }

    float3 a = asfloat(vertices.Load3(index.x * vertexStride + normalOffset));
    float3 b = asfloat(vertices.Load3(index.y * vertexStride + normalOffset));
    float3 c = asfloat(vertices.Load3(index.z * vertexStride + normalOffset));
    float3 normal = correction.facing * (a + (b - a) * bary.x + (c - a) * bary.y);
    // A nearby connected facet is a false blocker only if its interpolated
    // normal still faces the light and belongs to the same smooth surface.
    float lengthSquared = dot(normal, normal);
    return lengthSquared > 1e-8 && dot(normal, direction) > 0 &&
           dot(normal, correction.normal) > 0.9 * sqrt(lengthSquared);
}

#ifdef SOFTWARE_TRACE
#include "software_trace.hlsli"
#endif

float Visibility(float3 origin, float3 direction, float distance, ShadowCorrection correction)
{
#ifdef SOFTWARE_TRACE
    uint unusedSeed = 0;
    SoftwareHit unusedHit;
    float transmission;
    TraceBvh(origin, direction, .001, distance, softwareVisibility, 0, correction, unusedSeed, unusedHit, transmission);
    return transmission;
#else
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    uint flags = correction.range > 0 ? RAY_FLAG_FORCE_NON_OPAQUE : RAY_FLAG_NONE;
    query.TraceRayInline(scene, flags, 255, Ray(origin, direction, distance));
    float transmission = 1;
    while (query.Proceed())
    {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        uint geometry = query.CandidateGeometryIndex();
        uint primitive = query.CandidatePrimitiveIndex();
        float2 bary = query.CandidateTriangleBarycentrics();
        if (SkipSmoothShadowHit(correction, geometry, primitive, bary, query.CandidateTriangleRayT(), direction))
            continue;
        // A material the model excludes from its self-shadow map is not a
        // blocker either; its geometry still shades and receives normally.
        if (!(materials[geometry].shadowFlags & materialCastsSelfShadow)) continue;
        if (materials[geometry].opaque) return 0;
        transmission *= 1 - Opacity(geometry, primitive, bary);
        if (transmission <= 1.0 / 255.0) return 0;
    }
    return query.CommittedStatus() == COMMITTED_NOTHING ? transmission : 0;
#endif
}

uint Pack(float3 value, uint scale, uint bits)
{
    uint3 xyz = uint3(saturate(value) * scale + 0.5);
    return xyz.x | (xyz.y << bits) | (xyz.z << (2 * bits));
}

float3 Unpack(uint value, uint mask, uint bits)
{
    return float3(value & mask, (value >> bits) & mask, (value >> (2 * bits)) & mask) / mask;
}

struct Surface
{
    float3 position, normal, geometric, albedo, view;
    float distance, alpha, curvatureLift, shadowRange, normalFacing;
    uint material, primitive;
    uint3 vertices;
    float2 bary;
};

Surface ReadSurface(float3 direction, SurfaceHit hit)
{
    Surface surface = (Surface)0;
    surface.material = hit.material;
    surface.bary = hit.bary;
    uint primitive = hit.primitive;
    float2 bary = hit.bary;
    surface.distance = hit.distance;
    Material material = materials[surface.material];
    uint3 index = Triangle(material, primitive);
    float3 a = VertexPosition(index.x);
    float3 b = VertexPosition(index.y);
    float3 c = VertexPosition(index.z);
    float3 geometric = normalize(cross(b - a, c - a));
    if (dot(geometric, direction) > 0) geometric = -geometric;
    float3 normalA = asfloat(vertices.Load3(index.x * vertexStride + normalOffset));
    float3 normalB = asfloat(vertices.Load3(index.y * vertexStride + normalOffset));
    float3 normalC = asfloat(vertices.Load3(index.z * vertexStride + normalOffset));
    float3 normal = normalA + (normalB - normalA) * bary.x + (normalC - normalA) * bary.y;
    normal = dot(normal, normal) > 1e-8 ? normalize(normal) : geometric;
    float facing = dot(normal, geometric) < 0 ? -1 : 1;
    normal *= facing;
    float4 texel = BaseTexture(material, index, bary);
    float3 rgb = max(0, texel.rgb);
    surface.albedo = saturate(material.diffuse.rgb * ((material.textureFlags & 1u) ? rgb : DecodeSrgb(rgb)));
    if (material.sphereMode == 3)
        surface.albedo = MmdMultiply(surface.albedo, SphereColor(material, InterpolateUv(material.uv2Offset, index, bary)));
    if (material.mode != 0)
        surface.albedo = saturate(surface.albedo * material.tintEmission.rgb);
    surface.alpha = saturate(material.diffuse.a * texel.a);
    surface.view = -direction;
    surface.normal = normal;
    surface.geometric = geometric;
    surface.position = a + (b - a) * bary.x + (c - a) * bary.y;
    surface.primitive = primitive;
    surface.vertices = index;
    surface.normalFacing = facing;
    // Approximate the convex surface from vertex tangent planes. Equal
    // vertex normals give zero lift, including tilted normals on flat faces.
    float3 weights = float3(1 - bary.x - bary.y, bary.x, bary.y);
    float3 ab = b - a, bc = c - b, ca = a - c;
    float3 curvature = float3(dot(ab, normalB - normalA), dot(bc, normalC - normalB), dot(ca, normalA - normalC));
    float lift = facing * dot(curvature, weights * weights.yzx);
    float3 edgeSquared = float3(dot(ab, ab), dot(bc, bc), dot(ca, ca));
    float shortestEdge = sqrt(min(edgeSquared.x, min(edgeSquared.y, edgeSquared.z)));
    surface.curvatureLift = min(max(0, lift), min(0.04, shortestEdge * 0.075));
    float3 orientedCurvature = curvature * facing;
    if (max(orientedCurvature.x, max(orientedCurvature.y, orientedCurvature.z)) > 1e-5 &&
        dot(normal, geometric) > 0.75)
        surface.shadowRange = min(0.75, sqrt(max(edgeSquared.x, max(edgeSquared.y, edgeSquared.z))));
    return surface;
}

bool TraceSurface(float3 origin, float3 direction, float rayLength, bool stochastic, inout uint seed,
                  out Surface surface, float minDistance = .001)
{
    surface = (Surface)0;
    SurfaceHit closest;
#ifdef SOFTWARE_TRACE
    SoftwareHit hit;
    float unusedTransmission;
    if (!TraceBvh(origin, direction, minDistance, rayLength, stochastic ? softwareStochastic : softwareNearest,
                  0, (ShadowCorrection)0, seed, hit, unusedTransmission)) return false;
    closest.material = hit.material;
    closest.primitive = hit.primitive;
    closest.bary = hit.bary;
    closest.distance = hit.distance;
#else
    RayQuery<RAY_FLAG_NONE> query;
    RayDesc ray = Ray(origin, direction, rayLength);
    ray.TMin = minDistance;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 255, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        float a = Opacity(query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
                          query.CandidateTriangleBarycentrics());
        if (a > 0 && (!stochastic || a >= 1 || Uniform(seed) < a))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_NOTHING) return false;
    closest.material = query.CommittedGeometryIndex();
    closest.primitive = query.CommittedPrimitiveIndex();
    closest.bary = query.CommittedTriangleBarycentrics();
    closest.distance = query.CommittedRayT();
#endif
    surface = ReadSurface(direction, closest);
    return true;
}

CoplanarLayers FindCameraLayers(float3 origin, float3 direction, float minDistance, float rayLength, Surface surface)
{
    CoplanarLayers layers = (CoplanarLayers)0;
    SurfaceHit anchor = {surface.material, surface.primitive, surface.bary, surface.distance};
    AddCoplanarHit(layers, anchor);
    Material material = materials[surface.material];
    if (!material.layerGroup && !material.alphaObject) return layers;

    // Use a short interval around the nearest hit, then confirm the same
    // triangle positions so thin, separate surfaces keep their depth order.
    float tolerance = clamp(surface.distance * 0.000002, 0.00002, 0.0005);
    float length = min(rayLength, surface.distance + tolerance);
    CoplanarReference reference = {
        VertexPosition(surface.vertices.x), VertexPosition(surface.vertices.y),
        VertexPosition(surface.vertices.z), max(minDistance, surface.distance - tolerance), surface.material
    };
#ifdef SOFTWARE_TRACE
    TraceBvhLayers(origin, direction, length, reference, layers);
#else
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    RayDesc ray = Ray(origin, direction, length);
    ray.TMin = reference.minDistance;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 255, ray);
    while (query.Proceed())
    {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        SurfaceHit hit = {query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
                          query.CandidateTriangleBarycentrics(), query.CandidateTriangleRayT()};
        AcceptCoplanarHit(reference, hit, layers);
    }
#endif
    return layers;
}

float TerminatorWeight(Surface surface, float3 direction, float shadingCosine)
{
    // Chiang, Li and Burley, Taming the Shadow Terminator (SIGGRAPH 2019).
    float projected = shadingCosine * max(0, dot(surface.geometric, surface.normal));
    float g = saturate(dot(surface.geometric, direction) / max(projected, 1e-6));
    return g * (1 + g * (1 - g));
}

float LitCosine(Surface surface, float3 direction)
{
    float cosine = saturate(dot(surface.normal, direction));
    // Materials outside the MMD self-shadow map have no shadow terminator to
    // soften. Correcting one there would zero the light of low-poly facets
    // whose geometric normal turns away while the smooth normal still faces
    // the light, which is what painted dark triangles on noses and lips.
    if (!(materials[surface.material].shadowFlags & materialReceivesSelfShadow))
        return cosine;
    if (surface.shadowRange > 0)
        return cosine * smoothstep(-0.42, -0.28, dot(surface.geometric, direction));
    return cosine * TerminatorWeight(surface, direction, cosine);
}

float3 OffsetSurface(Surface surface, float3 direction)
{
    float grazing = 1 - smoothstep(0, 0.35, dot(surface.geometric, direction));
    return surface.position + surface.geometric * .002 + surface.normal * (surface.curvatureLift * grazing);
}

float SurfaceVisibility(Surface surface, float3 direction, float distance)
{
    // The model's own renderer leaves materials without the MMD receive flag
    // unshadowed (faces and eyes usually opt out to keep their toon bands
    // clean). Ray-traced self shadow must follow the same material decision.
    if (!(materials[surface.material].shadowFlags & materialReceivesSelfShadow)) return 1;
    float3 origin = OffsetSurface(surface, direction);
    ShadowCorrection correction = (ShadowCorrection)0;
    // Keep the opaque fast path away from the local geometric horizon.
    if (surface.shadowRange > 0 && dot(surface.geometric, direction) < 0.30)
    {
        correction.normal = surface.normal;
        correction.range = surface.shadowRange;
        correction.facing = surface.normalFacing;
        correction.geometry = surface.material;
        correction.primitive = surface.primitive;
        correction.vertices = surface.vertices;
    }
    if (distance >= 1e5) return Visibility(origin, direction, distance, correction);
    float3 segment = direction * distance - (origin - surface.position);
    float rayLength = length(segment);
    return rayLength > .001 ? Visibility(origin, segment / rayLength, rayLength, correction) : 1;
}

float GgxDistribution(float noH, float roughness)
{
    float a2 = pow(roughness, 4);
    float d = 1 + (a2 - 1) * noH * noH;
    return a2 / (d * d);
}

float3 Fresnel(Surface surface, Material material, float voH)
{
    float dielectric = (material.pbr.z - 1) / (material.pbr.z + 1);
    float3 f0 = lerp(dielectric * dielectric, surface.albedo, material.pbr.y);
    return f0 + (1 - f0) * pow(1 - voH, 5);
}

// BRDF multiplied by pi; the light and cosine-sampling weights use this convention.
float3 EvaluatePbr(Surface surface, Material material, float3 light, float3 diffuseScale, out float specularPdf)
{
    specularPdf = 0;
    float noV = max(0.001, dot(surface.normal, surface.view));
    float noL = saturate(dot(surface.normal, light));
    if (noL == 0 || dot(light + surface.view, light + surface.view) < 1e-8) return 0;
    float3 halfVector = normalize(light + surface.view);
    float noH = saturate(dot(surface.normal, halfVector));
    float voH = saturate(dot(surface.view, halfVector));
    if (voH == 0) return 0;
    float d = GgxDistribution(noH, material.pbr.x);
    float k = material.pbr.x * material.pbr.x * .5;
    float visibility = rcp(4 * (noV * (1 - k) + k) * (noL * (1 - k) + k));
    float3 f = Fresnel(surface, material, voH);
    specularPdf = d * noH / (4 * voH);
    return surface.albedo * (1 - material.pbr.y) * (1 - f) * diffuseScale + f * d * visibility;
}

float3 ScatterTransmission(Surface neighbor, Material material, float3 albedo, float3 direction, float distance)
{
    float back = saturate(-dot(neighbor.normal, direction));
    float strength = material.scattering.x * (1 - material.pbr.y);
    if (material.mode != 2 || strength <= 0 || back == 0 || material.scatteringColor == 0) return 0;
    float radius = material.scattering.y;
    float traceLength = min(4 * radius, distance - .004);
    if (traceLength <= .001) return 0;
    float3 entry = neighbor.position + direction * .002;
#ifdef SOFTWARE_TRACE
    uint unusedSeed = 0;
    float unusedTransmission;
    SoftwareHit opposing;
    ShadowCorrection receiver = (ShadowCorrection)0;
    receiver.primitive = neighbor.primitive;
    bool found = TraceBvh(entry, direction, .001, traceLength, softwareThickness,
                          neighbor.material, receiver, unusedSeed, opposing, unusedTransmission);
    float thickness = found ? opposing.distance : 0;
#else
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 255, Ray(entry, direction, traceLength));
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            query.CandidateGeometryIndex() == neighbor.material &&
            query.CandidatePrimitiveIndex() != neighbor.primitive &&
            Opacity(neighbor.material, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()) >= .5)
            query.CommitNonOpaqueTriangleHit();
    }
    // On an open sheet there is no opposing face. Test visibility from its
    // back side and use a small thickness for single scattering.
    float thickness = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedRayT() : 0;
#endif
    float remaining = distance - thickness - .004;
    if (remaining <= .001) return 0;
    float visibility = Visibility(entry + direction * (thickness + .002), direction, remaining, (ShadowCorrection)0);
    float3 scatterColor = ScatteringColor(material);
    float3 absorption = 1 + 3 * (1 - scatterColor);
    float3 transmission = scatterColor * exp(-thickness / radius * absorption);
    return albedo * transmission * (back * strength * visibility * .5);
}

bool ProjectDiffusionPoint(Surface surface, float3 tangent, float extent, inout uint seed, out Surface neighbor)
{
    // Keep the projection close to the surface even at the maximum radius.
    float height = min(.35, .008 + .4 * extent);
    return TraceSurface(surface.position + tangent * extent + height * surface.normal,
                        -surface.normal, 2 * height, false, seed, neighbor) &&
           neighbor.material == surface.material && neighbor.normalFacing == surface.normalFacing &&
           dot(neighbor.normal, surface.normal) > .60;
}

Surface DiffusionPoint(Surface surface, float radius, float2 samplePoint, inout uint seed)
{
    float3 tangent = CosineHemisphere(surface.normal, float2(1, samplePoint.y));
    // As the radius grows, favor nearby points while retaining long paths.
    float wide = smoothstep(.2, 2, radius);
    float fraction = lerp(sqrt(samplePoint.x), samplePoint.x * samplePoint.x, wide);
    float extent = 2 * radius * fraction;
    Surface neighbor;
    if (ProjectDiffusionPoint(surface, tangent, extent, seed, neighbor))
        return neighbor;
    if (extent > .08 && ProjectDiffusionPoint(surface, tangent, min(.45, extent * .25), seed, neighbor))
        return neighbor;
    return surface;
}

float3 ScatterDiffuse(Surface surface, Surface neighbor, Material material, float3 direction,
                      float distance, float3 fraction)
{
    float cosine = LitCosine(neighbor, direction);
    if (cosine == 0 || distance <= .001) return 0;
    float3 halfVector = direction + surface.view;
    float viewHalf = dot(halfVector, halfVector) > 1e-8 ? saturate(dot(surface.view, normalize(halfVector))) : 1;
    float3 diffuse = surface.albedo * (1 - material.pbr.y) * (1 - Fresnel(surface, material, viewHalf));
    return fraction * diffuse * cosine * SurfaceVisibility(neighbor, direction, distance);
}

bool AccumulateToon(Material material)
{
    return material.mode == 0 && material.toonTexture != 0;
}

float3 ToonRamp(Material material, float grade)
{
    float3 ramp = baseTextures[NonUniformResourceIndex(material.toonTexture)]
        .SampleLevel(clampSampler, float2(.5, 1 - saturate(grade)), 0).rgb;
    return (material.textureFlags & 2u) ? max(0, ramp) : DecodeSrgb(saturate(ramp));
}

float ToonKeyGrade(Surface surface)
{
    // Use the smooth MMD normal for the ramp, even below the geometric horizon.
    // A blocker selects the dark end of the ramp instead of multiplying it out.
    float amount = saturate(.5 + .5 * dot(surface.normal, sunDirection));
    return sunIntensity > 0 && any(sunColor > 0) ?
        amount * SurfaceVisibility(surface, sunDirection, 1e5) : 0;
}

float3 ResolveToonDiffuse(Material material, float3 albedo, float keyGrade, float3 fill, out float3 direct)
{
    float3 key = albedo * sunColor * sunIntensity;
    float3 band = ToonRamp(material, keyGrade);
    direct = key * band;
    fill = max(fill, 0);
    float power = dot(fill, float3(.2126, .7152, .0722));
    if (power <= 0) return direct;
    // Both neutral and colored light move the lookup. Keep at least half
    // the key band so crossing a hard threshold cannot erase the shadow.
    float weight = power / (1 + power);
    float3 lifted = ToonRamp(material, lerp(keyGrade, 1, weight));
    float3 tint = 1 + fill;
    tint /= max(tint.r, max(tint.g, tint.b));
    return key * lerp(band, lifted, .5 * weight) * tint;
}

float3 ShadeToonDiffuse(float3 color, float3 ramp, float lit)
{
    const float shadow = 1 - saturate(lit);
    const float3 lumaWeights = float3(.2126, .7152, .0722);
    const float peak = max(ramp.r, max(ramp.g, ramp.b));
    const float3 rampChroma = (ramp - dot(ramp, lumaWeights)) / max(peak, 1e-6);
    // Shift toward the sampled Toon hue at the same luminance. Limit the
    // whole shift together so clipping a channel cannot change its hue.
    const float3 shift = rampChroma * (.65 * shadow * dot(color, lumaWeights));
    const float3 removal = max(0, -shift);
    const float3 limit = color / max(removal, 1e-6) + step(removal, 0);
    const float blend = min(1, min(limit.r, min(limit.g, limit.b)));
    return max(0, color + shift * blend) * lerp(1, .35, shadow);
}

float3 ReflectDirect(Surface surface, Material material, float3 direction, float distance, float3 diffusion)
{
    float cosine = LitCosine(surface, direction);
    if (cosine <= 0 && !material.toonTexture) return 0;
    float visibility = cosine > 0 ? SurfaceVisibility(surface, direction, distance) : 1;
    float pdf;
    if (!material.toonTexture || material.mode == 0)
    {
        float3 brdf = material.mode != 0 ?
            EvaluatePbr(surface, material, direction, 1 - diffusion, pdf) : surface.albedo;
        return brdf * cosine * visibility;
    }

    // Use the interpolated ramp color for both the diffuse tint and shadow
    // hue so colored bands can change hue across their transitions.
    float amount = saturate(dot(surface.normal, direction) * .5 + .5) * visibility;
    float3 ramp = ToonRamp(material, amount);
    float3 diffuse = surface.albedo * ramp;
    float3 specular = 0;
    if (material.mode != 0)
    {
        float3 halfVector = direction + surface.view;
        float voH = dot(halfVector, halfVector) > 1e-8 ? saturate(dot(surface.view, normalize(halfVector))) : 1;
        diffuse *= (1 - material.pbr.y) * (1 - Fresnel(surface, material, voH));
        if (cosine > 0 && visibility > 0)
            specular = EvaluatePbr(surface, material, direction, 0, pdf) * cosine * visibility;
    }
    return ShadeToonDiffuse(diffuse, ramp, cosine * visibility) * (1 - diffusion) + specular;
}

float3 DirectLight(Surface surface, Surface scatterPoint, float3 diffusion, out float3 transmitted)
{
    transmitted = 0;
    Material material = materials[surface.material];
    float3 radiance = material.mode != 0 ? surface.albedo * material.tintEmission.w : 0;
    if (sunIntensity <= 0 || !any(sunColor > 0)) return radiance;

    float3 outgoing = ReflectDirect(surface, material, sunDirection, 1e5, diffusion);
    if (material.mode == 2)
        transmitted = sunColor * sunIntensity * ScatterTransmission(scatterPoint, material, surface.albedo, sunDirection, 1e5);
    return radiance + sunColor * sunIntensity * outgoing;
}

float PhotometricFalloff(SceneLight light, float3 outgoing)
{
    if (light.iesOffset == 0xffffffffu) return 1;
    // Type C profiles use the light's forward axis for vertical angle zero.
    float phi = atan2(dot(outgoing, light.axisY), dot(outgoing, light.axisX));
    float x = frac(phi / 6.28318531) * 128;
    float y = acos(clamp(dot(outgoing, light.axisZ), -1, 1)) * (64 / 3.14159265);
    uint a = uint(x) & 127u;
    uint b = (a + 1) & 127u;
    uint lo = min(uint(y), 64u), hi = min(lo + 1, 64u);
    uint left = light.iesOffset + a * 65;
    uint right = light.iesOffset + b * 65;
    return lerp(lerp(photometry[left + lo], photometry[left + hi], frac(y)),
                lerp(photometry[right + lo], photometry[right + hi], frac(y)), frac(x));
}

static const uint Directional = 0, Disk = 1, PointIes = 3, Rectangle = 4;
static const uint Rim = 5, Sphere = 6, Spot = 7, SpotIes = 8, Tube = 9;

struct EmitterSample
{
    float3 position, normal;
    float area;
};

EmitterSample SampleEmitter(SceneLight light, inout uint seed)
{
    EmitterSample emitter = {light.position, light.axisZ, 0};
    if (light.type != Disk && light.type != Rectangle && light.type != Sphere && light.type != Tube) return emitter;

    const float pi = 3.14159265;
    float u = Uniform(seed), v = Uniform(seed);
    float angle = 2 * pi * v;
    if (light.type == Disk)
    {
        emitter.position += light.width * sqrt(u) * (cos(angle) * light.axisX + sin(angle) * light.axisY);
        emitter.area = pi * light.width * light.width;
    }
    else if (light.type == Rectangle)
    {
        emitter.position += (u - .5) * light.width * light.axisX + (v - .5) * light.height * light.axisY;
        emitter.area = light.width * light.height;
    }
    else if (light.type == Sphere)
    {
        float z = 1 - 2 * u, r = sqrt(saturate(1 - z * z));
        emitter.normal = float3(r * cos(angle), r * sin(angle), z);
        emitter.position += light.width * emitter.normal;
        emitter.area = 4 * pi * light.width * light.width;
    }
    else
    {
        emitter.normal = cos(angle) * light.axisY + sin(angle) * light.axisZ;
        emitter.position += (u - .5) * light.width * light.axisX + light.height * emitter.normal;
        emitter.area = 2 * pi * light.height * light.width;
    }
    return emitter;
}

struct LightIncidence
{
    float3 direction;
    float distance, attenuation;
};

LightIncidence IncidentLight(SceneLight light, EmitterSample emitter, Surface surface, float3 view)
{
    LightIncidence arrival = {-light.axisZ, 1e5, 1};
    if (light.type == Directional) return arrival;
    if (light.type == Rim)
    {
        arrival.attenuation = pow(saturate(1 - dot(surface.normal, view)), light.rimPower);
        return arrival;
    }

    float3 span = emitter.position - surface.position;
    float distanceSquared = dot(span, span);
    arrival.distance = sqrt(distanceSquared);
    if (arrival.distance < .004 || (light.range > 0 && arrival.distance >= light.range))
    {
        arrival.attenuation = 0;
        return arrival;
    }
    arrival.direction = span / arrival.distance;
    arrival.attenuation = rcp(max(distanceSquared, .01));
    if (light.range > 0)
        arrival.attenuation *= 1 - smoothstep(.8 * light.range, light.range, arrival.distance);
    if (emitter.area > 0)
        arrival.attenuation *= emitter.area * saturate(dot(emitter.normal, -arrival.direction));
    if (light.type == Spot || light.type == SpotIes)
    {
        float cone = dot(light.axisZ, -arrival.direction);
        float falloff = saturate((cone - light.outerCos) / max(light.innerCos - light.outerCos, 1e-6));
        arrival.attenuation *= falloff * falloff * (3 - 2 * falloff);
    }
    if (light.type == PointIes || light.type == SpotIes)
        arrival.attenuation *= PhotometricFalloff(light, -arrival.direction);
    return arrival;
}

float3 SampleSceneLights(Surface surface, Surface neighbor, float3 diffusion, inout uint seed,
                         bool unitReceiver, bool shadedByFx, out float3 specular, out float3 backlight)
{
    specular = backlight = 0;
    // DXFX12 evaluated the FX lights at the receiver and at any reprojected
    // secondary hits. Keep only the path tracer's own lights at those points.
    uint count = unitReceiver || shadedByFx ? lightCount - (useHistory >> 16) : lightCount;
    if (count == 0) return 0;
    float mass = count == lightCount ? 1 : sceneLights[count - 1].cdf;
    float draw = Uniform(seed) * mass;
    uint lo = 0, hi = count - 1;
    while (lo < hi)
    {
        uint mid = lo + (hi - lo) / 2;
        if (sceneLights[mid].cdf > draw) hi = mid;
        else lo = mid + 1;
    }
    SceneLight light = sceneLights[lo];
    float probability = light.cdf - (lo > 0 ? sceneLights[lo - 1].cdf : 0);
    if (probability <= 0) return 0;

    EmitterSample emitter = SampleEmitter(light, seed);
    LightIncidence arrival = IncidentLight(light, emitter, surface, surface.view);
    const bool scatter = any(diffusion > 0);
    if (arrival.attenuation <= 0 && !scatter) return 0;

    Material material = materials[surface.material];
    float3 outgoing = 0;
    if (arrival.attenuation > 0)
    {
        float distance = arrival.distance < 1e5 ? arrival.distance - .003 : arrival.distance;
        if (unitReceiver || (!shadedByFx && AccumulateToon(material)))
        {
            // The FX or the final Toon lookup supplies the surface's base color.
            float cosine = AccumulateToon(material) ? saturate(dot(surface.normal, arrival.direction)) :
                                                     LitCosine(surface, arrival.direction);
            if (cosine > 0)
                outgoing = cosine * SurfaceVisibility(surface, arrival.direction, distance) * arrival.attenuation;
#ifdef LIGHTING_TAKEOVER
            // Reuse the exact emitter, PDF and visibility of the diffuse draw.
            // FX supplies Fresnel and the film/substrate weights at composition.
            if (unitReceiver && (material.fxPaths & fxSpecular) && outgoing.x > 0)
            {
                float3 h = surface.view + arrival.direction;
                float noH = saturate(dot(surface.normal, h) * rsqrt(max(dot(h, h), 1e-8)));
                float noV = max(.001, dot(surface.normal, surface.view));
                float noL = saturate(dot(surface.normal, arrival.direction));
                float rough = clamp(material.fxRoughness, .045, 1);
                float k = rough * rough * .5;
                float ggx = GgxDistribution(noH, rough) / (4 * (noV * (1-k) + k) * (noL * (1-k) + k));
                specular = light.color * outgoing * (ggx * mass / probability);
            }
            if (unitReceiver && (material.fxPaths & fxBacklight) && dot(surface.normal, arrival.direction) < 0)
            {
                // Start on the far side of a thin sheet so it cannot occlude itself.
                Surface back = surface;
                back.normal = -back.normal;
                back.geometric = -back.geometric;
                back.normalFacing = -back.normalFacing;
                float cosineBack = LitCosine(back, arrival.direction);
                if (cosineBack > 0)
                    backlight = light.color * (cosineBack * SurfaceVisibility(back, arrival.direction, distance) *
                                               arrival.attenuation * mass / probability);
            }
#endif
        }
        else
            outgoing = ReflectDirect(surface, material, arrival.direction, distance, diffusion) * arrival.attenuation;
    }
    if (scatter)
    {
        LightIncidence nearby = IncidentLight(light, emitter, neighbor, surface.view);
        if (nearby.attenuation > 0)
        {
            float shadowDistance = nearby.distance < 1e5 ? nearby.distance - .003 : nearby.distance;
            outgoing += (ScatterDiffuse(surface, neighbor, material, nearby.direction, shadowDistance, diffusion) +
                         ScatterTransmission(neighbor, material, surface.albedo, nearby.direction, nearby.distance))
                        * nearby.attenuation;
        }
    }
    return light.color * outgoing * (mass / probability);
}

float3 SampleSceneLights(Surface surface, Surface neighbor, float3 diffusion, inout uint seed,
                         bool unitReceiver = false, bool shadedByFx = false)
{
    float3 specular, backlight;
    return SampleSceneLights(surface, neighbor, diffusion, seed, unitReceiver, shadedByFx, specular, backlight);
}

float3 SampleSurface(Surface surface, inout uint seed, float2 samplePoint, out float3 direction)
{
    Material material = materials[surface.material];
    if (material.mode == 0)
    {
        direction = CosineHemisphere(surface.normal, samplePoint);
        return surface.albedo;
    }
    float specularChance = lerp(.25, .9, material.pbr.y);
    if (Uniform(seed) < specularChance)
    {
        float u = samplePoint.x;
        float a2 = pow(material.pbr.x, 4);
        float cosTheta = sqrt((1 - u) / (1 + (a2 - 1) * u));
        float sinTheta = sqrt(saturate(1 - cosTheta * cosTheta));
        float angle = samplePoint.y * 6.28318531;
        float3 reference = abs(surface.normal.y) > .99 ? float3(1, 0, 0) : float3(0, 1, 0);
        float3 tangent = normalize(cross(reference, surface.normal));
        float3 halfVector = sinTheta * (tangent * cos(angle) + cross(surface.normal, tangent) * sin(angle))
                            + cosTheta * surface.normal;
        direction = reflect(-surface.view, halfVector);
    }
    else
        direction = CosineHemisphere(surface.normal, samplePoint);

    float noL = saturate(dot(surface.normal, direction));
    if (noL == 0) return 0;
    float specularPdf;
    float3 brdf = EvaluatePbr(surface, material, direction, 1, specularPdf);
    return brdf * noL / max(1e-5, lerp(noL, specularPdf, specularChance));
}

#ifdef LIGHTING_TAKEOVER
float4 SampleFxTile(uint2 origin, uint edge, float2 bary)
{
    if (edge == 1) return fxRadianceAtlas.Load(int3(origin, 0));
    // The atlas rasterizer maps A,B,C to (0,0),(edge+.5,0),(0,edge+.5).
    // Its covered texel centers form an integer grid with x+y <= edge-1.
    // Project points near the boundary onto that grid before interpolation.
    uint limit = edge - 1;
    float2 p = bary * (edge + .5) - .5;
    p = clamp(p - .5 * max(0, p.x + p.y - limit), 0, float(limit));
    uint2 cell;
    cell.x = min(uint(p.x), limit - 1);
    cell.y = min(uint(p.y), limit - 1 - cell.x);
    float2 f = p - cell;
    // Split each square along its descending diagonal. The last row only
    // contains lower triangles. None of the three loads can cross a seam.
    bool upper = cell.x + cell.y + 1 < limit && f.x + f.y > 1;
    float2 bc = upper ? 1 - f.yx : f;
    float3 weights = float3(max(0, 1 - bc.x - bc.y), bc);
    uint2 base = origin + cell;
    float4 a = fxRadianceAtlas.Load(int3(base + (upper ? 1u : 0u), 0));
    float4 b = fxRadianceAtlas.Load(int3(base + uint2(1,0), 0));
    float4 c = fxRadianceAtlas.Load(int3(base + uint2(0,1), 0));
    float3 rgb = a.rgb * weights.x + b.rgb * weights.y + c.rgb * weights.z;
    return float4(rgb, dot(saturate(float3(a.a, b.a, c.a)), weights));
}

bool ReadFxRadiance(Surface hit, out float3 outgoing)
{
    outgoing = 0;
    if (!(useHistory & fxRadianceMode) || hit.alpha < .999) return false;
    // DXR reports a geometry-local primitive. Software BVH leaves already
    // store the original global triangle number, even for sparse draws.
    uint triangleId = hit.primitive;
#ifndef SOFTWARE_TRACE
    triangleId += materials[hit.material].firstIndex / 3;
#endif
    uint shift = (useHistory >> fxTileShift) & 7u;
    uint width, height;
    fxRadianceAtlas.GetDimensions(width, height);
    uint columns = width >> shift;
    uint2 tile = uint2(triangleId % columns, triangleId / columns);
    float4 sampleColor = SampleFxTile(tile << shift, 1u << shift, hit.bary);
    if (!all(isfinite(sampleColor)) || sampleColor.a < .999) return false;
    outgoing = max(sampleColor.rgb, 0);
    return true;
}
#endif

// A secondary hit uses the same off-camera FX radiance for diffuse, reflected
// and transmitted paths. The atlas already includes albedo, key and emission.
float3 SecondaryRadiance(Surface next, inout uint seed)
{
    bool shadedByFx = false;
    float3 outgoing = 0;
#ifdef LIGHTING_TAKEOVER
    shadedByFx = ReadFxRadiance(next, outgoing);
#endif
    float3 lamps = SampleSceneLights(next, next, 0, seed, false, shadedByFx);
    if (!shadedByFx && AccumulateToon(materials[next.material]))
        return ResolveToonDiffuse(materials[next.material], next.albedo, ToonKeyGrade(next), lamps, outgoing);
    if (!shadedByFx)
    {
        float3 transmitted;
        outgoing = DirectLight(next, next, 0, transmitted);
        outgoing += transmitted;
    }
    return outgoing + lamps;
}

float3 IndirectLight(Surface surface, inout uint seed, float2 firstDirectionSample)
{
    float3 radiance = 0;
    float3 throughput = 1;
    for (uint bounce = 0; bounce < maxBounces; ++bounce)
    {
        float3 direction;
        float2 samplePoint = firstDirectionSample;
        if (bounce > 0) samplePoint = float2(Uniform(seed), Uniform(seed));
        // FX and Toon receivers apply their own albedo after accumulation.
#ifdef LIGHTING_TAKEOVER
        const bool unitReceiver = true;
#else
        bool unitReceiver = AccumulateToon(materials[surface.material]);
#endif
        if (bounce == 0 && unitReceiver) direction = CosineHemisphere(surface.normal, samplePoint);
        else
            throughput *= SampleSurface(surface, seed, samplePoint, direction);
        if (!any(throughput > 0) || dot(surface.geometric, direction) <= 0) break;
        Surface next;
        if (!TraceSurface(OffsetSurface(surface, direction), direction, 1e5, true, seed, next))
            return radiance + throughput * Environment(direction, false);
        radiance += throughput * SecondaryRadiance(next, seed);
        surface = next;
    }
    return radiance;
}

#ifdef LIGHTING_TAKEOVER
static const uint sceneDirectMode = 128u;

struct FxPathSamples
{
    float3 reflection, transmission, specular, backlight;
};

// A negative sample requests the authored FX environment. A traced black
// surface and a black HDR texel are both valid and must suppress that fallback.
float3 TraceFxPath(Surface receiver, bool inside, float ior, uint seed)
{
    float3 direction = inside ? refract(-receiver.view, receiver.normal, rcp(ior)) :
                                reflect(-receiver.view, receiver.normal);
    float side = inside ? -1 : 1;
    if (side * dot(direction, receiver.geometric) <= 0) return -1;
    float3 origin = inside ? receiver.position - receiver.geometric * .002 : OffsetSurface(receiver, direction);
    // Open sheets have no exit interface. A closed gem can undergo total
    // internal reflection before the ray returns to air.
    [loop] for (uint segment = 0; segment < 6; ++segment)
    {
        Surface hit;
        if (!TraceSurface(origin, direction, 1e5, true, seed, hit))
        {
            if (all(environmentSize > 0)) return Environment(direction, false);
            return -1;
        }
        if (!inside || hit.material != receiver.material)
            return SecondaryRadiance(hit, seed);
        // ReadSurface orients both normals against the incoming ray.
        float3 exitDirection = refract(direction, hit.normal, ior);
        inside = dot(exitDirection, exitDirection) < 1e-8;
        direction = inside ? reflect(direction, hit.normal) : exitDirection;
        if ((inside ? 1 : -1) * dot(direction, hit.geometric) <= 0) return -1;
        origin = inside ? OffsetSurface(hit, direction) : hit.position - hit.geometric * .002;
    }
    return -1;
}

void SampleFxPaths(Surface receiver, Material material, uint seed, inout FxPathSamples paths)
{
    // Only split dispersive transmission. Use correlated random numbers across
    // wavelengths so the sampled emitter and alpha tests do not tint a clear gem.
    bool split = material.fxDispersion > 0;
    uint first = (material.fxPaths & fxReflection) ? 0 : 1;
    uint end = (material.fxPaths & fxTransmission) ? (split ? 4 : 2) : 1;
    [loop] for (uint ray = first; ray < end; ++ray)
    {
        float ior = max(1, material.fxIor + (split ? (float(ray) - 2) * material.fxDispersion : 0));
        float3 incoming = TraceFxPath(receiver, ray != 0, ior, seed ^ (ray ? 0x27d4eb2du : 0xc2b2ae35u));
        if (ray == 0) paths.reflection = incoming;
        else if (!split) paths.transmission = incoming;
        else paths.transmission[ray - 1] = incoming[ray - 1];
    }
}

void LightingSample(uint2 xy, uint seed, uint2 scramble, out float3 direct, out float3 indirect,
                    out float3 sceneDirect, out FxPathSamples paths, out uint4 guide, out float coverage, out float depth)
{
    // DXFX12 shifts the object viewport by (+.5,+.5), so its pixel center
    // projects at integer coordinates. The matrix already includes TAA jitter.
    float2 ndc = float2(xy) / imageSize * float2(2, -2) + float2(-1, 1);
    float4 near = mul(float4(ndc, 0, 1), inverseWvp);
    float4 far = mul(float4(ndc, 1, 1), inverseWvp);
    float3 origin = near.xyz / near.w;
    float3 span = far.xyz / far.w - origin;
    float rayLength = length(span);
    float3 direction = normalize(span);
    direct = float3(1, 0, 0);
    indirect = 0;
    sceneDirect = 0;
    paths.reflection = paths.transmission = paths.specular = paths.backlight = -1;
    guide = 0;
    coverage = 0;
    depth = 1;
    Surface surface;
    if (!TraceSurface(origin, direction, rayLength, false, seed, surface)) return;
    float t = surface.distance / rayLength;
    depth = saturate(t * near.w / ((1 - t) * far.w + t * near.w));
    // A single screen-space sample cannot describe two receivers at the same pixel.
    if (surface.alpha < 1 || FindCameraLayers(origin, direction, .001, rayLength, surface).count != 1) return;
    Material material = materials[surface.material];
    // Negative coverage carries the unshadowed half-Lambert coordinate for
    // original Toon receivers. Preserve deterministic data outside the filter.
    coverage = AccumulateToon(material) ? -(1 + saturate(.5 + .5 * dot(surface.normal, sunDirection))) :
        1 + ((useHistory & sceneDirectMode) ? LitCosine(surface, sunDirection) : 0);
    direct = float3(SurfaceVisibility(surface, sunDirection, 1e5), material.shadowStrength, material.indirectStrength);
    if ((useHistory & fxPathsMode) && maxBounces && (material.fxPaths & (fxReflection | fxTransmission)))
        SampleFxPaths(surface, material, seed, paths);
    // Keep the receiver fixed even on steeply sloped surfaces. Only the
    // incoming light direction changes across samples and accumulation frames.
    // Independent sampling keeps the indirect paths identical when toggling the extra lights.
    uint lightSeed = seed ^ 0x85ebca6bu;
    float3 specularSum = 0, backlightSum = 0;
    for (uint sample = 0; sample < samplesPerPixel; ++sample)
    {
        float2 directionSample = ScatterSample(historyFrames * samplesPerPixel + sample, scramble);
        indirect += IndirectLight(surface, seed, directionSample);
        if (useHistory & sceneDirectMode)
        {
            float3 specular, backlight;
            sceneDirect += SampleSceneLights(surface, surface, 0, lightSeed, true, false, specular, backlight);
            specularSum += specular;
            backlightSum += backlight;
        }
    }
    if (useHistory & sceneDirectMode)
    {
        if (material.fxPaths & fxSpecular) paths.specular = specularSum / samplesPerPixel;
        if (material.fxPaths & fxBacklight) paths.backlight = backlightSum / samplesPerPixel;
    }
    // Unit reflectance keeps the denoiser independent of the receiver's base map.
    guide = uint4(surface.material + 1, asuint(surface.distance),
                  Pack(surface.normal * .5 + .5, 1023, 10), 0x00ffffffu);
}

// These planes ride with directOutput through convergence, outside the wide
// diffuse filter. Each channel can independently fall back to its FX shader.
void StoreFxPair(uint pixel, uint pair, float3 first, float3 second)
{
    uint count = imageSize.x * imageSize.y;
    if (useHistory & 1u)
    {
        uint index = pixel + pair * count;
        if (historyFrames > 0)
        {
            HistoryPixel previous = history[index];
            float weight = 1.0 / (historyFrames + 1);
            if (all(first >= 0) && all(previous.indirect >= 0))
                first = lerp(previous.indirect, first, weight);
            if (all(second >= 0) && all(previous.direct >= 0))
                second = lerp(previous.direct, second, weight);
        }
        HistoryPixel stored = {first, second};
        history[index] = stored;
    }
    directOutput[pixel + (pair * 2 - 1) * count] = first;
    directOutput[pixel + (pair * 2) * count] = second;
}
#else
void CameraSample(float3 origin, float3 direction, float rayLength, inout uint seed, float2 firstDirectionSample,
                  out float3 direct, out float3 indirect, out uint4 guide, out float coverage, out float firstHit,
                  out float4 toonLight
#ifdef RAY_RECONSTRUCTION
                  , out Surface rrSurface
#endif
                  )
{
    direct = indirect = 0;
    guide = 0;
    toonLight = 0;
    firstHit = rayLength;
    float transmission = 1;
    float minDistance = .001, dominant = 0;
    float3 compositeAlbedo = 0;
    bool blended = false;
#ifdef RAY_RECONSTRUCTION
    rrSurface = (Surface)0;
#endif
    // Composite visible transparent layers with their actual coverage.
    for (uint layer = 0; layer < maxCoplanarLayers && transmission > 1.0 / 255.0;)
    {
        Surface surface;
        if (minDistance >= rayLength || !TraceSurface(origin, direction, rayLength, false, seed, surface, minDistance)) break;
        float lastDistance = surface.distance;
        CoplanarLayers layers = FindCameraLayers(origin, direction, minDistance, rayLength, surface);
        for (uint i = 0; i < layers.count && layer < maxCoplanarLayers && transmission > 1.0 / 255.0; ++i)
        {
            ++layer;
            SurfaceHit hit = layers.hits[i];
            lastDistance = max(lastDistance, hit.distance);
            if (hit.material != surface.material || hit.primitive != surface.primitive)
                surface = ReadSurface(direction, hit);
            Material material = materials[surface.material];
            float3 sphereAdd = 0;
            if (material.sphereMode == 1 || material.sphereMode == 2)
            {
                float3 right = normalize(inverseWvp[0].xyz);
                float3 up = normalize(inverseWvp[1].xyz);
                float2 uv = .5 + .5 * float2(dot(surface.normal, right), -dot(surface.normal, up));
                float3 sphere = SphereColor(material, uv);
                if (material.sphereMode == 1) surface.albedo = MmdMultiply(surface.albedo, sphere);
                else sphereAdd = sphere;
            }
            float weight = transmission * surface.alpha;
            if (weight > 0) firstHit = min(firstHit, surface.distance);
            float3 diffusion = 0;
            Surface neighbor = surface;
            float3 scatteredSun = 0;
            const bool sunEnabled = sunIntensity > 0 && any(sunColor > 0);
            if (material.mode == 2 && material.scattering.x > 0 && material.pbr.y < 1 &&
                material.scatteringColor != 0 && (sunEnabled || lightCount > 0))
            {
                diffusion = .65 * material.scattering.x * ScatteringColor(material);
                float2 diffusionSample = frac(firstDirectionSample + float2(.41421356, .73205081));
                neighbor = DiffusionPoint(surface, material.scattering.y, diffusionSample, seed);
                if (sunEnabled)
                    scatteredSun = sunColor * sunIntensity * ScatterDiffuse(surface, neighbor, material, sunDirection, 1e5, diffusion);
            }
            float3 reflected, scattered;
            bool toon = AccumulateToon(material);
            float3 fill = SampleSceneLights(surface, neighbor, diffusion, seed) +
                          IndirectLight(surface, seed, firstDirectionSample);
            if (toon)
            {
                float grade = ToonKeyGrade(surface);
                // Mixed coverage and RR require resolved samples here. Opaque
                // receivers also retain the ungraded light for the final pass.
                float3 resolved = ResolveToonDiffuse(material, surface.albedo, grade, fill, reflected);
                scattered = resolved - reflected;
                toonLight = float4(fill, grade);
            }
            else
            {
                float3 transmittedSun;
                reflected = DirectLight(surface, neighbor, diffusion, transmittedSun);
                scattered = scatteredSun + transmittedSun + fill;
            }
            if (any(sphereAdd > 0))
            {
                const float3 styledDirect = MmdAddSphere(reflected, sphereAdd);
                // Put the change caused by indirect light in the denoised channel.
                scattered = MmdAddSphere(reflected + scattered, sphereAdd) - styledDirect;
                if (!toon) scattered = max(0, scattered);
                reflected = styledDirect;
            }
            direct += weight * reflected;
            indirect += weight * scattered;
#ifdef RAY_RECONSTRUCTION
            if (weight > dominant)
            {
                dominant = weight;
                rrSurface = surface;
            }
#else
            if (denoisePasses || toon)
            {
                compositeAlbedo += weight * surface.albedo;
                blended = blended || surface.alpha < 1;
                if (weight > dominant)
                {
                    dominant = weight;
                    uint normal = Pack(surface.normal * 0.5 + 0.5, 1023, 10);
                    if (toon && weight == 1 && !any(sphereAdd > 0)) normal |= guideToon;
                    else if (material.mode == 0 && !toon) normal |= guideLambert;
                    guide = uint4(surface.material + 1, asuint(surface.distance), normal, 0);
                }
            }
#endif
            transmission *= 1 - surface.alpha;
            firstDirectionSample = frac(firstDirectionSample + float2(0.7548777, 0.5698403));
        }
        // Keep the original origin so intersection distances are repeatable.
        // Step by one float instead of skipping any nearby skin under a decal.
        minDistance = asfloat(asuint(lastDistance) + 1);
    }
    coverage = 1 - transmission;
    if (transmission > 0 && !(useHistory & 2u)) direct += transmission * Environment(direction, true);
    if (guide.x != 0)
    {
        if (blended) guide.x |= guideMixed;
        float3 albedo = compositeAlbedo / coverage;
        guide.w = Pack((guide.z & guideToon) ? EncodeSrgb(albedo) : albedo, 255, 8);
    }
}

#endif

#ifdef RAY_RECONSTRUCTION
void WriteRrGuides(uint2 pixel, Surface surface, float3 direction, inout uint seed)
{
    float4 current = mul(float4(direction, 0), currentWvp);
    float4 previous = mul(float4(direction, 0), previousWvp);
    float3 diffuse = 0, specular = 0;
    float4 normalRoughness = float4(0, 0, -1, 1);
    float depth = 1, specularDistance = 0;
    if (surface.alpha > 0)
    {
        Material material = materials[surface.material];
        const uint3 index = surface.vertices;
        float3 a = asfloat(previousVertices.Load3(index.x * vertexStride));
        float3 b = asfloat(previousVertices.Load3(index.y * vertexStride));
        float3 c = asfloat(previousVertices.Load3(index.z * vertexStride));
        float3 oldPosition = a + (b - a) * surface.bary.x + (c - a) * surface.bary.y;
        current = mul(float4(surface.position, 1), currentWvp);
        previous = mul(float4(oldPosition, 1), previousWvp);
        depth = saturate(current.z / max(1e-6, current.w));
        diffuse = surface.albedo * (material.mode != 0 ? 1 - material.pbr.y : 1);
        normalRoughness = float4(surface.normal, material.mode != 0 ? material.pbr.x : 1);
        if (material.mode != 0)
        {
            specular = Fresnel(surface, material, saturate(dot(surface.normal, surface.view)));
            float3 reflected = reflect(direction, surface.normal);
            Surface reflection;
            if (dot(reflected, surface.geometric) > 0 &&
                TraceSurface(OffsetSurface(surface, reflected), reflected, 1e5, true, seed, reflection))
                specularDistance = reflection.distance;
        }
    }
    float2 motion = 0;
    if (current.w > 1e-6 && previous.w > 1e-6)
        motion = (previous.xy / previous.w - current.xy / current.w) * float2(.5, -.5) * imageSize;
    rrDiffuseAlbedo[pixel] = float4(diffuse, 1);
    rrSpecularAlbedo[pixel] = float4(specular, 1);
    rrNormalRoughness[pixel] = normalRoughness;
    rrDepth[pixel] = depth;
    rrMotion[pixel] = motion;
    rrSpecularHitDistance[pixel] = specularDistance;
}
#endif

[numthreads(8, 8, 1)]
void Trace(uint3 id : SV_DispatchThreadID)
{
#ifdef SOFTWARE_TRACE
    id.y += filterAxis * 8;
#endif
    if (any(id.xy >= imageSize)) return;
    uint pixel = id.y * imageSize.x + id.x;
    uint seed = pixel ^ 0xd1b54a35u ^ (historyFrames * 0x9e3779b9u);
    uint scatterSeed = pixel ^ 0xa511e9b3u;
    const uint2 scramble = uint2(Random(scatterSeed), Random(scatterSeed)) << 8u;
    float3 direct = 0, indirect = 0;
    float coverage = 0, depth = 1;
    uint4 guide = 0;
#ifdef LIGHTING_TAKEOVER
    float3 sceneDirect;
    FxPathSamples paths;
    LightingSample(id.xy, seed, scramble, direct, indirect, sceneDirect, paths, guide, coverage, depth);
    if (useHistory & fxPathsMode)
    {
        StoreFxPair(pixel, 1, paths.reflection, paths.transmission);
        if (useHistory & sceneDirectMode) StoreFxPair(pixel, 2, paths.specular, paths.backlight);
    }
    layerOutput[pixel] = float2(depth, coverage);
#else
    float guideCoverage = 0;
    uint firstSurface = 0;
    bool mixed = false;
    float4 toonLight = 0;
    float3 toonAlbedo = 0;
    for (uint sample = 0; sample < samplesPerPixel; ++sample)
    {
#ifdef RAY_RECONSTRUCTION
        float2 jitter = .5 + rrJitter;
#else
        float2 jitter = float2(Uniform(seed), Uniform(seed));
#endif
        float2 ndc = (float2(id.xy) + jitter) / imageSize * float2(2, -2) + float2(-1, 1);
        float4 near = mul(float4(ndc, 0, 1), inverseWvp);
        float4 far = mul(float4(ndc, 1, 1), inverseWvp);
        float3 origin = near.xyz / near.w;
        float3 span = far.xyz / far.w - origin;
        uint4 sampleGuide;
        float3 sampleDirect, sampleIndirect;
        float4 sampleLight;
        float sampleCoverage, firstHit;
        float rayLength = length(span);
        float2 firstDirectionSample = ScatterSample(historyFrames * samplesPerPixel + sample, scramble);
#ifdef RAY_RECONSTRUCTION
        Surface rrSurface;
        CameraSample(origin, normalize(span), rayLength, seed, firstDirectionSample,
                     sampleDirect, sampleIndirect, sampleGuide, sampleCoverage, firstHit, sampleLight, rrSurface);
        if (sample == 0) WriteRrGuides(id.xy, rrSurface, normalize(span), seed);
#else
        CameraSample(origin, normalize(span), rayLength, seed, firstDirectionSample,
                     sampleDirect, sampleIndirect, sampleGuide, sampleCoverage, firstHit, sampleLight);
        if (sampleGuide.z & guideToon)
        {
            toonLight += sampleLight;
            toonAlbedo += DecodeSrgb(Unpack(sampleGuide.w, 255, 8));
        }
#endif
        if ((useHistory & 8u) && firstHit < rayLength)
        {
            // Unprojected endpoints carry reciprocal clip w. Reproject the
            // first visible hit to D3D depth for both perspective and ortho.
            float t = firstHit / rayLength;
            float z = t * near.w / ((1 - t) * far.w + t * near.w);
            depth = min(depth, saturate(z));
        }
        direct += sampleDirect;
        indirect += sampleIndirect;
        coverage += sampleCoverage;
        if (sample == 0) firstSurface = sampleGuide.x;
        else mixed = mixed || firstSurface != sampleGuide.x || ((sampleGuide.z ^ guide.z) & guideToon);
        if (sampleCoverage > guideCoverage)
        {
            guideCoverage = sampleCoverage;
            guide = sampleGuide;
        }
    }
    if (useHistory & (2u | 8u))
    {
        float alpha = coverage / samplesPerPixel;
        if ((useHistory & 1u) && historyFrames > 0)
        {
            float2 previous = layerOutput[pixel];
            depth = min(previous.x, depth);
            alpha = lerp(previous.y, alpha, 1.0 / (historyFrames + 1));
        }
        layerOutput[pixel] = float2(depth, alpha);
    }
#endif
#ifdef RAY_RECONSTRUCTION
    if (useHistory & 16u) directOutput[pixel] = direct / samplesPerPixel;
    rrColor[id.xy] = float4(clamp((direct + indirect) / samplesPerPixel, 0, 65504), 1);
#else
    HistoryPixel average;
    average.indirect = indirect / samplesPerPixel;
#ifdef LIGHTING_TAKEOVER
    // Visibility and material strengths are deterministic. Use the second
    // history channel for stochastic scene lighting instead.
    average.direct = sceneDirect / samplesPerPixel;
#else
    average.direct = direct / samplesPerPixel;
    if ((guide.z & guideToon) && !mixed)
    {
        // Only opaque, single-material samples can defer Toon until after
        // temporal accumulation and spatial filtering. A negative material
        // tag cannot collide with the radiance of an ordinary surface.
        average.direct = float3(-float(guide.x), toonLight.w / samplesPerPixel,
            float(Pack(EncodeSrgb(toonAlbedo / samplesPerPixel), 255, 8)));
        average.indirect = toonLight.rgb / samplesPerPixel;
    }
    else guide.z &= ~guideToon;
#endif
    if (useHistory & 1u)
    {
        if (historyFrames > 0)
        {
            HistoryPixel previous = history[pixel];
            float weight = 1.0 / (historyFrames + 1);
            if (previous.direct.x >= 0 && average.direct.x >= 0)
            {
                average.indirect = lerp(previous.indirect, average.indirect, weight);
                average.direct = lerp(previous.direct, average.direct, weight);
            }
            else if (previous.direct.x == average.direct.x)
            {
                average.indirect = lerp(previous.indirect, average.indirect, weight);
                average.direct.y = lerp(previous.direct.y, average.direct.y, weight);
            }
        }
        history[pixel] = average;
    }
    image[pixel] = average.indirect;
#ifdef LIGHTING_TAKEOVER
    directOutput[pixel] = direct;
    if (useHistory & sceneDirectMode) image[pixel + imageSize.x * imageSize.y] = average.direct;
#else
    directOutput[pixel] = average.direct;
#endif
    if (denoisePasses)
    {
#ifdef LIGHTING_TAKEOVER
        guide.w |= uint(saturate(abs(coverage)) * 255) << 24;
#else
        if (guide.x && mixed) guide.x |= guideMixed;
        guide.w |= uint(coverage * 255 / samplesPerPixel + 0.5) << 24;
#endif
        guideOutput[pixel] = guide;
    }
#endif
}

[numthreads(8, 8, 1)]
void Denoise(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= imageSize)) return;
    uint pixel = id.y * imageSize.x + id.x;
    // Both radiance planes share a receiver and the same edge guides.
    uint plane = id.z * imageSize.x * imageSize.y;
    uint4 center = guides[pixel];
    float3 color = renderedImage[plane + pixel];
    if (center.x == 0)
    {
        image[plane + pixel] = color;
        return;
    }

    float depth = asfloat(center.y);
    float3 normal = Unpack(center.z, 1023, 10) * 2 - 1;
    float3 albedo = Unpack(center.w, 255, 8);
    const bool diffuse = (center.z & guideLambert) && !(center.x & guideMixed);
    const float3 reflectance = max(albedo, 0.06);
    const bool wide = filterAxis != 0;
    // Use consecutive taps over a broader area to remove low-frequency
    // illumination noise without leaving a sampling grid on flat surfaces.
    const int wideRadius = 18;
    const int radiusX = filterAxis == 2 ? 0 : wide ? wideRadius : 2;
    const int radiusY = filterAxis == 1 ? 0 : wide ? wideRadius : 2;
    const float depthTolerance = max(0.05, depth * 0.02) * (wide ? 4 : 1);
    const float localKernel[] = {1.0, 0.667, 0.167};

    // Pass 0 (local 5x5): compute geometry-matched neighborhood mean and standard
    // deviation to clamp Monte Carlo fireflies before the wide separable passes
    // can smear a single spike into a 29x29 square patch.
    float3 clampMax = 65504.0;
    if (!wide)
    {
        float3 m1 = 0, m2 = 0;
        float mCount = 0;
        for (int cy = -2; cy <= 2; ++cy)
        for (int cx = -2; cx <= 2; ++cx)
        {
            if (cx == 0 && cy == 0) continue;
            int2 cpos = int2(id.xy) + int2(cx, cy);
            if (any(cpos < 0) || any(cpos >= int2(imageSize))) continue;
            uint cn = uint(cpos.y) * imageSize.x + uint(cpos.x);
            uint4 cother = guides[cn];
            if ((cother.x & ~guideMixed) != (center.x & ~guideMixed)) continue;
            if ((cother.z ^ center.z) & guideToon) continue;
            if (abs(asfloat(cother.y) - depth) >= depthTolerance) continue;
            float3 cnrm = Unpack(cother.z, 1023, 10) * 2 - 1;
            if (dot(normal, cnrm) <= 0.85) continue;
            float3 ccol = renderedImage[plane + cn];
            if (diffuse && cother.x == center.x)
                ccol *= reflectance / max(Unpack(cother.w, 255, 8), 0.06);
            m1 += ccol;
            m2 += ccol * ccol;
            mCount += 1.0;
        }
        if (mCount >= 4.0)
        {
            float3 mean = m1 / mCount;
            float3 sigma = sqrt(max(0.0, m2 / mCount - mean * mean));
            clampMax = mean + max(sigma * 2.0, mean * 0.5 + 0.05);
            color = min(color, clampMax);
        }
    }

    float centerLuma = dot(color, float3(0.2126, 0.7152, 0.0722));
    float total = 1;
    float3 sum = color;
    for (int y = -radiusY; y <= radiusY; ++y)
    for (int x = -radiusX; x <= radiusX; ++x)
    {
        if (x == 0 && y == 0) continue;
        int2 pos = int2(id.xy) + int2(x, y);
        if (any(pos < 0) || any(pos >= int2(imageSize))) continue;
        uint neighbor = uint(pos.y) * imageSize.x + uint(pos.x);
        uint4 other = guides[neighbor];
        if ((other.x & ~guideMixed) != (center.x & ~guideMixed)) continue;
        if ((other.z ^ center.z) & guideToon) continue;
        float depthDiff = abs(asfloat(other.y) - depth);
        float depthWeight = saturate(1 - depthDiff / depthTolerance);
        float3 otherNormal = Unpack(other.z, 1023, 10) * 2 - 1;
        float normalWeight = saturate((dot(normal, otherNormal) - 0.85) / 0.15);
        float3 otherAlbedo = Unpack(other.w, 255, 8);
        float3 albedoDifference = abs(albedo - otherAlbedo);
        // Original opaque materials multiply all indirect paths by the
        // first hit's albedo. Filter their illumination while retaining the texture.
        const bool filterIllumination = diffuse && other.x == center.x;
        float3 albedoTolerance = (filterIllumination ? 0.10 : 0.025) + 0.10 * max(albedo, otherAlbedo);
        float3 albedoDelta = albedoDifference / albedoTolerance;
        float albedoWeight = saturate(1 - max(albedoDelta.x, max(albedoDelta.y, albedoDelta.z)));
        float coverageWeight = saturate(1 - abs(int(center.w >> 24) - int(other.w >> 24)) * (4.0 / 255));
        // A partly covered sample can still share the dominant surface.
        // Give such neighbors less weight while retaining depth and color gates.
        float layerWeight = other.x == center.x ? 1 : 0.4;
        float3 nearColor = renderedImage[plane + neighbor];
        if (filterIllumination) nearColor *= reflectance / max(otherAlbedo, 0.06);
        if (!wide) nearColor = min(nearColor, clampMax);
        float tap = abs(x + y) / float(wideRadius + 1);
        float spatialWeight = wide ? exp(-2.5 * tap * tap) : localKernel[abs(x)] * localKernel[abs(y)];
        float nearLuma = dot(nearColor, float3(0.2126, 0.7152, 0.0722));
        float lumaScale = diffuse ? 1.2 : 0.45;
        float lumaBias = diffuse ? 0.25 : 0.12;
        float lumaWeight = wide ? exp(-abs(nearLuma - centerLuma) / max(lumaScale * max(centerLuma, nearLuma) + lumaBias, lumaBias)) : 1.0;
        float weight = spatialWeight * depthWeight * normalWeight * albedoWeight * coverageWeight * layerWeight * lumaWeight;
        total += weight;
        sum += nearColor * weight;
    }
    image[plane + pixel] = sum / total;
}

[numthreads(8, 8, 1)]
void ResolveToon(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= imageSize)) return;
    uint pixel = id.y * imageSize.x + id.x;
    float3 tag = directOutput[pixel];
    if (tag.x >= 0) return;
    Material material = materials[uint(-tag.x) - 1];
    float3 albedo = DecodeSrgb(Unpack(uint(tag.z), 255, 8));
    // Resolve after filtering. Keep the direct AOV independent of fill.
    float3 key;
    float3 resolved = ResolveToonDiffuse(material, albedo, tag.y, image[pixel], key);
    image[pixel] = resolved - key;
    directOutput[pixel] = key;
}

float4 Fullscreen(uint vertex : SV_VertexID) : SV_Position
{
    float2 uv = float2((vertex << 1) & 2, vertex & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

#ifdef EXPORT_PATHS
float4 ExportFxPath(uint pixel, uint plane, bool valid)
{
    float3 radiance = directImage[pixel + plane * imageSize.x * imageSize.y];
    return valid && all(radiance >= 0) && all(isfinite(radiance)) ? float4(min(radiance, 65504), 1) : 0;
}
#endif

// Unexposed linear data for subsequent material draws, outside the display blend stack.
float4 ExportLighting(float4 position : SV_Position, out float4 indirect : SV_Target1
#ifdef EXPORT_SCENE_LIGHTS
                      , out float4 lights : SV_Target2, out float4 sun : SV_Target3
#ifdef EXPORT_PATHS
                      , out float4 reflection : SV_Target4, out float4 transmission : SV_Target5
                      , out float4 specular : SV_Target6, out float4 backlight : SV_Target7
#endif
#elif defined(EXPORT_PATHS)
                      , out float4 reflection : SV_Target2, out float4 transmission : SV_Target3
#endif
                      ) : SV_Target0
{
    uint pixel = uint(position.y) * imageSize.x + uint(position.x);
    float2 hit = layerInfo[pixel];
    float3 direct = directImage[pixel];
    bool valid = abs(hit.y) >= 1;
    // A=1 for ordinary surfaces and 2..3 for a Toon coordinate.
    float receiver = hit.y < 0 ? 1 - hit.y : 1;
    indirect = valid ? float4(clamp(renderedImage[pixel], 0, 65504), receiver) : 0;
#ifdef EXPORT_SCENE_LIGHTS
    lights = valid ? float4(clamp(renderedImage[pixel + imageSize.x * imageSize.y], 0, 65504), 1) : 0;
    // Visibility is applied once by the receiver using its own shadow strength.
    float cosine = hit.y < 0 ? saturate(-2 * hit.y - 3) : hit.y - 1;
    sun = valid ? float4(clamp(sunColor * sunIntensity * cosine, 0, 65504), 1 + sunIntensity) : 0;
#endif
#ifdef EXPORT_PATHS
    reflection = ExportFxPath(pixel, 1, valid);
    transmission = ExportFxPath(pixel, 2, valid);
#ifdef EXPORT_SCENE_LIGHTS
    specular = ExportFxPath(pixel, 3, valid);
    backlight = ExportFxPath(pixel, 4, valid);
#endif
#endif
    return valid ? float4(saturate(direct.x), hit.x, direct.yz) : float4(1, hit.x, 0, 0);
}

float3 DisplayColor(float3 radiance)
{
    // Match the bridge's display curve for both the preview and the scene backdrop.
    float3 x = max(0, min(radiance * (exposure * 0.8), 1024) - 0.004);
    return saturate(x * (6.2 * x + 0.5) / (x * (6.2 * x + 1.7) + 0.06));
}

float4 EnvironmentBackground(float4 position : SV_Position) : SV_Target0
{
    float2 ndc = position.xy / imageSize * float2(2, -2) + float2(-1, 1);
    float4 near = mul(float4(ndc, 0, 1), inverseWvp);
    float4 far = mul(float4(ndc, 1, 1), inverseWvp);
    float3 direction = normalize(far.xyz / far.w - near.xyz / near.w);
    return float4(DisplayColor(Environment(direction, true)), 1);
}

float4 Composite(float4 position : SV_Position
#ifdef LAYER_DEPTH
                 , out float depth : SV_Target1
#endif
                 ) : SV_Target0
{
#ifdef RAY_RECONSTRUCTION
    uint2 fullSize;
    rrResolved.GetDimensions(fullSize.x, fullSize.y);
    uint2 source = min(uint2(position.xy * imageSize / fullSize), imageSize - 1);
    uint pixel = source.y * imageSize.x + source.x;
    float3 radiance = (useHistory & 4u) ? directImage[pixel] : rrResolved.Load(int3(position.xy, 0)).rgb;
#else
    uint pixel = uint(position.y) * imageSize.x + uint(position.x);
    float3 radiance = (useHistory & 4u) ? directImage[pixel] : (renderedImage[pixel] + directImage[pixel]);
#endif
#ifdef LAYER_DEPTH
    depth = layerInfo[pixel].x;
#endif
    float alpha = (useHistory & 2u) ? saturate(layerInfo[pixel].y) : 1.0;
    // Host layers use straight alpha. Remove coverage before tone mapping.
    if (useHistory & 2u) radiance = alpha > 0 ? radiance / alpha : 0;
    return float4(DisplayColor(radiance), alpha);
}
