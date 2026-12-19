#ifndef NATIVE_VOXEL_CLOUD_TEMPORAL_DEPTH
#define NATIVE_VOXEL_CLOUD_TEMPORAL_DEPTH

// Reverse Z spans several orders of magnitude in the Earth camera. Keep
// relative tolerance in an FP16-friendly logarithmic range, including a
// finite sky sentinel. Positive stored values always pack to a finite float.
float nativeCloudHistoryDepth(float reverseZ) {
    return reverseZ>0.0?1.0-log2(clamp(reverseZ,1.e-12,1.0)):48.0;
}

#endif
