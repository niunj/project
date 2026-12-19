#include <vsgraysim/spatial/BoundsHierarchy.h>
#include <vsgraysim/spatial/Navigation.h>
#include <vsgraysim/spatial/Camera.h>
#include <vsgraysim/spatial/Transform.h>
#include <stdexcept>

using namespace vsgraysim::spatial;
void check(bool ok){if(!ok)throw std::runtime_error("spatial contract");}
int main() {
    for(const auto anchor:{GeoAnchor{-42.42,173.69,13.,37.},GeoAnchor{90,0,42,180},GeoAnchor{0,-180,0,0}}) {
        LocalFrame grid(anchor);
        for(int i=-50;i<50;++i) {
            const glm::dvec3 xyz{i*10.,i*.5,-i*31.};
            const auto world=grid.toECEF(xyz);
            check(glm::length(grid.toLocal(world)-xyz)<1.e-8);
            check(world==localToECEF(anchor,xyz));
            const auto llh=ecefToGeodetic(world.x,world.y,world.z);
            check(glm::length(geodeticToECEF(llh.x,llh.y,llh.z)-world)<1.e-7);
        }
        const auto camera=initialCamera(anchor,1000.);
        glm::dvec3 hit;
        check(rayIntersectEllipsoid(camera.eye,camera.center-camera.eye,hit));
        check(std::abs(glm::length(camera.eye-hit)-1000.-anchor.alt_m)<1.e-6);
    }
    const LocalFrame equator({0,0,0,0});
    check(equator.toECEF({1,2,3})==glm::dvec3(GeoAnchor::kEarthA+2,1,-3));
    try {LocalFrame invalid({91,0,0,0});check(false);}
    catch(const std::invalid_argument&) {}

    BoundsHierarchy index;
    Bounds3f boxes[]={{{0,0,0},{1,1,1}},{{2,0,0},{3,1,1}},{{4,0,0},{5,1,1}}};
    const auto& tree=index.refit(boxes,3);
    check(tree.size()==5 && tree.front().escape==5);
    const auto* allocation=tree.data();
    unsigned hits=0;
    auto visit=[&](unsigned id,double nearT,double farT) {
        check(id==1&&nearT==1.&&farT==2.);
        ++hits;
    };
    index.queryRay({4,0,1},{-1,0,0},2,[](unsigned id,double,double){check(id==1||id==2);});
    index.queryRay({4,0,1},{0,0,0},2,visit);
    index.queryRay({4,0,2},{-1,0,0},2,visit);
    index.queryRay({4,0,1},{-1,0,0},-1,visit);
    check(!hits);
    boxes[2]={{4,3,2},{5,4,3}};
    check(index.refit(boxes,3).data()==allocation);
    index.queryRay({4,0,1},{-1,0,0},2,visit);
    check(hits==1);
    check(index.refit(nullptr,0).empty());
    index.queryRay({4,0,1},{-1,0,0},2,visit);
    check(hits==1);
}
