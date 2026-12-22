// Keep opaque and glass identities separate. A window witness is the
// existing glass composite over its opaque/background witness.
struct EdgeSurface {
    uint solid;
    float solidDistance;
#ifndef NATIVE_SOLID_EDGE_OPAQUE
    uint glass;
    float glassDistance;
#endif
    float depth;
};

EdgeSurface emptyEdgeSurface(float depth) {
#ifdef NATIVE_SOLID_EDGE_OPAQUE
    return EdgeSurface(0u,0.0,depth);
#else
    return EdgeSurface(0u,0.0,0u,0.0,depth);
#endif
}

float depthTolerance(float depth) {
    return max(2.e-7,abs(depth)*2.e-4);
}

bool visibleTarget(uint instance,float targetDepth,float opaqueDepth) {
    return instance!=0u&&targetDepth+depthTolerance(opaqueDepth)>=opaqueDepth&&
        view.instances[instance-1u].flags.y==0u;
}

EdgeSurface edgeSurface(ivec2 pixel,ivec2 extent) {
    uint index=uint(pixel.y*extent.x+pixel.x);
    float depth=texelFetch(sceneDepth,pixel,0).r;
    EdgeSurface surface=emptyEdgeSurface(depth);
#ifndef NATIVE_SOLID_EDGE_OPAQUE
    index*=2u;
#endif
    uint solid=nativeSolid.hits[index].instancePlusOne;
    if(visibleTarget(solid,nativeSolid.hits[index].reverseDepth,depth)) {
        surface.solid=solid;
        surface.solidDistance=nativeSolid.hits[index].distance;
    }
#ifndef NATIVE_SOLID_EDGE_OPAQUE
    uint glass=nativeSolid.hits[index+1u].instancePlusOne;
    if(visibleTarget(glass,nativeSolid.hits[index+1u].reverseDepth,depth)) {
        surface.glass=glass;
        surface.glassDistance=nativeSolid.hits[index+1u].distance;
    }
#endif
    return surface;
}

bool sameInterfaces(EdgeSurface first,EdgeSurface second) {
    return first.solid==second.solid
#ifndef NATIVE_SOLID_EDGE_OPAQUE
        &&first.glass==second.glass
#endif
        ;
}

bool sameDistance(uint instance,float first,float second) {
    if(instance==0u)return true;
    float tolerance=max(1.35*view.instances[instance-1u].originCell.w,.015*min(first,second));
    return abs(first-second)<=tolerance;
}

bool sameSurface(EdgeSurface first,EdgeSurface second) {
    return sameInterfaces(first,second)&&sameDistance(first.solid,first.solidDistance,second.solidDistance)
#ifndef NATIVE_SOLID_EDGE_OPAQUE
        &&sameDistance(first.glass,first.glassDistance,second.glassDistance)
#endif
        ;
}

#ifdef NATIVE_SOLID_EDGE_OPAQUE
const int edgeInstanceCapacity=9;
const int edgeWitnessKinds=1;
const uint edgeRayInterfaces=queryOpaque;
#else
const int edgeInstanceCapacity=18;
const int edgeWitnessKinds=2;
const uint edgeRayInterfaces=queryOpaque|queryGlass;
#endif

EdgeSurface edgeRay(vec2 uv,uint instances[edgeInstanceCapacity],uint count,float blockerDepth) {
    vec2 ndc=uv*2.0-1.0;
    vec4 farPoint=view.inverseClip*vec4(ndc,0,1);
    vec3 direction=farPoint.xyz-view.eye.xyz*farPoint.w;
    float squaredLength=dot(direction,direction);
    Ray ray=Ray(view.eye.xyz,squaredLength>1.e-12?direction*inversesqrt(squaredLength):vec3(0,0,-1));
    vec4 nearPoint=view.inverseClip*vec4(ndc,1,1);
    float minimum=max(0.0,dot(nearPoint.xyz/nearPoint.w-ray.origin,ray.direction));
    float maximum=farPoint.w>1.e-15?dot(farPoint.xyz/farPoint.w-ray.origin,ray.direction):rayInfinity;
    // Preserve the centre depth of terrain, water and raster objects as a
    // visibility bound. Only re-evaluate coverage of dispatched targets.
    if(blockerDepth>0.0) {
        vec4 blocker=view.inverseClip*vec4(ndc,blockerDepth,1);
        if(blocker.w>1.e-15)maximum=min(maximum,dot(blocker.xyz/blocker.w-ray.origin,ray.direction));
    }
    NativeVoxelQueryHit solid=nativeVoxelMiss(maximum),glass=nativeVoxelMiss(maximum);
    for(uint i=0u;i<count;++i)
        nativeVoxelTraceInstance(instances[i]-1u,ray,minimum,maximum,edgeRayInterfaces,false,false,false,solid,glass);
    EdgeSurface surface=emptyEdgeSurface(blockerDepth);
    if(solid.instance!=queryInvalidInstance) {
        surface.solid=solid.instance+1u;
        surface.solidDistance=solid.distance;
    }
#ifndef NATIVE_SOLID_EDGE_OPAQUE
    if(glass.instance!=queryInvalidInstance&&glass.distance<=solid.distance) {
        surface.glass=glass.instance+1u;
        surface.glassDistance=glass.distance;
    }
#endif
    return surface;
}

const ivec2 edgeTaps[9]=ivec2[9](ivec2(0),ivec2(-1,0),ivec2(1,0),ivec2(0,-1),ivec2(0,1),
    ivec2(-1,-1),ivec2(1,-1),ivec2(-1,1),ivec2(1,1));

// Each quartet is centred. Together the eight taps occupy distinct
// rows and columns and cover the corners missed by an axial second ring.
const vec2 edgeOffsets[8]=vec2[8](vec2(-.3125,-.0625),vec2(.0625,-.3125),
    vec2(.3125,.0625),vec2(-.0625,.3125),vec2(-.4375,.1875),
    vec2(-.1875,-.4375),vec2(.4375,-.1875),vec2(.1875,.4375));

// Compact reconstruction in linear HDR. Rejecting unmatched interfaces
// precedes this filter, so a foreground edge cannot bleed into a pane.
float edgeWitnessWeight(vec2 span,float distanceDelta,float tolerance) {
    float w=max(0.,1.-dot(span,span)/3.0625);
    float d=distanceDelta/max(tolerance,1.e-5);
    return w*w/(1.+4.*d*d);
}
