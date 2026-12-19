#ifndef VSGRAYSIM_SKY_SCATTERING_TABLE
#define VSGRAYSIM_SKY_SCATTERING_TABLE
#include "../earth_atmosphere_optics.glsl"

// The fourth coordinate is packed by relative azimuth and scattering order.
// Sample each altitude block independently to keep trilinear filtering inside it.
const int scatteringAzimuths = 4;
const int scatteringComponents = 3;
vec2 skyScatteringCoordinate(vec2 cosine) {
    vec2 x = (sqrt(.1225 + 2.60 * abs(cosine)) - .35) / 1.30;
    return clamp(.5 + .5 * sign(cosine) * x, 0., 1.);
}
vec3 skyScatteringIntegral(sampler3D table, float h, float mu, float sourceMu, int azimuth, int component) {
    vec3 size = vec3(textureSize(table, 0));
    float heights = size.z / float(scatteringAzimuths * scatteringComponents);
    vec3 index = vec3(skyScatteringCoordinate(vec2(sourceMu, mu)) * (size.xy - 1.),
        sqrt(clamp(h / EARTH_AIR_TOP, 0., 1.)) * (heights - 1.) +
        float(azimuth * scatteringComponents + component) * heights);
    return textureLod(table, (index + .5) / size, 0.).rgb;
}
vec3 skyScattering(sampler3D table, float h, float mu, float sourceMu, float cosine) {
    mu = clamp(mu, -1., 1.);
    sourceMu = clamp(sourceMu, -1., 1.);
    float horizontal = sqrt(max(0., (1. - mu * mu) * (1. - sourceMu * sourceMu)));
    float relative = horizontal > 1.e-6 ? clamp((cosine - mu * sourceMu) / horizontal, -1., 1.) : 0.;
    cosine = mu * sourceMu + horizontal * relative;
    float a = (relative + 1.) * .5 * float(scatteringAzimuths - 1);
    int a0 = int(floor(a)), a1 = min(a0 + 1, scatteringAzimuths - 1);
    vec3 scatter[3];
    for (int component = 0; component < 3; ++component) {
        scatter[component] = mix(skyScatteringIntegral(table, h, mu, sourceMu, a0, component),
                                 skyScatteringIntegral(table, h, mu, sourceMu, a1, component), fract(a));
    }
    const float g = .76;
    float mie = (1. - g * g) / (8. * 3.14159265359 * pow(1. + g * g - 2. * g * cosine, 1.5));
    return scatter[0] * earthRayleighPhase(cosine) + scatter[1] * mie + scatter[2];
}

vec3 skyAtmosphereRadiance(sampler3D table, float altitude, float rayUp, float sunUp, float raySun,
                           float moonUp, float rayMoon, float moonPhase, bool solarScattering) {
    vec3 value = solarScattering ? skyScattering(table, altitude, rayUp, sunUp, raySun) : vec3(0.);
    float lunar = earthDisplayMoon(moonPhase, sunUp);
    if (lunar > 1.e-5) value += lunar * skyScattering(table, altitude, rayUp, moonUp, rayMoon);
    return EARTH_AIR_SOLAR_SCALE * value;
}
#endif
