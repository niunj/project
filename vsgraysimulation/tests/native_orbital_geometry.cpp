#include <vsgraysim/spatial/Navigation.h>
#include <algorithm>
#include <vsgraysim/earth/OrbitalGeometry.h>
#include <cmath>
#include <limits>
#include <stdexcept>

using namespace vsgraysim::earth;
namespace {
void require(bool result,const char* error) {
    if(!result)throw std::runtime_error(error);
}
}
int main() {
    namespace geo=vsgraysim::spatial;
    const vsgraysim::spatial::GeoAnchor anchor{-42.42,173.69,13.,37.};
    const glm::dvec3 local{135.,78.,-224.};
    require(glm::length(geo::ecefToLocal(anchor,geo::localToECEF(anchor,local))-local)<1e-8,"local frame");
    auto camera=geo::initialCamera(anchor,2000.);
    auto moved=geo::panCamera(geo::orbitCamera(camera,.14,-.3),50.,12.);
    require(std::abs(glm::length(moved.center-moved.eye)-2000.)<1.e-7,"camera pan distance");
    const auto clip=geo::cameraClip(moved);
    require(clip.first>0. && clip.second>clip.first,"clip");
    glm::dvec3 surface;
    require(geo::rayIntersectEllipsoid(camera.eye,camera.center-camera.eye,surface),"earth hit");
    auto llh=geo::ecefToGeodetic(surface.x,surface.y,surface.z);
    require(std::abs(llh.x-anchor.lat_deg)<1e-9 && std::abs(llh.y-anchor.lon_deg)<1e-9 &&
            std::abs(llh.z)<1e-6,"geodetic inverse");
    require(!geo::rayIntersectEllipsoid(camera.eye,camera.eye-camera.center,surface),"ray away");
    OrbitalSurface grid;
    grid.side=8;
    grid.heights.assign(128,100.);
    constexpr double radius=6378137.+100.;
    const OrbitalGeometry sphere(grid);
    glm::dvec3 hit(0.);
    require(sphere.intersect({8e6,0,0},{-1,0,0},{},hit)&&std::abs(hit.x-radius)<.01,"equator");
    require(sphere.intersect({0,0,8e6},{0,0,-2},{},hit)&&std::abs(hit.z-6356852.314)<.5,"pole");
    require(!sphere.intersect({8e6,0,0},{1,0,0},{},hit),"backwards");
    require(!sphere.intersect({8e6,0,0},{0,1,0},{},hit),"parallel miss");
    require(!sphere.intersect({8e6,0,0},{0,0,0},{},hit),"zero length");
    const auto west=OrbitalGeometry::footprint({4,0,8});
    const auto east=OrbitalGeometry::footprint({4,16,8});
    for(double y:{-500.,500.}) {
        require(sphere.intersect({-8e6,y,0},{1,0,0},{},hit)&&hit.x<0.,"antimeridian");
        require(sphere.intersect({-8e6,y,0},{1,0,0},{west,{}},hit)&&hit.x>0.,"wrapped observer");
        require(!sphere.intersect({-8e6,y,0},{1,0,0},{west,east},hit),"both windows");
    }
    grid.heights[72]=std::numeric_limits<double>::quiet_NaN();
    require(!grid.top(-1.,1.),"empty column");
    grid.heights[73]=150.;
    const OrbitalGeometry query(grid),drawing(grid,true);
    require(query.elements.size()==drawing.elements.size(),"cap and wall count");
    require(query.normals.empty()&&drawing.normals.size()==drawing.vertices.size(),"no draw attributes in picking");
    auto equivalent=[&](const auto& geometry) {
        std::vector<std::array<float,15>> result;
        for(size_t k=0;k<geometry.elements.size();k+=3) {
            std::array<float,15> t{};
            for(int j=0;j<3;++j) {
                const auto index=geometry.elements[k+j];
                const auto v=geometry.vertices[index];
                const auto uv=geometry.coords[index];
                t[5*j]=v.x;t[5*j+1]=v.y;t[5*j+2]=v.z;t[5*j+3]=uv.x;t[5*j+4]=uv.y;
            }
            result.push_back(t);
        }
        std::sort(result.begin(),result.end());
        return result;
    };
    require(equivalent(query)==equivalent(drawing),"draw and query geometry diverged");
}
