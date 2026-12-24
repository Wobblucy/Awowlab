#version 450
// A spell effect or boss model for the boss preview: four-bone skinning and up
// to three texture coordinate sets. AbilityPreviewRenderer.cpp owns the layout.
layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec4 inWeights;
layout(location = 2) in uvec4 inBones;
layout(location = 3) in vec3 inNormal;
layout(location = 4) in vec4 inUv;

struct Draw {
    mat4 root;
    vec4 colour;
    vec4 uvScale[3];   // the 2x2 part, columns first
    vec4 uvShift[3];
    ivec4 uvSet;       // 0 first, 1 second, 2 environment; w: fade the edges
    ivec4 material;    // combiner, blend, lit, first bone
};
layout(set = 0, binding = 0) uniform Frame { mat4 view; mat4 projection; vec4 floorArea; } frame;
layout(std430, set = 0, binding = 1) readonly buffer Draws { Draw draws[]; };
layout(std430, set = 0, binding = 2) readonly buffer Bones { mat4 bones[]; };
layout(push_constant) uniform Push { ivec4 value; } push;

layout(location = 0) out vec2 outUv[3];
layout(location = 3) out vec3 outNormal;
layout(location = 4) out float outEdge;

void main() {
    Draw d = draws[push.value.x];
    int first = d.material.w;
    mat4 bone = bones[first + int(inBones.x)] * inWeights.x + bones[first + int(inBones.y)] * inWeights.y +
                bones[first + int(inBones.z)] * inWeights.z + bones[first + int(inBones.w)] * inWeights.w;
    mat4 world = d.root * bone;
    mat4 modelView = frame.view * world;
    vec4 position = modelView * vec4(inPosition, 1.0);
    vec3 normal = normalize(mat3(modelView) * inNormal);
    vec3 towards = normalize(position.xyz);
    gl_Position = frame.projection * position;
    outNormal = mat3(world) * inNormal;

    vec3 r = reflect(towards, normal);
    r.z += 1.0;
    vec2 environment = 0.5 * normalize(r).xy + 0.5;
    for (int i = 0; i < 3; ++i) {
        vec2 uv = d.uvSet[i] == 0 ? inUv.xy : d.uvSet[i] == 1 ? inUv.zw : environment;
        outUv[i] = mat2(d.uvScale[i].xy, d.uvScale[i].zw) * uv + d.uvShift[i].xy;
    }
    float facing = abs(dot(towards, normal));
    outEdge = d.uvSet.w == 1 ? clamp(2.7 * facing * facing - 0.4, 0.0, 1.0) : 1.0;
}
