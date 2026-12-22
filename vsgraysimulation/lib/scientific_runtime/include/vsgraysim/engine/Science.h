#pragma once
#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vsgraysim::sdk {
enum class ScienceMode { Preview, Engineering, Strict };
enum class WavelengthUnit { Nanometre, Micrometre, Metre };

struct SpectrumInfo {
    std::string id, quantity, unit, description, source, edition, sha256;
    std::string grade, conditions, rights;
    std::optional<double> uncertainty;
    double firstNm{}, lastNm{};
    std::vector<double> thicknessMm;
};
struct SpectralWeight {
    double wavelengthNm, weight; // net source x optics x detector weighting
};
struct ReferenceColor {
    std::array<double,3> xyz, linearSrgb; // D65, 2 degree, Y_white=1, unclipped
};

// Clear air and falling precipitation. Cloud occupancy is integrated separately.
struct AirState {
    double temperatureK=293.15, humidity=.55, visibilityM=40000, windMps=4;
    double rainMmHour=0, snowMmHour=0, cloudBaseM=1400, cloudTopM=3200;
    double fogHeightM=450, aerosolTurbidity=1;
};
struct InfraredPath {
    double firstNm=8000, lastNm=14000;
    double distanceM=1000, observerM=0, endpointM=0;
    std::string response; // empty for a rectangular band
};
struct BandTransport {
    double transmittance=1;        // flat spectral radiance, weighted by response
    double pathRadiance=0;         // band integrated W/(m^2 sr), LTE emission only
    double observerBlackbody=0;    // same passband at local air temperature
    double weatherOpticalDepth=0;  // precipitation alone, dimensionless
};

// An immutable reference release. Lookup never changes the underlying data.
class Science {
public:
    explicit Science(const std::filesystem::path& database);
    static const Science& shared();
    std::string release() const;
    std::vector<SpectrumInfo> catalog() const;
    SpectrumInfo describe(const std::string& id) const;
    double constant(const std::string& id,const std::string& siUnit) const;
    double sample(const std::string& id, double wavelength, WavelengthUnit unit,
                  ScienceMode mode, std::optional<double> thicknessMm={}) const;
    double weightedMean(const std::string& id,const std::vector<SpectralWeight>& weights,
                        ScienceMode mode) const;
    double visibleReflectance(const std::string& id,ScienceMode mode) const;
    std::vector<SpectralWeight> response(const std::string& id,ScienceMode mode) const;
    BandTransport transport(const AirState&,const InfraredPath&,ScienceMode mode) const;
    // Estimate only. Caller explicitly assumes opaque diffuse equilibrium.
    double opaqueEmissivity(const std::string& reflectance,bool longwave,double temperatureK,ScienceMode) const;
    ReferenceColor color(const std::string& id,ScienceMode mode) const;
private:
    struct State;
    std::shared_ptr<const State> state_;
};
}
