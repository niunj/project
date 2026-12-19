#ifndef VSGRAYSIM_MARINE_WATER_RADIANCE
#define VSGRAYSIM_MARINE_WATER_RADIANCE

layout(constant_id=1) const uint referenceMarineRadiance=0u;

// Gordon quasi-single-scattering model with NASA GIOP coefficients. The
// optical input stores total scattering, so use an estimated backscatter
// fraction in the absence of a measured phase function. The sky input is
// hemispherical irradiance divided by pi. Apply outgoing Fresnel separately.
vec3 deepWaterRadiance(vec3 absorption,vec3 scattering,vec3 skyLambert,
                       vec3 directIrradiance,float indexOfRefraction) {
    const float backscatterFraction=.12;
    vec3 backscatter=backscatterFraction*scattering;
    vec3 u=backscatter/max(vec3(1.e-6),absorption+backscatter);
    vec3 subsurfaceReflectance=u*(.0949+.0794*u);
    return (3.14159265*skyLambert+directIrradiance)*subsurfaceReflectance
           /(indexOfRefraction*indexOfRefraction);
}

#endif
