#version 450
layout(location = 0) in vec3 inPosition;
layout(location = 1) flat in vec3 inNormal;
layout(location = 0) out vec4 outColour;

layout(set = 0, binding = 0) uniform Frame { mat4 view; mat4 projection; vec4 floorArea; } frame;
layout(set = 1, binding = 0) uniform sampler2D textures[3];

float line(float x, float width) {
    float f = fwidth(x);
    float d = abs(fract(x - 0.5) - 0.5);
    return (1.0 - smoothstep(width, width + 1.5 * f, d)) * clamp(1.0 - f * 2.0, 0.0, 1.0);
}

// The floor picture is read as linear light; everything here is as stored
vec3 encode(vec3 c) {
    return mix(1.055 * pow(max(c, vec3(0.0)), vec3(1.0 / 2.4)) - 0.055, c * 12.92, lessThan(c, vec3(0.0031308)));
}

void main() {
    bool ground = inNormal.z > 0.5;
    vec2 g = ground ? inPosition.xy : abs(inNormal.x) > 0.5 ? inPosition.yz : inPosition.xz;
    vec3 c = vec3(ground ? 0.36 : 0.32);
    c *= 1.0 + 0.18 * max(line(g.x / 5.0, 0.01), line(g.y / 5.0, 0.01));
    float r = length(inPosition.xy - vec2(16.0, 0.0));
    c *= ground ? 0.62 * exp(-r * r / 3500.0) + 0.2 : 0.42 * exp(-inPosition.z / 45.0);
    // As EncounterTextureManager lays it: image right is +Y, image down is +X
    if (ground && frame.floorArea.z > 0.0) {
        vec2 t = (inPosition.xy - frame.floorArea.xy) / frame.floorArea.zw + 0.5;
        vec4 m = textureLod(textures[0], t.yx, 0.0);
        if (t == clamp(t, 0.0, 1.0)) c = mix(c, encode(m.rgb) * mix(1.0, 0.15, smoothstep(35.0, 75.0, r)), m.a);
    }
    outColour = vec4(c, 1.0);
}
