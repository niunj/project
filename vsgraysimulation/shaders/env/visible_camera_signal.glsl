// Post-ADC exposure merge. Inputs are independently quantized detector reads.
// Result is normalized to the SHORT exposure/full-well; never changes RAW.
vec3 cameraMergedSignal(vec4 shortRaw,vec4 longRaw) {
    float maximum=exp2(camera.det2.z)-1.,black=camera.readout.y;
    vec3 shortSignal=max(vec3(0),shortRaw.rgb-black)/(maximum-black);
    float ratio=max(1.,camera.qe.w);
    if(ratio<=1.)return shortSignal;
    vec3 longSignal=max(vec3(0),longRaw.rgb-black)/(maximum-black);
    vec3 weight=vec3(1)-smoothstep(vec3(.70),vec3(.90),longSignal);
    return mix(shortSignal,longSignal/ratio,weight);
}
// Log-spaced bins retain sub-short-DN precision after dual-exposure merging.
uint cameraHistogramBin(float signal) {
    if(camera.qe.w<=1.)return uint(round(clamp(signal,0.,1.)*65535.));
    return uint(round(clamp(log2(1.+65535.*max(signal,0.))/16.,0.,1.)*65535.));
}
float cameraHistogramValue(uint bin) {
    float value=float(bin)/65535.;
    return camera.qe.w<=1.?value:(exp2(16.*value)-1.)/65535.;
}
