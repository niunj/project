#ifndef NATIVE_VOXEL_CLOUD_DEEP_GLSL
#define NATIVE_VOXEL_CLOUD_DEEP_GLSL
// A regional texel step translates the inner window by exactly five
// local texels. Its location follows only the snapped shadow key, so a
// paused camera cannot read a shifted tile from an earlier dispatch.
const float nativeShadowMagnification=5.;
float nativeInnerShadowSpan(ivec2 extent) {
    return float(extent.y-extent.x)/(float(extent.x)*nativeShadowMagnification);
}
// Solar transmittance from a receiver to space. More knots in the dense
// lower deck, with a fifth, implicit white sample at the highest cloud top.
vec4 nativeDeepHeights() {
    float base=voxelFrame.cloudSun.w;
    return base+max(1.,voxelFrame.cloudUp.w-base)*vec4(.14,.37,.68,1.);
}
float nativeDeepVisibility(vec4 column,float altitude) {
    vec4 h=nativeDeepHeights();
    vec4 t=clamp((altitude-vec4(voxelFrame.cloudSun.w,h.xyz))/
        (h-vec4(voxelFrame.cloudSun.w,h.xyz)),0.,1.);
    // Piecewise linear interpolation in visibility preserves the area
    // average from the spatial filter and leaves fully clear columns clear.
    return clamp(column.x+dot(t,vec4(column.yzw,1.)-column),0.,1.);
}
#endif
