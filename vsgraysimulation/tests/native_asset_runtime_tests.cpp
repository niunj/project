#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/earth/VoxelScenePackage.h>
#include <vsgraysim/asset_runtime/Cache.h>
#include "../src/earth/VoxelTerrain.h"
#include "../src/earth/NativeModelBake.h"
#include "../lib/voxel_assets/AssetStream.h"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
using namespace vsgraysim::earth;
using namespace vsgraysim::asset;
using nlohmann::json;
namespace fs=std::filesystem;
void check(bool ok,const char* msg){if(!ok)throw std::runtime_error(msg);}
struct Temp {
    fs::path dir=fs::temp_directory_path()/("native-p2-"+std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    Temp(){check(fs::create_directory(dir),"temporary directory");}
    ~Temp(){std::error_code ec;fs::remove_all(dir,ec);}
};
json fixture(int n) {
    auto scene=json::parse(R"({"format":"voxel-scene-v1","fixed_step_seconds":0.02,
        "objects":[{"id":"body","source":{"type":"box","dimensions":[48,8,8],"cell_size_m":1},
          "material":{"density_kg_m3":1000},"physics":{"motion":"static","fracture":true,"support":"all"}}]})");
    for(int i=1;i<n;++i) {
        auto o=scene["objects"][0];
        o["id"]="extra"+std::to_string(i);
        o["position_m"]={100+2*i,0,0};
        o["source"]["dimensions"]={1,1,1};
        scene["objects"].push_back(std::move(o));
    }
    return scene;
}

void damage(VoxelScene& scene,const std::string& id,glm::dvec3 p,double radius) {
    scene.schedule({{"kind","damage"},{"object",id},{"tick",1},{"space","object"},
                    {"point_m",{p.x,p.y,p.z}},{"radius_m",radius}});
    scene.setPaused(false);
    scene.advanceTo(.02);
    scene.setPaused(true);
}

void publication(VoxelScene& scene,const std::string& id,glm::dvec3 p,double radius,bool survey) {
    NativeVoxelPublication pub(NativeVoxelPublication::Solids::AllVolumes);
    const auto original=pub.update(scene.snapshot()).solids;
    damage(scene,id,p,radius);
    auto state=scene.snapshot();
    using Clock=std::chrono::steady_clock;
    auto start=Clock::now();
    const auto& next=pub.update(state);
    auto elapsed=[&]{return std::chrono::duration<double,std::milli>(Clock::now()-start).count();};
    const double incremental=elapsed();
    const auto s=pub.stats();
    NativeVoxelPublication reference(NativeVoxelPublication::Solids::AllVolumes);
    start=Clock::now();
    const auto& full=reference.update(state);
    const double cold=elapsed();
    check(full.solids.size()==next.solids.size()&&full.solids.size()==state->objects.size(),"solid count");
    for(size_t i=0;i<next.solids.size();++i) {
        auto& a=next.solids[i];
        auto& b=full.solids[i];
        check(a.object==b.object&&a.pages.size()==b.pages.size(),"object pages");
        for(size_t j=0;j<a.pages.size();++j) {
            const auto& x=a.pages[j];const auto& y=b.pages[j];
            check(bool(x)==bool(y)&&(!x||(x->cells==y->cells&&x->displayCells==y->displayCells)),
                  "incremental cell data differs from cold publication");
        }
    }
    if(!survey) {
        check(s.solidPagesScheduled==2&&s.solidPagesExamined==6&&s.solidPagesBuilt>0,"brick boundary dirty set");
        for(int i=2;i<6;++i)check(original[0].pages[i]==next.solids[0].pages[i],"clean page replaced");
    } else {
        check(s.solidPagesReused>0&&next.solids.size()>original.size(),"terrain split and reuse");
    }
    std::cout<<json{{"update_ms",incremental},{"rebuild_ms",cold},{"objects",next.solids.size()},{"scheduled",s.solidPagesScheduled},
        {"examined",s.solidPagesExamined},{"new_solids_pages",s.solidPagesBuilt},{"reused_solids_pages",s.solidPagesReused},
        {"geometry_built",s.geometryPagesBuilt},{"geometry_reused",s.geometryPagesReused},
        {"textures_reused",s.texturePagesReused},{"blocks_built",s.terrainBlocksRebuilt},{"blocks_reused",s.terrainBlocksReused}}<<'\n';
}

void package() {
    auto input=fixture(256);
    input["objects"][0]["source"]["dimensions"]={5,1,1};
    auto scene=VoxelScene::load(input);
    damage(*scene,"body",{2.5,.5,.5},.25);
    check(scene->snapshot()->objects.size()==257,"root budget blocked fracture");
    Temp temp;
    auto path=(temp.dir/"test.vsimscene").string();
    VoxelScenePackage::save(path,{{"format","earth-scene-topic-v1"}},scene->checkpoint());
    auto state=VoxelScenePackage::checkpoint(path);
    auto hits=Cache::shared().stats().hits;
    check(VoxelScenePackage::checkpoint(path)==state&&Cache::shared().stats().hits>=hits+257,"warm package reuse");
    check(VoxelScene::load(state)->snapshot()->objects.size()==257,"detached object lost on restore");
    auto asset=fs::directory_iterator(path+".data")->path();
    std::fstream corrupt(asset,std::ios::in|std::ios::out|std::ios::binary);
    corrupt.put(0);corrupt.close();
    bool rejected=false;
    try {VoxelScenePackage::checkpoint(path);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"accepted corrupt asset from the warm cache");
    rejected=false;
    try {VoxelScenePackage::save(path,{{"format","earth-scene-topic-v1"}},state);}
    catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"republished damaged content-addressed data");
}
void materialGenerations() {
    using namespace vsgraysim::assets;
    Temp temp;
    auto obj=(temp.dir/"a.obj").string(),mtl=(temp.dir/"a.mtl").string(),file=(temp.dir/"a.ppm").string();
    std::ofstream(obj)<<"mtllib a.mtl\nv 0 0 0\nv 1 0 0\nv 0 1 0\nusemtl wall\nf 1 2 3\n";
    std::ofstream(mtl)<<"newmtl wall\nmap_Kd a.ppm\n";
    std::ofstream(file,std::ios::binary)<<"P6\n1 1\n255\nabc";
    const auto version=modelSourceVersion(obj);
    auto image=readImage(file,TextureEncoding::Srgb);
    check(image&&image==readImage(file,TextureEncoding::Srgb)&&image!=readImage(file,TextureEncoding::Data),
          "texture transfer function alias");
    std::ofstream(file,std::ios::binary)<<"P6\n1 1\n255\nxyz";
    fs::last_write_time(file,fs::last_write_time(file)+std::chrono::seconds(2));
    const auto changed=modelSourceVersion(obj);
    auto next=readImage(file,TextureEncoding::Srgb);
    check(next&&version!=changed&&image->rgba[0]=='a'&&next->rgba[0]=='x',"stale diffuse texture");
    std::ofstream(mtl,std::ios::app)<<"Pm 0.5\n";
    check(changed!=modelSourceVersion(obj),"stale MTL");
}

void terrainPackage(const std::string& source,const std::string& id,glm::dvec3 p,double radius) {
    auto input=json::parse(std::ifstream(source));
    for(const auto& obj:input.at("objects"))if(obj.at("id")==id) {
        auto one=json::array({obj});
        input["objects"]=std::move(one);
        break;
    }
    auto scene=VoxelScene::load(input,source);
    Temp temp;
    const auto path=(temp.dir/"terrain.vsimscene").string();
    json topic={{"format","earth-scene-topic-v1"},{"terrain_paging","quad-v1"}};
    auto checkpoint=scene->checkpoint();
    auto manifest=VoxelScenePackage::save(path,topic,checkpoint);
    auto catalog=manifest.at("terrain_pages").begin().value();
    auto grid=catalog.at("grid");
    auto origin=grid.at("origin_m").get<std::array<double,3>>();
    const auto cell=grid.at("cell_size_m").get<double>();
    std::array<double,4> bounds={origin[0],origin[2],origin[0]+cell,origin[2]+cell};
    auto single=VoxelScenePackage::terrainPagesAsync(path,bounds).get();
    check(single.size()==1&&single.at(0).at("page")==0,"loaded irrelevant terrain pages");
    check(VoxelScenePackage::checkpoint(path)==checkpoint,"initial page restore");
    damage(*scene,id,p,radius);
    auto result=scene->checkpoint();
    const auto hits=Cache::shared().stats().hits;
    auto after=VoxelScenePackage::save(path,topic,result);
    check(Cache::shared().stats().hits>=hits+3,"unchanged pages decoded again");
    auto pages=after.at("terrain_pages").begin().value().at("pages");
    int changed=0;
    for(int i=0;i<4;++i)changed+=pages[i]!=catalog.at("pages").at(i);
    check(changed>0&&changed<4,"lost all spatial page identities after fracture");
    check(VoxelScenePackage::checkpoint(path)==result&&VoxelScene::open(path)->checkpoint()==result,
          "detached terrain package restore changed data");
    auto stats=Cache::shared().stats();
    std::cout<<json{{"quad_pages_changed",changed},{"hits",stats.hits},{"evictions",stats.evicted},
         {"cache_bytes",stats.bytes},{"peak_cache_bytes",stats.peakBytes}}<<'\n';
}

void overflow() {
    auto input=fixture(1);
    std::vector<bool> mask(517);
    for(size_t i=0;i<mask.size();i+=2)mask[i]=true;
    auto volume=VoxelTerrain::fromOccupancy({0,0,0},1,517,1,1,mask);
    input["objects"][0]["source"]={{"type","volume"},{"volume",volume->encodeVolume()}};
    auto scene=VoxelScene::load(input);
    scene->schedule({{"kind","damage"},{"object","body"},{"tick",1},{"space","object"},
                     {"point_m",{.5,.5,.5}},{"radius_m",.25}});
    scene->setPaused(false);
    const auto before=scene->snapshot();
    bool rejected=false;
    try {scene->advanceTo(.02);}catch(const std::runtime_error& e){
        rejected=std::string(e.what()).find("fragment budget")!=std::string::npos;
    }
    check(rejected&&scene->snapshot()==before,"excess fragments did not roll back atomically");
}
}
int main(int argc,char** argv) try {
    auto scene=VoxelScene::load(fixture(1));
    publication(*scene,"body",{7.5,7.5,2.5},.25,false);
    materialGenerations();
    package();
    overflow();
    if(argc>1) {
        auto survey=VoxelScene::open(argv[1]);
        const std::string id="coast-r00-c05";
        const auto& obj=survey->snapshot()->objects.at(id);
        const auto grid=obj.volume->grid();
        const auto [nx,ny,nz]=grid.dimensions();
        for(int z=nz/4;z<nz;++z)for(int y=ny-1;y>=0;--y)for(int x=nx/4;x<nx;++x)
            if(obj.volume->cells()[grid.index(x,y,z)]) {
                const auto p=grid.centre(x,y,z);
                publication(*survey,id,p,grid.cellSize()*.25,true);
                terrainPackage(argv[1],id,p,grid.cellSize()*.25);
                return 0;
            }
        throw std::runtime_error("missing Kaikoura damage site");
    }
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
