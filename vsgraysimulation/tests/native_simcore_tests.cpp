#include <simcore/WorldState.h>
#include <simcore/NativeNavigation.h>
#include <simcore/SensorRuntime.h>
#include <simcore/ObjectId.h>
#include <simcore/UtcEpoch.h>
#include <stdexcept>

int main() {
    for (double yaw : {0., 40., 180., 359.9})
        for (double pitch : {-90., -15., 0., 23., 90.})
            for (double roll : {-25., 0., 42.}) {
                const auto q=simcore::bodyHeading(yaw,pitch,roll);
                const auto a=simcore::bodyHeadingAngles(q);
                const auto result=simcore::bodyHeading(a.x,a.y,a.z);
                if(std::abs(glm::dot(result,q))<1.-1.e-10)
                    throw std::runtime_error("heading inverse failed");
            }
    const simcore::geo::GeoAnchor anchor{-42.42,173.69,0.,10.};
    namespace ng=simcore::geo::nativegeo;
    const auto cam=ng::workspaceEarthCamera(anchor,false,{});
    if(glm::length(ng::ecefToLocal(anchor,cam.center)-glm::dvec3(0,500,0))>1e-7)
        throw std::runtime_error("native workspace camera lost anchor");
    for(double zoom:{1.,20.,52.,249.,250.,500.}) {
        ng::EarthNavigation input{12.,10.,zoom};
        const auto view=ng::navigateEarth(anchor,input,{0.,500.,0.},{8400.,7900.,-10300.},false,true);
        if(!std::isfinite(glm::length(view.eye))||std::abs(glm::length(view.up)-1.)>1e-9||
           (zoom>=250.&&glm::length(view.center)>1e-9))
            throw std::runtime_error("Earth navigation transition failed");
    }
    const auto pose=ng::workspaceEarthCamera(anchor,true,{});
    if(std::abs(glm::length(pose.eye)-17.8e6)>1e-6)
        throw std::runtime_error("invalid orbit distance");
}
