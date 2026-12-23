#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_color.glsl"

layout(location = 0) in vec2 sourceUV;
layout(location = 0) out vec4 displayColor;

layout(set = 0, binding = 0) uniform sampler2D linearHdr;
layout(set = 0, binding = 1) uniform sampler2D overlayDisplayLinear;
layout(push_constant) uniform PresentParameters {
    float exposure;
    float encodeSrgb;
    vec2 aspectFit;
    float hasOverlay;
} parameters;

vec3 sampleLinearHdr(vec2 uv) {
    ivec2 size = textureSize(linearHdr, 0);
    vec2 center = uv * vec2(size) - 0.5;
    ivec2 corner = ivec2(floor(center));
    vec2 fraction = fract(center);
    ivec2 low = clamp(corner, ivec2(0), size - 1);
    ivec2 high = clamp(corner + 1, ivec2(0), size - 1);
    vec3 a = texelFetch(linearHdr, ivec2(low.x, low.y), 0).rgb;
    vec3 b = texelFetch(linearHdr, ivec2(high.x, low.y), 0).rgb;
    vec3 c = texelFetch(linearHdr, ivec2(low.x, high.y), 0).rgb;
    vec3 d = texelFetch(linearHdr, ivec2(high.x, high.y), 0).rgb;
    return mix(mix(a, b, fraction.x), mix(c, d, fraction.x), fraction.y);
}

void main() {
    vec2 uv = (sourceUV - 0.5) * parameters.aspectFit + 0.5;
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) {
        displayColor = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec3 color = max(sampleLinearHdr(uv), vec3(0.0));
    vec3 mapped = parameters.hasOverlay < 0.0 ? color : filmicRadiance(color * parameters.exposure);
    if (parameters.hasOverlay > 0.5) {
        vec4 overlay = texture(overlayDisplayLinear,uv);
        mapped = overlay.rgb + (1.0-overlay.a)*mapped;
    }
    if (parameters.encodeSrgb > 0.5) mapped = sceneLinearToSrgb(mapped);
    displayColor = vec4(mapped, 1.0);
}
