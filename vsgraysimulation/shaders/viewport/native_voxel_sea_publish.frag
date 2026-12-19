#version 450
// Keep the original D32 depth test and attachment ownership. Never round
// reverse depth through the half precision HDR colour format.
layout(set=2,binding=5,rgba32f) readonly uniform image2D waterResult;
layout(location=0) out vec4 linearColor;
void main() {
    vec4 sampleValue=imageLoad(waterResult,ivec2(gl_FragCoord.xy));
    if(sampleValue.w<0.)discard;
    linearColor=vec4(sampleValue.rgb,1.);
    gl_FragDepth=sampleValue.w;
}
