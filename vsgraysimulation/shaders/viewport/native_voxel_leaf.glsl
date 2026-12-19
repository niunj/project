#ifndef NATIVE_VOXEL_LEAF_GLSL
#define NATIVE_VOXEL_LEAF_GLSL
// Thin-sheet backscatter is expressed as a cosine-weighted term. Bound its
// share when the shading normal and geometric normal straddle the light.
float nativeLeafTransmission(vec3 face,vec3 view,vec3 light,float thickness,float front) {
    float back=clamp(-dot(face,light),0.,1.);
    float forward=clamp(.5-.5*dot(view,light),0.,1.);
    float phase=.21+.79*forward*forward;
    float scatter=thickness*voxelFrame.plantResponse.x*back*phase;
    return min(1.-clamp(front,0.,1.),scatter);
}
// The face of the bent ribbon controls transmission. The smoothed
// upright shading normal is only suitable for the broad reflected lobe.
float nativeGrassTransmission(vec3 face,vec3 view,vec3 light,float openness,float front) {
    float forward=max(0.,-dot(view,light));
    float rim=forward*forward;
    float incidence=max(0.,-dot(face,light));
    float scatter=(.28+.52*rim)*incidence+.28*rim*rim;
    return min(max(0.,1.-front),voxelFrame.plantResponse.x*openness*scatter);
}
float nativePlantShelter(float height,float coverage) {
    float crown=smoothstep(.02,.88,height);
    return 1.-voxelFrame.plantResponse.y*coverage*(1.-crown);
}
#endif
