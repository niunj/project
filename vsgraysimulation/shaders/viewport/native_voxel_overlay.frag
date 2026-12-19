#version 450

layout(set=2,binding=1) uniform sampler2D sceneDepth;
layout(location=0) noperspective in vec2 relativePixel;
layout(location=1) flat in vec4 color;
layout(location=2) flat in vec3 lineMetrics;
layout(location=0) out vec4 overlay;

void main() {
    if(lineMetrics.z<0.5&&gl_FragCoord.z<texelFetch(sceneDepth,ivec2(gl_FragCoord.xy),0).r)discard;
    float distanceToStroke=length(vec2(relativePixel.x,
        relativePixel.y-clamp(relativePixel.y,0.0,lineMetrics.y)));
    float coverage=1.0-smoothstep(lineMetrics.x-0.5,lineMetrics.x+0.5,distanceToStroke);
    float alpha=color.a*coverage;
    overlay=vec4(color.rgb*alpha,alpha);
}
