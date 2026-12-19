#ifndef NATIVE_VOXEL_HYDROMETEORS_GLSL
#define NATIVE_VOXEL_HYDROMETEORS_GLSL

uint nativeWeatherVoxelHash(uvec3 key) {
    uint hash=key.x*1597334677u^key.y*2798796415u^key.z*3812015801u;
    hash=(hash^(hash>>16u))*2246822519u;
    hash=(hash^(hash>>13u))*3266489917u;
    return hash^(hash>>16u);
}

float nativeWeatherVoxelRandom(uvec3 key) {
    return float(nativeWeatherVoxelHash(key)>>8u)*(1.0/16777216.0);
}

vec4 nativeWeatherVoxelField(vec3 point,uvec3 seed) {
    ivec3 cell=ivec3(floor(point));
    vec3 fraction=smoothstep(vec3(0),vec3(1),fract(point));
    float largest=max(fraction.x,max(fraction.y,fraction.z));
    float smallest=min(fraction.x,min(fraction.y,fraction.z));
    float middle=dot(fraction,vec3(1))-largest-smallest;
    // The four corners of the containing tetrahedron reconstruct one
    // sparse lattice field. Ties take opposite priorities for the two
    // axes, and the zero weights remove seams between tetrahedra.
    ivec3 first=fraction.x==largest?ivec3(1,0,0):fraction.y==largest?ivec3(0,1,0):ivec3(0,0,1);
    ivec3 last=fraction.z==smallest?ivec3(0,0,1):fraction.y==smallest?ivec3(0,1,0):ivec3(1,0,0);
    uvec3 origin=uvec3(cell)+seed;
    return (1.0-largest)*unpackUnorm4x8(nativeWeatherVoxelHash(origin))+
           (largest-middle)*unpackUnorm4x8(nativeWeatherVoxelHash(origin+uvec3(first)))+
           (middle-smallest)*unpackUnorm4x8(nativeWeatherVoxelHash(origin+uvec3(1-last)))+
           smallest*unpackUnorm4x8(nativeWeatherVoxelHash(origin+1u));
}

#endif
