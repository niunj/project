#ifndef NATIVE_VOXEL_STORM_LIGHT_GLSL
#define NATIVE_VOXEL_STORM_LIGHT_GLSL

const vec3 nativeLightningTint=vec3(.71,.83,1.0);

vec3 nativeStormCloudGlow(vec3 position,vec3 upper,float pulse) {
    vec3 offset=upper-position;
    return nativeLightningTint*(pulse/(1.0+dot(offset,offset)/2200000.0));
}

float nativeLightningNoise(uint seed) {
    seed=(seed^(seed>>16u))*0x7feb352du;
    seed=(seed^(seed>>15u))*0x846ca68bu;
    return float((seed^(seed>>16u))>>8u)*(1.0/16777216.0)-.5;
}

float nativeLightningSegment(vec3 from,vec3 axis,vec3 direction,vec3 optics,float pixelRadius,
                             float thickness,float limit) {
    vec3 offset=from-direction*dot(from,direction);
    vec3 tangent=axis-direction*dot(axis,direction);
    float parameter=clamp(-dot(offset,tangent)/max(.01,dot(tangent,tangent)),0.0,1.0);
    vec3 toPoint=from+axis*parameter;
    float depth=dot(toPoint,direction);
    if(depth<=0.0||depth>=limit)return 0.0;
    float footprint=max(thickness,depth*pixelRadius);
    float distance=length(toPoint-direction*depth);
    float cloudTransmission=1.0-optics.y*smoothstep(optics.z-100.0,optics.z+450.0,depth);
    return (1.0-smoothstep(.12*footprint,1.35*footprint,distance))*cloudTransmission*
        exp(-min(8.0,depth*max(.000015,.23*optics.x)));
}

vec3 nativeStormChannel(vec3 origin,vec3 direction,vec4 lower,vec4 upper,float pixelRadius,
                        float limit,vec3 optics) {
    if(lower.w<=0.0)return vec3(0);
    vec3 bottom=lower.xyz,top=upper.xyz;
    vec3 center=.5*(top+bottom)-origin;
    float projection=dot(center,direction);
    float bounds=.56*length(top-bottom)+330.0;
    if(projection<-bounds||projection-limit>bounds||length(center-direction*max(0.0,projection))>bounds)return vec3(0);
    uint seed=uint(upper.w)&0x7fffffu;
    vec3 last=top;
    float line=0.0;
    for(int i=1;i<=9;++i) {
        float fraction=float(i)/9.0;
        uint location=seed+uint(i)*17u;
        float envelope=190.0*sqrt(max(0.0,4.0*fraction*(1.0-fraction)));
        vec3 p=mix(top,bottom,fraction)+vec3(nativeLightningNoise(location),0.0,
            nativeLightningNoise(location+1u))*envelope;
        line=max(line,nativeLightningSegment(last-origin,p-last,direction,optics,pixelRadius,1.2,limit));
        if(i==3||i==6) {
            vec3 tip=p+vec3(430.0*nativeLightningNoise(location+4u),-170.0,
                430.0*nativeLightningNoise(location+5u));
            vec3 bend=.49*p+.51*tip+vec3(45.0*nativeLightningNoise(location+8u),0.0,32.0);
            line=max(line,.52*max(nativeLightningSegment(p-origin,bend-p,direction,optics,pixelRadius,.58,limit),
                nativeLightningSegment(bend-origin,tip-bend,direction,optics,pixelRadius,.42,limit)));
        }
        last=p;
    }
    return nativeLightningTint*(14.0*lower.w*line);
}

#endif
