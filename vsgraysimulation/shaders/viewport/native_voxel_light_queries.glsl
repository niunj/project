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

// Use the nearest thin dielectric once on each lighting segment. The primary
// resolve still traces the actual exit surface and the refracted background.
vec3 paneThroughput(NativeVoxelQueryHit pane,vec3 ray) {
    vec4 optical=view.instances[pane.instance].glassAbsorption;
    float thickness=view.instances[pane.instance].glassOptics.x;
    float cosine=min(1.,abs(dot(nativeVoxelWorldNormal(pane),ray)));
    float path=(thickness>0.?thickness:.004)*inversesqrt(1.-(1.-cosine*cosine)/2.25);
    vec3 filterColor=optical.w>0.?pow(clamp(optical.rgb,vec3(0),vec3(1)),vec3(path/optical.w)):vec3(1);
    float transmit=1.-mix(.04,1.,nativeFresnelLobe(cosine));
    float alpha=float(pane.cell.rgba>>24u)/255.;
    if((pane.cell.surface&(32u<<24u))!=0u) {
        float weight=float(pane.cell.normal>>24u)/255.;
        return mix(vec3(1),nativeSolidCellAlbedo(pane.cell.rgba)*filterColor*(weight*transmit*transmit),alpha);
    }
    return filterColor*((1.-alpha)*transmit*transmit);
}

// Any opaque blocker terminates immediately. A clear path with a pane
// keeps its glass absorption, two Fresnel interfaces and authored coverage.
vec3 nativeLightPath(vec3 origin,vec3 direction,float minimum,float maximum) {
    NativeVoxelQueryHit solid=nativeVoxelMiss(maximum),pane=nativeVoxelMiss(maximum);
    nativeVoxelTraceScene(Ray(origin,direction),minimum,maximum,queryOpaque|queryGlass,false,true,true,solid,pane);
    if(solid.instance!=queryInvalidInstance)return vec3(0);
    return pane.instance==queryInvalidInstance?vec3(1):paneThroughput(pane,direction);
}

// The solar atlas stores a scalar visibility. Keep partial transmittance
// between the four disk samples, reserving zero for an absent entry.
const float nativeVisibilityScale=65532.;
float nativeSunPath(vec3 origin,vec3 direction,float minimum,float maximum) {
    return dot(nativeLightPath(origin,direction,minimum,maximum),vec3(.2126,.7152,.0722));
}

float nativeVoxelSolarVisibility(vec3 point,vec3 normal,float size,vec3 sun,float radius,float reach,bool disk) {
    if(dot(normal,sun)<=0.0)return 0.0;
    float bias=nativeSolidRayBias(size);
    vec3 origin=nativeSolidRayOrigin(point,normal,sun,bias);
    if(!disk)return nativeSunPath(origin,sun,bias*.25,reach);
    vec3 tangent=nativeSolidUnitTangent(sun);
    vec3 bitangent=cross(sun,tangent);
    float visible=0.0;
    for(int index=0;index<4;++index) {
        vec2 p=nativeSolidDiskSamples[index]*radius;
        vec3 direction=unitOr(sun+tangent*p.x+bitangent*p.y,sun);
        if(dot(normal,direction)>0.0)visible+=.25*nativeSunPath(origin,direction,bias*.25,reach);
    }
    return visible;
}

vec3 nativeSolidPointVisibility(NativePointLight light,vec3 position,vec3 geometryNormal,float size,bool disk) {
    vec3 direction;
    vec3 offset=light.positionRadius.xyz-position;
    float distanceSquared=dot(offset,offset);
    float distance=sqrt(distanceSquared);
    direction=offset/max(distance,1.e-6);
    float range=light.intensityRange.w;
    if(distance<=1.e-6||distance>=range||dot(geometryNormal,direction)<=0.0) return vec3(0);
    float radius=light.positionRadius.w;
    float bias=nativeSolidRayBias(size);
    vec3 origin=nativeSolidRayOrigin(position,geometryNormal,direction,bias);
    vec3 visibility=vec3(0);
    if(disk&&radius/max(distance,.001)>.002) {
        vec3 tangent=nativeSolidUnitTangent(direction);
        vec3 bitangent=cross(direction,tangent);
        for(int index=0;index<4;++index) {
            vec2 samplePoint=nativeSolidDiskSamples[index]*radius;
            vec3 ray=light.positionRadius.xyz+tangent*samplePoint.x+bitangent*samplePoint.y-origin;
            float reach=length(ray);
            visibility+=.25*nativeLightPath(origin,ray/max(reach,1.e-6),bias*.25,reach-bias);
        }
    } else {
        vec3 ray=light.positionRadius.xyz-origin;
        float reach=length(ray);
        visibility=nativeLightPath(origin,ray/max(reach,1.e-6),bias*.25,reach-bias);
    }
    return visibility;
}

uint nativePackPointVisibility(vec3 v) {
    uvec3 q=uvec3(round(clamp(v,0.,1.)*1023.));
    return q.x|(q.y<<10u)|(q.z<<20u);
}
vec3 nativeUnpackPointVisibility(uint v) {
    return vec3(uvec3(v,v>>10u,v>>20u)&1023u)/1023.;
}

vec3 nativePointFlux(NativePointLight light,vec3 position,vec3 visibility,out vec3 direction) {
    vec3 offset=light.positionRadius.xyz-position;
    float distanceSquared=dot(offset,offset);
    float distance=sqrt(distanceSquared);
    direction=offset/max(distance,1.e-6);
    float edge=1.0-smoothstep(.8,1.0,distance/light.intensityRange.w);
    float radius=light.positionRadius.w;
    return light.intensityRange.rgb*(edge*visibility/max(radius*radius,distanceSquared));
}

vec3 nativeSolidPointAt(NativePointLight light,vec3 position,vec3 geometryNormal,float size,bool disk,out vec3 direction) {
    vec3 v=nativeSolidPointVisibility(light,position,geometryNormal,size,disk);
    return nativePointFlux(light,position,v,direction);
}

#endif
