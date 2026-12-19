#pragma once

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace rockyenv::sensor {

// ITU-R P.526 single ideal knife edge. The signed height is perpendicular
// to the line of sight. Distances are measured along that line to its foot.
struct RadarKnifeEdgeLoss {
    double fresnelParameter;
    double oneWayPowerDb;

    static RadarKnifeEdgeLoss estimate(double clearanceM, double beforeM, double afterM, double wavelengthM) {
        if (!std::isfinite(clearanceM) || !std::isfinite(beforeM) || !std::isfinite(afterM) ||
            !std::isfinite(wavelengthM) || beforeM <= 0. || afterM <= 0. || wavelengthM <= 0.)
            throw std::invalid_argument("invalid knife-edge geometry");
        const double nu = clearanceM * std::sqrt((2. / wavelengthM) * (1. / beforeM + 1. / afterM));
        const double attenuation = nu <= -.78 ? 0. : std::max(0., 6.9 + 20. / std::log(10.) * std::asinh(nu - .1));
        return {nu, attenuation};
    }

    double reciprocalRoundTripPowerDb() const { return 2. * oneWayPowerDb; }
    double reciprocalRoundTripVoltage() const { return std::pow(10., -oneWayPowerDb / 10.); }
};

} // namespace rockyenv::sensor
