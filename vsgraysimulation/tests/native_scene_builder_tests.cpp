#include <vsgraysim/layer1_scene/SceneBuilder.h>
#include <nlohmann/json.hpp>
#include <cmath>
#include <stdexcept>

int main(int argc,char** argv) {
    using namespace vsgraysim;
    if(argc!=2) return 2;
    const auto materials=std::make_shared<PhysParamManager>();
    materials->loadObjectConfigFromJson({{"object_id","fixture"},{"mesh_path",argv[1]},
        {"face_count",2},{"scale",2.},{"temp_update_rate",0},
        {"physics",{{"initial_position",{10.,3.,-5.}},{"mass",0.}}}});
    materials->buildGeoUnitArray();
    const auto physics=std::make_shared<PhysicsEngine>();
    SceneBuilder scene(materials,physics);
    scene.build();
    scene.build();
    if(scene.assets().size()!=1 || scene.msNodes().size()!=1 || physics->bodyCount()!=1 ||
       scene.msNodes()[0]->lookupGeoUnit(1)!=materials->findFace("fixture",1)->geo_unit_id)
        throw std::runtime_error("spectral bindings or duplicate registration");
    const auto& asset=scene.assets().front();
    if(!asset.followsBody || *asset.pose!=physics->transform(asset.object))
        throw std::runtime_error("transform mismatch");
    double y=0;
    glm::dvec3 normal{};
    if(!physics->groundAt(13.,-2.,y,normal) || std::abs(y-3.)>.005 ||
        physics->groundAt(15.,-2.,y,normal))
        throw std::runtime_error("scaled OBJ collision limits");
}
