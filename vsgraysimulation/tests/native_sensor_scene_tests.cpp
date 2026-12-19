#include <vsgraysim/earth/VoxelSceneSensors.h>
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <rocky_env/PhysicalSky.h>
#include <rocky_env/SensorAcceleration.h>
#include <rocky_env/SensorAtmosphere.h>

#include <cmath>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace vsgraysim::earth;
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}

void checkAtmosphere() {
    rockyenv::physical::Ephemeris ephemeris;
    ephemeris.setDateTime(2024, 2, 28, 25.);
    check(ephemeris.valid() && ephemeris.day()==29 && ephemeris.hoursUtc()==1., "UTC rollover");
    glm::vec3 tau, radiance;
    const glm::dvec3 origin(6378137.,0.,0.);
    const auto path=[&](double height){
        return rockyenv::physical::sampleAtmospherePath(glm::vec3(1),{1,0,0},origin,
                   origin+glm::dvec3(height,0,0),tau,radiance);
    };
    check(path(0) && tau==glm::vec3(1) && radiance==glm::vec3(0),"zero path");
    check(path(2000) && tau.r<1 && tau.r>tau.g && tau.g>tau.b && tau.b>0 &&
          radiance.b>0,"atmospheric transmittance");
    check(path(-500) && tau==glm::vec3(0),"solid earth occlusion");
    using namespace rockyenv::sensor;
    SensorAtmosphere atmosphere;
    WeatherObservation obs;
    obs.cloud_cover=0;
    EnvRequest request;
    request.band=BandSpec::make(BandType::TV);
    atmosphere.update(obs);
    const auto clear=atmosphere.answerAtmosphere(request);
    obs.precipitation=1;
    atmosphere.update(obs);
    const auto rain=atmosphere.answerAtmosphere(request);
    check(rain.sigma_per_km>clear.sigma_per_km && rain.sun_el_deg==clear.sun_el_deg,
          "weather changed ephemeris or lost extinction");
}

void checkSnapshot(VoxelSceneSnapshotPtr state) {
    const auto data=makeVoxelSceneSensorData(state,true);
    check(data.snapshot==state && !data.instances.empty(),"lost sensor snapshot");
    std::map<std::string,size_t> counts;
    size_t triangles=0;
    for(const auto& part:data.instances) {
        const auto& object=state->objects.at(part.id);
        const auto& surface=object.surface();
        check(part.transform==object.pose(state->tick,state->fixedStep),"object transform");
        check(bool(part.geometry),"missing geometry");
        const auto& mesh=*part.geometry;
        mesh.validate();
        size_t cursor=0;
        auto compare=[&](size_t first,size_t count){
            for(size_t i=first;i<first+count;++i) {
                const auto index=mesh.indices.at(cursor++);
                check(mesh.positions.at(index)==glm::vec3(surface.vertices().at(surface.indices().at(i))),
                      "triangle order or position changed");
                check(mesh.material.at(index)<data.materials.size() &&
                      mesh.slot.at(index)<data.textures.slotData.size(),"invalid binding");
            }
        };
        if(part.geometryPart) {
            const auto* blocks=voxelEarthTriangleBlocks(surface);
            check(blocks && part.geometryPart<=blocks->size(),"invalid terrain block");
            for(const auto& range:(*blocks)[part.geometryPart-1]) compare(3ull*range.first,3ull*range.count);
        } else compare(0,surface.indices().size());
        check(cursor==mesh.indices.size(),"incomplete block");
        counts[part.id]+=cursor;
        triangles+=cursor/3;
    }
    for(const auto& [id,object]:state->objects)
        check(counts[id]==object.surface().indices().size(),"missing surface");
    using namespace rockyenv::sensor;
    auto gpu=SensorDevice::create();
    SensorAcceleration::Streams streams;
    SceneResourceStats initial, refreshed;
    SensorAcceleration original(gpu,data.instances,streams,initial);
    check(initial.accelerationBuilt==data.instances.size() && initial.accelerationTrianglesBuilt==triangles,
          "incomplete acceleration structure");
    check(gpu->rayTracing()?bool(original.rayScene()):streams.primitives.size()==triangles,
          "missing traversal resources");
    std::vector<glm::dmat4> poses;
    std::vector<bool> masks;
    for(const auto& part:data.instances) {
        poses.push_back(part.transform);
        masks.push_back(part.visible);
    }
    original.setTransforms(poses,masks,streams.instances);
    SensorAcceleration next(gpu,data.instances,streams,refreshed,&original);
    check(refreshed.accelerationBuilt==0 && refreshed.accelerationReused==data.instances.size(),
          "unchanged topology rebuilt");
    std::cout<<"traversal="<<(gpu->rayTracing()?"Vulkan RT":"compute BVH")
             <<" built="<<initial.accelerationBuilt<<" reused="<<refreshed.accelerationReused<<'\n';
    std::cout<<"tick="<<state->tick<<" objects="<<counts.size()<<" parts="<<data.instances.size()
             <<" triangles="<<triangles<<" layers="<<data.textures.layers.size()<<'\n';
}
}

int main(int argc, char** argv) try {
    checkAtmosphere();
    if(argc==2) checkSnapshot(VoxelScene::open(argv[1])->snapshot());
    else checkSnapshot(VoxelScene::load(nlohmann::json::parse(R"({
        "format":"voxel-scene-v1","fixed_step_seconds":0.02,
        "objects":[{"id":"box","source":{"type":"box","dimensions":[4,3,2],"cell_size_m":0.5},
        "material":{"density_kg_m3":500},"physics":{"motion":"static"}}]})"))->snapshot());
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
