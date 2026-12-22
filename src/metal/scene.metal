#include <metal_stdlib>
using namespace metal;

struct DrawVertex {
    float4 position;
    float4 normal;
    float4 color;
};

struct SceneVertex {
    float4 position [[position]];
    float4 color;
    float facing [[flat]];
};

vertex SceneVertex mms_scene_vertex(uint index [[vertex_id]],
                                    const device DrawVertex* vertices [[buffer(0)]],
                                    constant float4x4& wvp [[buffer(1)]]) {
    const device DrawVertex& v = vertices[index];
    SceneVertex result;
    // The host matrix rows become MSL columns, giving MMD's row-vector
    // product. Metal already maps +Y to the top of the framebuffer.
    result.position = wvp * float4(v.position.xyz, 1.f);
    result.color = v.color;
    result.facing = v.normal.w;
    return result;
}

fragment float4 mms_scene_fragment(SceneVertex input [[stage_in]], bool front [[front_facing]]) {
    // Keep mixed one- and two-sided triangles in the supplied depth order.
    if (input.facing > 0.f && !front) discard_fragment();
    if (input.facing < 0.f && (front || input.color.a < 1.f / 255.f)) discard_fragment();
    const float4 color = saturate(input.color);
    return float4(color.rgb * color.a, color.a);
}
