#pragma once
#include "../../stations/DriveModel.h"
namespace vsgraysim::stations {
// Low-speed bicycle model. Longitudinal response and steering rate are estimates.
struct G63 final: DriveModel {
    G63():DriveModel("g63/bicycle-v1","car",25.){}
    Json fields()const override{
        return Json::array({field("speed_mps","目标车速 m/s",0,-5,25),field("steer_deg","前轮转角 °",0,-32,32)});
    }
    glm::dvec3 advance(Body& b,Json& actual,const Json& input,double dt,const Environment&) const override{
        double az=glm::radians(spatial::bodyHeadingAngles(b.orientation).x);
        double v=glm::dot(b.velocity,glm::dvec3(std::sin(az),0,-std::cos(az)));
        double angle=actual.value("steer_deg",0.);
        const double target=input.at("speed_mps"),steer=input.at("steer_deg");
        const auto delta=integrate(b,dt,[&](double h){
            v=approach(v,target,h*(std::abs(target)<std::abs(v)?6.:3.));
            angle=approach(angle,steer,45.*h);
            az+=v*std::tan(glm::radians(angle))*h/2.89;
            b.velocity={v*std::sin(az),0,-v*std::cos(az)};
        });
        b.orientation=spatial::bodyHeading(glm::degrees(az),0,0);
        actual={{"steer_deg",angle},{"speed_mps",v}};
        return delta;
    }
};
}
