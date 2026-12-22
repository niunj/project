#ifndef NATIVE_VOXEL_PROBE_SAMPLE_GLSL
#define NATIVE_VOXEL_PROBE_SAMPLE_GLSL

#include "native_voxel_probe_data.glsl"
layout(std430,set=3,binding=4) readonly buffer NativeVoxelProbeField {
    NativeVoxelProbe values[nativeProbeCount];
    uint solarVisibility[];
} nativeProbeField;

vec3 nativeVoxelProbeIrradiance(vec3 point,vec3 normal,vec3 geometricNormal,vec3 fallback) {
    // Keep the broad exterior field. The second bank is populated only
    // near an occupied model, and never substitutes for missing sky data.
    bool fine=nativeProbeField.values[nativeProbeLevelSize].key.w!=0;
    vec3 eyeCell=floor(clamp(voxelFrame.eye.xyz/nativeInteriorSpacing,vec3(-1.e8),vec3(1.e8)));
    vec3 border=vec3(nativeProbeDimensions)*.5-abs(point/nativeInteriorSpacing-eyeCell);
    float blend=fine?smoothstep(.0,1.25,min(border.x,min(border.y,border.z))):0.;
    vec3 combined=fallback;
    for(int level=0;level<=int(blend>0.);++level) {
        float spacing=level==1?nativeInteriorSpacing:nativeProbeSpacing;
        vec3 grid=(point+geometricNormal*(level==1?.025:.15))/spacing-.5;
        vec3 first=floor(clamp(voxelFrame.eye.xyz/spacing,vec3(-1.e8),vec3(1.e8)))-vec3(nativeProbeDimensions/2);
        if(any(lessThan(grid,first-1.0))||any(greaterThanEqual(grid,first+vec3(nativeProbeDimensions)))) continue;
        // The 18 m probe radius is smaller than one cloud atlas texel.
        // Re-light the cached transfer at the receiver on every draw.
        vec3 direct=voxelFrame.sunDirection.w>.5?voxelFrame.moonRadiance.rgb:nativeSunAt(point);
        vec3 sky=nativeWeatherSky(point,nativeAirUp(point));
        vec3 fraction=fract(grid);
        ivec3 base=ivec3(floor(grid));
        vec3 result=vec3(0);
        float total=0.0;
        float available=0.0;
        for(int corner=0;corner<8;++corner) {
            ivec3 offset=ivec3(corner&1,(corner>>1)&1,corner>>2);
            ivec3 key=base+offset;
            vec3 spatial=mix(1.0-fraction,fraction,vec3(offset));
            float weight=spatial.x*spatial.y*spatial.z;
            if(weight==0.)continue;
            uint slot=nativeProbeSlot(key)+uint(level*nativeProbeLevelSize);
            ivec4 identity=nativeProbeField.values[slot].key;
            if(identity.w!=level+1||any(notEqual(identity.xyz,key)))continue;

            vec3 toProbe=(vec3(key)+.5)*spacing-point;
            float distance=length(toProbe);
            vec3 toward=toProbe/max(distance,1.e-6);
            float facing=clamp(.5+.5*dot(geometricNormal,toward),0.0,1.0);
            available+=weight;
            weight*=max(.001,facing*facing);

            vec4 irradiance=vec4(0);
            vec2 moments=vec2(0);
            float angular=0.0,visibilityAngular=0.0;
            for(int axis=0;axis<3;++axis) {
                int responseLobe=2*axis+int(normal[axis]<0.0);
                int visibilityLobe=2*axis+int(toward[axis]>0.0);
                float response=abs(normal[axis]);
                float visibility=abs(toward[axis]);
                irradiance+=response*nativeProbeField.values[slot].diffuse[responseLobe];
                irradiance.rgb+=response*(direct*nativeProbeField.values[slot].solarTransfer[responseLobe].rgb+
                    sky*nativeProbeField.values[slot].skyTransfer[responseLobe].rgb);
                moments+=visibility*nativeProbeField.values[slot].distanceMoments[visibilityLobe];
                angular+=response;
                visibilityAngular+=visibility;
            }
            irradiance/=max(.001,angular);
            moments/=max(.001,visibilityAngular);
            float variance=max(level==1?.00025:.01,moments.y-moments.x*moments.x);
            float over=max(0.0,distance-moments.x-(level==1?.015:.1));
            float visibility=variance/(variance+over*over);
            weight*=visibility*visibility*visibility;
            result+=weight*(irradiance.rgb+irradiance.a*fallback);
            total+=weight;
        }
        if(available<1.e-5) continue;
        // Rejected probes are not black light samples. Fall back to the
        // receiver sky when no trustworthy side of the wall remains.
        float confidence=smoothstep(.04,.55,available)*smoothstep(.0002,.006,total);
        combined=mix(combined,result/max(1.e-6,total),confidence*(level==1?blend:1.));
    }
    return combined;
}

#endif
