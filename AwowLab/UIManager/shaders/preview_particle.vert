#version 450
// Particle quads for the boss preview, already turned to face the camera
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inUv;
layout(location = 2) in vec2 inUvThird;
layout(location = 3) in vec4 inColour;

layout(set = 0, binding = 0) uniform Frame { mat4 view; mat4 projection; vec4 floorArea; } frame;

layout(location = 0) out vec4 outUv;
layout(location = 1) out vec2 outUvThird;
layout(location = 2) out vec4 outColour;

void main() {
    gl_Position = frame.projection * frame.view * vec4(inPosition, 1.0);
    outUv = inUv;
    outUvThird = inUvThird;
    outColour = inColour;
}
