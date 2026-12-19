#include "PathModels.h"
#include "../vendor/ntia_p528/include/p528.h"

#include <cmath>

namespace vsgraysim::radio::detail {
Evaluation aeronautical(const Values& inputs)
{
    const auto polarization=inputs.at("polarization");
    if (polarization!=0. && polarization!=1.) return {"input_out_of_range",{},{}};
    ntia::Result result{};
    const auto code=ntia::P528(inputs.at("distance_km"),inputs.at("lower_msl_m"),inputs.at("upper_msl_m"),
        inputs.at("frequency_hz")/1e6,int(polarization),inputs.at("time_percent"),&result);
    if ((code!=SUCCESS && code!=SUCCESS_WITH_WARNINGS) || !std::isfinite(result.A__db))
        return {"outside_air_ground_geometry",{},{{"reference_code",double(code)}}};
    return {code==SUCCESS?"ok":"warning",result.A__db,{
        {"free_space_db",result.A_fs__db},{"atmospheric_absorption_db",result.A_a__db},
        {"lower_terminal_elevation_rad",result.theta_h1__rad},{"model_distance_km",result.d__km},
        {"propagation_mode",double(result.propagation_mode)},{"warning_flags",double(result.warnings)}}};
}
}
