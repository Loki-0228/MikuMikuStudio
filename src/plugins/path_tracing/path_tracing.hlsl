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
    uint reserved;
    uint normalOffset;
    uint uvOffset;
    uint filterStep;
    uint historyFrames;
    float3 sunColor;
    uint useHistory;
};

struct Material
{
    uint firstIndex;
    uint textureIndex;
    uint linearTexture;
    uint mode;
    float4 diffuse;
    float4 tintEmission;
    float4 pbr;
    float4 scattering;
};

RaytracingAccelerationStructure scene : register(t0);
ByteAddressBuffer vertices : register(t1);
ByteAddressBuffer indices : register(t2);
StructuredBuffer<float4> environment : register(t3);
StructuredBuffer<Material> materials : register(t4);
Texture2D<float4> baseTextures[] : register(t5);
SamplerState textureSampler : register(s0);
RWStructuredBuffer<float3> image : register(u0);
RWStructuredBuffer<uint4> guideOutput : register(u1);
RWStructuredBuffer<float3> directOutput : register(u2);
struct HistoryPixel
{
    float3 indirect;
    float3 direct;
};
RWStructuredBuffer<HistoryPixel> history : register(u3);
StructuredBuffer<float3> renderedImage : register(t0);
StructuredBuffer<uint4> guides : register(t1);
StructuredBuffer<float3> directImage : register(t1);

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

float3 CosineHemisphere(float3 normal, inout uint seed)
{
    float radiusSquared = Uniform(seed);
    float angle = Uniform(seed) * 6.28318531;
    float radius = sqrt(radiusSquared);
    float3 reference = abs(normal.y) > 0.99 ? float3(1, 0, 0) : float3(0, 1, 0);
    float3 tangent = normalize(cross(reference, normal));
    float3 bitangent = cross(normal, tangent);
    return radius * (cos(angle) * tangent + sin(angle) * bitangent)
           + sqrt(1 - radiusSquared) * normal;
}

RayDesc Ray(float3 origin, float3 direction, float length)
{
    RayDesc ray;
    ray.Origin = origin;
    ray.Direction = direction;
    ray.TMin = 0.001;
    ray.TMax = length;
    return ray;
}

uint3 Triangle(Material material, uint primitive)
{
    return indices.Load3((material.firstIndex + primitive * 3) * 4);
}

float4 BaseTexture(Material material, uint3 index, float2 bary)
{
    if (material.textureIndex == 0) return 1;
    float2 a = asfloat(vertices.Load2(index.x * vertexStride + uvOffset));
    float2 b = asfloat(vertices.Load2(index.y * vertexStride + uvOffset));
    float2 c = asfloat(vertices.Load2(index.z * vertexStride + uvOffset));
    float2 uv = a + (b - a) * bary.x + (c - a) * bary.y;
    return baseTextures[NonUniformResourceIndex(material.textureIndex)].SampleLevel(textureSampler, uv, 0);
}

float3 DecodeSrgb(float3 color)
{
    return lerp(color / 12.92, pow((color + 0.055) / 1.055, 2.4), step(0.04045, color));
}

float Opacity(uint geometry, uint primitive, float2 bary)
{
    Material material = materials[geometry];
    float a = saturate(material.diffuse.a * BaseTexture(material, Triangle(material, primitive), bary).a);
    return a <= 1.0 / 255.0 ? 0 : a;
}

float SunVisibility(float3 origin)
{
    RayQuery<RAY_FLAG_ACCEPT_FIRST_HIT_AND_END_SEARCH> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 255, Ray(origin, sunDirection, 1e5));
    float transmission = 1;
    while (query.Proceed())
    {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        transmission *= 1 - Opacity(query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
                                    query.CandidateTriangleBarycentrics());
        if (transmission <= 1.0 / 255.0) return 0;
    }
    return query.CommittedStatus() == COMMITTED_NOTHING ? transmission : 0;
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
    float distance, alpha;
    uint material;
};

bool TraceSurface(float3 origin, float3 direction, float rayLength, bool stochastic, inout uint seed,
                  out Surface surface)
{
    surface = (Surface)0;
    RayQuery<RAY_FLAG_NONE> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 255, Ray(origin, direction, rayLength));
    while (query.Proceed())
    {
        if (query.CandidateType() != CANDIDATE_NON_OPAQUE_TRIANGLE) continue;
        float a = Opacity(query.CandidateGeometryIndex(), query.CandidatePrimitiveIndex(),
                          query.CandidateTriangleBarycentrics());
        if (a > 0 && (!stochastic || a >= 1 || Uniform(seed) < a))
            query.CommitNonOpaqueTriangleHit();
    }
    if (query.CommittedStatus() == COMMITTED_NOTHING) return false;

    surface.material = query.CommittedGeometryIndex();
    Material material = materials[surface.material];
    uint3 index = Triangle(material, query.CommittedPrimitiveIndex());
    float3 a = asfloat(vertices.Load3(index.x * vertexStride));
    float3 b = asfloat(vertices.Load3(index.y * vertexStride));
    float3 c = asfloat(vertices.Load3(index.z * vertexStride));
    float3 geometric = normalize(cross(b - a, c - a));
    if (dot(geometric, direction) > 0) geometric = -geometric;
    float2 bary = query.CommittedTriangleBarycentrics();
    float3 normalA = asfloat(vertices.Load3(index.x * vertexStride + normalOffset));
    float3 normalB = asfloat(vertices.Load3(index.y * vertexStride + normalOffset));
    float3 normalC = asfloat(vertices.Load3(index.z * vertexStride + normalOffset));
    float3 normal = normalA + (normalB - normalA) * bary.x + (normalC - normalA) * bary.y;
    normal = dot(normal, normal) > 1e-8 ? normalize(normal) : geometric;
    if (dot(normal, geometric) < 0) normal = -normal;
    float4 texel = BaseTexture(material, index, bary);
    float3 rgb = max(0, texel.rgb);
    surface.albedo = saturate(material.diffuse.rgb * (material.linearTexture ? rgb : DecodeSrgb(rgb)));
    if (material.mode != 0)
        surface.albedo = saturate(surface.albedo * material.tintEmission.rgb);
    surface.alpha = saturate(material.diffuse.a * texel.a);
    surface.view = -direction;
    surface.normal = normal;
    surface.geometric = geometric;
    surface.distance = query.CommittedRayT();
    surface.position = origin + direction * surface.distance;
    return true;
}

float3 OffsetSurface(Surface surface)
{
    return surface.position + surface.geometric * 0.002;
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
float3 EvaluatePbr(Surface surface, Material material, float3 light, out float specularPdf)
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
    return surface.albedo * (1 - material.pbr.y) * (1 - f) + f * d * visibility;
}

float3 ScatterSun(Surface surface, Material material)
{
    float back = saturate(-dot(surface.geometric, sunDirection));
    float strength = material.scattering.x * (1 - material.pbr.y);
    if (material.mode != 2 || strength <= 0 || back == 0) return 0;
    float radius = material.scattering.y;
    float3 entry = surface.position + sunDirection * .002;
    RayQuery<RAY_FLAG_FORCE_NON_OPAQUE> query;
    query.TraceRayInline(scene, RAY_FLAG_NONE, 255, Ray(entry, sunDirection, 4 * radius));
    while (query.Proceed())
    {
        if (query.CandidateType() == CANDIDATE_NON_OPAQUE_TRIANGLE &&
            query.CandidateGeometryIndex() == surface.material &&
            Opacity(surface.material, query.CandidatePrimitiveIndex(), query.CandidateTriangleBarycentrics()) >= .5)
            query.CommitNonOpaqueTriangleHit();
    }
    // On an open sheet there is no opposing face. Test visibility from its
    // back side and use a small thickness for single scattering.
    float thickness = query.CommittedStatus() == COMMITTED_TRIANGLE_HIT ? query.CommittedRayT() : 0;
    float visibility = SunVisibility(entry + sunDirection * (thickness + .002));
    return surface.albedo * (back * strength * visibility * .5 * exp(-thickness / radius));
}

float3 DirectLight(Surface surface)
{
    Material material = materials[surface.material];
    float3 radiance = material.mode != 0 ? surface.albedo * material.tintEmission.w : 0;
    if (sunIntensity <= 0 || !any(sunColor > 0)) return radiance;

    float cosine = dot(surface.normal, sunDirection);
    float3 outgoing = 0;
    if (cosine > 0 && dot(surface.geometric, sunDirection) > 0)
    {
        float pdf;
        float3 brdf = material.mode != 0 ? EvaluatePbr(surface, material, sunDirection, pdf) : surface.albedo;
        outgoing = brdf * cosine * SunVisibility(OffsetSurface(surface));
    }
    if (material.mode == 2) outgoing += ScatterSun(surface, material);
    return radiance + sunColor * sunIntensity * outgoing;
}

float3 SampleSurface(Surface surface, inout uint seed, out float3 direction)
{
    Material material = materials[surface.material];
    if (material.mode == 0)
    {
        direction = CosineHemisphere(surface.normal, seed);
        return surface.albedo;
    }
    float specularChance = lerp(.25, .9, material.pbr.y);
    if (Uniform(seed) < specularChance)
    {
        float u = Uniform(seed);
        float a2 = pow(material.pbr.x, 4);
        float cosTheta = sqrt((1 - u) / (1 + (a2 - 1) * u));
        float sinTheta = sqrt(saturate(1 - cosTheta * cosTheta));
        float angle = Uniform(seed) * 6.28318531;
        float3 reference = abs(surface.normal.y) > .99 ? float3(1, 0, 0) : float3(0, 1, 0);
        float3 tangent = normalize(cross(reference, surface.normal));
        float3 halfVector = sinTheta * (tangent * cos(angle) + cross(surface.normal, tangent) * sin(angle))
                            + cosTheta * surface.normal;
        direction = reflect(-surface.view, halfVector);
    }
    else
        direction = CosineHemisphere(surface.normal, seed);

    float noL = saturate(dot(surface.normal, direction));
    if (noL == 0) return 0;
    float specularPdf;
    float3 brdf = EvaluatePbr(surface, material, direction, specularPdf);
    return brdf * noL / max(1e-5, lerp(noL, specularPdf, specularChance));
}

float3 IndirectLight(Surface surface, inout uint seed)
{
    float3 radiance = 0;
    float3 throughput = 1;
    for (uint bounce = 0; bounce < maxBounces; ++bounce)
    {
        float3 direction;
        throughput *= SampleSurface(surface, seed, direction);
        if (!any(throughput > 0) || dot(surface.geometric, direction) <= 0) break;
        Surface next;
        if (!TraceSurface(OffsetSurface(surface), direction, 1e5, true, seed, next))
            return radiance + throughput * Environment(direction, false);
        radiance += throughput * DirectLight(next);
        surface = next;
    }
    return radiance;
}

void CameraSample(float3 origin, float3 direction, float rayLength, inout uint seed,
                  out float3 direct, out float3 indirect, out uint4 guide, out float coverage)
{
    direct = indirect = 0;
    guide = 0;
    float transmission = 1;
    float distance = 0, dominant = 0;
    float3 compositeAlbedo = 0;
    bool blended = false;
    // Composite visible transparent layers with their actual coverage.
    for (uint layer = 0; layer < 8 && transmission > 1.0 / 255.0; ++layer)
    {
        Surface surface;
        if (rayLength <= 0.001 || !TraceSurface(origin, direction, rayLength, false, seed, surface)) break;
        float weight = transmission * surface.alpha;
        float3 reflectance = weight * surface.albedo;
        direct += weight * DirectLight(surface);
        indirect += weight * IndirectLight(surface, seed);
        if (denoisePasses)
        {
            compositeAlbedo += reflectance;
            blended = blended || surface.alpha < 1;
            if (weight > dominant)
            {
                dominant = weight;
                guide = uint4(surface.material + 1, asuint(distance + surface.distance),
                              Pack(surface.normal * 0.5 + 0.5, 1023, 10), 0);
            }
        }
        transmission *= 1 - surface.alpha;
        // Ray TMin skips the last intersection without changing the next hit's position.
        origin = surface.position;
        rayLength -= surface.distance;
        distance += surface.distance;
    }
    coverage = 1 - transmission;
    if (transmission > 0) direct += transmission * Environment(direction, true);
    if (guide.x != 0)
    {
        if (blended) guide.x |= 0x80000000u;
        guide.w = Pack(compositeAlbedo / coverage, 255, 8);
    }
}

[numthreads(8, 8, 1)]
void Trace(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= imageSize)) return;
    uint pixel = id.y * imageSize.x + id.x;
    uint seed = pixel ^ 0xd1b54a35u ^ (historyFrames * 0x9e3779b9u);
    float3 direct = 0, indirect = 0;
    float coverage = 0, guideCoverage = 0;
    uint4 guide = 0;
    uint firstSurface = 0;
    bool mixed = false;
    for (uint sample = 0; sample < samplesPerPixel; ++sample)
    {
        float2 jitter = float2(Uniform(seed), Uniform(seed));
        float2 ndc = (float2(id.xy) + jitter) / imageSize * float2(2, -2) + float2(-1, 1);
        float4 near = mul(float4(ndc, 0, 1), inverseWvp);
        float4 far = mul(float4(ndc, 1, 1), inverseWvp);
        float3 origin = near.xyz / near.w;
        float3 span = far.xyz / far.w - origin;
        uint4 sampleGuide;
        float3 sampleDirect, sampleIndirect;
        float sampleCoverage;
        CameraSample(origin, normalize(span), length(span), seed, sampleDirect, sampleIndirect, sampleGuide, sampleCoverage);
        direct += sampleDirect;
        indirect += sampleIndirect;
        coverage += sampleCoverage;
        if (sample == 0) firstSurface = sampleGuide.x;
        else mixed = mixed || firstSurface != sampleGuide.x;
        if (sampleCoverage > guideCoverage)
        {
            guideCoverage = sampleCoverage;
            guide = sampleGuide;
        }
    }
    HistoryPixel average;
    average.indirect = indirect / samplesPerPixel;
    average.direct = direct / samplesPerPixel;
    if (useHistory)
    {
        if (historyFrames > 0)
        {
            HistoryPixel previous = history[pixel];
            float weight = 1.0 / (historyFrames + 1);
            average.indirect = lerp(previous.indirect, average.indirect, weight);
            average.direct = lerp(previous.direct, average.direct, weight);
        }
        history[pixel] = average;
    }
    image[pixel] = average.indirect;
    directOutput[pixel] = average.direct;
    if (denoisePasses)
    {
        if (guide.x && mixed) guide.x |= 0x80000000u;
        guide.w |= uint(coverage * 255 / samplesPerPixel + 0.5) << 24;
        guideOutput[pixel] = guide;
    }
}

[numthreads(8, 8, 1)]
void Denoise(uint3 id : SV_DispatchThreadID)
{
    if (any(id.xy >= imageSize)) return;
    uint pixel = id.y * imageSize.x + id.x;
    uint4 center = guides[pixel];
    float3 color = renderedImage[pixel];
    if (center.x == 0)
    {
        image[pixel] = color;
        return;
    }

    float depth = asfloat(center.y);
    float3 normal = Unpack(center.z, 1023, 10) * 2 - 1;
    float3 albedo = Unpack(center.w, 255, 8);
    float total = 1;
    float3 sum = color;
    const float kernel[] = {1.0, 0.667, 0.167};
    for (int y = -2; y <= 2; ++y)
    for (int x = -2; x <= 2; ++x)
    {
        if (x == 0 && y == 0) continue;
        int2 pos = int2(id.xy) + int2(x, y) * int(filterStep);
        if (any(pos < 0) || any(pos >= int2(imageSize))) continue;
        uint neighbor = uint(pos.y) * imageSize.x + uint(pos.x);
        uint4 other = guides[neighbor];
        if (other.x != center.x) continue;
        float depthDiff = abs(asfloat(other.y) - depth);
        float depthWeight = saturate(1 - depthDiff / (max(0.05, depth * 0.02) * filterStep));
        float3 otherNormal = Unpack(other.z, 1023, 10) * 2 - 1;
        float normalWeight = saturate((dot(normal, otherNormal) - 0.85) / 0.15);
        float3 albedoDifference = abs(albedo - Unpack(other.w, 255, 8));
        float albedoWeight = saturate(1 - max(albedoDifference.x, max(albedoDifference.y, albedoDifference.z)) * 8);
        float coverageWeight = saturate(1 - abs(int(center.w >> 24) - int(other.w >> 24)) * (4.0 / 255));
        float3 nearColor = renderedImage[neighbor];
        float weight = kernel[abs(x)] * kernel[abs(y)] * depthWeight * normalWeight * albedoWeight * coverageWeight;
        total += weight;
        sum += nearColor * weight;
    }
    image[pixel] = sum / total;
}

float4 Fullscreen(uint vertex : SV_VertexID) : SV_Position
{
    float2 uv = float2((vertex << 1) & 2, vertex & 2);
    return float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
}

float4 Composite(float4 position : SV_Position) : SV_Target
{
    uint pixel = uint(position.y) * imageSize.x + uint(position.x);
    float3 radiance = renderedImage[pixel] + directImage[pixel];
    // The bridge's filmic curve maps directly to display RGB. Calibrate its
    // input for the linear radiance scale used by this tracer.
    float3 x = max(0, min(radiance * (exposure * 0.8), 1024) - 0.004);
    float3 display = x * (6.2 * x + 0.5) / (x * (6.2 * x + 1.7) + 0.06);
    return float4(saturate(display), 1);
}
