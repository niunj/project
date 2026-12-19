#pragma once
#include <vsgraysim/spatial/Geodesy.h>
#include <algorithm>
#include <cmath>
#include <utility>

namespace vsgraysim::spatial {
struct CameraPose { glm::dvec3 eye, center, up; };
inline CameraPose initialCamera(const GeoAnchor& anchor, double height) {
    if (!std::isfinite(height) || height <= 0) throw std::invalid_argument("invalid camera height");
    const auto center = geodeticToECEF(anchor.lat_deg, anchor.lon_deg, anchor.alt_m);
    const auto up = geoUp(anchor.lat_deg, anchor.lon_deg);
    const auto east = geoEast(anchor.lat_deg, anchor.lon_deg);
    // North is screen-up in the nadir view; the viewing direction is radial.
    return {center + up * height, center, -glm::cross(east, up)};
}
inline CameraPose orbitCamera(const CameraPose& pose, double azimuth, double elevation) {
    const auto geo = ecefToGeodetic(pose.center.x, pose.center.y, pose.center.z);
    const auto up = geoUp(geo.x, geo.y), east = geoEast(geo.x, geo.y);
    const auto south = glm::cross(east, up);
    const auto offset = pose.eye - pose.center;
    const double distance = glm::length(offset);
    if (!(distance > 1e-6)) return pose;
    const double az = std::atan2(glm::dot(offset,east),glm::dot(offset,south)) + azimuth;
    const double el = std::clamp(std::asin(std::clamp(glm::dot(offset,up)/distance,-1.,1.)) + elevation,-1.54,1.54);
    const auto direction = east*(std::cos(el)*std::sin(az)) + up*std::sin(el) + south*(std::cos(el)*std::cos(az));
    return {pose.center + direction*distance, pose.center, up};
}
inline CameraPose panCamera(const CameraPose& pose, double dx, double dy) {
    if (glm::length(pose.center-pose.eye)<1e-10) return pose;
    const auto direction = glm::normalize(pose.center-pose.eye);
    auto right = glm::cross(direction,pose.up);
    if (glm::length(right)<1e-10) return pose;
    right = glm::normalize(right);
    const auto screenUp = glm::normalize(glm::cross(right,direction));
    const auto oldGeo = ecefToGeodetic(pose.center.x,pose.center.y,pose.center.z);
    const auto candidate = pose.center + right*dx + screenUp*dy;
    const auto newGeo = ecefToGeodetic(candidate.x,candidate.y,candidate.z);
    const auto center = geodeticToECEF(newGeo.x,newGeo.y,oldGeo.z);
    const auto oldEast=geoEast(oldGeo.x,oldGeo.y),oldUp=geoUp(oldGeo.x,oldGeo.y),oldSouth=glm::cross(oldEast,oldUp);
    const auto newEast=geoEast(newGeo.x,newGeo.y),newUp=geoUp(newGeo.x,newGeo.y),newSouth=glm::cross(newEast,newUp);
    auto transport=[&](const glm::dvec3& v) {
        return newEast*glm::dot(v,oldEast)+newUp*glm::dot(v,oldUp)+newSouth*glm::dot(v,oldSouth);
    };
    return {center+transport(pose.eye-pose.center),center,transport(pose.up)};
}
inline std::pair<double,double> cameraClip(const CameraPose& pose) {
    const auto geo=ecefToGeodetic(pose.eye.x,pose.eye.y,pose.eye.z);
    const double height=std::max(0.,geo.z),distance=glm::length(pose.eye-pose.center);
    const double horizon=std::sqrt(height*(2*GeoAnchor::kEarthA+height));
    const double near=std::clamp(std::max(height,distance)*1e-4,.1,10000.);
    return {near,std::clamp(std::max(300000.,distance+2*horizon+10000.),300000.,1e8)};
}

struct EarthNavigation {
    static constexpr double orbitDegreesPerPixel = .008 * 180. / 3.14159265358979323846;
    static constexpr double panPerPixel = .0016;
    static constexpr double zoomPerNotch = .82;
    static constexpr double dollyPerPixel = .0035;
    double yaw = 0., pitch = 0., zoom = 1., panX = 0., panY = 0.;

    void orbit(double dx, double dy) {
        yaw = std::remainder(yaw + dx * orbitDegreesPerPixel, 360.);
        pitch = std::clamp(pitch + dy * orbitDegreesPerPixel, -89., 89.);
    }
    void pan(double dx, double dy) {
        panX = std::clamp(panX - dx * panPerPixel, -4., 4.);
        panY = std::clamp(panY + dy * panPerPixel, -4., 4.);
    }
    void dolly(double scale) { zoom = std::clamp(zoom * scale, .25, 4.); }
};

inline CameraPose workspaceEarthCamera(GeoAnchor anchor, bool globe, const EarthNavigation& input,
                                       glm::dvec3 aim = {0.,500.,0.}, glm::dvec3 offset = {8400.,7900.,-10300.}) {
    if (globe) {
        anchor.lat_deg = std::clamp(anchor.lat_deg + input.pitch + input.panY * 55., -86., 86.);
        anchor.lon_deg += input.yaw + input.panX * 55.;
        const auto up = geoUp(anchor.lat_deg, anchor.lon_deg);
        const auto east = geoEast(anchor.lat_deg, anchor.lon_deg);
        return {up * std::clamp(17.8e6 * input.zoom, 8.1e6, 80e6), {0.,0.,0.}, -glm::cross(east,up)};
    }
    const double radius = glm::length(offset) * input.zoom;
    const double azimuth = std::atan2(offset.x, offset.z) + glm::radians(input.yaw);
    const double altitude = std::clamp(std::atan2(offset.y, std::hypot(offset.x, offset.z)) + glm::radians(input.pitch),
                                       glm::radians(3.), glm::radians(86.));
    const auto model = makeEnuToWorldMatrix(anchor);
    offset = {radius * std::cos(altitude) * std::sin(azimuth), radius * std::sin(altitude),
              radius * std::cos(altitude) * std::cos(azimuth)};
    const auto up = model * glm::dvec4(0.,1.,0.,0.);
    CameraPose pose{glm::dvec3(model*glm::dvec4(aim+offset,1.)),
                    glm::dvec3(model*glm::dvec4(aim,1.)), {up.x,up.y,up.z}};
    return input.panX == 0. && input.panY == 0. ? pose : panCamera(pose, input.panX * radius, input.panY * radius);
}
// Smoothly blend a local east/up/south camera into an Earth-centred
// orbit. All inputs and results are in metres and degrees, independent of UI.
inline CameraPose navigateEarth(GeoAnchor anchor,const EarthNavigation& input,
                                glm::dvec3 aim,glm::dvec3 offset,bool globe,bool continuous) {
    auto pose=workspaceEarthCamera(anchor,globe,input,aim,offset);
    if(globe||!continuous||input.zoom<=20.)return pose;
    auto orbital=input;
    const glm::dvec3 reference{8400.,7900.,-10300.};
    orbital.zoom=(GeoAnchor::kEarthA+glm::length(reference)*input.zoom)/17.8e6;
    const auto far=workspaceEarthCamera(anchor,true,orbital);
    if(input.zoom>=250.)return far;
    const double t=std::log(input.zoom/20.)/std::log(12.5);
    const double blend=t*t*(3.-2.*t);
    return {pose.eye*(1.-blend)+far.eye*blend,pose.center*(1.-blend)+far.center*blend,
            glm::normalize(pose.up*(1.-blend)+far.up*blend)};
}
} // namespace vsgraysim::spatial
