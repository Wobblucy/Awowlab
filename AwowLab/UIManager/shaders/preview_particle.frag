#version 450
layout(location = 0) in vec4 inUv;
layout(location = 1) in vec2 inUvThird;
layout(location = 2) in vec4 inColour;
layout(location = 0) out vec4 outColour;

layout(set = 1, binding = 0) uniform sampler2D textures[3];
// x: 0 one texture, 1 three with the third as alpha, 2 all three; y: blend mode;
// w: convert the colour, see toLinear
layout(push_constant) uniform Push { ivec4 value; } push;

// The pass stores sRGB, so hand it light the way it expects. A doubling blend
// doubles stored colours, not light.
vec3 toLinear(vec3 c, int blend) {
    vec3 l = pow(max(c, vec3(0.0)), vec3(2.2));
    return blend == 6 ? l * 2.2974 : l;
}

void main() {
    vec4 r = texture(textures[0], inUv.xy);
    if (push.value.x > 0) {
        vec4 b = texture(textures[1], inUv.zw);
        vec4 c = texture(textures[2], inUvThird);
        r = vec4(r.rgb * b.rgb, r.a * b.a * c.a);
        if (push.value.x == 2) r.rgb *= c.rgb;
    }
    int blend = push.value.y;
    r.rgb *= inColour.rgb;
    if (blend == 3 || blend == 7) r.rgb *= inColour.a;
    r.a *= inColour.a;
    if (blend == 1 && r.a < 0.5) discard;
    if (push.value.w == 1) r.rgb = toLinear(r.rgb, blend);
    outColour = r;
}
