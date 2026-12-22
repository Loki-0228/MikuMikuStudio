#version 450
layout(location = 0) in vec4 position;
layout(location = 1) in vec4 color;
layout(location = 2) in vec4 normal;
layout(location = 0) out vec4 vertexColor;
layout(location = 1) flat out float facing;
layout(push_constant) uniform Camera { mat4 wvp; };

void main() {
    // GLSL reads each host row as a column. The resulting transpose gives
    // MMD's row-vector product, including translation in the last host row.
    gl_Position = wvp * vec4(position.xyz, 1.0);
    gl_Position.y = -gl_Position.y;
    vertexColor = color;
    facing = normal.w;
}
