#include <vsgraysim/layer0_phys/ObjCollision.h>
#include <filesystem>
#include <cmath>
#include <limits>
#include <stdexcept>

using namespace vsgraysim;
namespace {
void require(bool ok) {
    if(!ok)throw std::runtime_error("native collision contract failed");
}
}
int main(int argc,char** argv) {
    const std::vector<glm::dvec3> points={{0,0,0},{2,0,0},{0,0,2},{2,0,2}};
    const std::vector<uint16_t> indices={0,2,1,1,2,3};
    const auto parent=glm::translate(glm::dmat4(1.),glm::dvec3(10.,2.,-5.));
    const auto child=glm::scale(glm::dmat4(1.),glm::dvec3(2.,1.,3.));
    const auto plane=PhysicsEngine::indexedMesh(points,indices,parent*child);
    require(plane.size()==6&&plane[5]==glm::dvec3(14.,2.,1.));
    if(argc==2) {
        const auto parts=loadObjMesh(argv[1]);
        require(parts.size()==2&&parts.front().material.name=="ground"&&parts.back().material.name=="edge");
        require(objCollisionMesh(parts,parent*child)==plane);
        require(!std::filesystem::exists(std::string(argv[1])+".vsgb"));
    }
    bool invalid=false;
    try{PhysicsEngine::indexedMesh(points,std::vector<int>{0,-1,2});}
    catch(const std::out_of_range&){invalid=true;}
    require(invalid);
    RigidBodyDef def;
    def.object_id="__earth_surface";
    def.mass=0;
    def.use_trimesh_shape=true;
    def.earth_surface_revision=1;
    auto malformed=plane;
    malformed[1].x=std::numeric_limits<double>::infinity();
    invalid=false;
    try{PhysicsEngine::prepareMesh(malformed,def);}
    catch(const std::invalid_argument&){invalid=true;}
    require(invalid);
    PhysicsEngine engine;
    require(engine.createRigidBodyFromMesh(plane,def));
    const auto before=engine.snapshot();
    glm::dvec3 normal;
    double h=0;
    require(engine.groundAt(11.,-2.,h,normal)&&std::abs(h-2.)<.005&&normal.y>.999);
    def.start_position.y=3.;
    def.earth_surface_revision=2;
    auto prepared=engine.prepareMesh(plane,def);
    require(prepared&&engine.snapshot()==before);
    require(engine.installMesh(*prepared,true));
    require(engine.bodyCount()==1&&before->surface_revision==1&&engine.snapshot()->surface_revision==2);
    require(engine.groundAt(11.,-2.,h,normal)&&std::abs(h-5.)<.005);
    require(!engine.groundAt(15.,-2.,h,normal));
    const auto rotation=simcore::bodyHeading(90.,0.,0.);
    require(glm::length(rotation*glm::dvec3(0,0,-1)-glm::dvec3(1,0,0))<1e-12);
    require(glm::length(simcore::bodyAngularVelocity(rotation,-rotation,.1))<1e-12);
}
