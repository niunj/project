#pragma once

#include <cmath>
#include <stdexcept>

namespace rockyenv::radio {

inline constexpr double lightSpeedMetresPerSecond=299792458.;

// ITU-R P.525-5 §2.3, equation (5). Isotropic point-to-point basic loss.
inline double freeSpaceLossDb(double distanceM,double frequencyHz)
{
    if (!(distanceM>0.) || !std::isfinite(distanceM) ||
        !(frequencyHz>0.) || !std::isfinite(frequencyHz))
        throw std::invalid_argument("free-space loss requires positive finite distance and frequency");
    constexpr double fourPi=12.56637061435917295385;
    return 20.*(std::log10(fourPi/lightSpeedMetresPerSecond)+std::log10(distanceM)+std::log10(frequencyHz));
}

// ITU-R P.840-9 Annex 1 §§1–2. Coefficient in (dB/km)/(g/m³).
// The temperature limits bound this study's liquid-water inputs.
inline double cloudLiquidCoefficient(double frequencyGHz,double temperatureK)
{
    if (!(frequencyGHz>=1. && frequencyGHz<=200. && temperatureK>=233. && temperatureK<=330.))
        throw std::invalid_argument("liquid-water model requires 1–200 GHz and 233–330 K");
    const double theta=300./temperatureK-1.;
    const double staticPermittivity=77.66+103.3*theta;
    const double intermediatePermittivity=.0671*staticPermittivity;
    constexpr double highPermittivity=3.52;
    const double firstRelaxation=20.20-146.*theta+316.*theta*theta;
    const double primary=frequencyGHz/firstRelaxation;
    const double secondary=primary/39.8;
    const double first=(staticPermittivity-intermediatePermittivity)/(1.+primary*primary);
    const double second=(intermediatePermittivity-highPermittivity)/(1.+secondary*secondary);
    const double real=first+second+highPermittivity;
    const double imaginary=primary*first+secondary*second;
    return .819*frequencyGHz*imaginary/((2.+real)*(2.+real)+imaginary*imaginary);
}

} // namespace rockyenv::radio
