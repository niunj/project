// Published liquid water in kg/m³. A world tick pins this buffer for the whole draw.
layout(std430,set=0,binding=5) readonly buffer PublishedCloud {
    vec4 originCell;
    uvec4 size;
    vec4 liquidMin,liquidMax;
    float liquid[];
} publishedCloud;

vec2 publishedBoxSpan(vec3 origin,vec3 ray,float limit,vec3 lo,vec3 hi) {
    float entry=0.,exit=limit;
    for(int axis=0;axis<3;++axis) {
        if(abs(ray[axis])<1.e-7) {
            if(origin[axis]<lo[axis]||origin[axis]>hi[axis])return vec2(0);
        } else {
            float a=(lo[axis]-origin[axis])/ray[axis], b=(hi[axis]-origin[axis])/ray[axis];
            entry=max(entry,min(a,b));exit=min(exit,max(a,b));
        }
    }
    return vec2(entry,exit);
}

vec2 publishedCloudSpan(vec3 origin,vec3 ray,float limit) {
    vec3 lo=publishedCloud.originCell.xyz;
    return publishedBoxSpan(origin,ray,limit,lo,lo+vec3(publishedCloud.size.xyz)*publishedCloud.originCell.w);
}

#ifndef PUBLISHED_DOMAIN_ONLY
layout(set=0,binding=6) uniform sampler3D publishedDensity;
float publishedLiquid(vec3 p) {
    vec3 grid=(p-publishedCloud.originCell.xyz)/publishedCloud.originCell.w;
    if(any(lessThan(grid,vec3(0)))||any(greaterThanEqual(grid,vec3(publishedCloud.size.xyz))))return 0.;
    if(publishedCloud.size.w!=0u) {
        vec3 dims=vec3(publishedCloud.size.xyz);
        return textureLod(publishedDensity,clamp(grid,vec3(.5),dims-.5)/dims,0.).r;
    }
    grid=clamp(grid-.5,vec3(0),vec3(publishedCloud.size.xyz)-1.);
    uvec3 a=uvec3(grid), b=min(a+1u,publishedCloud.size.xyz-1u);
    vec3 f=fract(grid);
    uint nx=publishedCloud.size.x, slice=nx*publishedCloud.size.y;
    float planes[2];
    for(int k=0;k<2;++k) {
        uint z=(k==0?a.z:b.z)*slice;
        uint j=z+a.y*nx,h=z+b.y*nx;
        planes[k]=mix(mix(publishedCloud.liquid[j+a.x],publishedCloud.liquid[j+b.x],f.x),
                      mix(publishedCloud.liquid[h+a.x],publishedCloud.liquid[h+b.x],f.x),f.y);
    }
    return mix(planes[0],planes[1],f.z);
}


const float publishedMassExtinction=150.; // m²/kg, liquid water at 10 µm effective radius
const int publishedBrick=2; // Also used to size the native optical lattice.

// Integrate only the interval with liquid support, including the interpolation halo.
// Integral is optical depth. Units are kg/m³ × m²/kg × m.
vec4 publishedDeepDepth(vec3 origin,vec3 direction,float limit,vec4 cuts) {
    if(publishedCloud.liquidMax.x<=publishedCloud.liquidMin.x)return vec4(0);
    vec2 hit=publishedBoxSpan(origin,direction,limit,publishedCloud.liquidMin.xyz,publishedCloud.liquidMax.xyz);
    if(hit.y<=hit.x)return vec4(0);
    vec2 domain=publishedCloudSpan(origin,direction,limit);
    if(domain.y<=domain.x)return vec4(0);
    int n=clamp(int(ceil((domain.y-domain.x)/publishedCloud.originCell.w)),1,128);
    float ds=(domain.y-domain.x)/float(n);
    vec4 depth=vec4(0);
    int first=clamp(int(ceil((hit.x-domain.x)/ds-.5)),0,n);
    int end=clamp(int(floor((hit.y-domain.x)/ds-.5))+1,0,n);
    for(int i=first;i<end&&depth.w<16.;++i) {
        float start=domain.x+float(i)*ds;
        depth+=publishedLiquid(origin+direction*(start+.5*ds))*publishedMassExtinction*
            clamp(vec4(start+ds)-cuts,vec4(0),vec4(ds));
    }
    return min(depth,16.);
}
float publishedDepth(vec3 origin,vec3 direction,float limit) {
    return publishedDeepDepth(origin,direction,limit,vec4(0)).x;
}
#endif
