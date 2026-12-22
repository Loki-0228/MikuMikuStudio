StructuredBuffer<MmsDx12GeometryVertex> vertices : register(t0);
StructuredBuffer<MmsDx12GeometryVertex> previousVertices : register(t4);
Texture2D diffuseMap : register(t1);
Texture2D sphereMap : register(t2);
Texture2D toonMap : register(t3);
Texture2D<float> shadowMap : register(t5);
StructuredBuffer<uint> shadowBounds : register(t6);
#ifdef MMS_STOCK_LIGHTING
Texture2D<float4> dxrVisibility : register(t8);
Texture2D<float4> dxrIndirect : register(t9);
Texture2D<float4> dxrLights : register(t10);
Texture2D<float4> dxrSun : register(t11);
#endif
SamplerState linearWrap : register(s0);
SamplerState linearClamp : register(s1);
cbuffer Draw : register(b0) {
    row_major float4x4 worldViewProjection : packoffset(c0);
    row_major float4x4 worldView : packoffset(c4);
    float4 lightDirection : packoffset(c8);
    float4 lightColor : packoffset(c9);
    float4 materialAmbient : packoffset(c10);
    float4 emissive : packoffset(c11);
    float4 specular : packoffset(c12);
    float4 outlineViewport : packoffset(c13);
    float4 flags : packoffset(c14);
    row_major float4x4 previousWorldViewProjection : packoffset(c15);
    row_major float4x4 motionWorldViewProjection : packoffset(c19);
    row_major float4x4 previousWorldView : packoffset(c23);
    row_major float4x4 shadowProjection : packoffset(c27);
    row_major float4x4 shadowToNative : packoffset(c31);
    float4 toonColor : packoffset(c35);
    float4 lightSpecular : packoffset(c36);
    float4 lighting : packoffset(c37);
    uint halfTransparentModel : packoffset(c42.w);
    float isAccessory : packoffset(c48.w);
    float4 sphereMultiply : packoffset(c62);
    float4 sphereAdd : packoffset(c63);
};
// Ordered float keys allow min/max reduction of the current skinned vertices.
uint orderedFloat(float v) { uint b=asuint(v);return (b&0x80000000)?~b:(b^0x80000000); }
float unorderedFloat(uint b) { return asfloat((b&0x80000000)?(b^0x80000000):~b); }
void shadowBox(out float3 centre,out float3 extent) {
    float3 lo=float3(unorderedFloat(shadowBounds[0]),unorderedFloat(shadowBounds[1]),unorderedFloat(shadowBounds[2]));
    float3 hi=float3(unorderedFloat(shadowBounds[3]),unorderedFloat(shadowBounds[4]),unorderedFloat(shadowBounds[5]));
    centre=(lo+hi)*.5;
    extent=max((hi-lo)*.525,float3(.01,.01,.01));
    extent.xy=max(max(extent.x,extent.y),1.0);
    extent.z=max(extent.z,.5);
}
float3 fittedShadow(float3 p) {
    float3 centre=0,extent=1;shadowBox(centre,extent);
    return (p-centre)/extent*float3(1,1,.5)+float3(0,0,.5);
}
cbuffer ShadowPass : register(b1) {
    row_major float4x4 boundsProjection;
    uint boundsVertexCount;float3 boundsPadding;
};
RWStructuredBuffer<uint> boundsOutput : register(u0);
[numthreads(128,1,1)]
void shadowBoundsCS(uint id:SV_DispatchThreadID) {
    if(id>=boundsVertexCount)return;
    float3 p=mul(float4(vertices[id].position,1),boundsProjection).xyz;
    if(!all(isfinite(p)))return;
    for(uint axis=0;axis<3;++axis) {
        InterlockedMin(boundsOutput[axis],orderedFloat(p[axis]));
        InterlockedMax(boundsOutput[axis+3],orderedFloat(p[axis]));
    }
}
float4 shadowVS(uint id:SV_VertexID):SV_Position {
    return float4(fittedShadow(mul(float4(vertices[id].position,1),boundsProjection).xyz),1);
}
// Share the built-in SM3 material's receiver-plane and contour reconstruction.
// Both the native depth and ZPlot targets contain raw texel depths.
#define sampler Texture2D<float>
#define tex2Dlod(source, coords) source.SampleLevel(linearClamp, (coords).xy, 0)
#define MdsShadowToNative shadowToNative
#define parthf (lighting.z != 0)
#define SKII1 1500
#define SKII2 8000
static const float MdsShadowFilterSideWeight = 0.14195122f;
static const bool MdsDirectionalShadowFilter = true;
// MMS_SHARED_SHADOW_KERNEL
#undef SKII2
#undef SKII1
#undef parthf
#undef MdsShadowToNative
#undef tex2Dlod
#undef sampler

float shadowVisibility(float3 base, float3 normal) {
    float3 p=fittedShadow(base);
    bool outside=any(abs(p.xy)>1) || p.z<0 || p.z>1;
    float2 uv=p.xy*float2(.5,-.5)+.5;
    [branch] if (lighting.w != 0) {
        // Evaluate gradients before the per-pixel coverage test. The host
        // fits the projection in b0 and binds an identity box for t6.
        float2 uvDx=ddx(p.xy)*float2(.5,-.5), uvDy=ddy(p.xy)*float2(.5,-.5);
        float2 depthDxDy=float2(ddx(p.z),ddy(p.z));
        float normalVariation=max(length(ddx(normal)),length(ddy(normal)));
        if (outside) return 1;
        uint mapW, mapH;
        shadowMap.GetDimensions(mapW,mapH);
        return MdsLayerFilteredVisibility(shadowMap, p, uv, 1.0/float2(mapW,mapH),
            uvDx, uvDy, depthDxDy, normalVariation);
    }
    if (outside) return 1;
    float3 centre=0,extent=1;shadowBox(centre,extent);
    // Use the same depth ramp as the DX9 built-in effect, after undoing the fit.
    float4 receiver=mul(float4(base,1),shadowToNative);
    float receiverDepth=receiver.z/receiver.w;
    float strength=lighting.z!=0?8000*(1-receiver.y/receiver.w)*.5:1500;
    float depth=shadowMap.SampleLevel(linearClamp,uv,0);
    float baseDepth=(depth-.5)*2*extent.z+centre.z;
    float4 caster=mul(float4(base.xy,baseDepth,1),shadowToNative);
    float difference=max(receiverDepth-caster.z/caster.w,0);
    return 1-saturate(difference*strength-.3);
}
MmsDx12GeometryVaryings vs(uint index:SV_VertexID) {
    return MmsDx12ProjectGeometryVertex(vertices[index], previousVertices[index], worldViewProjection, worldView,
        motionWorldViewProjection, previousWorldViewProjection, previousWorldView, shadowProjection, flags, outlineViewport);
}

// g_UraEdge_03 facing-based double-sided outline:
//   NdotV >= 0.75 -> width 0 (faces looking at camera)
//   NdotV <= 0.00 -> full width (side/back faces)
//   backShift = BackShiftMin + localWidth * BackShiftRatio * edgeBoost
//   edgeBoost = 1.0 + EdgeBackBoost * pow(facingWidth, EdgeBackPower)
void uraEdgePosition(MmsDx12GeometryVertex v, float4x4 wv, float4x4 wvp,
                     out float3 hullLocal, out float3 hullView, out bool hasEdge) {
    const float3 offset = v.edgePosition - v.position;
    hasEdge = dot(offset, v.normal) > 0;
    const float3 bodyView = mul(float4(v.position, 1), wv).xyz;
    const bool perspective = any(float3(wvp[0].w, wvp[1].w, wvp[2].w) != 0);
    const float3 away = perspective ? bodyView : float3(0, 0, 1);
    const float awayLen2 = dot(away, away);
    const float3 viewBack = awayLen2 > 1e-12 ? away * rsqrt(awayLen2) : float3(0, 0, 1);
    const float3 toCam = -viewBack;
    float3 normalView = mul(float4(v.normal, 0), wv).xyz;
    const float normLen2 = dot(normalView, normalView);
    normalView = normLen2 > 1e-12 ? normalView * rsqrt(normLen2) : float3(0, 0, -1);
    const float NdotV = saturate(dot(normalView, toCam));
    const float facingWidth = 1.0 - smoothstep(0.0, 0.75, NdotV);
    const float3 offsetView = hasEdge ? mul(offset, (float3x3)wv) : float3(0, 0, 0);
    const float3 localOffsetView = offsetView * facingWidth;
    const float localWidth = length(localOffsetView);
    const float edgeBoost = 1.0 + 5.0 * facingWidth;
    const float backShift = 0.25 + 2.0 * localWidth * edgeBoost;
    const float3 deltaView = localOffsetView + viewBack * backShift;
    hullView = bodyView + deltaView;
    const float3 a = wv[0].xyz, b = wv[1].xyz, c = wv[2].xyz;
    const float3 bc = cross(b, c), ca = cross(c, a), ab = cross(a, b);
    const float det = dot(a, bc);
    if (det * det > 1e-12 * dot(a, a) * dot(b, b) * dot(c, c)) {
        hullLocal = v.position + float3(dot(deltaView, bc), dot(deltaView, ca), dot(deltaView, ab)) / det;
    } else {
        hullLocal = v.position;
    }
}

MmsDx12GeometryVaryings uraEdgeVS(uint index : SV_VertexID) {
    MmsDx12GeometryVertex v = vertices[index];
    MmsDx12GeometryVertex old = previousVertices[index];
    MmsDx12GeometryVaryings output = (MmsDx12GeometryVaryings)0;
    float3 world, view, oldWorld, oldView;
    bool hasEdge = false, oldHasEdge = false;
    uraEdgePosition(v, worldView, worldViewProjection, world, view, hasEdge);
    if (flags.z != 0) {
        uraEdgePosition(old, previousWorldView, previousWorldViewProjection, oldWorld, oldView, oldHasEdge);
    } else {
        oldWorld = world;
        oldView = view;
    }
    output.position = mul(float4(world, 1), worldViewProjection);
    output.currentClip = mul(float4(world, 1), motionWorldViewProjection);
    output.previousClip = mul(float4(oldWorld, 1), previousWorldViewProjection);
    output.linearDepth = float2(view.z, oldView.z);
    MmsDx12SetGeneratedCoordinates(output, view, mul(float4(v.normal, 0), worldView).xyz);
    output.shadowPosition = mul(float4(v.position, 1), shadowProjection).xyz;
    output.uv = v.uv;
    output.additionalUv = v.additionalUv[0];
    output.additionalUv2 = v.additionalUv[1];
    output.additionalUv3 = v.additionalUv[2];
    output.additionalUv4 = v.additionalUv[3];
    output.edgeColor = float4((v.edgeColor >> 16) & 255, (v.edgeColor >> 8) & 255,
        v.edgeColor & 255, v.edgeColor >> 24) / 255.0;
    if (!hasEdge) output.edgeColor.a = 0;
    return output;
}

MmsDx12GeometryVaryings zplotVS(uint index : SV_VertexID) {
    MmsDx12GeometryVaryings o = vs(index);
    o.position = float4(fittedShadow(o.shadowPosition), 1);
    return o;
}

float zplotPS(MmsDx12GeometryVaryings input) : SV_Target0 { return input.position.z; }

struct Pixel {float4 color:SV_Target0;float4 motion:SV_Target1;float4 outline:SV_Target2;};
Pixel result(MmsDx12GeometryVaryings i,float4 color) {
    Pixel o;o.color=color;o.motion=float4(0,0,max(i.linearDepth.x,1e-6),0);
    o.outline = flags.x == 1 ? float4(1, 0, 0, color.a) : 0;
    if(flags.z!=0&&i.currentClip.w>0&&i.previousClip.w>0) {
        float3 current=i.currentClip.xyz/i.currentClip.w,previous=i.previousClip.xyz/i.previousClip.w;
        o.motion=float4((previous.xy-current.xy)*float2(.5,-.5),max(i.linearDepth.x,1e-6),max(i.linearDepth.y,1e-6));
    }
    return o;
}
float4 projectedColor(float edgeAlpha) {
    // The model edge stream supplies diffuse alpha; its white PNG 114
    // texture modulates that alpha. Accessories use the material directly.
    float alpha = flags.x == 2 ? edgeAlpha * (166.0 / 255.0) : materialAmbient.a;
    clip(alpha - 1.0 / 255.0);
    return float4(saturate(materialAmbient.rgb * lightColor.rgb), alpha);
}

// Single-target ground projection needs neither motion nor material UVs.
// UploadGroundConstants selects edge positions for models and body positions
// for accessories, matching MmsDx12ProjectGeometryVertex for these two modes.
struct ProjectedVertex { float4 position : SV_Position; float alpha : COLOR0; };
ProjectedVertex projectedVS(uint index : SV_VertexID) {
    MmsDx12GeometryVertex v = vertices[index];
    float3 position = flags.x == 2 ? v.edgePosition : v.position;
    ProjectedVertex o;
    o.position = mul(float4(position, 1), worldViewProjection);
    o.alpha = (v.edgeColor >> 24) / 255.0;
    return o;
}
float4 projectedPS(ProjectedVertex i) : SV_Target0 { return projectedColor(i.alpha); }

#ifdef MMS_STOCK_LIGHTING
// At a shared vertex the ray opposite the matching neighbor can already
// belong to a third triangle. Measure the same slope on the two parallel
// rows, requiring both depths to remain on the center side of the edge.
bool lightingCorner(int3 center, int3 offset, float2 dz, float depth, float delta, float limit) {
    [unroll] for (int side = -1; side <= 1; side += 2) {
        int3 across = int3(-offset.y, offset.x, 0) * side;
        int3 a = center + across, b = a + offset;
        float za = depth + dot(dz, across.xy);
        float da = sign(delta) * (za - dxrVisibility.Load(a).g);
        float db = sign(delta) * (za + dot(dz, offset.xy) - dxrVisibility.Load(b).g);
        if (db > limit && db <= 2 * abs(delta) && da - db >= abs(delta) &&
            dxrIndirect.Load(a).a >= .999 && dxrIndirect.Load(b).a >= .999) return true;
    }
    return false;
}

// A partly covered MSAA pixel may be shaded by a triangle that doesn't
// contain the center ray. Match its projected depth plane to a neighboring
// ray without relaxing the ordinary center depth test.
int3 lightingPixel(float4 position, uint coverage) {
    int3 center = int3(position.xy, 0);
    float2 dz = float2(ddx(position.z), ddy(position.z));
    float slope = abs(dz.x) + abs(dz.y);
    float tolerance = .000006 + min(.00002, .5 * slope) + min(.0005, slope / 256);
    float z = dxrVisibility.Load(center).g;
    float delta = position.z - z;
    if (abs(delta) <= tolerance) return center;
    uint samples = GetRenderTargetSampleCount();
    if (samples <= 1 || coverage == ((1u << samples) - 1) || dxrIndirect.Load(center).a < .999)
        return int3(-1, -1, 0);

    const int2 offsets[8] = {int2(-1,0), int2(1,0), int2(0,-1), int2(0,1),
                             int2(-1,-1), int2(1,-1), int2(-1,1), int2(1,1)};
    int3 best = int3(-1, -1, 0);
    float limit = .000002 + min(.0005, slope / 256);
    float error = limit;
    [loop] for (int k = 0; k < 8; ++k) {
        int3 offset = int3(offsets[k], 0);
        float gradient = dot(dz, offsets[k]);
        float residual = abs(dxrVisibility.Load(center + offset).g - (position.z + gradient));
        if (residual > error || dxrIndirect.Load(center + offset).a < .999) continue;
        // Extrapolate the center face from the opposite pixel. The two
        // planes must meet between the rays. Parallel layers stay separate.
        float otherGradient = z - dxrVisibility.Load(center - offset).g;
        if (dxrIndirect.Load(center - offset).a < .999) continue;
        if (sign(delta) * (otherGradient - gradient) < abs(delta)) {
            if (k >= 4 || countbits(coverage) != 1) continue;
            if (!lightingCorner(center, offset, dz, position.z, delta, limit)) continue;
        }
        error = residual;
        best = center + offset;
    }
    return best;
}
Pixel ps(MmsDx12GeometryVaryings i, uint coverage : SV_Coverage) {
#else
Pixel ps(MmsDx12GeometryVaryings i) {
#endif
    if (flags.x >= 2) return result(i, projectedColor(i.edgeColor.a));
    if (flags.x == 1) {
        if (outlineViewport.z != 0)
            i.edgeColor.a *= shellCoverage(-i.eye,any(worldViewProjection._14_24_34 != 0));
        clip(i.edgeColor.a-1./255.);
        return result(i,i.edgeColor);
    }
    float3 normal=normalize(i.normal);
    float3 direction=normalize(mul(float4(lightDirection.xyz,0),worldView).xyz);
    const float4 textureColor = diffuseMap.Sample(linearWrap, i.uv);
    float alpha = textureColor.a * materialAmbient.a;
    // DX9 clamps before modulation.
    float3 color = saturate(materialAmbient.rgb * lightColor.rgb + emissive.rgb) * textureColor.rgb;
    float visibility = 1;
    bool receivesShadow = lighting.x != 0 && lighting.y != 0;
    [branch] if (receivesShadow)
        visibility = shadowVisibility(i.shadowPosition, normal);
    float3 towardLight = -direction;
    float facing = dot(normal, towardLight);
    // Native coverage is a fraction of the two shaded colours. Feeding it
    // into a step toon ramp would quantize a filtered edge a second time.
    bool blendCoverage = receivesShadow && !isAccessory;
    float highlightGain = 1;
    bool lightAccessory = false;
#ifdef MMS_STOCK_LIGHTING
    float toonFillWeight = 0;
    // The native viewport has a half-pixel origin. The producer traces the
    // matching integer pixel center, including temporal camera jitter.
    int3 pixel = lightingPixel(i.position, coverage);
    float4 hit = dxrVisibility.Load(pixel);
    float4 bounce = dxrIndirect.Load(pixel);
    float4 lamps = dxrLights.Load(pixel);
    float4 sun = dxrSun.Load(pixel);
    if (bounce.a >= .999 &&
        (hit.b > 0 || hit.a > 0 || lamps.a >= .999 || sun.a >= 1)) {
        // The external lighting pass supplies its own ramp position.
        blendCoverage = false;
        visibility = lerp(visibility, saturate(hit.r), saturate(hit.b));
        float3 fill = bounce.rgb * hit.a + (lamps.a >= .999 ? lamps.rgb : 0);
        float3 key = lightColor.rgb;
        uint rampWidth, rampHeight;
        toonMap.GetDimensions(rampWidth, rampHeight);
        bool useRamp = !isAccessory && rampHeight > 1;
        if (sun.a >= 1) {
            highlightGain = sun.a - 1;
            // The exported sun includes N.L. A Toon surface needs the
            // unprojected key here because its ramp supplies the cosine.
            key = useRamp ? lightColor.rgb * highlightGain : sun.rgb;
        }
        if (useRamp) {
            if (!any(key > 0)) visibility = 0;
            // Luminance controls the ramp position, chroma tints the base.
            fill = max(fill, 0);
            float power = dot(fill, float3(.2126, .7152, .0722));
            toonFillWeight = power / (1 + power);
            float3 tint = 1 + fill;
            tint /= max(tint.r, max(tint.g, tint.b));
            color = saturate(materialAmbient.rgb * key + emissive.rgb) * textureColor.rgb * tint;
        } else {
            key *= visibility;
            lightAccessory = isAccessory != 0;
            color = (saturate(materialAmbient.rgb * key + emissive.rgb) +
                     materialAmbient.rgb * fill) * textureColor.rgb;
        }
    }
#endif
    float2 toonUv = float2(.5, .5 - .5 * facing);
    if (!isAccessory) {
        float3 up = any(towardLight.xz != 0) ? float3(0, 1, 0) : float3(0, 0, -1);
        float3 horizontal = normalize(cross(up, towardLight));
        float grade = saturate(.5 + .5 * dot(i.normal, towardLight));
        if (!blendCoverage) grade *= visibility;
        toonUv = float2(.5 + .5 * dot(i.normal, horizontal), 1 - saturate(grade));
    }
    if (!isAccessory || lighting.x == 0) {
        float3 band = toonMap.SampleLevel(linearClamp, toonUv, 0).rgb;
        [branch] if (blendCoverage && visibility < 1) {
            float3 shade = toonMap.SampleLevel(linearClamp, float2(toonUv.x, 1), 0).rgb;
            band = lerp(shade, band, visibility);
        }
#ifdef MMS_STOCK_LIGHTING
        if (toonFillWeight > 0) {
            float2 filledUv = float2(toonUv.x, toonUv.y * (1 - toonFillWeight));
            float3 lifted = toonMap.SampleLevel(linearClamp, filledUv, 0).rgb;
            band = lerp(band, lifted, .5 * toonFillWeight);
        }
#endif
        color *= band;
    }
    if(flags.y!=0) {
        // DX9 generates model sphere coordinates per vertex, before interpolation.
        float2 sphereNormal = isAccessory ? normal.xy : i.normal.xy;
        float2 uv = flags.y == 3 ? i.additionalUv.xy : sphereNormal * float2(.5, -.5) + .5;
        float4 sphere = sphereMap.Sample(linearWrap, uv);
        float weight = sphereMultiply.a + sphereAdd.a;
        float3 tinted = sphere.rgb * sphereMultiply.rgb + sphereAdd.rgb;
        color = flags.y == 2 ? color + tinted * weight : color * lerp(1, tinted, weight);
        // Both the additive and multiplicative model stages modulate coverage.
        if (!isAccessory) alpha *= sphere.a;
    }
    if (halfTransparentModel) alpha = .5;
    float power=specular.w==0?.1:specular.w;
    float3 highlight=saturate(specular.rgb*lightSpecular.rgb*pow(saturate(dot(normal,normalize(-direction+normalize(i.eye)))),power));
    float specVisibility = lighting.x != 0 ? min(saturate(facing * 3), visibility) : visibility;
    if (lighting.x != 0 && isAccessory && !lightAccessory) color *= lerp(toonColor.rgb, 1, specVisibility);
    highlight *= specVisibility * highlightGain;
    color += highlight;
    clip(alpha-max(1.,outlineViewport.z)/255.);
    // A grazing triangle can sample across a whole cutout. Keep real
    // soft edges by checking the local footprint for coverage.
    if (outlineViewport.z > 1 && textureColor.a < 1 && abs(dot(normal,normalize(i.eye))) < .25)
        clip(diffuseMap.SampleLevel(linearWrap,i.uv,2).a-1./255.);
    return result(i,float4(color,alpha));
}

#ifdef MMS_STOCK_LIGHTING
float4 psColor(MmsDx12GeometryVaryings input, uint coverage : SV_Coverage) : SV_Target0 {
    return ps(input, coverage).color;
}
#else
float4 psColor(MmsDx12GeometryVaryings input) : SV_Target0 { return ps(input).color; }
#endif
