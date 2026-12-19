#pragma once

#include <vsgraysim/earth/VoxelSpatialMath.h>
#include <nlohmann/json.hpp>
#include <numbers>
#include <algorithm>
#include <cmath>

namespace vsgraysim::gui {
inline constexpr double modelRadians=std::numbers::pi/180.;

inline glm::dvec3 modelDirection(double azimuth,double elevation) {
    const double a=azimuth*modelRadians,e=elevation*modelRadians;
    return {std::cos(e)*std::sin(a),std::sin(e),-std::cos(e)*std::cos(a)};
}

inline glm::dvec3 modelViewDirection(const nlohmann::json& camera) {
    return modelDirection(509.-camera.at("yaw_deg").get<double>(),
                          std::clamp(23.+camera.at("pitch_deg").get<double>(),-65.,75.));
}

inline glm::dmat4 modelRotation(const nlohmann::json& camera,const nlohmann::json& fallback) {
    const auto& angle=camera.contains("model_rotation_deg") ? camera.at("model_rotation_deg") : fallback;
    return glm::mat4_cast(simcore::bodyHeading(angle.at(1).get<double>(),angle.at(0).get<double>(),angle.at(2).get<double>()));
}

inline glm::dvec3 rotateModelDirection(const glm::dmat4& rotation,const glm::dvec3& direction) {
    const auto transformed=rotation*glm::dvec4(direction,0.);
    return {transformed.x,transformed.y,transformed.z};
}

inline std::pair<double,double> modelAspect(const glm::dvec3& direction) {
    const double a=std::atan2(direction.x,-direction.z)/modelRadians;
    return {std::fmod(a+360.,360.),std::atan2(direction.y,std::hypot(direction.x,direction.z))/modelRadians};
}

inline nlohmann::json unposedModelDefinition(const nlohmann::json& specification) {
    auto definition=specification.at("definition");
    definition.at("objects").at(0)["rotation_deg"]={0.,0.,0.};
    return definition;
}
}
