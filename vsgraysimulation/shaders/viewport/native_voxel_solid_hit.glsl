#ifndef NATIVE_VOXEL_SOLID_HIT_GLSL
#define NATIVE_VOXEL_SOLID_HIT_GLSL

// std430, 40 bytes per surface. Resolve fetches appearance from the cell
// reached by traversal. Depth, normal and motion retain their precision.
struct NativePackedSolidHit {
    float distance;
    float reverseDepth;
    uint shadingNormal;
    uint geometricNormal;
    uint cellIndex;
    uint surface;
    uint instancePlusOne;
    float motionX;
    float motionY;
    float oldDepth;
};

struct NativeSolidHit {
    vec4 worldDepth;
    vec4 normalSurface;
    vec4 base;
    vec4 motion;
    uvec4 ids;
    vec3 geometryNormal;
};

vec2 nativeSolidOctSigns(vec2 value) {
    return mix(vec2(-1),vec2(1),greaterThanEqual(value,vec2(0)));
}

uint nativeEncodeSolidNormal(vec3 normal) {
    vec3 oct = normal/dot(abs(normal),vec3(1));
    vec2 uv = oct.z<0.0 ? (1.0-abs(oct.yx))*nativeSolidOctSigns(oct.xy) : oct.xy;
    return packSnorm2x16(uv);
}

vec3 nativeDecodeSolidNormal(uint packed) {
    vec2 oct = unpackSnorm2x16(packed);
    vec3 normal = vec3(oct,1.0-dot(abs(oct),vec2(1)));
    if (normal.z<0.0) normal.xy=(1.0-abs(normal.yx))*nativeSolidOctSigns(normal.xy);
    return normalize(normal);
}

vec3 nativeSolidCameraDirection(vec2 uv,mat4 inverseClip,vec3 eye) {
    vec4 farPoint = inverseClip*vec4(uv*2.0-1.0,0,1);
    vec3 direction = farPoint.xyz-eye*farPoint.w;
    float squaredLength = dot(direction,direction);
    return squaredLength>1.e-12 ? direction*inversesqrt(squaredLength) : vec3(0,0,-1);
}

NativeSolidHit nativeUnpackSolidHit(NativePackedSolidHit hit,vec3 eye,vec3 direction,
                                    uvec4 instanceFlags,float cellSize,uint rgba) {
    vec4 base = unpackUnorm4x8(rgba);
    base.rgb = mix(pow((base.rgb+0.055)/1.055,vec3(2.4)),base.rgb/12.92,
                   lessThanEqual(base.rgb,vec3(0.04045)));
    return NativeSolidHit(vec4(fma(direction,vec3(hit.distance),eye),hit.reverseDepth),
        vec4(nativeDecodeSolidNormal(hit.shadingNormal),float(hit.surface&255u)/255.0),
        base,vec4(hit.motionX,hit.motionY,hit.oldDepth,float(hit.oldDepth>0.0)),
        uvec4(instanceFlags.x,hit.surface,instanceFlags.y,floatBitsToUint(cellSize)),
        nativeDecodeSolidNormal(hit.geometricNormal));
}

#endif
