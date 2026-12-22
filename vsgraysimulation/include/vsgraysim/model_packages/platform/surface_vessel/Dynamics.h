#pragma once
#include "../../stations/DriveModel.h"

namespace vsgraysim::stations {
// Horizontal drive only. Surface pose, waves and collisions remain scene-owned.
class SurfaceVessel : public DriveModel {
protected:
    struct Hull {
        double fullRpm, reverseRpm, slowRpm, halfRpm, spoolS, gearDps;
        double acceleration, yawGain, yawS, swayS, drift;
    };
    const Hull hull;
    SurfaceVessel(const char* revision,Hull profile,double referenceMps=12.)
        :DriveModel(revision,"bridge",referenceMps),hull(profile){}
public:
    SurfaceVessel():SurfaceVessel("surface-vessel/v1",{150,-60,55,95,4,2.5,.32,1.8,12,1,0}){}
    Json fields()const override{
        return Json::array({choices("telegraph","车钟","slow",{{"astern","倒车"},{"stop","停车"},{"slow","前进一"},
            {"half","前进二"},{"full","前进三"},{"rpm","转速控制"}}),
            field("rpm_cmd","直控轴速 rpm",60,hull.reverseRpm,hull.fullRpm,1),field("rudder_deg","舵令 °",0,-35,35)});
    }
    glm::dvec3 advance(Body& body,Json& actual,const Json& input,double dt,const Environment&)const override{
        const auto order=input.at("telegraph").get<std::string>();
        const double target=order=="rpm"?input.at("rpm_cmd").get<double>():order=="full"?hull.fullRpm:
            order=="half"?hull.halfRpm:order=="slow"?hull.slowRpm:order=="astern"?hull.reverseRpm:0.;
        const double command=input.at("rudder_deg");
        const auto angles=spatial::bodyHeadingAngles(body.orientation);
        double yaw=glm::radians(angles.x);
        const auto forward=[&]{return glm::dvec3(std::sin(yaw),0,-std::cos(yaw));};
        const auto right=[&]{return glm::dvec3(std::cos(yaw),0,std::sin(yaw));};
        double speed=glm::dot(body.velocity,forward()),sway=glm::dot(body.velocity,right());
        double rpm=actual.value("shaft_rpm",std::clamp(speed*hull.fullRpm/courseLimit,hull.reverseRpm,hull.fullRpm));
        double rudder=actual.value("rudder_deg",0.),turn=actual.value("turn_dps",0.);
        const auto sq=[](double x){return x*std::abs(x);};
        auto delta=integrate(body,dt,[&](double h){
            rpm+=(target-rpm)*(-std::expm1(-h/hull.spoolS));
            rudder=approach(rudder,command,hull.gearDps*h);
            speed+=h*(hull.acceleration*(sq(rpm/hull.fullRpm)-sq(speed/courseLimit))-.002*std::abs(turn)*speed);
            turn+=(hull.yawGain*(rudder/35.)*(speed/courseLimit)-turn)*(-std::expm1(-h/hull.yawS));
            // A turning hull changes heading before its velocity vector follows.
            sway+=(-hull.drift*speed*glm::radians(turn)*hull.swayS-sway)*(-std::expm1(-h/hull.swayS));
            yaw+=glm::radians(h*turn);
            body.velocity=speed*forward()+sway*right();
        });
        body.orientation=spatial::bodyHeading(glm::degrees(yaw),angles.y,angles.z);
        actual={{"shaft_rpm",rpm},{"target_rpm",target},{"rudder_deg",rudder},{"turn_dps",turn},
                {"surge_mps",speed},{"sway_mps",sway}};
        return delta;
    }
};
}
