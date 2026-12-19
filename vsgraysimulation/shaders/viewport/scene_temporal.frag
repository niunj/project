#version 450
#extension GL_GOOGLE_include_directive : require
#include "scene_visibility.glsl"
layout(set=0,binding=0) uniform sampler2D sceneColor;
layout(set=0,binding=1) uniform sampler2D opaqueDepth;
layout(set=0,binding=2) uniform sampler2D motionField;
layout(set=0,binding=3) uniform sampler2D previousFrame;
layout(set=0,binding=4) uniform sampler2D sceneDepth;
layout(set=0,binding=5) uniform sampler2D opaqueColor;
layout(set=0,binding=6) uniform Frame {
    mat4 currentToPrevious;
    vec4 control; // width, height, history validity, exposure
    vec4 rasterOffset; // UV offset from stable presentation to current raster
} frame;
layout(location=0) out vec4 resolved;
layout(location=1) out float historyWeight;

float luma(vec3 rgb) {return dot(rgb,vec3(.2126,.7152,.0722));}
void main() {
    vec2 size=frame.control.xy;
    vec2 uv=gl_FragCoord.xy/size;
    vec2 rawUv=uv+frame.rasterOffset.xy;
    ivec2 p=clamp(ivec2(rawUv*size),ivec2(0),ivec2(size)-1);
    vec3 current=texture(sceneColor,rawUv).rgb;
    float depth=texelFetch(opaqueDepth,p,0).r;
    if(hasTransparentCoverage(p,depth,sceneDepth,opaqueColor,sceneColor))depth=0.;
    resolved=vec4(current,depth);
    historyWeight=0.;
    if(frame.control.z<.5||depth<=0.)return;
    vec4 displacement=texelFetch(motionField,p,0);
    if(displacement.w<.5 || displacement.z<=0.)return;
    vec2 priorUV=rawUv+displacement.xy;
    if(any(lessThan(priorUV,1./size))||
       any(greaterThan(priorUV,1.-1./size)))return;
    float oldDepth=texelFetch(previousFrame,ivec2(priorUV*size),0).a;
    if(oldDepth<=0.||abs(oldDepth-displacement.z)>max(3.e-6,.025*displacement.z))return;
    vec3 lo=current,hi=current;
    for(int y=-1;y<=1;++y)for(int x=-1;x<=1;++x){
        ivec2 tap=clamp(p+ivec2(x,y),ivec2(0),ivec2(size)-1);
        vec3 c=texelFetch(sceneColor,tap,0).rgb;
        lo=min(lo,c);hi=max(hi,c);
    }
    vec3 history=clamp(texture(previousFrame,priorUV).rgb,lo,hi);
    float disagreement=abs(luma(history)-luma(current))/max(.075,luma(current));
    float motion=length((priorUV-uv)*size);
    float weight=mix(.88,.55,smoothstep(.75,13.,motion))*
                 (1.-smoothstep(.12,.65,disagreement));
    resolved.rgb=mix(current,history,weight);
    historyWeight=weight;
}
