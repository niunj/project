#version 460
#extension GL_GOOGLE_include_directive : require
#include "visible_camera_params.glsl"

layout(set = 0, binding = 1) uniform sampler2D apertureRadiance;
layout(location = 0) in vec2 vUv;
layout(location = 0) out vec4 outFocal;

vec2 distort(vec2 p) {
    float r2 = dot(p, p);
    vec4 k = camera.distortion;
    return p * (1.0 + (k.x + k.y*r2)*r2)
         + vec2(2.0*k.z*p.x*p.y + k.w*(r2+2.0*p.x*p.x),
                k.z*(r2+2.0*p.y*p.y) + 2.0*k.w*p.x*p.y);
}

vec3 radianceAt(vec2 uv) {
    if (any(lessThan(uv, vec2(0.0))) || any(greaterThan(uv, vec2(1.0)))) return vec3(0.0);
    vec4 incident = texture(apertureRadiance, uv);
    return camera.spectralLens.w > .5 ? vec3(incident.r) : incident.rgb;
}

void main() {
    vec2 size = camera.elec.zw;
    float focalPixels = 1000.0*camera.lens.w / camera.det2.y;
    vec2 distortedRay = (vUv * size - 0.5*size - camera.lens.xy) / focalPixels;
    vec2 ray = distortedRay;
    for (int i = 0; i < 8; ++i) ray += distortedRay - distort(ray);
    if (any(greaterThan(abs(distort(ray)-distortedRay), vec2(.001))) || any(isnan(ray))) {
        outFocal = vec4(0.0);
        return;
    }
    vec2 uv = vec2(.5) + ray * focalPixels / size;
    float field = clamp(length((uv - .5) * 2.0), 0.0, 1.0);
    float sigmaCenter = camera.optics.z;
    float sigma = mix(sigmaCenter, camera.lens.z, field);
    float cosTheta = inversesqrt(1.0 + dot(ray, ray));
    if (camera.focus.y > .5) {
        // P0 alpha is the offscreen provider's ray range in km. Convert to
        // axial distance before applying the thin-lens defocus approximation.
        float focalM = camera.lens.w * .001;
        float z = max(texture(apertureRadiance, uv).a*1000.0*cosTheta, focalM+.001);
        float imageM = focalM*z/(z-focalM);
        float focusM = camera.focus.x;
        float sensorM = focusM > 0.0 ? focalM*focusM/(focusM-focalM) : focalM;
        float diameter = focalPixels / camera.optics.x * abs(sensorM/imageM-1.0);
        sigma = min(8.0, length(vec2(sigma, .25*diameter)));
    }
    sigma = length(vec2(sigma, camera.spectralLens.y));
    vec3 radiance = radianceAt(uv);
    if (sigma > .001) {
        vec3 sum = vec3(0.0);
        float weights = 0.0;
        for (int y = -2; y <= 2; ++y) {
            for (int x = -2; x <= 2; ++x) {
                vec2 p = vec2(x, y);
                float weight = exp(-.5*dot(p,p));
                sum += weight*radianceAt(uv + p*sigma/size);
                weights += weight;
            }
        }
        radiance = sum/weights;
    }
    float cos2 = cosTheta*cosTheta;
    float vignetting = mix(1.0, cos2*cos2, camera.optics.w);
    // P2 is an exposure-averaged focal-plane irradiance in W/m².
    float apertureFactor = .78539816339 / (camera.optics.x*camera.optics.x);
    outFocal = vec4((radiance * (camera.optics.y*vignetting) + vec3(camera.spectralLens.x)) * (apertureFactor*camera.focus.z), 0.0);
}
