#pragma once
// Only the compatibility scene layer includes these explicit conversions.
// GLM builds quaternions as (w,x,y,z), scene math as (x,y,z,w).
#include <simcore/PhysicsState.h>
#include <vsg/maths/quat.h>
#include <vsg/maths/mat4.h>
namespace simcore {
inline vsg::vec2 toScene(const glm::vec2& v) {return {v.x,v.y};}
inline vsg::vec3 toScene(const glm::vec3& v) {return {v.x,v.y,v.z};}
inline glm::vec2 toBody(const vsg::vec2& v) {return {v.x,v.y};}
inline glm::vec3 toBody(const vsg::vec3& v) {return {v.x,v.y,v.z};}
inline glm::dvec3 toBody(const vsg::dvec3& v) {return {v.x,v.y,v.z};}
inline glm::dquat toBody(const vsg::dquat& q) {return {q.w,q.x,q.y,q.z};}
inline vsg::dvec3 toScene(const glm::dvec3& v) {return {v.x,v.y,v.z};}
inline vsg::dquat toScene(const glm::dquat& q) {return {q.x,q.y,q.z,q.w};}
inline glm::dmat4 toBody(const vsg::dmat4& m) {
    glm::dmat4 result(1.);
    for(int col=0;col<4;++col)for(int row=0;row<4;++row)result[col][row]=m[col][row];
    return result;
}
inline vsg::dmat4 toScene(const glm::dmat4& m) {
    vsg::dmat4 result;
    for(int col=0;col<4;++col)for(int row=0;row<4;++row)result[col][row]=m[col][row];
    return result;
}
}
