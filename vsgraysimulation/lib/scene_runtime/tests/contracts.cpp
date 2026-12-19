#include <vsgraysim/render/NativeEarth.h>
#include <vsgraysim/render/NativeEnvironment.h>
#include <vsgraysim/render/NativeVoxelLighting.h>
#include <vsgraysim/nature/SurfaceSystems.h>
#include <cmath>
#include <stdexcept>
using namespace vsgraysim::render;
int main(){
    // This test is also built by an external consumer of the installed SDK.
    vsgraysim::nature::Conditions weather{};
    weather.windMps=5;
    if(vsgraysim::nature::evaluate({},weather).windXZ[1]!=-5)
        throw std::runtime_error("nature runtime wind convention changed");
    NativeVoxelScene scene;
    auto page=std::make_shared<NativeGeometryPage>();
    page->vertices={{{0,0,0},{0,1,0},{0,0}},{{1,0,0},{0,1,0},{1,0}},{{0,0,1},{0,1,0},{0,1}}};
    page->indices={0,2,1};
    page->sphere=nativePageSphere(*page);
    scene.geometry.push_back(page);
    auto& draw=scene.draws.emplace_back();
    draw.geometry=0;
    draw.object="floor";
    NativeEarth earth;
    auto group=std::make_shared<NativeEarth::Group>();
    earth.setGroup(group);
    auto camera=nativePerspectiveView({0,3,2},{0,0,0},1,1,.1f,100);
    NativeVoxelLighting lighting;
    lighting.update(scene,camera);
    lighting.selectView(2);
    lighting.update(scene,camera);
    if(lighting.draws().size()!=1||!lighting.stats().sharedProbes)
        throw std::runtime_error("scene preparation failed to share transport");
    lighting.releaseView(0);
    return 0;
}
