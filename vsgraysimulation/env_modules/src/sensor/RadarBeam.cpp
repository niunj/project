#include <rocky_env/SensorMaterial.h>
#include <algorithm>
#include <cmath>

namespace rockyenv::sensor {
float radarBeamExponent(double halfPowerAngle, RadarPropagationModel model) {
    if (model == RadarPropagationModel::CoherentSurface) {
        const double halfSine = std::sin(0.5 * halfPowerAngle);
        return float(std::log(0.5) / std::log1p(-2.0 * halfSine * halfSine));
    }
    if (halfPowerAngle > 0.0 && halfPowerAngle < 1.5)
        return std::clamp(float(std::log(0.5) / std::log(std::cos(float(halfPowerAngle)))), 1.0f, 5000.0f);
    return 1.0f;
}
}
