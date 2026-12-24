#version 450
// The room the boss preview plays in: a floor and three walls, no vertex buffer
layout(set = 0, binding = 0) uniform Frame { mat4 view; mat4 projection; vec4 floorArea; } frame;
layout(location = 0) out vec3 outPosition;
layout(location = 1) flat out vec3 outNormal;

const vec3 corners[8] = vec3[](vec3(-60, -90, 0), vec3(90, -90, 0), vec3(90, 90, 0), vec3(-60, 90, 0),
                               vec3(-60, -90, 80), vec3(90, -90, 80), vec3(90, 90, 80), vec3(-60, 90, 80));
const int quads[16] = int[](0, 1, 2, 3, 2, 1, 5, 6, 3, 2, 6, 7, 1, 0, 4, 5);
const vec3 normals[4] = vec3[](vec3(0, 0, 1), vec3(-1, 0, 0), vec3(0, -1, 0), vec3(0, 1, 0));
const int triangle[6] = int[](0, 1, 2, 0, 2, 3);

void main() {
    int side = gl_VertexIndex / 6;
    outPosition = corners[quads[side * 4 + triangle[gl_VertexIndex % 6]]];
    outNormal = normals[side];
    gl_Position = frame.projection * frame.view * vec4(outPosition, 1.0);
}
