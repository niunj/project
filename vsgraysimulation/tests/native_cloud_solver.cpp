#include <vsgraysim/render/NativeCloudSolver.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
using namespace vsgraysim::render;
int main(){
    GpuVoxelCloudConfig config;
    config.width=33;config.height=24;config.depth=31;
    config.pressureIterations=9;
    NativeCloudSolver field(config);
    if(field.config().pressureIterations!=10)throw std::runtime_error("unpaired pressure pass");
    GpuVoxelCloudFrame frame;
    frame.ambientWind={3,0,1};
    field.advance(frame);
    auto first=field.readThermodynamics();
    std::vector<glm::vec4> initial(first.begin(),first.end());
    if(first.size()!=33*24*31||field.revision()!=1)throw std::runtime_error("volume shape");
    field.advance(frame,3);
    field.advance(frame,2);
    field.advance(frame);
    auto result=field.readThermodynamics();
    std::vector<glm::vec4> snapshot(result.begin(),result.end());
    double mass=0;
    for(const auto& cell:result) {
        for(int k=0;k<4;++k)if(!std::isfinite(cell[k]))throw std::runtime_error("invalid cloud cell");
        mass+=cell.y;
    }
    if(!(mass>0)||snapshot==initial||field.revision()!=7)throw std::runtime_error("no cloud evolution");
    if(std::memcmp(snapshot.data(),field.readThermodynamics().data(),result.size_bytes()))throw std::runtime_error("unstable read");
    field.reset();
    field.advance(frame);
    if(std::memcmp(initial.data(),field.readThermodynamics().data(),result.size_bytes()))throw std::runtime_error("reset differs");
    field.advance(frame,6);
    if(std::memcmp(snapshot.data(),field.readThermodynamics().data(),result.size_bytes()))throw std::runtime_error("split steps differ");
    std::cout<<"liquid sum "<<mass<<" revision "<<field.revision()<<"\n";
}
