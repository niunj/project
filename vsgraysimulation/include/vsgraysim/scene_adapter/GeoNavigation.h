#pragma once
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <simcore/NativeNavigation.h>

namespace simcore::geo {
using EarthNavigation = nativegeo::EarthNavigation;
struct CameraPose { vsg::dvec3 eye, center, up; };
inline nativegeo::CameraPose nativePose(const CameraPose& p) {
    return {toBody(p.eye),toBody(p.center),toBody(p.up)};
}
inline CameraPose scenePose(const nativegeo::CameraPose& p) {
    return {toScene(p.eye),toScene(p.center),toScene(p.up)};
}
inline CameraPose initialCamera(const GeoAnchor& anchor,double height) {
    return scenePose(nativegeo::initialCamera(anchor,height));
}
inline CameraPose orbitCamera(const CameraPose& p,double azimuth,double elevation) {
    return scenePose(nativegeo::orbitCamera(nativePose(p),azimuth,elevation));
}
inline CameraPose panCamera(const CameraPose& p,double dx,double dy) {
    return scenePose(nativegeo::panCamera(nativePose(p),dx,dy));
}
inline std::pair<double,double> cameraClip(const CameraPose& p) {
    return nativegeo::cameraClip(nativePose(p));
}
inline CameraPose workspaceEarthCamera(GeoAnchor anchor,bool globe,const EarthNavigation& input,
        vsg::dvec3 aim={0.,500.,0.},vsg::dvec3 offset={8400.,7900.,-10300.}) {
    return scenePose(nativegeo::workspaceEarthCamera(anchor,globe,input,toBody(aim),toBody(offset)));
}
} // namespace simcore::geo
