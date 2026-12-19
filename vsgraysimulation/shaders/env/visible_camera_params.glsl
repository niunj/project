// Camera-only controls. The first fields retain the shared sensor ABI.
layout(set = 0, binding = 0, std140) uniform VisibleCameraUBO {
    mat4 vp;
    vec4 cam, env, band, optics, det, det2, elec;
    vec4 sunDirection, thermalState, thermalExtra;
    vec4 lens;           // principal x/y in px, edge PSF sigma, focal length mm
    vec4 distortion;     // k1, k2, p1, p2
    vec4 focus;          // set distance m, defocus enabled, exposure sample weight, monochrome
    vec4 readout;        // analog gain, black level DN, dark electrons/sec, fixed seed
    vec4 nonuniformity;  // photoresponse stddev, dark offset stddev in electrons, dead pixel fraction, display gain
    vec4 qe;
    vec4 whiteBalance;
    vec4 colorRowR, colorRowG, colorRowB;
    vec4 spectralLens; // internal radiance, diffraction sigma px, NETD radiance, infrared
} camera;
