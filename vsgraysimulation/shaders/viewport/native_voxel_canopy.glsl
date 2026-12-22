#ifndef NATIVE_VOXEL_CANOPY_GLSL
#define NATIVE_VOXEL_CANOPY_GLSL

// Leaf area is an optical property of the display cover. Coordinates are
// metres in the local chart. Neither this field nor its gaps enter collision.
float nativeClumpDensity(vec2 root,float level,float footprint,bool scrub) {
    float scale=scrub?.39:.19;
    vec2 p=root+vec2(.22,-.31)*level*scale;
    vec3 clump=nativeGroundDetail(p,scale,footprint);
    vec3 leaf=nativeGroundDetail(mat2(.8,.6,-.6,.8)*p+vec2(3.6,-.13)*level,scale*.34,footprint);
    return clamp(.53+.81*clump.x+.58*leaf.x,0.,1.);
}

// Integrate the occupied column above a leaf along the incident ray.
// Compress grazing paths to the horizontal extent of a clump. Long range
// terrain and whole-tree occlusion remain the responsibility of shadow pages.
float nativeCoverDepth(vec2 root,float level,float height,float coverage,
                       float footprint,bool scrub,vec3 light) {
    float overburden=clamp(1.-level,0.,1.);
    float path=overburden/max(.24,light.y);
    vec2 stepXZ=light.xz*min(height*path,scrub?1.24:.47);
    float sum=0.;
    for(int i=0;i<3;++i) {
        float u=(float(i)+.5)/3.;
        float h=level+u*overburden;
        float rho=nativeClumpDensity(root+stepXZ*u,h,footprint,scrub);
        sum+=rho*(1.19-.48*h);
    }
    return (scrub?2.15:1.74)*coverage*path*(sum/3.);
}

// Chord to the sun through a normalized ellipsoidal crown. Integrate a
// porous, tapered density, not a solid sphere. The same envelope handles
// full geometry and distant slice stacks. Canopy gaps are world anchored.
float nativeWoodDepth(mat4 pose,vec3 p,vec3 light,float skyAccess,float footprint,
                      bool scrub,bool needles) {
    // Row lengths recover the observed horizontal radii after an arbitrary
    // rotation in the source chart, including a 90-degree turn.
    vec3 extent=max(vec3(length(vec2(pose[0].x,pose[2].x)),abs(pose[1].y),
                         length(vec2(pose[0].z,pose[2].z))),vec3(.02));
    vec3 r=extent*(scrub?vec3(.49,.49,.49):vec3(.50,.38,.50));
    vec3 centre=pose[3].xyz+vec3(0.,extent.y*(scrub?.50:.64),0.);
    vec3 origin=(p-centre)/r;
    vec3 ray=normalize(light/r);
    float b=dot(origin,ray);
    float det=b*b+1.-dot(origin,origin);
    if(det<=0.)return 0.;
    float t0=max(0.,-b-sqrt(det)), t1=-b+sqrt(det);
    if(t1<=t0)return 0.;
    // Integrate in metres. Retain a shared low frequency envelope for
    // branch meshes and slices, filtering fine gaps by the pixel footprint.
    float metres=length(ray*r)*(t1-t0);
    float mass=0.;
    for(int i=0;i<5;i++) {
        vec3 q=origin+ray*mix(t0,t1,(float(i)+.5)*.2);
        float taper=needles?1.-smoothstep(.22,1.,length(q.xz)+.48*q.y):1.;
        vec3 pos=centre+q*r;
        vec2 chart=pos.xz+pos.y*vec2(.55,-.81);
        float broad=nativeGroundDetail(chart,scrub?.38:1.16,footprint).x;
        float fine=nativeGroundDetail(pos.zy+vec2(-.43,.78)*pos.x,scrub?.14:.39,footprint).x;
        float clump=smoothstep(-.35,.32,broad+.59*fine);
        mass+=taper*(.24+1.04*clump)*(1.-.66*dot(q,q));
    }
    // Crown size grows faster than leaf density. Blend the measured
    // chord with normalized path length to bound saturation in old trees.
    float path=mix(t1-t0,metres*(scrub?1.75:.43),.58);
    return path*(mass*.2)*mix(1.33,.48,skyAccess);
}

// Isotropic inter-leaf transport. Each successive order retains the
// fraction intercepted by other leaves. Sum the convergent geometric
// series, limiting outgoing energy to the incident fraction removed.
vec3 nativeCanopyScatter(vec3 albedo,float escape,float intercepted) {
    vec3 w=clamp(albedo,vec3(0.),vec3(.86));
    float gap=clamp(escape,.06,1.);
    return intercepted*gap*w/(vec3(1.)-(1.-gap)*w);
}
#endif
