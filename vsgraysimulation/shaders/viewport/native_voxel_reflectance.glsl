#ifndef NATIVE_VOXEL_REFLECTANCE_GLSL
#define NATIVE_VOXEL_REFLECTANCE_GLSL
vec3 nativeSolidCellAlbedo(uint rgba) {
    vec3 rgb=unpackUnorm4x8(rgba).rgb;
    return mix(pow((rgb+.055)/1.055,vec3(2.4)),rgb/12.92,lessThanEqual(rgb,vec3(.04045)));
}


// Dielectric reflectance at normal and grazing incidence. Water pooled over
// the surface supplies its own interface and fades out the dry finish.
vec2 nativeDielectricReflectance(float authoredStrength,float pooling) {
    float strength=mix(authoredStrength,1.0,pooling);
    return vec2(strength*mix(.04,.0204,pooling),strength);
}

float nativeFresnelLobe(float cosine) {
    float edge=1.0-clamp(cosine,0.0,1.0);
    float edge2=edge*edge;
    return edge2*edge2*edge;
}

vec3 nativeMixedFresnel(vec3 base,float metal,float dielectric,float lobe) {
    return mix(vec3(dielectric),mix(base,vec3(1),lobe),metal);
}

#ifndef NATIVE_VOXEL_REFLECTANCE_NO_TABLE
#include "native_voxel_lighting_tables.glsl"
vec2 nativeGgxResponseAt(ivec2 samplePoint) {
    int i=samplePoint.y*nativeGgxDfgSize+samplePoint.x;
    return unpackUnorm2x16(opticalResponse.environmentGgxDfg[i/4][i%4]);
}

vec3 nativeEnvironmentGgx(vec3 f0,vec3 f90,float roughness,float normalDotView) {
    // Each coefficient is the directional integral of the shader's GGX
    // distribution and height-correlated Smith visibility for one Schlick
    // Fresnel weight. Apply the material's separate F0 and F90 afterwards.
    vec2 coordinate=vec2(sqrt(clamp(normalDotView,0.0,1.0)),
        (clamp(roughness,.04,1.0)-.04)/.96)*float(nativeGgxDfgSize-1);
    ivec2 lower=ivec2(floor(coordinate));
    ivec2 upper=min(lower+1,ivec2(nativeGgxDfgSize-1));
    vec2 weight=fract(coordinate);
    vec2 terms=mix(mix(nativeGgxResponseAt(lower),nativeGgxResponseAt(ivec2(upper.x,lower.y)),weight.x),
        mix(nativeGgxResponseAt(ivec2(lower.x,upper.y)),nativeGgxResponseAt(upper),weight.x),weight.y);
    return (terms.x*clamp(f0,vec3(0),vec3(1))+terms.y*clamp(f90,vec3(0),vec3(1)))/
        max(1.0,terms.x+terms.y);
}

#endif
float nativeSolidSpecularStrength(uint packedNormal) {
    return 1.0-float(packedNormal>>24u)/255.0;
}

#endif
