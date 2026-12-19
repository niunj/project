bool hasTransparentCoverage(ivec2 pixel, float depth,
                            sampler2D sceneDepth, sampler2D opaqueColor, sampler2D sceneColor) {
    float composedDepth=texelFetch(sceneDepth,pixel,0).r;
    vec3 solid=texelFetch(opaqueColor,pixel,0).rgb;
    vec3 composed=texelFetch(sceneColor,pixel,0).rgb;
    return abs(composedDepth-depth)>1.e-7||any(greaterThan(abs(composed-solid),vec3(.001)+abs(solid)*.002));
}
