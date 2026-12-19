#pragma once
/// @file GeoFrame.h
/// @brief 场景与地球共用的地理坐标转换。
///
/// 两级坐标策略:
///   规范坐标 = WGS84 大地坐标 (纬度/经度/椭球高), 用于场景文件与跨软件传递;
///   作业坐标 = 锚点切平面 ENU 局部米制 (x=东, y=上, z=... ), 现有物理/光追/
///             特效全部在该局部系中原样运行。
///
/// 兼容接口转发给原生 WGS84 大地→ECEF→ENU 解析变换,
/// 不依赖第三方 Rocky, 不负责地球资源加载或渲染。
///
/// 局部系约定 (与项目既有场景一致): Y 轴朝上, X/Z 为地面。为保持右手系且
/// Y=Up, 局部轴映射为  X→East, Y→Up, Z→(East×Up)=-North (即局部 +Z 指南)。
/// 场景本身无固有的地理北方向, 该旋转不影响模型/特效的正确性。
#ifndef SIMCORE_GEOFRAME_H
#define SIMCORE_GEOFRAME_H

#include <vsg/maths/mat4.h>
#include <vsg/maths/vec3.h>
#include <vsg/maths/vec4.h>

#include <simcore/NativeGeodesy.h>
#include <vsgraysim/scene_adapter/SceneMathBridge.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace simcore { namespace geo {

/// 度 → 弧度。
using nativegeo::deg2rad;

// Compatibility signatures delegate to the shared native geodesy implementation.
inline vsg::dvec3 geodeticToECEF(double lat_deg,double lon_deg,double alt_m)
{
    const auto p=nativegeo::geodeticToECEF(lat_deg,lon_deg,alt_m);
    return {p.x,p.y,p.z};
}
inline vsg::dvec3 geoEast(double lat_deg,double lon_deg)
{
    const auto p=nativegeo::geoEast(lat_deg,lon_deg);
    return {p.x,p.y,p.z};
}
inline vsg::dvec3 geoUp(double lat_deg,double lon_deg)
{
    const auto p=nativegeo::geoUp(lat_deg,lon_deg);
    return {p.x,p.y,p.z};
}

inline vsg::dmat4 makeEnuToWorldMatrix(const GeoAnchor& anchor) {
    return toScene(nativegeo::makeEnuToWorldMatrix(anchor));
}
inline vsg::dvec3 localToECEF(const GeoAnchor& anchor, const vsg::dvec3& local) {
    return toScene(nativegeo::localToECEF(anchor,toBody(local)));
}
inline vsg::dvec3 ecefToLocal(const GeoAnchor& anchor, const vsg::dvec3& world) {
    return toScene(nativegeo::ecefToLocal(anchor,toBody(world)));
}
inline vsg::dvec3 ecefToGeodetic(double x,double y,double z) {
    return toScene(nativegeo::ecefToGeodetic(x,y,z));
}
inline bool rayIntersectEllipsoid(const vsg::dvec3& origin,const vsg::dvec3& dir,vsg::dvec3& hit) {
    glm::dvec3 value;
    if(!nativegeo::rayIntersectEllipsoid(toBody(origin),toBody(dir),value))return false;
    hit=toScene(value);
    return true;
}
}} // namespace simcore::geo
#endif // SIMCORE_GEOFRAME_H
