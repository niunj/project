#ifndef VSGRAYSIM_SURFACE_CLOUD_SHADOW
#define VSGRAYSIM_SURFACE_CLOUD_SHADOW

struct SurfaceCloudShadowChart {vec4 origin,east,north,up,sun,moon;};

// Move the receiver along the light ray onto the stored plane. Altitude
// changes move the footprint across the ground. Receivers too close to
// the volume or to the atlas edge use their local shadow evaluation.
float lookupSurfaceCloudShadow(sampler2D atlas,SurfaceCloudShadowChart chart,vec3 point,bool moon,out float weight) {
    weight=0.;
    vec4 light=moon?chart.moon:chart.sun;
    if(chart.up.w<=0.||light.w<=0.)return 1.;
    vec3 relative=point-chart.origin.xyz;
    float h=dot(relative,chart.up.xyz);
    if(h>=chart.north.w-80.||abs(h)>18000.)return 1.;
    vec3 projected=relative-light.xyz*(h/dot(light.xyz,chart.up.xyz));
    vec2 uv=.5+vec2(dot(projected,chart.east.xyz),dot(projected,chart.north.xyz))*chart.origin.w;
    float edge=max(abs(uv.x-.5),abs(uv.y-.5));
    if(edge>=.5)return 1.;
    weight=(1.-smoothstep(.44,.50,edge))*(1.-smoothstep(chart.north.w-280.,chart.north.w-80.,h));
    vec2 result=textureLod(atlas,uv,0.).rg;
    return moon?result.y:result.x;
}

#endif
