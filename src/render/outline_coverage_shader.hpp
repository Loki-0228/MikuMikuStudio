#pragma once
namespace mikumikustudio::antialias {
inline constexpr char kOutlineCoverageShader[] = R"hlsl(
row_major float4x4 transform : register(c0);
float4 viewport : register(c4); // half viewport dimensions, NDC jitter
float4 edgeColor : register(c5);
float4 options : register(c6); // uniform color, silhouette hull, push-back ratio, subpixel coverage
row_major float4x4 worldView : register(c7);
row_major float4x4 projection : register(c11);
float4 objectEye : register(c15); // camera point (w=1) or parallel direction away from camera (w=0)
struct Output { float4 position : POSITION; float4 color : COLOR0; };
void ApplySubpixelCoverage(inout Output result, float2 delta) {
    float width = length(delta * viewport.xy);
    if (width > 1e-5 && width < 1) {
        // Supply spatial AA with continuous subpixel coverage, preserving
        // the authored amount of ink.
        result.position.xy += delta * (1 / width - 1) * result.position.w;
        result.color.a *= width;
    }
}
Output outlineVertex(float3 edge : POSITION0, float4 color : COLOR0,
                     float3 body : POSITION1, float3 normal : NORMAL0) {
    Output result;
    result.color = options.x > 0 ? edgeColor : color;
    // Disabled PMD/PMX edges are inset, not extruded. Do not turn them into
    // visible outlines, or expand vertices across the camera plane.
    bool expanded = dot(edge - body, normal) > 0 && options.y >= 0;
    if (options.y > 0) {
        if (!expanded) {
            result.position = mul(mul(float4(edge, 1), worldView), projection);
        } else {
            float3 bodyView = mul(float4(body, 1), worldView).xyz;
            float4 baseClip = mul(float4(bodyView, 1), projection);
            float3 offsetView = mul(float4(edge - body, 0), worldView).xyz;
            bool perspective = objectEye.w > 0;
            float3 away = perspective ? bodyView : float3(0, 0, 1);
            float3 localRay = perspective ? body - objectEye.xyz : objectEye.xyz;
            float denom2 = dot(normal, normal) * dot(localRay, localRay);
            float facing = denom2 > 1e-12 ? -dot(normal, localRay) * rsqrt(denom2) : 1.0;
            float weight = 1.0 - smoothstep(0.30, 0.58, facing);
            expanded = weight > 1e-4;
            float3 finalOffset = 0;
            if (expanded) {
                finalOffset = offsetView;
                float baseRayLen2 = dot(away, away);
                if (baseRayLen2 > 1e-12) {
                    float3 rayDir = away * rsqrt(baseRayLen2);
                    float alongRay = dot(offsetView, rayDir);
                    if (alongRay < 0) finalOffset -= alongRay * rayDir;
                }
                finalOffset *= weight;
            }
            if (!expanded && options.z == 0) {
                result.position = baseClip;
            } else {
                float3 hullView = bodyView + finalOffset;
                // Follow the selected endpoint's own ray so depth changes without
                // widening the projected hull, including for off-axis vertices.
                float3 pushRay = perspective ? hullView : float3(0, 0, 1);
                float rayLength2 = dot(pushRay, pushRay);
                if (options.z != 0 && rayLength2 > 1e-12) {
                    hullView += pushRay * (options.z * length(offsetView) * rsqrt(rayLength2));
                }
                result.position = mul(float4(hullView, 1), projection);
            }
            if (options.w > 0 && expanded && baseClip.w > 1e-5 && result.position.w > 1e-5) {
                float4 offsetClip = mul(float4(finalOffset, 0), projection);
                float hullW = baseClip.w + offsetClip.w;
                if (hullW > 1e-5) {
                    // Project the displacement directly to preserve thin hulls at large clip coordinates.
                    float2 delta = (offsetClip.xy * baseClip.w - baseClip.xy * offsetClip.w) / (baseClip.w * hullW);
                    ApplySubpixelCoverage(result, delta);
                }
            }
        }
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
float4 outlinePixel(float4 color : COLOR0) : COLOR0 { return color; }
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
