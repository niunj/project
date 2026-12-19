#pragma once
#include <rocky_env/EnvApi.h>
#include <rocky_env/PhysicalSky.h>
#include <vsgraysim/scene_adapter/SceneMathBridge.h>
namespace rockyenv {
class EphemerisBridge : public physical::Ephemeris {
    static void copy(const physical::EnvSunInfo& body,EnvSunInfo& out) {
        out={simcore::toScene(body.dirECEF),simcore::toScene(body.dirENU),body.elevationDeg,body.azimuthDeg};
    }
public:
    bool sunInfo(const vsg::dmat4& chart,EnvSunInfo& out,float* radius=nullptr) const {
        physical::EnvSunInfo body;
        if(!Ephemeris::sunInfo(simcore::toBody(chart),body,radius))return false;
        copy(body,out);
        return true;
    }
    bool moonInfo(const vsg::dmat4& chart,EnvSunInfo& out,float& phase,float* radius=nullptr) const {
        physical::EnvSunInfo body;
        if(!Ephemeris::moonInfo(simcore::toBody(chart),body,phase,radius))return false;
        copy(body,out);
        return true;
    }
};
}
