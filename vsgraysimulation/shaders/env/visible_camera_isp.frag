#version 460
#extension GL_GOOGLE_include_directive : require
#include "visible_camera_params.glsl"
#include "visible_camera_signal.glsl"

layout(set = 0, binding = 1) uniform sampler2D rawDn;
layout(set=0,binding=2) uniform sampler2D windowBounds;
layout(set=0,binding=3) uniform sampler2D longRawDn;
layout(set=0,binding=4) uniform sampler2D histogramCurve;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outImage;

vec3 srgb(vec3 linear) {
    linear = clamp(linear, 0.0, 1.0);
    return mix(1.055*pow(linear, vec3(1.0/2.4))-.055, 12.92*linear,
               lessThanEqual(linear, vec3(.0031308)));
}

void main() {
    float black = camera.readout.y;
    float maxDn = exp2(camera.det2.z) - 1.0;
    vec3 linear = cameraMergedSignal(texelFetch(rawDn,ivec2(gl_FragCoord.xy),0),texelFetch(longRawDn,ivec2(gl_FragCoord.xy),0));
    if (camera.focus.w < .5) {
        vec3 balanced = linear * camera.whiteBalance.xyz;
        linear = vec3(dot(camera.colorRowR.xyz, balanced), dot(camera.colorRowG.xyz, balanced),
                      dot(camera.colorRowB.xyz, balanced));
    }
    vec2 window=camera.colorRowB.w>.5?texelFetch(windowBounds,ivec2(0),0).xy:vec2(camera.whiteBalance.w,camera.colorRowR.w);
    float physicalSignal=linear.r;
    linear = (linear-window.x)/max(window.y-window.x,1e-8);
    float contrast=clamp(camera.colorRowB.w-1.,0.,1.);
    if(contrast>0.) {
        uint bin=cameraHistogramBin(physicalSignal);
        vec2 cdf=texelFetch(histogramCurve,ivec2(bin%256,bin/256),0).rg;
        float rank=clamp(((cdf.x+cdf.y)*.5-.005)/.99,0.,1.);
        linear=mix(clamp(linear,0.,1.),vec3(rank),contrast);
    }
    linear = max(vec3(0),linear * camera.nonuniformity.w);
    const float compression = camera.colorRowG.w;
    if(compression > 0.0) linear = log(vec3(1.0)+compression*linear)/log(1.0+compression);
    outImage = vec4(srgb(linear), 1.0);
}
