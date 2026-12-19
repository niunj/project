#ifndef VSGRAYSIM_SCENE_COLOR
#define VSGRAYSIM_SCENE_COLOR
// Only the linear scene pass overrides this specialization constant.
layout(constant_id=31) const uint linearSceneColor=0u;

float filmicCurve(float value) {
    return value*(2.51*value+.03)/(value*(2.43*value+.59)+.14);
}

vec3 filmicRadiance(vec3 radiance) {
    vec3 x=clamp(radiance,vec3(0.),vec3(65504.));
    // Apply the filmic curve to luminance and rescale the colour, so bright
    // highlights keep their hue instead of shearing toward the strongest
    // channel. Only colours that still overflow the gamut after rescaling
    // bleed gently toward white, which reads as real highlight clipping.
    float luma=dot(x,vec3(.2126,.7152,.0722));
    float curved=filmicCurve(luma);
    vec3 scaled=x*(curved/max(luma,1.e-6));
    float peak=max(scaled.r,max(scaled.g,scaled.b));
    if(peak>1.0)scaled=mix(scaled,vec3(curved),(peak-1.0)/peak);
    return clamp(scaled,0.,1.);
}

vec3 sceneLinearToSrgb(vec3 color) {
    return mix(1.055*pow(color,vec3(1.0/2.4))-.055,
        12.92*color,lessThanEqual(color,vec3(.0031308)));
}

vec3 displayRadiance(vec3 radiance,float exposure) {
    return linearSceneColor!=0u?max(radiance,vec3(0.)):filmicRadiance(radiance*exposure);
}
#endif
