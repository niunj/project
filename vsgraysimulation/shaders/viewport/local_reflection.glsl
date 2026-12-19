#ifndef VSGRAYSIM_LOCAL_REFLECTION
#define VSGRAYSIM_LOCAL_REFLECTION

const float localReflectionLevels=5.;
struct LocalReflectionState {
    mat4 viewToScene, sceneToWorld;
    vec4 originAndActive, extentAndReach;
    vec4 sunDirection, sun, moonDirection, moon;
};

vec2 localReflectionUv(vec3 direction) {
    return skyDirectionUv(direction.xzy);
}

vec3 localReflectionDirection(vec2 uv) {
    float azimuth=uv.x*2.*skyPi, elevation=(uv.y-.5)*skyPi;
    return vec3(cos(azimuth)*cos(elevation),sin(elevation),sin(azimuth)*cos(elevation));
}

float reflectionDistance(sampler2D capture,vec3 ray) {
    ivec2 size=textureSize(capture,0);
    vec2 uv=localReflectionUv(ray);
    ivec2 pixel=ivec2(fract(uv.x)*size.x,clamp(int(uv.y*size.y),0,size.y-1));
    return texelFetch(capture,pixel,0).a;
}

vec3 localSpecularRadiance(sampler2D capture,sampler2DArray filtered,LocalReflectionState state,
                           vec3 viewPosition,vec3 viewReflection,float roughness,vec3 sky) {
    if(state.originAndActive.w<=0.)return sky;
    vec3 p=(state.viewToScene*vec4(viewPosition,1.)).xyz-state.originAndActive.xyz;
    vec3 extent=state.extentAndReach.xyz;
    vec3 edge=max(vec3(0.),1.-abs(p)/extent);
    float weight=smoothstep(0.,.38,min(edge.x,min(edge.y,edge.z)))*state.originAndActive.w;
    if(weight<=0.)return sky;
    vec3 r=normalize(mat3(state.viewToScene)*viewReflection);
    vec3 distanceToExit=(extent-mix(-p,p,greaterThanEqual(r,vec3(0.))))/max(abs(r),vec3(1.e-5));
    float t=min(distanceToExit.x,min(distanceToExit.y,distanceToExit.z));
    vec3 probeDirection=normalize(p+t*r);
    // Refine the box projection with the hit radius captured at that angle.
    // Keep broad reflections continuous across depth discontinuities.
    if(roughness<.55) {
        vec3 boxDirection=probeDirection;
        float along=dot(p,r);
        float perpendicular2=max(0.,dot(p,p)-along*along);
        for(int iteration=0;iteration<2;++iteration) {
            float depth=reflectionDistance(capture,probeDirection);
            if(depth==0.||depth*depth<=perpendicular2)break;
            float hit=sqrt(depth*depth-perpendicular2)-along;
            if(hit<.08) {weight*=smoothstep(0.,.08,hit);break;}
            probeDirection=normalize(p+hit*r);
        }
        probeDirection=normalize(mix(probeDirection,boxDirection,smoothstep(.38,.55,roughness)));
    }
    vec2 uv=localReflectionUv(probeDirection);
    float layer=sqrt(clamp(roughness,0.,1.))*(localReflectionLevels-1.);
    vec4 local=mix(textureLod(filtered,vec3(uv,floor(layer)),0.),
                   textureLod(filtered,vec3(uv,ceil(layer)),0.),fract(layer));
    return sky*(1.-weight*local.a)+weight*local.rgb;
}
#endif
