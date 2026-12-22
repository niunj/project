#include <vsgraysim/engine/ComputedResources.h>
#include <vsgraysim/asset_runtime/PageVersion.h>
#include <bit>
#include "GroundDetails.h"
#include <vsgraysim/vegetation_runtime/WoodyPlant.h>
#include <vsgraysim/vegetation_runtime/Understory.h>
#include <vsgraysim/terrain_runtime/Gravel.h>
#include <vsgraysim/scene_runtime/ProjectedBounds.h>
#include <nlohmann/json.hpp>
#include <cmath>
#include <cstring>
#include <fstream>
#include <set>
#include <mutex>
#include <type_traits>

namespace vsgraysim::terrain {
using namespace render;
namespace {
uint32_t stableSeed(const std::string& s) {
    uint32_t h=2166136261u;
    for(unsigned char c:s)h=(h^c)*16777619u;
    return h;
}
Page plantPage(unsigned variant,unsigned band,vegetation::Species species,bool distant) {
    // Common immutable prototypes shared by all views. Crown proportions
    // select the fork level, while the actual dimensions stay per instance.
    struct Slot {std::once_flag flag; Page page;};
    static Slot slots[4][5][vegetation::speciesLibrary.size()][2];
    const bool shrub=species==vegetation::Species::Scrub;
    auto& slot=slots[variant][band][size_t(species)][distant];
    std::call_once(slot.flag,[&]{
        auto page=std::make_shared<NativeGeometryPage>();
        const auto key=std::to_string(variant)+"/"+std::to_string(band)+"/"+
                       std::to_string(unsigned(species))+"/"+std::to_string(distant);
        static_assert(sizeof(NativeSurfaceVertex)==32&&std::is_trivially_copyable_v<NativeSurfaceVertex>);
        const auto bytes=sdk::Resources::shared().reuse({"vegetation.prototype","grow-plant",key,1,{}},[&]{
            auto tree=vegetation::growPlant(0xcad9u+variant*23972u,shrub?.055f:.22f+.14f*band,shrub,distant,species);
            page->indices=std::move(tree.indices);
            page->vertices.reserve(tree.vertices.size());
            // Decode the chart coordinate in the vertex stage, before interpolation.
            for(const auto& v:tree.vertices) {
                float packed=v.pigment<0?-1.f-v.across:2.f*std::round(v.pigment*127.f)+v.across;
                page->vertices.push_back({v.position,v.normal,{packed,v.flexibility}});
            }
            const uint32_t nv=page->vertices.size(),ni=page->indices.size();
            const auto length=nv*sizeof(NativeSurfaceVertex);
            sdk::Resources::Bytes out(8+length+ni*sizeof(uint32_t));
            std::memcpy(out.data(),&nv,4);
            std::memcpy(out.data()+4,&ni,4);
            std::memcpy(out.data()+8,page->vertices.data(),length);
            std::memcpy(out.data()+8+length,page->indices.data(),ni*4ull);
            return out;
        });
        if(page->vertices.empty()){
            if(bytes.size()<8)throw std::runtime_error("truncated tree prototype");
            uint32_t nv,ni;
            std::memcpy(&nv,bytes.data(),4);
            std::memcpy(&ni,bytes.data()+4,4);
            const auto length=nv*sizeof(NativeSurfaceVertex);
            if(8+length+ni*4ull!=bytes.size())throw std::runtime_error("invalid tree prototype");
            page->vertices.resize(nv);page->indices.resize(ni);
            std::memcpy(page->vertices.data(),bytes.data()+8,length);
            std::memcpy(page->indices.data(),bytes.data()+8+length,ni*4ull);
        }
        page->sphere=nativePageSphere(*page);
        page->sphere[3]+=.065f;
        validateNativeGeometryPage(*page);
        slot.page=std::move(page);
    });
    return slot.page;
}
}

void GroundDetails::readTrees(const std::filesystem::path& path,const std::array<double,4>& anchor) {
    auto data=nlohmann::json::parse(std::ifstream(path));
    const auto& observations=data.at("observations");
    if(data.at("anchor").get<std::array<double,4>>()!=anchor||!observations.is_array()||observations.size()>100000)
        throw std::invalid_argument("invalid tree catalogue or mismatched terrain chart");
    std::set<std::string> ids;
    for(auto& existing:plants)ids.insert(existing.name);
    for(const auto& entry:observations) {
        auto name=entry.at("id").get<std::string>();
        auto root=entry.at("position_m").get<NativeVec3>();
        auto span=entry.at("crown_width_m").get<std::array<float,2>>();
        float height=entry.at("top_agl_m"),base=entry.at("crown_base_agl_m");
        if(name.empty()||!ids.insert(name).second||!(height>0&&height<150&&base>=0&&base<height&&
           span[0]>0&&span[0]<100&&span[1]>0&&span[1]<100)||
           !std::all_of(root.begin(),root.end(),[](float x){return std::isfinite(x);}))
            throw std::invalid_argument("invalid tree observation: "+name);
        const auto seed=stableSeed(name);
        const auto species=entry.contains("species")?vegetation::speciesByName(entry.at("species").get<std::string>()):
            vegetation::selectSpecies(height,span[0],span[1],base,seed);
        plants.push_back({root,height,span[0],span[1],base,seed,false,name,species});
    }
}

static void integrateShelter(std::vector<Crown>& plants) {
    // Project neighbouring crown envelopes onto the plant. Use the same
    // competition value in every camera, without moving any observations.
    using Cell=std::pair<int,int>;
    std::map<Cell,std::vector<const Crown*>> grid;
    auto cell=[](float x){return int(std::floor(x/12));};
    for(auto& tree:plants)grid[{cell(tree.root[0]),cell(tree.root[2])}].push_back(&tree);
    for(auto& t:plants) {
        float competition=0;
        t.occluder={};
        for(int z=cell(t.root[2])-1;z<=cell(t.root[2])+1;++z)
            for(int x=cell(t.root[0])-1;x<=cell(t.root[0])+1;++x) {
                auto group=grid.find({x,z});
                if(group==grid.end())continue;
                for(auto* n:group->second)if(n!=&t) {
                    float r=std::hypot((n->root[0]-t.root[0])/(t.width+n->width),
                                       (n->root[2]-t.root[2])/(t.depth+n->depth));
                    const float area=std::max(0.f,1.f-r)*std::min(1.f,n->height/t.height);
                    competition+=area;
                    const float dx=n->root[0]-t.root[0],dz=n->root[2]-t.root[2];
                    const float weight=area/std::max(.1f,std::hypot(dx,dz));
                    t.occluder[0]+=weight*dx;
                    t.occluder[1]+=weight*dz;
                }
            }
        t.shelter=1.f-std::exp(-competition*.41f);
        for(auto& v:t.occluder)v*=t.shelter/std::max(.001f,competition);
    }
}

void GroundDetails::resolveStands() {
    stand.reset();
    optical.reset();
    if(plants.empty())return;
    // Crown order indexes the output. Include all neighbours, even those
    // beyond the current frustum. Wind and sun are applied by the shader.
    asset::PageVersion version;
    for(const auto& tree:plants) {
        const std::array shape{tree.root[0],tree.root[2],tree.width,tree.depth,tree.height};
        version.add(std::as_bytes(std::span(shape)));
    }
    static const compute::Registry recipes({{"vegetation.shelter",1,compute::Scope::Persistent,{}}});
    auto plan=recipes.plan({"vegetation.shelter"},[&](const auto&){
        return compute::Stamp{{version.digest,version.second,plants.size(),std::endian::native==std::endian::little}};
    });
    using Moment=std::array<float,3>;
    const auto size=plants.size()*sizeof(Moment);
    auto recipe=sdk::persistentComputation(plan.jobs.back(),"vegetation.shelter",{},size);
    auto data=sdk::Resources::shared().reuse(recipe,[&]{
        integrateShelter(plants);
        sdk::Resources::Bytes out(size);
        for(size_t i=0;i<plants.size();++i) {
            const auto& t=plants[i];
            Moment m{t.shelter,t.occluder[0],t.occluder[1]};
            std::memcpy(out.data()+i*sizeof(m),m.data(),sizeof(m));
        }
        return out;
    });
    for(size_t i=0;i<plants.size();++i) {
        Moment m;
        std::memcpy(m.data(),data.data()+i*sizeof(m),sizeof(m));
        plants[i].shelter=m[0];
        plants[i].occluder={m[1],m[2]};
    }
}

void GroundDetails::prepareShrubs(NativePlantCover& tile,const NativeTexturePage* boundary,const std::string& name) {
    const auto& b=tile.vegetationBounds;
    const auto& h=tile.vegetationHeight;
    const auto& field=*tile.vegetation;
    const float dx=(b[2]-b[0])/field.width,dz=(b[3]-b[1])/field.height;
    if(!boundary||boundary->width!=field.width||boundary->height!=field.height||dx>.85f||dz>.85f)return;
    // Exclude the tall tree's skirt from the low cover. A clipped height
    // chart otherwise reconstructs the same crown as a hollow hedge.
    std::unique_ptr<NativeTexturePage> clipped;
    for(const auto& tree:plants) {
        if(tree.shrub)continue;
        float rx=tree.width*.57f,rz=tree.depth*.57f;
        if(tree.root[0]+rx<b[0]||tree.root[0]-rx>b[2]||tree.root[2]+rz<b[1]||tree.root[2]-rz>b[3])continue;
        for(int j=std::max(0,int((tree.root[2]-rz-b[1])/dz));j<int(field.height)&&b[1]+j*dz<tree.root[2]+rz;++j)
            for(int i=std::max(0,int((tree.root[0]-rx-b[0])/dx));i<int(field.width)&&b[0]+i*dx<tree.root[0]+rx;++i) {
                float u=(b[0]+(i+.5f)*dx-tree.root[0])/rx,v=(b[1]+(j+.5f)*dz-tree.root[2])/rz;
                auto k=4*(size_t(j)*field.width+i);
                if(u*u+v*v>1||field.rgba[k+3]<40)continue;
                if(!clipped)clipped=std::make_unique<NativeTexturePage>(field);
                // Suppress duplicate tall crowns, keep a low, broken skirt
                // of ground cover where the classified vegetation reaches it.
                float light=std::clamp((u*u+v*v-.1f)*(.86f-.25f*tree.shelter),0.f,1.f);
                clipped->rgba[k+2]=std::min(clipped->rgba[k+2],uint8_t(168*light));
                clipped->rgba[k+3]=std::min(clipped->rgba[k+3],uint8_t(12*light));
            }
    }
    if(clipped)tile.vegetation=publishNativeTexturePage(std::move(*clipped));
    const auto& image=*tile.vegetation;
    const unsigned sx=std::max(1u,unsigned(std::round(1.75f/dx))),sz=std::max(1u,unsigned(std::round(1.75f/dz)));
    for(unsigned j=1;j+1<image.height;j+=sz)for(unsigned i=1;i+1<image.width;i+=sx) {
        unsigned best=0,count=0,x=0,z=0;
        for(unsigned y=j;y<std::min(j+sz,image.height-1);++y)
            for(unsigned u=i;u<std::min(i+sx,image.width-1);++u) {
                auto k=4*(size_t(y)*image.width+u);
                const auto* p=image.rgba.data()+k;
                if(p[2]<90||p[3]<47||std::min(boundary->rgba[k],boundary->rgba[k+1])<135)continue;
                ++count;
                unsigned quality=unsigned(p[3])*p[2];
                if(quality>best){best=quality;x=u;z=y;}
            }
        if(!best||count<2)continue;
        size_t k=4*(size_t(z)*image.width+x);
        auto p=image.rgba.data()+k;
        const float y=h[0]+(h[1]-h[0])*(256*p[0]+p[1])/65535.f;
        const float clearance=std::min(boundary->rgba[k],boundary->rgba[k+1])*(2.4f/255)-.8f;
        float diameter=std::min(1.84f*clearance,.42f+1.15f*std::sqrt(count*dx*dz));
        auto id=name+"/bush/"+std::to_string(i)+"-"+std::to_string(j);
        plants.push_back({{b[0]+(x+.5f)*dx,y,b[1]+(z+.5f)*dz},p[3]/51.f,diameter,diameter*.92f,
                          0,stableSeed(id),true,std::move(id),vegetation::Species::Scrub});
    }
}

uint32_t GroundDetails::drawPlants(NativeVoxelScene& frame,const NativeVoxelView& camera,unsigned width,unsigned height)const {
    uint32_t atlas=UINT32_MAX;
    std::map<const NativeGeometryPage*,uint32_t> pages;
    std::map<const NativeTexturePage*,uint32_t> charts;
    auto texture=[&](const TreeModel::Texture& page){
        auto [it,added]=charts.try_emplace(page.get(),uint32_t(frame.textures.size()));
        if(added)frame.textures.push_back(page);
        return it->second;
    };
    const auto& light=beamDirection(camera);
    for(size_t index=0;index<plants.size();++index) {
        const auto& c=plants[index];
        auto& r=c.root;
        float distance=std::hypot(camera.eye[0]-r[0],camera.eye[1]-r[1]-.5f*c.height,camera.eye[2]-r[2]);
        if(distance>=(c.shrub?38.f:1500.f))continue;
        // Retain local occluders behind the camera, including trees whose
        // high-detail draw has already been culled by another view.
        if(distance<42.f&&c.height>.45f) {
            const auto& tint=vegetation::speciesLibrary.at(size_t(c.species)).pigment;
            const float start=std::clamp(float(c.base),0.f,c.height*.87f);
            const float h=.5f*(c.height-start),rx=.5f*c.width,rz=.5f*c.depth;
            frame.radiancePatches.push_back({{r[0],r[1]+start+h,r[2],std::max({rx,h,rz})},
                {rx,h,rz,-1.f},{.089f*tint[0],.151f*tint[1],.053f*tint[2],.68f+.24f*c.shelter}});
        }
        if(distance>15&&projectedCoverage({r[0]-c.width,r[1]-.8f,r[2]-c.depth},
            {r[0]+c.width,r[1]+c.height+.5f,r[2]+c.depth},1,camera.viewProjection,width,height).priority<=0)continue;
        float sky=1.f-.25f*c.shelter;
        float beam=1.f-.56f*std::clamp(light[0]*c.occluder[0]+light[2]*c.occluder[1],0.f,1.f);
        if(optical&&optical->size()==plants.size()){
            const auto& transport=(*optical)[index];
            const auto flux=transport.sample(light);
            // Long-range opaque occlusion and the leaf's own optical depth
            // remain live. Only replace the inter-crown competition term.
            sky=std::lerp(1.f,transport.sky,.65f);
            beam=std::clamp(flux.direct+flux.scattered,0.f,1.f);
        }
        const auto band=unsigned(std::clamp(std::lround((c.base/c.height-.22f)/.14f),0L,4L));
        if(atlas==UINT32_MAX&&color&&material) {
            atlas=uint32_t(frame.textures.size());
            frame.textures.push_back(color);
            frame.textures.push_back(material);
        }
        const auto type=c.species==vegetation::Species::Gum&&!trees[size_t(c.species)]?
            vegetation::Species::Broadleaf:c.species;
        const auto& model=trees.at(size_t(type));
        const auto& layers=slices.at(size_t(type));
        if(model) {
            const auto& profile=vegetation::speciesLibrary.at(size_t(c.species));
            const bool pine=type==vegetation::Species::Pine;
            const float base=pine?.283f:type==vegetation::Species::Willow?.368f:.322f;
            const float delta=c.shrub?0.f:std::clamp(c.base/c.height-base,-.12f,.12f);
            const float fade=c.shrub?std::clamp((distance-24.f)/14.f,0.f,1.f):layers?vegetation::crownBlend(distance,c.height):0.f;
            // Rotate in the normalized crown chart, then scale the world
            // axes. Rotation preserves the measured ellipse, root and height.
            // The real bark/leaf meshes and sliced LOD share a single pose.
            const auto growthPose=[&](bool second) {
                const float azimuth=float(c.seed>>8)*(6.28318530718f/16777216.f)+(second?2.39996323f:0.f);
                const float scale=second?.84f:1.f;
                const float cs=std::cos(azimuth)*scale,sn=std::sin(azimuth)*scale;
                return NativeMatrix{cs*c.width,0,sn*c.depth,0,0,c.height*(second?.90f:1.f),0,0,
                                    -sn*c.width,0,cs*c.depth,0,r[0],r[1],r[2],1};
            };
            const auto primaryPose=growthPose(false),lateralPose=growthPose(true);
            auto emit=[&](const TreeModel::Part& part,bool proxy,bool second) {
                auto [it,added]=pages.try_emplace(part.page.get(),uint32_t(frame.geometry.size()));
                if(added)frame.geometry.push_back(part.page);
                auto& draw=frame.draws.emplace_back();
                draw.object=c.name;
                draw.geometry=it->second;
                draw.detail=NativeSurfaceDraw::Detail::Wood;
                draw.pose=second?lateralPose:primaryPose;
                // Pigment remains independent of neighbouring trees. The
                // response belongs in illumination, including the proxy LOD.
                float variation=.90f+.23f*(c.seed&255)/255.f;
                float dry=((c.seed>>9)&255)/255.f;
                draw.tint={variation*(.93f+.20f*dry),variation,variation*(1.05f-.18f*dry),1};
                draw.woodyProfile={proxy?-4.f:c.shrub?-6.f:part.foliage?(pine?-3.f:-2.f):-1.f,
                                   delta,profile.material[2],profile.material[3]};
                draw.texture=texture(part.albedo);
                draw.surfaceTexture=texture(part.surface);
                // Wood is dielectric. Its otherwise unused metallic lane
                // carries the complementary crossfade to both shadow and color.
                // The mapped lamina takes roughness from the material atlas.
                // Its second lane supplies directional gap fraction instead.
                draw.surface={sky,part.foliage?beam:.8f,fade,proxy?(pine?.42f:.35f):part.foliage?(pine?.34f:.46f):0.f};
            };
            if(fade<1.f) {
                const auto& parts=model->get();
                if(c.shrub) {
                    const auto primary=c.seed%parts.size();
                    emit(parts.at(primary),false,false);
                    // Smaller lateral shoots share the original root and stay
                    // inside its clearance. Retire them before the main fade.
                    if(parts.size()>1&&distance<24.f) {
                        emit(parts[(primary+1)%parts.size()],false,true);
                        auto& lateral=frame.draws.back();
                        lateral.pose[5]=c.height*(.49f+.25f*((c.seed>>16)&255)/255.f);
                        lateral.surface[2]=std::clamp((distance-14.f)/10.f,0.f,1.f);
                    }
                } else for(const auto& part:parts) {
                    emit(part,false,false);
                    if(part.secondary)emit(part,false,true);
                }
            }
            if(layers&&fade>0.f)for(const auto& part:layers->get())emit(part,true,false);
            // Retain the scanned scrub tips. The low woody interior uses the
            // existing branched growth template and stays inside the measured
            // footprint. No separate plant, collider or selectable ID.
            if(!c.shrub||distance>=23.f||atlas==UINT32_MAX)continue;
        }
        const bool interior=bool(model);
        auto page=plantPage((c.seed>>8)%4,band,c.species,interior||distance>(c.shrub?9.f:70.f));
        auto [it,added]=pages.try_emplace(page.get(),uint32_t(frame.geometry.size()));
        if(added)frame.geometry.push_back(page);
        auto& draw=frame.draws.emplace_back();
        draw.object=c.name;
        draw.geometry=it->second;
        draw.detail=NativeSurfaceDraw::Detail::Wood;
        draw.pose={c.width,0,0,0, 0,c.height,0,0, 0,0,c.depth,0, r[0],r[1],r[2],1};
        if(interior) {
            float u=std::clamp((distance-12.f)/11.f,0.f,1.f);
            float size=1.f-.95f*u*u*(3.f-2.f*u);
            draw.pose[0]*=.70f*size;
            draw.pose[5]*=(.35f+.29f*((c.seed>>12)&255)/255.f)*size;
            draw.pose[10]*=.70f*size;
        }
        draw.tint={.80f+.28f*(c.seed&255)/255.f,.88f+.2f*((c.seed>>16)&255)/255.f,.93f,1};
        const auto& profile=vegetation::speciesLibrary.at(size_t(c.species));
        for(int i=0;i<3;i++)draw.tint[i]*=profile.pigment[i];
        draw.woodyProfile=profile.material;
        if(atlas!=UINT32_MAX){draw.texture=atlas;draw.surfaceTexture=atlas+1;}
        draw.surface={sky,beam,0,0};
    }
    return atlas;
}
namespace {
using vegetation::ForestSample;
using vegetation::DebrisKind;
void floorPiece(NativeGeometryPage& page,const ForestSample& item,float y,float gx,float gz) {
    const bool mat=item.kind==DebrisKind::Mat,live=item.kind==DebrisKind::Rosette;
    const int kind=int(item.kind);
    for(int f=0;f<(live?6:1);++f) {
        const float angle=item.azimuth+f*2.39996f;
        const float c=std::cos(angle),s=std::sin(angle);
        const float length=item.radius*(live?.82f+.18f*std::sin(3.71f*f):1.f);
        const float width=length*item.aspect;
        const uint32_t base=uint32_t(page.vertices.size());
        auto point=[&](float u,float v,float h){
            const float l=length*v;
            float dx=c*l-s*u*width,dz=s*l+c*u*width;
            const float t=item.rise;
            float nx=-gx-s*u*.24f,nz=-gz+c*u*.24f;
            float scale=1/std::hypot(nx,nz,1.f);
            float U=mat?.5f:.5f+.49f*u,V=mat?float(h>0):.5f+.49f*v;
            // Finish the feather above the tangent plane. Sinking the rim
            // into the DTM depth-clipped the disk at non-zero opacity.
            const float lift=mat?(.0025f+.43f*std::max(0.f,h)*t):h*t;
            page.vertices.push_back({{item.x+dx,y+gx*dx+gz*dz+lift,item.z+dz},
                {nx*scale,scale,nz*scale},{2.f*kind+U,V}});
        };
        if(mat) {
            point(0,0,1);
            for(int i=0;i<10;i++){
                float a=i*.62831853f;
                float radial=.82f+.18f*std::cos(4.3f*i+angle);
                point(radial*std::cos(a),radial*std::sin(a),0.f);
                page.indices.insert(page.indices.end(),{base,base+1+i,base+1+(i+1)%10});
            }
        } else if(live) {
            // Opposing blades rise steeply at the crown and bend outwards.
            // Use the slope of the same arc for both lighting and placement.
            const float bend=.49f+.34f*std::sin(angle*3.2f);
            const float rise=item.rise*(.76f+.23f*std::cos(1.34f*f));
            for(int j=0;j<5;++j) {
                float t=j*.25f;
                float span=.025f+.975f*std::sin(3.14159265f*t);
                float h=rise*(t*(.74f+bend*(1-t))-.035f);
                float slope=rise*(.74f+bend*(1-2*t))/(2*length);
                for(float edge:{-1.f,1.f}) {
                    float dx=2*length*t*c-s*edge*span*width;
                    float dz=2*length*t*s+c*edge*span*width;
                    float nx=-gx-c*slope-s*edge*.28f,nz=-gz-s*slope+c*edge*.28f;
                    float scale=1/std::hypot(nx,1.f,nz);
                    page.vertices.push_back({{item.x+dx,y+gx*dx+gz*dz+h,item.z+dz},
                        {nx*scale,scale,nz*scale},{2.f*kind+.5f+edge*.48f*span,.01f+.98f*t}});
                }
                if(j) {
                    uint32_t k=base+2*j;
                    page.indices.insert(page.indices.end(),{k-2,k-1,k,k-1,k+1,k});
                }
            }
        } else {
            point(0,-1,.04f);
            point(-1,-.21f,.27f);
            point(1,-.21f,.16f);
            point(0,1,.09f);
            point(0,-.21f,.91f);
            for(unsigned i:{0u,1u,4u,4u,1u,3u,4u,3u,2u,0u,4u,2u})page.indices.push_back(base+i);
        }
    }
}
void pebble(NativeGeometryPage& mesh,const Pebble& s,float y,float gradeX,float gradeZ) {
    uint32_t first=uint32_t(mesh.vertices.size());
    auto vertex=[&](float t,float u,float v,float top) {
        float c=std::cos(s.yaw),d=std::sin(s.yaw);
        float x=s.radius*(u*c-v*d*s.aspect),z=s.radius*(u*d+v*c*s.aspect);
        float rise=top*s.rise*s.radius;
        float nx=u*c-v*d/s.aspect-t*gradeX,nz=u*d+v*c/s.aspect-t*gradeZ;
        float len=std::hypot(nx,nz,t);
        mesh.vertices.push_back({{s.x+x,y+rise+gradeX*x+gradeZ*z,s.z+z},{nx/len,t/len,nz/len},{s.tone,top}});
    };
    vertex(1,.12f,-.14f,.84f);
    for(int i=0;i<7;++i) {
        float a=i*6.2831853f/7.f;
        float radius=.85f+.15f*std::sin(i*4.7f+s.yaw*3);
        float u=radius*std::cos(a),v=radius*std::sin(a);
        vertex(1.22f,u*.72f,v*.72f,.40f+.21f*std::cos(i*4.f+s.yaw));
        vertex(.08f,u,v,-.31f);
        auto j=first+1+i*2,k=first+1+((i+1)%7)*2;
        mesh.indices.insert(mesh.indices.end(),{first,k,j,j,k,k+1,j,k+1,j+1});
    }
}
}
void StoneCache::append(NativeVoxelScene& frame,size_t index,const NativeVec3& eye,
                        const NativeTexturePage& boundary,const NativeTexturePage& surface,const GroundDetails* cover,uint32_t atlas) {
    const auto& draw=frame.draws[index];
    const auto& page=*frame.geometry[draw.geometry];
    const auto& a=draw.pose;
    int cx=int(std::floor(eye[0]/4)),cz=int(std::floor(eye[2]/4));
    const bool useChart=draw.groundMaterialDetail==5&&draw.woodyProfile[0]>0.f;
    if(source.lock().get()!=&page||x!=cx||z!=cz||pose!=a||useChart!=chartActive) {
        chartActive=useChart;
        auto mesh=std::make_shared<NativeGeometryPage>();
        auto bed=std::make_shared<NativeGeometryPage>(),mat=std::make_shared<NativeGeometryPage>();
        std::array<std::vector<ForestSample>,25> patches;
        if(cover&&atlas!=UINT32_MAX)for(const auto& plant:cover->plants) {
            const auto& r=plant.root;
            if(std::abs(r[0]-cx*4-2)>10+plant.width*.6f||
               std::abs(r[2]-cz*4-2)>10+plant.depth*.6f)continue;
            for(auto sample:vegetation::forestSamples(plant.seed,plant.species,plant.width,plant.depth)) {
                if(useChart&&sample.kind==DebrisKind::Mat)continue;
                sample.x+=r[0];sample.z+=r[2];
                int i=int(std::floor(sample.x/4))-cx+2,j=int(std::floor(sample.z/4))-cz+2;
                if(i>=0&&j>=0&&i<5&&j<5)patches[j*5+i].push_back(sample);
            }
        }
        std::array<std::vector<Pebble>,25> cells;
        for(int j=0;j<5;++j)for(int i=0;i<5;++i)cells[j*5+i]=gravel(cx+i-2,cz+j-2);
        auto world=[&](const NativeSurfaceVertex& vertex){
            NativeVec3 result{};
            for(unsigned i=0;i<3;++i)result[i]=a[i]*vertex.position[0]+a[i+4]*vertex.position[1]+a[i+8]*vertex.position[2]+a[i+12];
            return result;
        };
        for(size_t k=0;k+2<page.indices.size();k+=3) {
            const auto& v0=page.vertices[page.indices[k]];
            const auto& v1=page.vertices[page.indices[k+1]];
            const auto& v2=page.vertices[page.indices[k+2]];
            const auto p=world(v0),q=world(v1),r=world(v2);
            int left=std::max(0,int(std::floor(std::min({p[0],q[0],r[0]})/4))-cx+2);
            int right=std::min(4,int(std::floor(std::max({p[0],q[0],r[0]})/4))-cx+2);
            int back=std::max(0,int(std::floor(std::min({p[2],q[2],r[2]})/4))-cz+2);
            int front=std::min(4,int(std::floor(std::max({p[2],q[2],r[2]})/4))-cz+2);
            if(left>right||back>front)continue;
            float ux=q[0]-p[0],uz=q[2]-p[2],vx=r[0]-p[0],vz=r[2]-p[2];
            float det=ux*vz-uz*vx;
            if(std::abs(det)<1.e-7f)continue;
            float gy=q[1]-p[1],hy=r[1]-p[1];
            float gx=(gy*vz-hy*uz)/det,gz=(ux*hy-vx*gy)/det;
            if(gx*gx+gz*gz>.48f)continue;
            for(int j=back;j<=front;++j)for(int i=left;i<=right;++i) {
                auto project=[&](auto& samples) {
                    for(auto& s:samples) {
                        if(s.radius==0)continue;
                        float u=((s.x-p[0])*vz-(s.z-p[2])*vx)/det;
                        float v=(ux*(s.z-p[2])-uz*(s.x-p[0]))/det;
                        if(u<0||v<0||u+v>1)continue;
                        auto texel=[&](unsigned axis,uint32_t extent,unsigned border) {
                            float t=v0.uv[axis]*(1-u-v)+v1.uv[axis]*u+v2.uv[axis]*v;
                            return std::min(extent-1,border+uint32_t(std::clamp(t,0.f,1.f)*(extent-2*border)));
                        };
                        auto b=boundary.rgba.data()+4*(texel(1,boundary.height,1)*boundary.width+texel(0,boundary.width,1));
                        auto m=surface.rgba.data()+4*(texel(1,surface.height,0)*surface.width+texel(0,surface.width,0));
                        if constexpr(std::is_same_v<std::remove_cvref_t<decltype(s)>,ForestSample>) {
                            // Clearances are signed metres in [-0.8,1.6].
                            // A bent rosette spans twice its radius from the stem.
                            const float reach=(s.kind==DebrisKind::Rosette?2.02f:1.04f)*s.radius;
                            if(std::min(b[0],b[1])<(1.02f+reach)*(255.f/2.4f)||m[2]>45||m[3]<58)continue;
                            floorPiece(s.kind==DebrisKind::Mat?*mat:*bed,s,p[1]+u*gy+v*hy,gx,gz);
                        } else {
                            // Profile 4 porosity separates paving (.09) and concrete (.20)
                            // from rock (.25), shore (.37) and bare earth (.47).
                            if(std::min(b[0],b[1])<150||m[0]>65||m[2]>34||m[3]<58||
                               std::abs(int(b[3])-128)<56)continue;
                            pebble(*mesh,s,p[1]+u*gy+v*hy,gx,gz);
                        }
                        s.radius=0;
                    }
                };
                project(cells[j*5+i]);
                project(patches[j*5+i]);
            }
        }
        x=cx;z=cz;pose=a;source=frame.geometry[draw.geometry];
        if(!mesh->vertices.empty())mesh->sphere=nativePageSphere(*mesh);
        geometry=mesh;
        if(!bed->vertices.empty())bed->sphere=nativePageSphere(*bed);
        litter=bed;
        if(!mat->vertices.empty())mat->sphere=nativePageSphere(*mat);
        mulch=mat;
    }
    auto publish=[&](const Page& page,bool soft){
        if(!page||page->vertices.empty()||atlas==UINT32_MAX)return;
        NativeSurfaceDraw spread;
        spread.object=frame.draws[index].object+(soft?"/mulch/":"/forest-floor/")+std::to_string(index);
        spread.transparent=soft;
        spread.geometry=uint32_t(frame.geometry.size());
        spread.detail=NativeSurfaceDraw::Detail::Wood;
        spread.woodyProfile={0,3,0,0};
        spread.texture=atlas;spread.surfaceTexture=atlas+1;
        // Reuse the host's chart without adding a descriptor or an upload.
        const auto& host=frame.draws[index];
        if(soft&&host.groundMaterialDetail==5&&host.emissiveTexture!=UINT32_MAX&&
           frame.textures.at(host.emissiveTexture)->height==4352)
            spread.emissiveTexture=host.emissiveTexture;
        frame.geometry.push_back(page);
        frame.draws.push_back(std::move(spread));
    };
    publish(litter,false);
    if(!useChart)publish(mulch,true);
    if(!geometry||geometry->vertices.empty())return;
    NativeSurfaceDraw detail;
    detail.object=frame.draws[index].object+"/gravel/"+std::to_string(index);
    detail.geometry=uint32_t(frame.geometry.size());
    detail.detail=NativeSurfaceDraw::Detail::Stone;
    detail.surface={1,.85f,0,0};
    frame.geometry.push_back(geometry);
    frame.draws.push_back(std::move(detail));
}
}
