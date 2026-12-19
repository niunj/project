#pragma once
#include <simcore/Orientation.h>
#include <vsgraysim/scene_adapter/WorldState.h>

namespace simcore {
/// Hamilton product: rotate by b, then by a. VSG's quaternion operator*
/// uses the opposite composition order; keep that convention out of physics.
inline vsg::dquat composeRotations(const vsg::dquat& a,const vsg::dquat& b) {
    return toScene(toBody(a)*toBody(b));
}
/// Local +X east, +Y up, -Z north. Heading increases clockwise from north;
/// pitch is nose-up and roll is right-wing-down, all in degrees.
inline vsg::dquat headingRotation(double heading, double pitch=0, double roll=0) {
    if (!std::isfinite(heading) || !std::isfinite(pitch) || !std::isfinite(roll))
        throw std::invalid_argument("nonfinite heading/pitch/roll");
    return toScene(bodyHeading(heading,pitch,roll));
}
inline vsg::dvec3 headingAngles(const vsg::dquat& orientation) {
    return toScene(bodyHeadingAngles(toBody(orientation)));
}
inline vsg::dvec3 angularVelocityBetween(const vsg::dquat& a,const vsg::dquat& b,double dt) {
    return toScene(bodyAngularVelocity(toBody(a),toBody(b),dt));
}
} // namespace simcore
