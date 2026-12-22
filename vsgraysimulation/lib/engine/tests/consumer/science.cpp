#include <vsgraysim/engine/Science.h>
#include <vsgraysim/engine/WorldSession.h>
#include <cmath>
#include <stdexcept>
using namespace vsgraysim::sdk;
int main(){
    const auto& db=Science::shared();
    if(db.sample("cie.d65",560,WavelengthUnit::Nanometre,ScienceMode::Strict)!=100||
       std::abs(db.visibleReflectance("road.asphalt",ScienceMode::Engineering)-.090063974)>1e-7)
        throw std::runtime_error("wrong relocated reference data");
    auto air=db.transport({}, {8000,14000,1000,0,0,"aqua.31"},ScienceMode::Engineering);
    if(!(air.pathRadiance>0&&air.transmittance>0&&air.transmittance<1))
        throw std::runtime_error("relocated infrared reference missing");
    World world;
    world.load(R"({"format":"voxel-scene-v1","fixed_step_seconds":0.02,
        "objects":[{"id":"panel","source":{"type":"box","dimensions":[3,3,3],"cell_size_m":1},
        "scientific_material":{"sample":"road.concrete","display_color":true}}]})");
}
