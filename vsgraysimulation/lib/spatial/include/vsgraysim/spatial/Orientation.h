#pragma once
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace vsgraysim::spatial {
inline bool finiteBodyVector(const glm::dvec3& v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}
inline glm::dquat unitBodyQuat(const glm::dquat& q) {
    const double n = std::hypot(std::hypot(q.x, q.y), std::hypot(q.z, q.w));
    if (!std::isfinite(n) || n < 1e-12) throw std::invalid_argument("invalid body orientation");
    return {q.w/n, q.x/n, q.y/n, q.z/n};
}
inline glm::dquat interpolateBodyRotation(glm::dquat a, glm::dquat b, double u) {
    a = unitBodyQuat(a); b = unitBodyQuat(b);
    double d = a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w;
    if (d < 0) { b = -b; d = -d; }
    d = std::clamp(d, 0.0, 1.0);
    double wa = 1-u, wb = u;
    if (d < .9995) {
        const double angle = std::acos(d), s = std::sin(angle);
        wa = std::sin((1-u)*angle)/s; wb = std::sin(u*angle)/s;
    }
    return unitBodyQuat(wa*a + wb*b);
}

inline glm::dquat bodyHeading(double heading,double pitch,double roll) {
    const auto r=glm::radians(glm::dvec3{pitch,heading,roll});
    return unitBodyQuat(glm::angleAxis(-r.y,glm::dvec3{0,1,0}) *
        (glm::angleAxis(r.x,glm::dvec3{1,0,0}) * glm::angleAxis(-r.z,glm::dvec3{0,0,1})));
}
inline glm::dvec3 bodyAngularVelocity(const glm::dquat& a,const glm::dquat& b,double dt) {
    if(!std::isfinite(dt)||dt<=0)throw std::invalid_argument("invalid rotation interval");
    auto delta=unitBodyQuat(unitBodyQuat(b)*glm::conjugate(unitBodyQuat(a)));
    if(delta.w<0)delta=-delta;
    const double n=std::hypot(std::hypot(delta.x,delta.y),delta.z);
    if(n<1e-12)return {};
    return glm::dvec3(delta.x,delta.y,delta.z)*(2*std::atan2(n,delta.w)/(n*dt));
}

/// Heading clockwise from north, pitch nose up, roll right wing down, degrees.
inline glm::dvec3 bodyHeadingAngles(const glm::dquat& orientation) {
    const auto m=glm::mat3_cast(unitBodyQuat(orientation));
    // asin of an almost unit component loses the horizontal direction at
    // vertical attitudes. Use the measured horizontal length for both tests.
    const double horizontal=std::hypot(m[2][0],m[2][2]);
    const double pitch=std::atan2(-m[2][1],horizontal);
    const bool locked=horizontal<1e-9;
    const double yaw=locked ? -std::atan2(-m[0][2],m[0][0]) : -std::atan2(m[2][0],m[2][2]);
    const double roll=locked ? 0 : -std::atan2(m[0][1],m[1][1]);
    constexpr double d=180/3.14159265358979323846;
    return {std::fmod(yaw*d+360,360),pitch*d,roll*d};
}
} // namespace vsgraysim::spatial
