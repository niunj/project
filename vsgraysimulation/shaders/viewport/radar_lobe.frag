#version 450

layout(push_constant) uniform Camera { mat4 projection; mat4 modelView; } camera;
layout(set=0,binding=0,std140) uniform Appearance { vec4 tint; } appearance;
layout(set=0,binding=1,std140) uniform Beam {
    vec4 window; // tangent bounds, visual fade start (fraction of extent), cosine exponent
} beam;
layout(set=0,binding=2,std140) uniform Terrain {
    vec4 rangeFraction[21]; // 9 x 9 angular samples and an enabled flag in the final .w
} terrain;
layout(location=0) in vec3 boxPosition;
layout(location=1) flat in vec3 eye;
layout(location=0) out vec4 outColor;

float terrainRangeAt(ivec2 cell) {
    int index=cell.y*9+cell.x;
    return terrain.rangeFraction[index/4][index%4];
}

float terrainVisibility(vec2 angle, float slantRange) {
    vec2 grid=clamp((angle*.5+.5)*8.,0.,8.);
    ivec2 cell=min(ivec2(grid),ivec2(7));
    vec2 offset=grid-vec2(cell);
    vec4 stop=vec4(terrainRangeAt(cell),terrainRangeAt(cell+ivec2(1,0)),
                   terrainRangeAt(cell+ivec2(0,1)),terrainRangeAt(cell+ivec2(1,1)));
    // Blend neighboring visibility estimates at this depth, keeping each ray's stop.
    vec4 visible=1.-smoothstep(stop-.012,stop,vec4(slantRange));
    visible=mix(visible,vec4(1.),greaterThanEqual(stop,vec4(1.)));
    return mix(mix(visible.x,visible.y,offset.x),mix(visible.z,visible.w,offset.x),offset.y);
}

void main() {
    vec3 ray=boxPosition-eye;
    float boxDistance=length(ray);
    vec3 direction=ray/max(boxDistance,1.e-6);
    vec3 inv=1./mix(vec3(1.e-6),direction,greaterThan(abs(direction),vec3(1.e-6)));
    vec3 a=(vec3(-1.,-1.,0.)-eye)*inv;
    vec3 b=(vec3(1.)-eye)*inv;
    vec3 nearPlane=min(a,b);
    vec3 farPlane=max(a,b);
    float first=max(0.,max(nearPlane.x,max(nearPlane.y,nearPlane.z)));
    float last=min(farPlane.x,min(farPlane.y,farPlane.z));
    // Integrate once on the exit faces, including when the camera is inside the proxy.
    if (last<=first || abs(last-boxDistance)>max(.001,boxDistance*1.e-5)) discard;

    const int samples=24;
    float stepSize=(last-first)/float(samples);
    float thickness=0.;
    float brightness=0.;
    float entry=last;
    bool terrainBlocked=terrain.rangeFraction[20].w>0.;
    for (int i=0; i<samples; ++i) {
        float t=first+(float(i)+.5)*stepSize;
        vec3 p=eye+t*direction;
        if (p.z<=0. || any(greaterThan(abs(p.xy),vec2(p.z)))) continue;
        vec3 slant=vec3(p.xy*beam.window.xy,p.z);
        float distanceToAperture=length(slant);
        if (distanceToAperture<=1.e-6 || distanceToAperture>1.) continue;
        float visibility=terrainBlocked?terrainVisibility(p.xy/p.z,distanceToAperture):1.;
        if (visibility<.001) continue;
        float weight=pow(clamp(slant.z/distanceToAperture,0.,1.),beam.window.w);
        float edgeFade=1.-smoothstep(beam.window.z,1.,distanceToAperture);
        float density=smoothstep(.5,.98,weight)*visibility*edgeFade;
        thickness+=density;
        brightness+=density*(.58+.28*weight);
        if (density>.001) entry=min(entry,t);
    }
    float alpha=min(.58,1.-exp(-1.10*thickness*stepSize));
    if (alpha<.004) discard;

    // Test the visible lobe against opaque depth at its front, not at the proxy box.
    vec4 clip=camera.projection*camera.modelView*vec4(eye+entry*direction,1.);
    gl_FragDepth=clamp(clip.z/clip.w,0.,1.);
    vec3 hue=appearance.tint.rgb*brightness/max(thickness,1.e-6);
    outColor=vec4(hue*alpha,alpha);
}
