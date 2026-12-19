#include "GroundDetails.h"
#include <vsgraysim/vegetation_runtime/GrassBlade.h>
#include <vsgraysim/scene_runtime/ProjectedBounds.h>
#include <algorithm>
#include <cmath>

namespace vsgraysim::terrain {
namespace {
using namespace render;
struct Random {
    uint32_t seed;
    float next() {
        seed^=seed<<13; seed^=seed>>17; seed^=seed<<5;
        return float(seed>>8)/16777216.f;
    }
};

void clump(NativeGeometryPage& page,const NativeGeometryPage& source,NativeVec3 root,
           float width,float height,float angle,float gx,float gz) {
    auto base=uint32_t(page.vertices.size());
    float c=std::cos(angle),s=std::sin(angle);
    for(auto& vertex:source.vertices) {
        const auto& p=vertex.position;
        const auto& n=vertex.normal;
        float x=width*(c*p[0]-s*p[2]),z=width*(s*p[0]+c*p[2]);
        float t=std::clamp(p[1],0.f,1.f);
        float y=height*p[1]-.009f+(gx*x+gz*z)*(1.f-.7f*t);
        float nx=c*n[0]-s*n[2],ny=n[1]*width/height,nz=s*n[0]+c*n[2];
        float scale=(.5f+.5f*t)/std::max(.001f,std::hypot(nx,ny,nz));
        page.vertices.push_back({{root[0]+x,root[1]+y,root[2]+z},{nx*scale,ny*scale,nz*scale},vertex.uv});
    }
    for(auto i:source.indices)page.indices.push_back(base+i);
}

void filaments(NativeGeometryPage& page,const vegetation::GrassPatch& patch,
               NativeVec3 root,float angle,uint32_t seed,bool middle) {
    Random random{seed|1u};
    const unsigned count=middle?4:12+seed%6;
    for(unsigned k=0;k<count;++k) {
        float a=angle+2.399963f*k+.66f*random.next();
        float radius=.003f+.020f*random.next();
        float dx=radius*std::cos(a),dz=radius*std::sin(a);
        // A splayed basal tier hides the contact line without lifting the ground.
        auto shoot=patch;
        if(!middle&&k%4==0) {
            shoot.length*=.70f;
            shoot.lodging=.69f+.31f*patch.lodging;
            shoot.layAngle=a;
        }
        const auto leaf=vegetation::grassBlade(shoot,a,random.seed);
        for(unsigned i=0;i<=leaf.segments;i++) {
            const auto& [center,edge]=leaf.sections[i];
            const auto index=uint32_t(page.vertices.size());
            // These visual-only pages use the normal stream for the rest
            // lever and the two UV channels for side, maturity and arc length.
            for(float side:{-1.f,1.f}) {
                const float halfSpan=side*(middle?1.32f:1.f);
                NativeVec3 position{root[0]+dx+center[0]+halfSpan*edge[0],
                    root[1]+patch.slopeX*dx+patch.slopeZ*dz+center[1]-.006f,
                    root[2]+dz+center[2]+halfSpan*edge[2]};
                page.vertices.push_back({position,center,{side*(1+leaf.dryness),float(i)/leaf.segments}});
                if(i==leaf.segments)break;
            }
            if(i) {
                page.indices.insert(page.indices.end(),{index-2,index-1,index});
                if(i!=leaf.segments)page.indices.insert(page.indices.end(),{index,index-1,index+1});
            }
        }
    }
}

using Patch=std::array<Page,5>;
Patch build(const GroundDetails& plants,const NativePlantCover& tile,const NativeTexturePage& boundary,int x,int z,bool middle) {
    const auto& field=*tile.vegetation;
    const auto& b=tile.vegetationBounds;
    const float dx=(b[2]-b[0])/field.width,dz=(b[3]-b[1])/field.height;
    const auto& h=tile.vegetationHeight;
    if(field.width!=boundary.width||field.height!=boundary.height)return {};
    std::array<std::shared_ptr<NativeGeometryPage>,5> pages;
    // Two-metre cells have half-open ownership. Roots never depend on the
    // camera or on how many terrain pages happened to finish loading.
    Random rng{(uint32_t(x)*978767u^uint32_t(z)*1469317u^(middle?0xc41e237du:0x83d2835du))|1u};
    std::vector<const Crown*> neighbours;
    for(auto& tree:plants.plants)if(!tree.shrub&&std::abs(tree.root[0]-x-1)<tree.width*.6f+1&&
            std::abs(tree.root[2]-z-1)<tree.depth*.6f+1)neighbours.push_back(&tree);
    // Dense low runners fill the gaps under sparse flowering shoots.
    for(bool runners:{false,true}) {
        if((middle&&!runners)||(runners&&!plants.flora[3]))continue;
        const int side=middle?14:runners?35:12;
        for(int row=0;row<side;row++)for(int col=0;col<side;col++) {
            float wx=x+(col+.05f+.9f*rng.next())*2.f/side,wz=z+(row+.05f+.9f*rng.next())*2.f/side;
            float survival=rng.next(),variation=rng.next(),kind=rng.next(),yaw=6.2831853f*rng.next();
            float u=(wx-b[0])/dx,v=(wz-b[1])/dz;
            // The one-sample halo published by terrain_vegetation_cover is
            // shared support for interpolation, never a second owner of roots.
            if(u<1||v<1||u>=field.width-1||v>=field.height-1)continue;
            size_t k=4*(size_t(v)*field.width+size_t(u));
            auto* guard=boundary.rgba.data()+k;
            float clearance=std::min(guard[0],guard[1])*(2.4f/255)-.8f;
            if(clearance<.24f)continue;
            float cover=field.rgba[k+2]/255.f,target=field.rgba[k+3]/51.f;
            if(target>.67f)continue;
            float light=1.f;
            for(auto* t:neighbours) {
                float radius=std::hypot((wx-t->root[0])/t->width,(wz-t->root[2])/t->depth);
                light=std::min(light,std::clamp((radius-.08f)*2.0f,0.f,1.f));
            }
            if(light<.13f)continue;
            bool fern=!runners&&cover>.025f&&light<.86f&&kind<.115f&&clearance>.4f;
            if(!fern&&(target<.025f||survival>std::sqrt(cover)*(.42f+.58f*light)))continue;
            // Species patches vary slowly across the slope, not at every blade.
            float moisture=.46f+.19f*std::sin(.81f*wx+1.6f*wz)+.20f*std::cos(.43f*wz-.53f*wx);
            size_t group=runners?3:fern?2:kind<moisture?1:0;
            if(!plants.flora[group])continue;
            float fu=u-.5f,fv=v-.5f;
            int i=int(fu),j=int(fv);
            auto support=[&](int a,int b) {
                auto* p=field.rgba.data()+4*(size_t(b)*field.width+a);
                return h[0]+(h[1]-h[0])*(256*p[0]+p[1])/65535.f;
            };
            float a=support(i,j),b0=support(i+1,j),c=support(i,j+1),d=support(i+1,j+1);
            float y=std::lerp(std::lerp(a,b0,fu-i),std::lerp(c,d,fu-i),fv-j);
            float gx=std::lerp(b0-a,d-c,fv-j)/dx,gz=std::lerp(c-a,d-b0,fu-i)/dz;
            if(gx*gx+gz*gz>1.45f)continue;
            float height=(fern?.14f:std::clamp(target,.085f,.29f))*(.73f+.56f*variation+.22f*moisture);
            float width=std::min(1.5f*(clearance-.12f),fern?.33f:std::clamp(1.61f*height,.17f,.34f));
            if(runners) {
                height=std::clamp(height*.84f,.061f,.135f);
                if(!pages[4])pages[4]=std::make_shared<NativeGeometryPage>();
                auto patch=vegetation::grassPatch(wx,wz,std::min(.025f+1.31f*height,(clearance-.04f)*.68f),light,gx,gz);
                filaments(*pages[4],patch,{wx-x,y,wz-z},yaw,rng.seed,middle);
                // Broad runners form the basal rosette, not the top of the lawn.
                if(!middle&&kind>.25f)continue;
                height*=middle?.91f:.63f;
                width=std::min(middle?.174f:.115f,.055f+.91f*height);
            } else if(!fern) {
                width*=.55f;
                if(variation>.62f)continue;
            }
            const auto& assets=plants.flora[group]->get();
            const auto& asset=assets[(size_t(yaw*97))%assets.size()];
            if(!pages[group])pages[group]=std::make_shared<NativeGeometryPage>();
            clump(*pages[group],*asset.page,{wx-x,y,wz-z},width,height,yaw,gx,gz);
        }
    }
    for(auto& page:pages)if(page) {
        page->sphere=nativePageSphere(*page);
        // Include the swept tip, even on the windward edge of a cell.
        page->sphere[3]+=page==pages[4]?.26f:.14f;
    }
    return {pages[0],pages[1],pages[2],pages[3],pages[4]};
}
}

void MeadowCache::append(const GroundDetails& plants,NativeVoxelScene& frame,const NativeVoxelView& view,
                    const NativePlantCover& tile,const NativeTexturePage& boundary,const std::string& name,
                    unsigned width,unsigned height) {
    if(!plants.flora[0]||!tile.vegetation||tile.vegetation->width<2||tile.vegetation->height<2)return;
    const auto& eye=view.eye;
    const auto& b=tile.vegetationBounds;
    const auto& h=tile.vegetationHeight;
    auto cell=[](float x){return int(std::floor(x/2))*2;};
    std::array<uint32_t,4> charts;
    charts.fill(UINT32_MAX);
    auto band=[&](Cells& pages,bool middle,float start,float end,int radius) {
        if(eye[1]>h[1]+end||eye[1]<h[0]-end||eye[0]<b[0]-radius||eye[0]>b[2]+radius||
           eye[2]<b[1]-radius||eye[2]>b[3]+radius){pages.clear();return;}
        for(int z=cell(eye[2])-radius;z<=cell(eye[2])+radius;z+=2)
        for(int x=cell(eye[0])-radius;x<=cell(eye[0])+radius;x+=2) {
            if(x+2<=b[0]||z+2<=b[1]||x>=b[2]||z>=b[3])continue;
            if(projectedCoverage({x-.4f,h[0]-.2f,z-.4f},{x+2.4f,h[1]+.7f,z+2.4f},1,
                                 view.viewProjection,width,height).priority<=0)continue;
            if(std::hypot(x+1-eye[0],z+1-eye[2])>end+1.5f)continue;
            auto key=std::pair{x,z};
            auto found=pages.find(key);
            if(found==pages.end())found=pages.emplace(key,build(plants,tile,boundary,x,z,middle)).first;
            for(unsigned g=0;g<found->second.size();g++)if(auto& page=found->second[g]) {
                const auto& s=page->sphere;
                float distance=std::hypot(eye[0]-x-s[0],eye[1]-s[1],eye[2]-z-s[2]);
                if(distance>=end)continue;
                if(g<charts.size()&&charts[g]==UINT32_MAX) {
                    const auto& part=plants.flora[g]->get().front();
                    charts[g]=uint32_t(frame.textures.size());
                    frame.textures.push_back(part.albedo);
                    frame.textures.push_back(part.surface);
                }
                auto& draw=frame.draws.emplace_back();
                draw.object=name+(middle?"/sward/":"/meadow/")+std::to_string(x)+"/"+std::to_string(z)+"/"+std::to_string(g);
                draw.geometry=uint32_t(frame.geometry.size());
                frame.geometry.push_back(page);
                draw.pose[12]=float(x);draw.pose[14]=float(z);
                draw.detail=NativeSurfaceDraw::Detail::Wood;
                const float fade=std::clamp((distance-start)/(end-start),0.f,1.f);
                if(g==4) {
                    draw.surface={1,.81f,fade,0};
                    draw.woodyProfile={-7,0,.87f,1.f};
                    continue;
                }
                draw.texture=charts[g];draw.surfaceTexture=charts[g]+1;
                draw.surface={1,.78f,fade,.38f};
                draw.woodyProfile={-5,0,g==2?.72f:.92f,g==2?.043f:g==3?.023f:.054f};
            }
        }
        std::erase_if(pages,[&](const auto& item){
            return std::abs(item.first.first+1-eye[0])>radius+1||std::abs(item.first.second+1-eye[2])>radius+1;
        });
    };
    band(cells,false,3.8f,6.4f,8);
    if(plants.flora[3])band(mid,true,5.f,14.f,16);
}
}
