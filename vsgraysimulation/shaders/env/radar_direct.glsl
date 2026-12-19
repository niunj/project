// Monostatic coherent surface approximation. The scatter buffer carries
// complex reflection times the projected surface footprint in square metres.
// The two legs contribute 1/R each to field amplitude. A one-way power loss
// in dB becomes twice that loss on the round trip before voltage conversion.
float directRadarVoltage(float range, float oneWayLossDbPerKm) {
    return exp(-0.0002302585093 * oneWayLossDbPerKm * range)
         / (12.566370614359 * range * range);
}

float directRadarPhase(float range, float wavelength) {
    const float halfWave = 0.5 * wavelength;
    const float cycles = floor(range / halfWave);
    // Reduce range before evaluating the trigonometric functions so that
    // multiplying a large range by 4*pi/lambda cannot discard the cycles.
    precise float residual = fma(-cycles, halfWave, range);
    return -6.283185307179586 * (residual / halfWave);
}
