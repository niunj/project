// Surface tint is applied once. A slab may add path-dependent absorption.
const float glassIor = 1.5;
struct GlassTransport {
    vec3 transmittance;
    vec3 absorption;
};

GlassTransport glassTransport(float transmission, float metallic, vec3 tint, float cosIncident) {
    const float f0 = (glassIor - 1.) * (glassIor - 1.) / ((glassIor + 1.) * (glassIor + 1.));
    float grazing = 1. - cosIncident;
    float fresnel = f0 + (1. - f0) * grazing*grazing*grazing*grazing*grazing;
    vec3 surfaceTint = clamp(tint, 0., 1.);
    float available = transmission * (1. - metallic) * (1. - fresnel);
    return GlassTransport(available * surfaceTint, available * (1. - surfaceTint));
}

// Opaque colour and depth are a snapshot taken before the transparent bin.
// A zero reverse-Z depth denotes sky; a nearer surface cannot be transmitted.
layout(constant_id=31) const uint linearHdrView = 0;
#ifdef VSG_VOXEL_BLEND
layout(set=3,binding=0) uniform sampler2D opaqueTransmissionColor;
layout(set=3,binding=1) uniform sampler2D opaqueTransmissionDepth;
layout(set=3,binding=2) uniform OpaqueTransmissionProjection {
    mat4 projection, inverseProjection;
    vec4 depthQuery;
} transmissionView;
layout(set=3,binding=3) uniform sampler2D opaqueTransmissionPyramid;

vec3 glassFaceNormal(vec3 dx, vec3 dy, vec3 v, vec3 fallback) {
    vec3 face = cross(dx, dy);
    float areaSquared = dot(face, face);
    if (areaSquared <= 1.e-26) face = fallback;
    else face *= inversesqrt(areaSquared);
    return dot(face, v) < 0. ? -face : face;
}

vec3 glassOpticalNormal(vec3 n, vec3 face, vec3 v) {
    float viewCos = clamp(dot(face, v), 0., 1.);
    float normalCos = dot(n, face);
    // Keep reflections on the visible side, with a small margin for grazing
    // rays. An incoming ray shallower than the margin can still reflect.
    float clearance = min(.01, .9 * viewCos);
    if (normalCos <= 0.) return face;
    if (2. * dot(v, n) * normalCos - viewCos >= clearance) return n;

    // Rotate in the plane of the two normals. If a and b are the view's
    // components along face and tangent, the reflected ray has a normal
    // component a*cos(2*angle) + b*sin(2*angle). Solve at the clearance.
    vec3 tangent = n - face * normalCos;
    float tangentSquared = dot(tangent, tangent);
    if (tangentSquared <= 1.e-12) return face;
    tangent *= inversesqrt(tangentSquared);
    float viewTangent = dot(v, tangent);
    float span = viewCos*viewCos + viewTangent*viewTangent;
    if (span <= 1.e-12) return face;
    float opposite = sqrt(max(span - clearance*clearance, 0.));
    float doubleAngleCos = clamp((viewCos*clearance - viewTangent*opposite) / span, -1., 1.);
    return face * sqrt(.5 + .5 * doubleAngleCos) + tangent * sqrt(.5 - .5 * doubleAngleCos);
}

float glassReflectionVisibility(vec3 n, vec3 face, vec3 v, vec3 reflected, float roughness) {
    // Linearize the reflected ray's height above the face with respect to
    // the two microfacet slopes. Their projected GGX CDF gives the fraction
    // of the filtered specular lobe visible above the geometric surface.
    float height = max(dot(face, reflected), 0.);
    vec3 gradient = 2. * (dot(face, n)*v + dot(v, n)*face);
    gradient -= n * dot(n, gradient);
    float alpha = roughness*roughness;
    float widthSquared = alpha*alpha * dot(gradient, gradient);
    if (widthSquared <= 1.e-12) return 1.;
    return .5 + .5 * height * inversesqrt(height*height + widthSquared);
}

vec3 glassBackground(vec3 exitPoint, vec3 outsideRay, float thickness) {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(opaqueTransmissionDepth, pixel, 0).r;
    if (depth > gl_FragCoord.z) return vec3(0.);
    vec3 undistorted = texelFetch(opaqueTransmissionColor, pixel, 0).rgb;
    if (thickness <= 0. || outsideRay.z >= -1.e-4) return undistorted;

    mat4 projection = transmissionView.projection;
    DepthTraceHit hit = traceSceneDepth(opaqueTransmissionDepth, opaqueTransmissionPyramid,
        projection*vec4(exitPoint,1.), projection*vec4(outsideRay,0.),
        48, 0., transmissionView.depthQuery.x>.5);
    return hit.found ? texelFetch(opaqueTransmissionColor, hit.pixel, 0).rgb : undistorted;
}
#endif

vec4 voxelSurfaceColor(vec3 radiance, float coverage) {
#ifdef VSG_VOXEL_BLEND
    return vec4(radiance * coverage, coverage);
#else
    return vec4(radiance, coverage);
#endif
}
