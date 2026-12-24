#version 450
// The game's texture combiners and blend modes. Colours stay as the game's
// files store them (no sRGB decoding): it blends them that way too.
layout(location = 0) in vec2 inUv[3];
layout(location = 3) in vec3 inNormal;
layout(location = 4) in float inEdge;
layout(location = 0) out vec4 outColour;

struct Draw {
    mat4 root;
    vec4 colour;
    vec4 uvScale[3];
    vec4 uvShift[3];
    ivec4 uvSet;
    ivec4 material;
};
layout(std430, set = 0, binding = 1) readonly buffer Draws { Draw draws[]; };
layout(set = 1, binding = 0) uniform sampler2D textures[3];
// x: which draw; w: convert the colour, see toLinear
layout(push_constant) uniform Push { ivec4 value; } push;

// The pass stores sRGB, so hand it light the way it expects. A doubling blend
// doubles stored colours, not light.
vec3 toLinear(vec3 c, int blend) {
    vec3 l = pow(max(c, vec3(0.0)), vec3(2.2));
    return blend == 6 ? l * 2.2974 : l;
}

void main() {
    vec4 tint = draws[push.value.x].colour;
    ivec4 material = draws[push.value.x].material;
    int combiner = material.x, blend = material.y;
    vec4 a = texture(textures[0], inUv[0]);
    vec4 b = texture(textures[1], inUv[1]);
    vec4 mask = texture(textures[2], inUv[2]);

    vec3 light = tint.rgb;
    if (material.z == 1) {
        float facing = dot(normalize(inNormal), normalize(vec3(-0.6, 0.3, 0.75)));
        light *= 0.7 + 0.6 * max(facing, 0.0) + 0.1 * max(-facing, 0.0);
    }

    // Order of ability_preview::Combiner
    vec4 r;
    vec3 add = vec3(0.0);
    switch (combiner) {
        case 0: r = vec4(a.rgb, 1.0); break;
        case 1: r = a; break;
        case 2: r = a * b; break;
        case 3: r = vec4(a.rgb * b.rgb * 2.0, a.a * b.a * 2.0); break;
        case 4: r = vec4(a.rgb * b.rgb * 2.0, a.a); break;
        case 5: r = vec4(a.rgb, a.a + b.a); add = b.rgb; break;
        case 6: r = a; add = b.rgb; break;
        case 7: r = vec4(a.rgb * b.rgb, 1.0); break;
        case 8:
        case 9: r = vec4(a.rgb * b.rgb * 2.0, 1.0); break;
        case 10:
        case 11: r = vec4(a.rgb, 1.0); add = b.rgb; break;
        case 12: r = vec4(mix(a.rgb * b.rgb * 2.0, a.rgb, a.a), 1.0); break;
        case 14: r = vec4(a.rgb, 1.0); add = b.rgb * b.a * (1.0 - a.a); break;
        default: r = vec4(a.rgb, 1.0); add = b.rgb * b.a; break;
    }
    r *= mask;
    add *= mask.rgb;

    float fade = tint.a * inEdge;
    float alpha = clamp(r.a, 0.0, 1.0) * fade;
    if (blend == 1 && r.a * tint.a < 0.5) discard;
    vec3 rgb = r.rgb * light + add;
    if (blend == 3 || blend == 7) rgb *= fade;
    if (blend == 5) rgb = mix(vec3(1.0), rgb, fade);
    if (blend == 6) rgb = mix(vec3(0.5), rgb, fade);
    if (push.value.w == 1) rgb = toLinear(rgb, blend);
    outColour = vec4(rgb, blend < 2 ? 1.0 : alpha);
}
