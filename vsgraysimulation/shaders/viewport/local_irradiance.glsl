#ifndef VSGRAYSIM_LOCAL_IRRADIANCE
#define VSGRAYSIM_LOCAL_IRRADIANCE
struct LocalIrradianceState {
    mat4 viewToScene;
    mat4 sceneToWorld;
    vec4 originAndSpacing;
    vec4 sizeAndActive;
    vec4 sunDirection, sun;
    vec4 moonDirection, moon;
};

struct LocalIrradiance {
    vec3 bounce, skyTransmission;
};

LocalIrradiance localIrradianceSample(sampler2DArray field,LocalIrradianceState state,vec3 viewPosition,
                                      vec3 viewNormal,vec3 geometricNormal) {
    const LocalIrradiance outside=LocalIrradiance(vec3(0.),vec3(1.));
    if(state.sizeAndActive.w<=0.)return outside;
    vec3 point=(state.viewToScene*vec4(viewPosition,1.)).xyz;
    ivec3 size=ivec3(state.sizeAndActive.xyz);
    vec3 surface=(point-state.originAndSpacing.xyz)/state.originAndSpacing.w;
    vec3 geometric=normalize(mat3(state.viewToScene)*geometricNormal);
    // Interpolate from the air side of the receiver. The plane test below
    // also rejects probes behind a wall when the offset straddles its cell.
    vec3 grid=surface+geometric*.18;
    vec3 edge=min(grid,vec3(size)-1.-grid);
    float blend=smoothstep(0.,.85,min(edge.x,min(edge.y,edge.z)));
    if(blend<=0.)return outside;
    vec3 n=normalize(mat3(state.viewToScene)*viewNormal);
    vec3 lobe=n*n;
    ivec3 face=ivec3(0,2,4)+ivec3(lessThan(n,vec3(0.)));
    ivec3 first=ivec3(floor(grid));
    vec3 fraction=fract(grid);
    vec3 bounce=vec3(0.),transmission=vec3(0.);
    float total=0.;
    for(int corner=0;corner<8;++corner) {
        ivec3 side=ivec3(corner&1,(corner>>1)&1,(corner>>2)&1);
        ivec3 probe=first+side;
        vec3 trilinear=mix(1.-fraction,fraction,vec3(side));
        float plane=dot(vec3(probe)-surface,geometric);
        float weight=trilinear.x*trilinear.y*trilinear.z*smoothstep(-.025,.12,plane);
        if(weight<=1.e-5)continue;
        for(int axis=0;axis<3;++axis) {
            if(lobe[axis]<=1.e-4)continue;
            ivec3 cell=probe+ivec3(0,0,face[axis]*size.z);
            vec4 incoming=texelFetch(field,cell,0);
            if(incoming.a<=0.)break;
            float amount=weight*lobe[axis];
            bounce+=incoming.rgb*amount;
            transmission+=texelFetch(field,cell+ivec3(0,0,6*size.z),0).rgb*amount;
            total+=amount;
        }
    }
    if(total<=1.e-5)return outside;
    return LocalIrradiance(bounce*(blend/total),mix(vec3(1.),transmission/total,blend));
}
#endif
