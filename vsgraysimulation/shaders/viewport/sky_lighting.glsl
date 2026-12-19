#ifndef VSGRAYSIM_SKY_LIGHTING
#define VSGRAYSIM_SKY_LIGHTING

const float skyPi = 3.14159265359;
const float skySpecularLevels = 5.;

vec3 ggxHalfVector(vec2 samplePoint, float roughness) {
    float alpha = roughness * roughness;
    float cosine = sqrt((1. - samplePoint.y) / (1. + (alpha * alpha - 1.) * samplePoint.y));
    float sine = sqrt(max(0., 1. - cosine * cosine));
    return vec3(cos(samplePoint.x) * sine, sin(samplePoint.x) * sine, cosine);
}

mat3 skyProbeBasis(vec3 eye) {
    vec3 up = normalize(eye * vec3(1., 1., 1.0067394967));
    vec3 east = length(eye.xy) > 1. ? normalize(vec3(-eye.y, eye.x, 0.)) : vec3(0., 1., 0.);
    return mat3(east, cross(up, east), up);
}

float skyAzimuth(vec3 direction) {
    return dot(direction.xy, direction.xy) > 1.e-12 ?
        atan(direction.y, direction.x) / (2. * skyPi) : 0.;
}

vec2 skyDirectionUv(vec3 direction) {
    return vec2(skyAzimuth(direction), .5 + asin(clamp(direction.z, -1., 1.)) / skyPi);
}

vec2 skyHemisphereUv(vec3 direction) {
    return vec2(skyAzimuth(direction), asin(clamp(direction.z, 0., 1.)) * (2. / skyPi));
}

vec3 skyDiffuse(sampler2DArray lighting, vec3 normal) {
    // Cosine-weighted irradiance divided by pi, for a Lambertian unit albedo.
    return textureLod(lighting, vec3(skyDirectionUv(normal), 0.), 0.).rgb;
}

vec4 skySpecularSample(sampler2DArray lighting, vec3 direction, float roughness) {
    float layer = 1. + sqrt(clamp(roughness, 0., 1.)) * (skySpecularLevels - 1.);
    vec2 uv = skyDirectionUv(direction);
    return mix(textureLod(lighting, vec3(uv, floor(layer)), 0.),
               textureLod(lighting, vec3(uv, ceil(layer)), 0.), fract(layer));
}

vec3 skySpecular(sampler2DArray lighting, vec3 direction, float roughness) {
    return skySpecularSample(lighting, direction, roughness).rgb;
}

vec3 skySpecularFactor(sampler2DArray lighting, vec3 f0, float ndotv, float roughness) {
    vec2 size = vec2(textureSize(lighting, 0).xy);
    vec2 uv = clamp(vec2(ndotv, roughness), .5 / size, 1. - .5 / size);
    vec2 coefficients = textureLod(lighting, vec3(uv, skySpecularLevels + 1.), 0.).rg;
    return f0 * coefficients.x + coefficients.y;
}
#endif
