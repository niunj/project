#pragma once
namespace rockyenv::sensor {
// Spectral sky is an incident-light query. It has no dependency on a
// viewport, display exposure or a particular graphics backend.
struct SkyConditions {
    double sunElevationDegrees,daylight,visibilityM;
};
bool sampleSkyBand(const SkyConditions&,double lambdaMinM,double lambdaMaxM,
                   double viewElevationDegrees,double& radiance,double& sigmaPerKm,double& sunIrradiance);
}
