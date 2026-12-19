#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_color.glsl"
layout(set=0,binding=0) uniform sampler2D image;
layout(set=0,binding=1) uniform Frame {
    mat4 currentToPrevious;
    vec4 control;
    vec4 raster;
} frame;
layout(location=0) out vec4 color;
void main() {
    vec3 linear=texelFetch(image,ivec2(gl_FragCoord.xy),0).rgb;
    color=vec4(frame.raster.z>.5?clamp(linear,0.,1.):filmicRadiance(linear*frame.control.w),1.);
}
