#ifndef NATIVE_VOXEL_LIGHT_QUERIES_GLSL
#define NATIVE_VOXEL_LIGHT_QUERIES_GLSL

float nativeSolidRayBias(float cellSize) {
    return clamp(.015*cellSize,.0006,.045);
}

vec3 nativeSolidRayOrigin(vec3 point,vec3 geometryNormal,vec3 direction,float bias) {
    vec3 facing=dot(geometryNormal,direction)>=0.0?geometryNormal:-geometryNormal;
    return point+facing*bias+direction*(.5*bias);
}

vec3 nativeSolidUnitTangent(vec3 direction) {
    vec3 axis=abs(direction.y)<.9?vec3(0,1,0):vec3(1,0,0);
    return unitOr(cross(axis,direction),vec3(0,0,1));
}

const vec2 nativeSolidDiskSamples[4]=vec2[4](vec2(.29,.09),vec2(.38,-.76),vec2(-.75,-.46),vec2(-.23,.79));

float nativeVoxelSolarVisibility(vec3 point,vec3 normal,float size,vec3 sun,float radius,float reach,bool disk) {
    if(dot(normal,sun)<=0.0)return 0.0;
    float bias=nativeSolidRayBias(size);
    vec3 origin=nativeSolidRayOrigin(point,normal,sun,bias);
    if(!disk)return nativeVoxelTraceOccluded(origin,sun,bias*.25,reach)?0.0:1.0;
    vec3 tangent=nativeSolidUnitTangent(sun);
    vec3 bitangent=cross(sun,tangent);
    float visible=0.0;
    for(int index=0;index<4;++index) {
        vec2 p=nativeSolidDiskSamples[index]*radius;
        vec3 direction=unitOr(sun+tangent*p.x+bitangent*p.y,sun);
        if(dot(normal,direction)>0.0&&!nativeVoxelTraceOccluded(origin,direction,bias*.25,reach))
            visible+=.25;
    }
    return visible;
}

vec3 nativeSolidPointAt(NativePointLight light,vec3 position,vec3 geometryNormal,float size,bool disk,out vec3 direction) {
    vec3 offset=light.positionRadius.xyz-position;
    float distanceSquared=dot(offset,offset);
    float distance=sqrt(distanceSquared);
    direction=offset/max(distance,1.e-6);
    float range=light.intensityRange.w;
    if(distance<=1.e-6||distance>=range||dot(geometryNormal,direction)<=0.0) return vec3(0);
    float radius=light.positionRadius.w;
    float bias=nativeSolidRayBias(size);
    vec3 origin=nativeSolidRayOrigin(position,geometryNormal,direction,bias);
    float visibility=0.0;
    if(disk&&radius/max(distance,.001)>.002) {
        vec3 tangent=nativeSolidUnitTangent(direction);
        vec3 bitangent=cross(direction,tangent);
        for(int index=0;index<4;++index) {
            vec2 samplePoint=nativeSolidDiskSamples[index]*radius;
            vec3 ray=light.positionRadius.xyz+tangent*samplePoint.x+bitangent*samplePoint.y-origin;
            float reach=length(ray);
            if(!nativeVoxelTraceOccluded(origin,ray/max(reach,1.e-6),bias*.25,reach-bias))visibility+=.25;
        }
    } else {
        vec3 ray=light.positionRadius.xyz-origin;
        float reach=length(ray);
        visibility=nativeVoxelTraceOccluded(origin,ray/max(reach,1.e-6),bias*.25,reach-bias)?0.0:1.0;
    }
    float edge=1.0-smoothstep(.8,1.0,distance/range);
    return light.intensityRange.rgb*(edge*visibility/max(radius*radius,distanceSquared));
}

#endif
