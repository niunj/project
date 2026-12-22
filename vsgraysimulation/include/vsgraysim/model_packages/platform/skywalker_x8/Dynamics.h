#pragma once
#include "../../stations/DriveModel.h"
#include "Aerodynamics.h"

namespace vsgraysim::stations {
// Payload, inertia and propulsion remain estimates. Axes +X right, +Y up, -Z forward.
class SkywalkerX8 final : public DriveModel {
    static constexpr double mass=3.5,area=.8,span=x8::span,chord=x8::chord;
public:
    SkywalkerX8():DriveModel("skywalker-x8/v3","wing",35.,5.){}
    Json fields()const override{
        return Json::array({field("throttle_pct","油门 %",45,0,100,1),
            field("pitch_deg","升降舵指令 °",0,-16,16),field("roll_deg","副翼指令 °",0,-16,16)});
    }
    glm::dvec3 advance(Body& b,Json& a,const Json& in,double dt,const Environment& env)const override{
        const glm::dvec3 inertia{.25,.85,.69};
        const double pitch=in.at("pitch_deg"),roll=in.at("roll_deg");
        const double targetRpm=in.at("throttle_pct").get<double>()*90.;
        double left=a.value("left_deg",0.),right=a.value("right_deg",0.),rpm=a.value("motor_rpm",0.);
        glm::dvec3 omega{a.value("wx",0.),a.value("wy",0.),a.value("wz",0.)};
        // Troposphere approximation using scene height as an altitude estimate.
        const double rho=1.225*std::pow(1.-2.25577e-5*std::clamp(env.altitudeM,-500.,11000.),4.25588);
        double liftN=0,dragN=0,thrust=0;
        bool withinAlphaFit=true;
        x8::Coefficients coeff{};
        auto delta=integrate(b,dt,[&](double h){
            left=approach(left,std::clamp(pitch-roll,-22.,22.),120.*h);
            right=approach(right,std::clamp(pitch+roll,-22.,22.),120.*h);
            rpm+=(targetRpm-rpm)*(-std::expm1(-h/.42));
            const auto air=glm::conjugate(b.orientation)*(b.velocity-env.wind);
            const double v=glm::length(air),q=.5*rho*v*v;
            const double alpha=v>1.e-6?std::atan2(-air.y,-air.z):0.;
            const double beta=std::asin(std::clamp(air.x/std::max(1.e-6,v),-1.,1.));
            const double elevator=glm::radians((left+right)*.5),aileron=glm::radians((right-left)*.5);
            // Panel elevator is positive nose-up. The reference uses positive
            // trailing edge down. Body axes right/up/aft map to FRD rates.
            const auto rates=omega/(2.*std::max(v,2.));
            coeff=x8::bounded(alpha,beta,-elevator,aileron,-span*rates.z,chord*rates.x,-span*rates.y);
            withinAlphaFit=withinAlphaFit&&v>1.e-6&&alpha>=0.&&alpha<=12.*x8::rad;
            thrust=18.*(rho/1.225)*std::pow(rpm/9000.,2.)*std::clamp(1.+air.z/48.,0.,1.);
            liftN=q*area*coeff.lift;dragN=q*area*coeff.drag;
            const auto lift=glm::dvec3(0.,std::cos(alpha),-std::sin(alpha));
            const auto direction=air/std::max(1.e-6,v);
            const auto side=glm::cross(direction,lift);
            const auto force=liftN*lift-dragN*direction+q*area*coeff.side*side+glm::dvec3(0,0,-thrust);
            b.velocity+=h*(b.orientation*force/mass+glm::dvec3(0,-9.80665,0));
            const auto moment=q*area*glm::dvec3(chord*coeff.pitch,-span*coeff.yaw,-span*coeff.roll);
            omega+=h*(moment-glm::cross(omega,inertia*omega))/inertia;
            const double rate=glm::length(omega);
            if(rate>1e-10)b.orientation=spatial::unitBodyQuat(b.orientation*glm::angleAxis(h*rate,omega/rate));
        });
        const auto air=glm::conjugate(b.orientation)*(b.velocity-env.wind);
        const auto tas=glm::length(air);
        a={{"motor_rpm",rpm},{"left_deg",left},{"right_deg",right},{"wx",omega.x},{"wy",omega.y},{"wz",omega.z},
           {"airspeed_mps",tas},{"density_kg_m3",rho},{"dynamic_pressure_pa",.5*rho*tas*tas},
           {"lift_n",liftN},{"drag_n",dragN},{"thrust_n",thrust},{"cl",coeff.lift},{"cd",coeff.drag},
           {"cm",coeff.pitch},{"alpha_in_fit",withinAlphaFit}};
        if(std::hypot(air.y,air.z)>1.e-6)a["alpha_deg"]=glm::degrees(std::atan2(-air.y,-air.z));
        return delta;
    }
};
}
