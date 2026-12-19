#pragma once

#include <simcore/PhysicsState.h>
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsg/maths/quat.h>
#include <vsg/maths/transform.h>
#include <deque>
#include <map>
#include <memory>
#include <string>

namespace simcore {

inline bool finite(const vsg::dvec3& v) {
    return finiteBodyVector(toBody(v));
}
inline vsg::dquat normalized(const vsg::dquat& q) {
    return toScene(unitBodyQuat(toBody(q)));
}
inline vsg::dquat interpolateRotation(vsg::dquat a,vsg::dquat b,double u) {
    return toScene(interpolateBodyRotation(toBody(a),toBody(b),u));
}
} // namespace simcore
