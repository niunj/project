#include "../GroundDetails.h"
#include <vsgraysim/adapters/NatureProfile.h>
#include <vsgraysim/render/NativeFoliage.h>
#include <stdexcept>

namespace {
void require(bool ok,const char* text){if(!ok)throw std::runtime_error(text);}
}
int main(){
    using namespace vsgraysim;
    auto profile=adapters::natureProfile({{"water",{{"body","river"},{"extinction_per_m",.32}}},
        {"terrain",{{"wet_margin_m",.6}}},{"vegetation",{{"flexibility",.83}}}});
    require(profile.water.body==nature::WaterBody::River&&profile.water.suspendedMatterPerM==.32f&&
        profile.terrain.wetMarginM==.6f&&profile.vegetation.flexibility==.83f,"profile binding");
    bool rejected=false;
    try{adapters::natureProfile({{"water",{{"body","pondx"}}}});}
    catch(const std::invalid_argument&){rejected=true;}
    require(rejected,"unknown water type accepted");
    const auto& pages=render::nativeVegetationPages();
    for(size_t i=0;i<pages.size();++i) {
        require(pages[i]==render::nativeVegetationPages()[i],"vegetation page not shared");
        render::validateNativeGeometryPage(*pages[i]);
        if(i>0&&i<4)require(pages[i-1]->indices.size()>pages[i]->indices.size(),"LOD order");
    }
    for(unsigned type:{4u,5u}) {
        const auto& grid=*pages[type];
        const unsigned count=type==4?2:3;
        require(grid.indices.size()==count*64*64*6,"incomplete canopy layers");
        for(size_t j=0;j<grid.indices.size();++j)
            require(grid.indices[j]/(65*65)==j/(64*64*6),"canopy bridged different layers");
    }
    auto turf=render::nativeTurfTexture();
    require(turf==render::nativeTurfTexture()&&turf->rgba.size()==size_t(turf->width)*turf->height*4,
        "turf chart must be complete and reusable");

    terrain::GroundDetails scene;
    scene.plants.push_back({{0,0,0},7.2f,4.f,5.f,2.4f,109,false,"treeA"});
    auto second=scene.plants.front();
    second.name="treeB";second.root[0]=7;
    scene.plants.push_back(second);
    scene.resolveStands();
    require(scene.plants[0].shelter>0&&scene.plants[0].shelter==scene.plants[1].shelter,
            "canopy competition not symmetric");
    require(scene.plants[0].occluder[0]>0&&scene.plants[1].occluder[0]<0,"neighbour direction lost");
    auto cached=scene.plants[0].occluder;
    scene.resolveStands();
    require(scene.plants[0].occluder==cached,"crown exposure accumulated on reload");
    scene.resolveOptics();
    require(scene.groundOptics({0,.1f,0}).sky<scene.groundOptics({50,.1f,0}).sky,
            "ground beneath the tree lost optical shelter");
    const auto optical=scene.optical;
    const auto east=optical->at(0).sample({1,0,0}),west=optical->at(0).sample({-1,0,0});
    require(east.direct<west.direct&&west.direct==1&&east.scattered>0&&east.direct+east.scattered<=1,
            "directional crown transmission or scattering");
    scene.resolveOptics();
    require(optical->at(0).direct==scene.optical->at(0).direct,"crown optical cache changed");
    auto moved=scene;
    moved.plants[1].root[1]=-10;
    moved.resolveOptics();
    require(moved.optical->at(0).sample({1,0,0}).direct==1,"stale crown under elevation edit");
    moved=scene;
    moved.plants[1].species=vegetation::Species::Pine;
    moved.resolveOptics();
    require(moved.optical->at(0).sample({1,0,0}).direct<east.direct,"species optics not invalidated");
    render::NativeVoxelScene woody;
    render::NativeVoxelView camera;
    camera.eye={0,2,2};
    scene.drawPlants(woody,camera,1280,720);
    require(woody.draws.size()==2&&woody.geometry.size()==1&&woody.solids.empty(),
            "tree prototype must be shared and visual only");
    require(woody.draws[1].pose[12]==7&&woody.draws[0].pose[5]==7.2f&&
            woody.draws[1].detail==render::NativeSurfaceDraw::Detail::Wood,"observation dimensions");
    render::validateNativeGeometryPage(*woody.geometry[0]);
    {
        unsigned loads=0;
        auto near=scene;
        auto& model=near.trees[size_t(vegetation::Species::Broadleaf)];
        model=std::make_shared<terrain::TreeModel>();
        model->load=[&] {
            ++loads;
            auto color=std::make_shared<render::NativeTexturePage>();
            auto surface=std::make_shared<render::NativeTexturePage>();
            return std::vector<terrain::TreeModel::Part>{{woody.geometry.front(),color,surface,true},
                {woody.geometry.front(),color,surface,false}};
        };
        auto secondView=near;
        render::NativeVoxelScene first,other;
        near.drawPlants(first,camera,1280,720);
        secondView.drawPlants(other,camera,1280,720);
        require(loads==1&&first.geometry==other.geometry&&first.textures==other.textures&&
            first.textures.size()==2&&first.draws.size()==4&&first.solids.empty(),"authored plant sharing");
        require(first.draws[0].object=="treeA"&&first.draws[1].object=="treeA"&&first.draws[2].object=="treeB"&&
            first.draws[1].surface[3]==0,"stem and foliage must pick as one tree");
        require(first.draws.front().woodyProfile[0]==-2&&first.draws.front().surface[3]>0&&
            first.draws.front().pose[5]==7.2f,"authored foliage chart or envelope");
        auto sunlight=camera;
        sunlight.sunDirection={1,0,0};
        render::NativeVoxelScene east,west;
        near.drawPlants(east,sunlight,1280,720);
        sunlight.sunDirection={-1,0,0};
        near.drawPlants(west,sunlight,1280,720);
        require(east.draws[0].surface[1]<west.draws[0].surface[1]&&east.draws[0].tint==west.draws[0].tint&&
                east.geometry==west.geometry,"canopy light must track the sun without recolouring assets");
        near.plants.resize(1);
        near.slices[size_t(vegetation::Species::Broadleaf)]=model;
        auto observe=[&](float distance) {
            render::NativeVoxelScene out;
            auto eye=render::nativePerspectiveView({0,3,distance},{0,3,0},1.f,1.5f,.05f,100.f);
            near.drawPlants(out,eye,1280,720);
            return out;
        };
        auto mid=observe(17),far=observe(35);
        require(mid.draws.size()==4&&mid.draws[0].surface[2]>0&&mid.draws[0].surface[2]<1&&
                mid.draws[0].surface[2]==mid.draws[2].surface[2]&&mid.draws[2].woodyProfile[0]==-4&&
                mid.draws[0].object==mid.draws[2].object,"mismatched overlapping crown levels");
        require(far.draws.size()==2&&far.draws[0].woodyProfile[0]==-4&&loads==1,"missing far crown");
        near.plants[0].shrub=true;
        near.plants[0].species=vegetation::Species::Scrub;
        near.trees[size_t(vegetation::Species::Scrub)]=model;
        auto clump=observe(7);
        require(clump.draws.size()==2&&clump.draws[1].pose[5]<clump.draws[0].pose[5]&&
            clump.draws[1].object==clump.draws[0].object&&clump.solids.empty(),"missing lower shrub tier");
        near.color=near.material=std::make_shared<render::NativeTexturePage>();
        auto interior=observe(7);
        require(interior.draws.size()==3&&interior.draws.back().pose[5]<near.plants[0].height&&
            interior.draws.back().object==interior.draws[0].object&&interior.solids.empty(),
            "woody interior must remain visual and share the parent shrub");
        auto shrub=observe(31);
        require(shrub.draws.size()==1&&shrub.draws.front().surface[2]>0&&observe(40).draws.empty(),
                "shrub without a distant atlas must fade into the cover");
    }
    render::NativePlantCover cover;
    cover.vegetationBounds={-2,-2,2,2};
    cover.vegetationHeight={0,5};
    auto chart=std::make_shared<render::NativeTexturePage>(render::NativeTexturePage{8,8,std::vector<uint8_t>(256,128)});
    cover.vegetation=chart;
    auto clearance=*chart;
    std::fill(clearance.rgba.begin(),clearance.rgba.end(),255);
    scene.prepareShrubs(cover,&clearance,"sample");
    require(chart->rgba[4*36+3]==128&&cover.vegetation->rgba[4*36+3]==0,
            "duplicate crown or mutation of source cover");
    terrain::GroundDetails undergrowth;
    cover.vegetation=chart;
    undergrowth.prepareShrubs(cover,&clearance,"sample");
    require(!undergrowth.plants.empty()&&undergrowth.plants.front().shrub,
            "missing shrubs in supported cover");

    render::NativeVoxelScene seed;
    auto support=std::make_shared<render::NativeGeometryPage>();
    support->vertices={{{0,0,0},{0,1,0},{0,0}},{{4,.4f,0},{0,1,0},{1,0}},
                       {{0,0,4},{0,1,0},{0,1}},{{4,.4f,4},{0,1,0},{1,1}}};
    support->indices={0,2,1,1,2,3};
    seed.geometry.push_back(support);
    seed.draws.emplace_back().pose[13]=3;
    {
        terrain::GroundDetails meadow;
        terrain::MeadowCache cache;
        auto grass=std::make_shared<terrain::TreeModel>();
        grass->load=[&]{
            return std::vector<terrain::TreeModel::Part>{{support,chart,chart,true}};
        };
        meadow.flora.fill(grass);
        auto field=std::make_shared<render::NativeTexturePage>(*chart);
        for(size_t k=3;k<field->rgba.size();k+=4)field->rgba[k]=6;
        cover.vegetation=field;
        auto observe=[&] {
            render::NativeVoxelScene out;
            auto eye=render::nativePerspectiveView({0,3,2},{0,2,0},1.1f,1.6f,.05f,100.f);
            cache.append(meadow,out,eye,cover,clearance,"lawn",1280,720);
            return out;
        };
        auto grassA=observe(),grassB=observe();
        require(!grassA.draws.empty()&&grassA.geometry==grassB.geometry&&grassA.solids.empty()&&
                grassA.draws.front().woodyProfile[0]==-5,"grass page stability");
        size_t filaments=0,midFilaments=0;
        for(const auto& draw:grassA.draws)if(draw.woodyProfile[0]==-7.f) {
            const auto& pg=*grassA.geometry.at(draw.geometry);
            render::validateNativeGeometryPage(pg);
            require(pg.vertices.size()%17==0&&pg.indices.size()==45*(pg.vertices.size()/17),
                    "incomplete grass strand");
            for(size_t j=0;j<pg.vertices.size();j+=17) {
                require(pg.vertices[j].normal==render::NativeVec3{}&&pg.vertices[j].uv[1]==0&&
                    pg.vertices[j+16].uv[1]==1,"moving roots or missing grass tips");
                ++filaments;
                if(draw.object.find("/sward/")!=std::string::npos)++midFilaments;
            }
        }
        require(midFilaments>0&&filaments>midFilaments,"missing fine or middle grass fans");
        cache.clear();
        std::fill(clearance.rgba.begin(),clearance.rgba.end(),0);
        require(observe().draws.empty(),"grass on excluded paving");
    }
    render::NativeTexturePage bound{4,4,std::vector<uint8_t>(64,255)};
    render::NativeTexturePage soil{2,2,std::vector<uint8_t>(16,0)};
    for(size_t i=3;i<soil.rgba.size();i+=4)soil.rgba[i]=120;
    auto frame=seed;
    terrain::StoneCache cache;
    cache.append(frame,0,{1,4,1},bound,soil);
    require(frame.draws.size()==2&&frame.draws.back().detail==render::NativeSurfaceDraw::Detail::Stone,
            "stone draw missing");
    render::validateNativeGeometryPage(*frame.geometry.back());
    for(auto& v:frame.geometry.back()->vertices) {
        float dy=v.position[1]-3-.1f*v.position[0];
        require(dy>-.023&&dy<.065,"stone detached from slope");
    }
    auto next=seed;
    cache.append(next,0,{2,4,1},bound,soil);
    require(frame.geometry.back()==next.geometry.back(),"rebuilt unchanged gravel");
    auto forest=seed;
    terrain::GroundDetails habitat;
    habitat.plants.push_back({{2,3.2,2},7.f,3.f,3.f,2.f,5,false,"tree"});
    habitat.color=habitat.material=chart;
    const auto atlas=habitat.drawPlants(forest,camera,1280,720);
    terrain::StoneCache understory;
    understory.append(forest,0,{1,4,1},bound,soil,&habitat,atlas);
    require(atlas==0&&forest.textures.size()==2&&understory.litter&&!understory.litter->vertices.empty()
        &&forest.solids.empty(),"forest floor or material binding missing");
    render::validateNativeGeometryPage(*understory.litter);
    require(understory.mulch&&!understory.mulch->vertices.empty()&&
        std::any_of(forest.draws.begin(),forest.draws.end(),[](const auto& d){
            return d.transparent&&d.woodyProfile[1]==3&&d.woodyProfile[3]==0;
        }),"missing blended woody ground cover");
    render::validateNativeGeometryPage(*understory.mulch);
    for(const auto& v:understory.litter->vertices) {
        const float dy=v.position[1]-3-.1f*v.position[0];
        require(dy>-.014&&dy<.18,"detached understory");
    }
    auto paved=seed;
    terrain::StoneCache road;
    auto asphalt=soil;
    for(size_t i=3;i<asphalt.rgba.size();i+=4)asphalt.rgba[i]=23;
    road.append(paved,0,{1,4,1},bound,asphalt,&habitat,atlas);
    require(paved.draws.size()==1,"stone on a paved road");
    std::fill(bound.rgba.begin(),bound.rgba.end(),0);
    terrain::StoneCache protectedArea;
    protectedArea.append(seed,0,{1,4,1},bound,soil);
    require(seed.draws.size()==1&&seed.solids.empty(),"pavement exclusion or physics regression");
}
