#include "sky_lighting.glsl"
// Longitude wraps; elevation is linear over the upper hemisphere. Direction
// is reconstructed per fragment so the hemisphere is not a triangle blend.
vec3 reflectionDirection(vec2 uv,vec3 eye){
    float az=uv.x*6.28318530718,el=uv.y*1.57079632679;
    return skyProbeBasis(eye)*vec3(vec2(cos(az),sin(az))*cos(el),sin(el));
}
