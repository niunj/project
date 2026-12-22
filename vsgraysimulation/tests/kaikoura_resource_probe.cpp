// Isolated SDK consumer for check_kaikoura_resources.py. No internal renderer API.
#include <vsgraysim/engine/Engine.h>
#include <vsgraysim/engine/Resources.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

using namespace vsgraysim::sdk;
int main(int argc,char** argv) try {
    if(argc!=3&&argc!=4)throw std::invalid_argument("expected project, output prefix and optional in-memory definition");
    const std::string project=argv[1],prefix=argv[2];
    World world;
    std::unique_ptr<Simulation> simulation;
    if(project.ends_with(".topic.json")){
        simulation=std::make_unique<Simulation>(project);
        simulation->bind(world);
    }else if(argc==4){
        std::ifstream input(argv[3]);
        if(!input)throw std::runtime_error("missing scenario override");
        world.load(std::string(std::istreambuf_iterator<char>(input),{}),project);
    }else world.open(project);
    if(world.version().tick!=0)throw std::runtime_error("expected initial snapshot");
    std::ofstream hits(prefix+".hits");
    hits<<std::setprecision(17);
    unsigned count=0;
    for(int z=-395;z<600;z+=40)for(int x=-595;x<400;x+=40){
        if(auto h=world.raycast({double(x),600,double(z)},{0,-1,0},1200,true)){
            ++count;
            hits<<x<<' '<<z<<' '<<h->distance<<'\n';
        }
    }
    Camera camera;
    camera.width=960;camera.height=540;
    camera.eye={-147.5,85,64.5};camera.target={-228,49.713478565216064,281};
    camera.verticalFovDegrees=52;
    Frame image;
    {
        Viewport view;
        view.setCamera(camera);
        image=view.render(world);
        // The first image may legitimately use proxy pages. Do not tear down
        // the process in the middle of populating the persistent stand index.
        view.waitForSurfacePrewarm();
        if(!image.terrainError.empty())throw std::runtime_error(image.terrainError);
    }
    if(!count||image.rgba.size()!=4*camera.width*camera.height)throw std::runtime_error("missing surface or frame");
    std::ofstream frame(prefix+".rgba",std::ios::binary);
    frame.write(reinterpret_cast<const char*>(image.rgba.data()),image.rgba.size());
    if(simulation&&(!simulation->step()||world.version().tick!=1))throw std::runtime_error("single step failed");
    const auto s=Resources::shared().stats();
    std::ofstream stats(prefix+".stats");
    stats<<count<<' '<<s.hits<<' '<<s.builds<<' '<<s.corrupt<<' '<<s.bypass<<'\n';
    return !stats||!frame||!hits;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
