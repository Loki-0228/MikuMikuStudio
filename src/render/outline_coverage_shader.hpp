#pragma once
namespace mikumikustudio::antialias {
inline constexpr char kOutlineCoverageShader[] = R"hlsl(
row_major float4x4 transform : register(c0);
float4 viewport : register(c4); // half viewport dimensions, NDC jitter
float4 edgeColor : register(c5);
float4 options : register(c6); // uniform color, projection (0 stock, 1 MME, 2 fitted), reserved, subpixel coverage
row_major float4x4 worldView : register(c7);
row_major float4x4 projection : register(c11);
float4 objectEye : register(c15); // camera point (w=1) or parallel direction away from camera (w=0)
struct Output {
    float4 position : POSITION;
    float4 color : COLOR0;
    float4 shellView : TEXCOORD6; // Preserve the input signature for custom MME pixel shaders.
};
void ApplySubpixelCoverage(inout Output result, float2 delta) {
    float width = length(delta * viewport.xy);
    if (width > 1e-5 && width < 1) {
        // Supply spatial AA with continuous subpixel coverage, preserving
        // the authored amount of ink.
        result.position.xy += delta * (1 / width - 1) * result.position.w;
        result.color.a *= width;
    }
}
float silhouetteWeight(float3 body, float3 normal) {
    float3 localRay = objectEye.w > 0 ? body - objectEye.xyz : objectEye.xyz;
    float denom2 = dot(normal, normal) * dot(localRay, localRay);
    float facing = denom2 > 1e-12 ? -dot(normal, localRay) * rsqrt(denom2) : 1.0;
    float weight = 1.0 - smoothstep(0.30, 0.58, facing);
    return weight > 1e-4 ? weight : 0;
}
// g_UraEdge_03 facing-based double-sided outline:
//   NdotV >= 0.92 -> width 0 (flat front faces; retains forward-edited anime chins),
//   NdotV <= 0.45 -> full width.
//   backShift = BackShiftMin + localWidth * BackShiftRatio * edgeBoost
//   edgeBoost = 1.0 + EdgeBackBoost * pow(facingWidth, EdgeBackPower)
float uraEdgeFacingWidth(float3 normalView, float3 toCam) {
    float NdotV = saturate(dot(normalView, toCam));
    return 1.0 - smoothstep(0.45, 0.92, NdotV);
}
Output outlineVertex(float3 edge : POSITION0, float4 color : COLOR0,
                     float3 body : POSITION1, float3 normal : NORMAL0) {
    Output result;
    result.shellView = 0;
    result.color = options.x > 0 ? edgeColor : color;
    // Disabled PMD/PMX edges are inset, not extruded. Do not turn them into
    // visible outlines, or expand vertices across the camera plane.
    bool expanded = dot(edge - body, normal) > 0 && options.y >= 0;
    if (options.y == 2) {
        float3 bodyView = mul(float4(body, 1), worldView).xyz;
        bool perspective = objectEye.w > 0;
        float3 away = perspective ? bodyView : float3(0, 0, 1);
        float awayLen2 = dot(away, away);
        float3 viewBack = awayLen2 > 1e-12 ? away * rsqrt(awayLen2) : float3(0, 0, 1);
        float3 toCam = -viewBack;
        float3 offsetView = expanded ? mul(float4(edge - body, 0), worldView).xyz : float3(0, 0, 0);
        if (!expanded) result.color.a = 0;
        // Derive NdotV from the smooth outline extrusion direction when available so
        // coincident split vertices share the exact same facingWidth and backShift.
        float rawLen2 = dot(offsetView, offsetView);
        float3 normalView = rawLen2 > 1e-12 ? offsetView * rsqrt(rawLen2) : mul(float4(normal, 0), worldView).xyz;
        float normLen2 = dot(normalView, normalView);
        normalView = normLen2 > 1e-12 ? normalView * rsqrt(normLen2) : float3(0, 0, -1);
        float facingWidth = uraEdgeFacingWidth(normalView, toCam);
        float3 localOffset = offsetView * facingWidth;
        float localWidth = length(localOffset);
        float edgeBoost = 1.0 + 1.5 * facingWidth;
        float backShift = 0.22 + 1.5 * localWidth * edgeBoost;
        float3 hullView = bodyView + localOffset + viewBack * backShift;
        result.position = mul(float4(hullView, 1), projection);
        result.position.xy += viewport.zw * result.position.w;
        return result;
    }
    if (options.y == 1) {
        // A pixel-only MME pass owns opacity, depth and culling. Keep its
        // original one-sided projection and preserve disabled edge insets.
        float4 view = mul(float4(expanded ? body : edge, 1), worldView);
        if (expanded) {
            float3 offset = mul(float4(edge - body, 0), worldView).xyz;
            float3 away = objectEye.w > 0 ? view.xyz : float3(0, 0, 1);
            float rayLen2 = dot(away, away);
            if (rayLen2 > 1e-12) {
                float3 ray = away * rsqrt(rayLen2);
                offset -= min(0, dot(offset, ray)) * ray;
            }
            view.xyz += offset * silhouetteWeight(body, normal);
            view.w = 1;
        }
        result.position = mul(view, projection);
        result.position.xy += viewport.zw * result.position.w;
        return result;
    }
    result.position = mul(float4(edge, 1), transform);
    float4 origin = mul(float4(body, 1), transform);
    if (options.w > 0 && expanded && origin.w > 1e-5 && result.position.w > 1e-5) {
        float2 delta = result.position.xy / result.position.w - origin.xy / origin.w;
        ApplySubpixelCoverage(result, delta);
    }
    return result;
}
float4 outlinePixel(float4 color : COLOR0) : COLOR0 {
    return color;
}
struct MaskOutput { float4 color : COLOR0; float4 coverage : COLOR1; };
MaskOutput outlineMaskPixel(float4 color : COLOR0) {
    MaskOutput result;
    // COLOR0 is identical to the ordinary outline shader, including coverage
    // alpha. Shared SRCALPHA/INVSRCALPHA blending accumulates coverage in R of
    // the separate MRT; the existing scene depth test rejects occluded hulls.
    result.color = color;
    result.coverage = float4(1, 0, 0, color.a);
    return result;
}
)hlsl";
}
