#include "../lib/voxel_assets/NativeAssetPages.h"
#include "../src/earth/NativeModelBake.h"
#include <algorithm>
#include <vsgraysim/render/NativeVoxelQuery.h>
#include <chrono>
#include <fstream>
#include <iostream>

using namespace vsgraysim;
namespace fs = std::filesystem;
namespace {
void check(bool ok,const char* message) {
    if(!ok) throw std::runtime_error(message);
}
struct Scratch {
    fs::path root=fs::temp_directory_path()/("asset-pages-"+std::to_string(
        std::chrono::steady_clock::now().time_since_epoch().count()));
    Scratch(){check(fs::create_directory(root),"cannot create test folder");}
    ~Scratch(){std::error_code ec;fs::remove_all(root,ec);}
};
}
int main() try {
    Scratch dir;
    const auto obj=dir.root/"triangle.obj";
    std::ofstream(obj)<<"v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
    auto scene=earth::publishStreamedModel(obj,"z");
    check(scene.geometry.size()==1&&scene.geometry.at(0)->vertices.size()==3,"unexpected geometry");
    const auto p=scene.geometry.front()->vertices.at(2).position;
    check(std::abs(p[1])<1e-6f && p[2]==-1.f,"Z-up conversion changed");
    bool rejected=false;
    try { earth::publishStreamedModel(obj,"invalid"); } catch(const std::invalid_argument&) { rejected=true; }
    check(rejected,"invalid axis was accepted");

    const auto source=dir.root/"part.obj";
    const auto cached=dir.root/"part.obj.vsgb";
    std::ofstream(source)<<"abc";
    std::ofstream(cached)<<"old cache";
    check(earth::voxelMeshSourcePath(cached.string())==cached.string(),"unverified cache accepted");
    std::ofstream(cached.string()+".meta")<<"part.obj|16242233503745875709|3\n";
    check(earth::voxelMeshSourcePath(cached.string())==source.string(),"verified OBJ cache source missing");
    std::ofstream(source)<<"abd";
    check(earth::voxelMeshSourcePath(cached.string())==cached.string(),"stale cache accepted");

    // Exercise the same importer without a viewer, scene graph or a Vulkan device.
    std::ofstream(dir.root/"paint.ppm",std::ios::binary) << "P6\n1 1\n255\n" << "\x82\xd7\x31";
    std::ofstream(dir.root/"paint.mtl") << "newmtl paint\nKd 1 1 1\nmap_Kd paint.ppm\n";
    const auto panel=dir.root/"panel.vsgb.native.obj";
    std::ofstream(panel) << "mtllib paint.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\n"
                            "vt 0 0\nvt 1 0\nvt 0 1\nusemtl paint\nf 1/1 2/2 3/3\n";
    earth::VoxelModelConfig options;
    options.upAxis="z";
    options.sourceSurface=true;
    options.maxDimension=12;
    options.workers=1;
    const auto baked=earth::bakeNativeFile((dir.root/"panel.vsgb").string(),options);
    check(baked.ny<baked.nz && baked.nx==baked.nz && baked.occupiedCount>0 &&
          size_t(std::count(baked.occupied.begin(),baked.occupied.end(),true))==baked.occupiedCount,
          "native axis conversion or occupancy changed");
    check(baked.appearance && baked.appearance->detailed(),"lost clipped source patches");
    const auto& pixels=baked.appearance->rgba;
    bool painted=false;
    for(size_t i=0;i+3<pixels.size();i+=4)
        if(pixels[i+1]>pixels[i]&&pixels[i]>pixels[i+2])painted=true;
    check(painted,"texture missing from native voxel atlas");
    options.workers=3;
    const auto parallel=earth::bakeNativeFile(panel.string(),options);
    check(parallel.occupied==baked.occupied && parallel.appearance &&
          parallel.appearance->rgba==pixels,"parallel native bake changed material or occupancy");

    const auto solid=earth::publishSolidModel(panel,options);
    check(solid.solids.size()==1&&solid.draws.empty()&&solid.geometry.empty(),"unexpected triangle fallback");
    render::writeNativeVoxelScene(dir.root/"solid.vxdraw",solid);
    const auto loaded=render::readNativeVoxelScene(dir.root/"solid.vxdraw");
    check(loaded.weather.utcHours==10. && loaded.revision==1,"unplaced asset lost its daylight preview");
    const auto hit=render::nativeQuerySolid(loaded,{{.2f,1.f,-.2f},{0,-1,0}});
    check(hit&&std::abs(hit->distance-1.f)<.01f,"native solid lost panel surface on round trip");
    check(!render::nativeQuerySolid(loaded,{{.9f,1.f,-.9f},{0,-1,0}}),"native solid expanded outside panel");

    // The page order must follow authored materials regardless of allocator order.
    auto red=std::make_shared<assets::Image>(1,1,assets::TextureEncoding::Srgb);
    auto blue=std::make_shared<assets::Image>(1,1,assets::TextureEncoding::Srgb);
    red->rgba={255,0,0,255}; blue->rgba={0,0,255,255};
    scene=earth::publishAssetPages([&](const assets::CornerSink& sink){
        assets::Corner corner;
        corner.present=true;
        corner.emissive={4.f,2.f,.5f};
        for(auto image:{blue,red,blue}) {
            corner.image=image;
            sink({0,0,0},corner);sink({1,0,0},corner);sink({0,1,0},corner);
        }
    });
    check(scene.draws.size()==2 && scene.geometry[0]->indices.size()==6,"material batching changed");
    const auto& draw=scene.draws.front();
    check(scene.textures.at(draw.texture)->rgba==blue->rgba,"material or image order changed");
    check(scene.textures.at(draw.emissiveTexture)->encoding==render::NativeTextureEncoding::Rgb9e5,
          "emission lost HDR encoding");
    render::writeNativeVoxelScene(dir.root/"roundtrip.vxdraw",scene);
    const auto copy=render::readNativeVoxelScene(dir.root/"roundtrip.vxdraw");
    check(copy.draws.size()==scene.draws.size() &&
          copy.textures.at(copy.draws[0].texture)->rgba==blue->rgba,"page roundtrip changed");
    return 0;
} catch(const std::exception& error) {
    std::cerr<<error.what()<<'\n';
    return 1;
}
