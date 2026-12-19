#pragma once
#include <algorithm>
#include <cmath>
#include <type_traits>
#include <stdexcept>
#include <cstdint>

namespace vsgraysim::render {
// Single std140 layout for both solvers. Vector arithmetic is supplied by the caller.
template<class Config, class Frame, class Block>
void packCloudParameters(const Config& config_,const Frame& frame,uint32_t substeps,Block& u) {
    using Vector=std::remove_reference_t<decltype(u[0])>;
    if(substeps==0||substeps>64||!std::isfinite(frame.simulationSeconds)||!std::isfinite(frame.stepSeconds)||
       frame.stepSeconds<=0||frame.stepSeconds>.1f||frame.ambientVapourMixingRatio<0||
       frame.ambientTemperatureK<180||frame.ambientPressurePa<1000)
        throw std::invalid_argument("invalid GPU voxel cloud frame");
    const float scalars[]{frame.ambientVapourMixingRatio,frame.ambientTemperatureK,
        frame.ambientPressurePa,frame.gravity,frame.lapseRateKPerMetre,
        frame.condensationRate,frame.evaporationRate,frame.buoyancy,frame.waterLoading,
        frame.vorticityConfinement,frame.velocityDamping,frame.solarHeatingKPerSecond,
        frame.wakeSeconds,frame.displacement,frame.cloudCover};
    for(float scalar:scalars)if(!std::isfinite(scalar)||scalar<0)
        throw std::invalid_argument("invalid cloud thermodynamic/forcing parameter");
    if(!std::isfinite(length(frame.ambientWind)))throw std::invalid_argument("invalid cloud wind");
    for(const auto& body:frame.colliders)
        if(!std::isfinite(length(body.centreMetres))||!std::isfinite(length(body.velocityMetresPerSecond))||
           !std::isfinite(body.radiusMetres)||body.radiusMetres<=0||!std::isfinite(body.coupling)||body.coupling<0)
            throw std::invalid_argument("invalid cloud collider");
    for(const auto& event:frame.impulses)
        if(!std::isfinite(length(event.centreMetres))||!std::isfinite(event.radiusMetres)||event.radiusMetres<=0||
           !std::isfinite(event.temperatureKickK)||event.temperatureKickK<0||
           !std::isfinite(event.radialVelocityMetresPerSecond)||event.radialVelocityMetresPerSecond<0||
           !std::isfinite(event.dissipation)||event.dissipation<0||event.dissipation>1||
           !std::isfinite(event.durationSeconds)||event.durationSeconds<=0)
            throw std::invalid_argument("invalid cloud impulse");
    u[0]=Vector(config_.originMetres,config_.voxelSizeMetres);
    u[1]=Vector(float(config_.width),float(config_.height),float(config_.depth),frame.stepSeconds);
    u[2]=Vector(frame.ambientWind,frame.ambientVapourMixingRatio);
    u[3]=Vector(frame.ambientTemperatureK,frame.ambientPressurePa,frame.gravity,frame.lapseRateKPerMetre);
    u[4]=Vector(frame.condensationRate,frame.evaporationRate,frame.buoyancy,frame.waterLoading);
    u[5]=Vector(frame.vorticityConfinement,frame.velocityDamping,frame.solarHeatingKPerSecond,float(frame.simulationSeconds));
    const size_t count=std::min<size_t>({frame.colliders.size(),config_.maxColliders,32});
    // colliderMeta.w carries the coverage-dependent weather regime into the
    // seed pass (cumulus / stratiform deck / deep convection blend).
    u[6]=Vector(float(count),frame.wakeSeconds,std::clamp(frame.displacement,0.f,1.f),std::clamp(frame.cloudCover,0.f,1.f));
    for(size_t collider=0;collider<32;++collider) {
        if(collider<count) {
            const auto& body=frame.colliders[collider];
            u[7+collider]=Vector(body.centreMetres,std::max(body.radiusMetres,.1f));
            u[39+collider]=Vector(body.velocityMetresPerSecond,std::max(body.coupling,0.f));
        } else {u[7+collider]=Vector{};u[39+collider]=Vector{};}
    }
    // Impulse block: meta vector at 71, then 16 slots of 3 vec4 each.
    // Impulses carry energy (temperature kick + radial shock + liquid
    // dissipation) and act inside the microphysics pass, unlike colliders
    // which only displace. Each impulse tracks its remaining lifetime so a
    // multi-second blast keeps expanding until it decays.
    const size_t impulseCount=std::min<size_t>(frame.impulses.size(),16u);
    u[71]=Vector(float(impulseCount),frame.stepSeconds,0.f,0.f);
    for(size_t k=0;k<16u;++k) {
        const size_t base=72+3*k;
        if(k<impulseCount) {
            const auto& impulse=frame.impulses[k];
            u[base+0]=Vector(impulse.centreMetres,std::max(impulse.radiusMetres,.5f));
            u[base+1]=Vector(impulse.temperatureKickK,impulse.dissipation,
                                std::max(impulse.durationSeconds,.05f),
                                impulse.radialVelocityMetresPerSecond);
            u[base+2]=Vector{}; // reserved (e.g. per-impulse timing)
        } else {u[base+0]=Vector{};u[base+1]=Vector{};u[base+2]=Vector{};}
    }
}
}
