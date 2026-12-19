#include "../lib/voxel_assets/NativeAssetPages.h"
#include "../src/earth/NativeModelBake.h"
#include <iostream>
#include <charconv>

int main(int argc,char** argv) try {
    if(argc<3 || argc>8) {
        std::cerr<<"Usage: vsgraysim_model_pages <asset> <output.vxdraw> [y|z] [--solid MAX_DIMENSION | --cell METRES] [--scale METRES_PER_UNIT]\n";
        return 2;
    }
    if(std::filesystem::exists(argv[2]) && std::filesystem::equivalent(argv[1],argv[2]))
        throw std::invalid_argument("input and output must differ");
    int next=3;
    vsgraysim::earth::VoxelModelConfig config;
    if(next<argc&&!std::string_view(argv[next]).starts_with("--"))config.upAxis=argv[next++];
    bool solidMode=false,scaled=false;
    while(next<argc) {
        const std::string_view flag=argv[next++];
        if(next==argc)throw std::invalid_argument("missing option value");
        const std::string_view value=argv[next++];
        const auto parse=[&](auto& number) {
            const auto end=value.data()+value.size();
            const auto [stop,error]=std::from_chars(value.data(),end,number);
            if(error!=std::errc{}||stop!=end||!std::isfinite(number)||number<=0)
                throw std::invalid_argument("expected a positive number for "+std::string(flag));
        };
        if(flag=="--solid"&&!solidMode){parse(config.maxDimension);solidMode=true;}
        else if(flag=="--cell"&&!solidMode){parse(config.voxelSize);solidMode=true;}
        else if(flag=="--scale"&&!scaled){parse(config.unitsToMetres);scaled=true;}
        else throw std::invalid_argument("unknown or conflicting option "+std::string(flag));
    }
    if(scaled&&!solidMode)throw std::invalid_argument("--scale requires --solid or --cell");
    const auto scene=solidMode?vsgraysim::earth::publishSolidModel(argv[1],config)
                              :vsgraysim::earth::publishStreamedModel(argv[1],config.upAxis);
    vsgraysim::render::writeNativeVoxelScene(argv[2],scene);
    if(solidMode) {
        const auto& solid=scene.solids.front();
        std::cout<<"Solid "<<solid.object<<" dimensions "<<solid.dimensions[0]<<"x"<<solid.dimensions[1]
                 <<"x"<<solid.dimensions[2]<<" cell "<<solid.cellSize<<" m, origin "<<solid.origin[0]<<","<<solid.origin[1]<<","<<solid.origin[2]<<"\n";
    } else std::cout<<"Model surface pages "<<scene.geometry.size()<<", textures "<<scene.textures.size()<<'\n';
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
