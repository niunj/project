#pragma once
#include "../../stations/DriveModel.h"
namespace vsgraysim::stations {
// Assisted velocity control, not a calibrated rotor or flight dynamics model.
struct AH64 final: DriveModel {
    AH64():DriveModel("ah64/assisted-v1","rotor",65.,8.){}
    Json fields()const override{
        return Json::array({field("speed_mps","前飞速度 m/s",0,0,65),field("climb_mps","升降率 m/s",0,-8,8),
                            field("turn_dps","偏航角速度 °/s",0,-45,45)});
    }
    glm::dvec3 advance(Body& b,Json& actual,const Json& input,double dt,const Environment&) const override{
        double az=glm::radians(spatial::bodyHeadingAngles(b.orientation).x);
        double turn=actual.value("turn_dps",0.);
        const double speed=input.at("speed_mps"),climb=input.at("climb_mps"),command=input.at("turn_dps");
        auto delta=integrate(b,dt,[&](double h){
            turn=approach(turn,command,24*h);
            az+=glm::radians(turn)*h;
            auto dv=glm::dvec3(speed*std::sin(az)-b.velocity.x,0,-speed*std::cos(az)-b.velocity.z);
            b.velocity+=dv*std::min(1.,4*h/std::max(glm::length(dv),1.e-9));
            b.velocity.y=approach(b.velocity.y,climb,2.5*h);
        });
        b.orientation=spatial::bodyHeading(glm::degrees(az),0,0);
        actual={{"turn_dps",turn},{"speed_mps",std::hypot(b.velocity.x,b.velocity.z)},{"climb_mps",b.velocity.y}};
        return delta;
    }
};
}
