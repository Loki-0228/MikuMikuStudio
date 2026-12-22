#version 450
layout(location = 0) in vec4 vertexColor;
layout(location = 1) flat in float facing;
layout(location = 0) out vec4 result;

void main() {
    // Sorted transparent draws can alternate between one- and two-sided
    // materials. Do not regroup by cull mode after sorting.
    if (facing > 0.0 && !gl_FrontFacing) discard;
    if (facing < 0.0 && (gl_FrontFacing || vertexColor.a < 1.0 / 255.0)) discard;
    vec4 color = clamp(vertexColor, 0.0, 1.0);
    result = vec4(color.rgb * color.a, color.a);
}
