R"MMS_VERTEX(
struct MmsDx12GeometryVertex {
    float3 position, normal;
    float2 uv;
    float4 additionalUv[4];
    float3 edgePosition;
    uint edgeColor;
};

struct MmsDx12GeometrySourceVertex {
    float3 position;
    float reservedPosition;
    float3 normal;
    uint reservedNormal;
    float4 reserved[10];
};

struct MmsDx12GeometryVaryings {
    float4 position : SV_Position;
    float3 normal : NORMAL;
    float3 eye : TEXCOORD2;
    float2 uv : TEXCOORD0;
    float4 additionalUv : TEXCOORD1;
    float4 edgeColor : COLOR0;
    float4 currentClip : TEXCOORD3;
    float4 previousClip : TEXCOORD4;
    float2 linearDepth : TEXCOORD5;
    float3 shadowPosition : TEXCOORD6;
    float3 textureReflection : TEXCOORD7;
    float2 textureSphere : TEXCOORD8;
    float4 additionalUv2 : TEXCOORD9;
    float4 additionalUv3 : TEXCOORD10;
    float4 additionalUv4 : TEXCOORD11;
};

void MmsDx12SetGeneratedCoordinates(inout MmsDx12GeometryVaryings output, float3 view, float3 normal) {
    output.normal = normal;
    output.eye = -view;
    const float eyeLength2 = dot(view, view);
    const float3 incident = eyeLength2 > 0 ? view * rsqrt(eyeLength2) : 0;
    output.textureReflection = reflect(incident, normal);
    const float3 sphere = output.textureReflection - float3(0, 0, 1);
    const float sphereLength2 = dot(sphere, sphere);
    output.textureSphere = sphereLength2 > 0 ? .5 + .5 * sphere.xy * rsqrt(sphereLength2) : .5;
}

float MmsDx12SilhouetteWeight(float3 normal, float3 localRay) {
    const float denom2 = dot(normal, normal) * dot(localRay, localRay);
    const float facing = denom2 > 1e-12 ? -dot(normal, localRay) * rsqrt(denom2) : 1.0;
    const float weight = 1.0 - smoothstep(0.30, 0.58, facing);
    return weight > 1e-4 ? weight : 0;
}

// A negative push must disappear with the extrusion on a retracted front.
float MmsDx12SilhouettePush(float ratio, float weight) {
    return ratio < 0 ? ratio * weight : ratio;
}

void MmsDx12SilhouettePosition(MmsDx12GeometryVertex v, float4x4 wv, float4x4 wvp,
                              float pushBack, out float3 hull, out bool expanded) {
    const float3 offset = v.edgePosition - v.position;
    hull = v.edgePosition;
    expanded = false;
    if (dot(offset, v.normal) <= 0) return;

    // An orthographic projection has constant clip W throughout an affine model.
    const bool perspective = any(float3(wvp[0].w, wvp[1].w, wvp[2].w) != 0);
    const float3 bodyView = mul(float4(v.position, 1), wv).xyz;
    const float3 away = perspective ? bodyView : float3(0, 0, 1);
    // The inverse view ray pairs with the authored normal even under unequal
    // axis scales. The same ray places the hull for both motion projections.
    const float3 a = wv[0].xyz, b = wv[1].xyz, c = wv[2].xyz;
    const float3 bc = cross(b, c), ca = cross(c, a), ab = cross(a, b);
    const float determinant = dot(a, bc);
    if (determinant * determinant <= 1e-12 * dot(a, a) * dot(b, b) * dot(c, c)) return;
    float3 localRay = float3(dot(away, bc), dot(away, ca), dot(away, ab)) / determinant;
    const float weight = MmsDx12SilhouetteWeight(v.normal, localRay);
    pushBack = MmsDx12SilhouettePush(pushBack, weight);
    expanded = weight > 0;
    const float3 offsetView = mul(offset, (float3x3)wv);
    float3 finalOffsetView = 0;
    float3 finalOffsetLocal = 0;
    if (expanded) {
        finalOffsetView = offsetView;
        const float baseRayLen2 = dot(away, away);
        if (baseRayLen2 > 1e-12) {
            const float3 rayDir = away * rsqrt(baseRayLen2);
            const float alongRay = dot(offsetView, rayDir);
            if (alongRay < 0) finalOffsetView -= alongRay * rayDir;
        }
        finalOffsetView *= weight;
        finalOffsetLocal = float3(dot(finalOffsetView, bc), dot(finalOffsetView, ca), dot(finalOffsetView, ab)) / determinant;
    }
    hull = v.position + finalOffsetLocal;
    if (pushBack == 0) return;

    float3 ray = away;
    if (perspective && expanded) {
        ray += finalOffsetView;
        localRay += finalOffsetLocal;
    }
    const float rayLength2 = dot(ray, ray);
    if (rayLength2 > 1e-12) hull += localRay * (rsqrt(rayLength2) * length(offsetView) * pushBack);
}

MmsDx12GeometryVaryings MmsDx12ProjectGeometryVertex(MmsDx12GeometryVertex v, MmsDx12GeometryVertex previous,
    float4x4 wvp, float4x4 wv, float4x4 motionWvp, float4x4 priorWvp, float4x4 priorWv,
    float4x4 shadow, float4 flags, float4 outlineViewport) {
    MmsDx12GeometryVaryings output = (MmsDx12GeometryVaryings)0;
    const bool expanded = flags.x == 1 || flags.x == 2;
    float4 world = float4(expanded ? v.edgePosition : v.position, 1);
    float4 old = float4(expanded ? previous.edgePosition : previous.position, 1);
    bool coverHull = true;
    if (flags.x == 1 && outlineViewport.z != 0) {
        MmsDx12SilhouettePosition(v, wv, wvp, outlineViewport.w, world.xyz, coverHull);
        if (flags.z != 0) {
            bool previousExpanded;
            MmsDx12SilhouettePosition(previous, priorWv, priorWvp, outlineViewport.w, old.xyz, previousExpanded);
        } else {
            old = world;
        }
    }
    const float3 view = mul(world, wv).xyz;
    output.position = mul(world, wvp);
    output.currentClip = mul(world, motionWvp);
    output.previousClip = mul(old, priorWvp);
    output.linearDepth = float2(view.z, mul(old, priorWv).z);
    MmsDx12SetGeneratedCoordinates(output, view, mul(float4(v.normal, 0), wv).xyz);
    output.shadowPosition = mul(float4(v.position, 1), shadow).xyz;
    output.uv = v.uv;
    output.additionalUv = v.additionalUv[0];
    output.additionalUv2 = v.additionalUv[1];
    output.additionalUv3 = v.additionalUv[2];
    output.additionalUv4 = v.additionalUv[3];
    output.edgeColor = float4((v.edgeColor >> 16) & 255, (v.edgeColor >> 8) & 255,
        v.edgeColor & 255, v.edgeColor >> 24) / 255.0;
    if (flags.x == 1 && flags.w != 0 && coverHull) {
        const float4 body = mul(float4(v.position, 1), wvp);
        if (body.w > 1e-5 && output.position.w > 1e-5 && dot(v.edgePosition - v.position, v.normal) > 0) {
            const float2 delta = output.position.xy / output.position.w - body.xy / body.w;
            const float width = length(delta * outlineViewport.xy);
            if (width > 1e-5 && width < 1) {
                output.position.xy += delta * (1 / width - 1) * output.position.w;
                output.edgeColor.a *= width;
            }
        }
    }
    return output;
}

MmsDx12GeometryVaryings MmsDx12ProjectGeometryVertex(MmsDx12GeometryVertex v, MmsDx12GeometryVertex previous,
    float4x4 wvp, float4x4 wv, float4x4 motionWvp, float4x4 priorWvp, float4x4 priorWv,
    float4x4 shadow, float4 flags, float2 outlineViewport) {
    return MmsDx12ProjectGeometryVertex(v, previous, wvp, wv, motionWvp, priorWvp, priorWv, shadow,
        flags, float4(outlineViewport, 0, 0));
}
)MMS_VERTEX"
