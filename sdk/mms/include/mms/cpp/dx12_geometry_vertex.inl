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

MmsDx12GeometryVaryings MmsDx12ProjectGeometryVertex(MmsDx12GeometryVertex v, MmsDx12GeometryVertex previous,
    float4x4 wvp, float4x4 wv, float4x4 motionWvp, float4x4 priorWvp, float4x4 priorWv,
    float4x4 shadow, float4 flags, float2 outlineViewport) {
    MmsDx12GeometryVaryings output = (MmsDx12GeometryVaryings)0;
    const bool expanded = flags.x == 1 || flags.x == 2;
    const float4 world = float4(expanded ? v.edgePosition : v.position, 1);
    const float4 old = float4(expanded ? previous.edgePosition : previous.position, 1);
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
    if (flags.x == 1 && flags.w != 0) {
        const float4 body = mul(float4(v.position, 1), wvp);
        if (body.w > 1e-5 && output.position.w > 1e-5 && dot(v.edgePosition - v.position, v.normal) > 0) {
            const float2 delta = output.position.xy / output.position.w - body.xy / body.w;
            const float width = length(delta * outlineViewport);
            if (width > 1e-5 && width < 1) {
                output.position.xy += delta * (1 / width - 1) * output.position.w;
                output.edgeColor.a *= width;
            }
        }
    }
    return output;
}
)MMS_VERTEX"
