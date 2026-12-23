#pragma once
#include "VoxelDisplayGlassMap.h"
#include "VoxelSurfaceAppearance.h"
#include "VoxelRenderMaterial.h"
#include <vsgraysim/earth/EmissionPack.h>

#include <algorithm>
#include <cstdlib>
#include <future>
#include <map>
#include <thread>
#include <limits>
#include <stdexcept>
namespace vsgraysim::earth::detail {
inline uint8_t atlasOpacity(float alpha,bool blend,float cutoff) {
    if(blend)return uint8_t(std::lround(std::clamp(alpha,0.f,1.f)*255.f));
    return cutoff>=0.f&&alpha<cutoff?0:255;
}
inline uint8_t atlasOcclusion(float texel,float strength) {
    return uint8_t(std::clamp(1.f-strength*(1.f-texel),0.f,1.f)*255+.5f);
}
inline uint8_t atlasFinish(bool blend,float transmission) {
    return transmission>0.f?uint8_t(1+std::lround(253.f*transmission)):blend?0:255;
}
inline bool highEmission(const glm::vec3& color) {
    return std::max({color.r,color.g,color.b})>1.f;
}
inline void bakeEmission(uint8_t* pixel,const glm::vec3& color,bool hdr) {
    if(hdr)writeEmissionRgb(pixel,{color.r,color.g,color.b});
    else {
        for(int c=0;c<3;++c)pixel[c]=unormByte(color[c]);
        pixel[3]=255;
    }
}
struct SourcePatch {uint32_t cell;size_t triangle;std::vector<glm::dvec3> points;};
inline std::vector<glm::dvec3> clipSourceTriangle(glm::dvec3 a,glm::dvec3 b,glm::dvec3 c,const glm::dvec3& low,double cell) {
    std::vector<glm::dvec3> polygon{a,b,c};
    for(int axis=0;axis<3;++axis)for(int side=0;side<2;++side){
        const double plane=low[axis]+side*cell;std::vector<glm::dvec3> out;
        if(polygon.empty())return {};
        auto previous=polygon.back();double pd=(previous[axis]-plane)*(side?-1:1);
        for(const auto& p:polygon){double d=(p[axis]-plane)*(side?-1:1);
            if((d>=0)!=(pd>=0)){auto q=previous+(p-previous)*(pd/(pd-d));q[axis]=plane;out.push_back(q);}
            if(d>=0)out.push_back(p);previous=p;pd=d;
        }
        polygon=std::move(out);
    }
    // Remove clipping duplicates and zero-area fans, without snapping vertices.
    std::vector<glm::dvec3> clean;for(const auto& p:polygon)if(clean.empty()||glm::length(p-clean.back())>cell*1e-11)clean.push_back(p);
    if(clean.size()>1&&glm::length(clean.front()-clean.back())<=cell*1e-11)clean.pop_back();
    if(clean.size()<3)return {};
    glm::dvec3 area{};for(size_t j=1;j+1<clean.size();++j)area+=glm::cross(clean[j]-clean[0],clean[j+1]-clean[0]);
    if(glm::length(area)<cell*cell*1e-15)return {};
    return clean;
}
template<class Collector>
std::shared_ptr<VoxelSurfaceAppearance> sourceAppearance(const Collector& source,std::vector<SourcePatch> patches,
 const glm::dvec3& origin,double cell,std::array<int,3> dimensions,const std::vector<bool>& occupied,unsigned workers,int maxTile,
 const VoxelDisplayGlassMap* displayGlass){
    if(patches.empty())throw std::runtime_error("source surface has no clipped triangles");
    std::stable_sort(patches.begin(),patches.end(),[](const auto& a,const auto& b){return a.cell<b.cell;});
    size_t vertices=0;for(const auto& p:patches)vertices+=p.points.size();
    if(vertices>3'900'000)throw std::runtime_error("clipped source surface requires "+std::to_string(vertices)+" vertices; exceeds 4M detail budget");
    auto out=std::make_shared<VoxelSurfaceAppearance>();out->origin=origin;out->cellSize=cell;out->dimensions=dimensions;out->originalOccupancy=occupied;
    // Uniform material patches can share a texel region while each keeps its
    // own geometry and cell owner. Textured and vertex-painted patches still
    // receive separate regions.
    struct AtlasSlot {unsigned index;bool write;bool uniform;};
    std::vector<AtlasSlot> slots;
    slots.reserve(patches.size());
    unsigned nextSlot=1;
    std::map<std::array<float,13>,unsigned> uniformSlots;
    for(const auto& patch:patches){
        const auto i=patch.triangle;
        const auto& a=source.attributes[i];
        const auto& b=source.attributes[i+1];
        const auto& c=source.attributes[i+2];
        const std::array<float,13> key{a.color.r,a.color.g,a.color.b,a.color.a,
            a.emissive.r,a.emissive.g,a.emissive.b,a.roughness,a.metallic,a.alphaCutoff,float(a.blend),a.transmission,a.specularStrength};
        const bool uniform=!a.image&&!a.normalImage&&!a.mrImage&&!a.occlusionImage&&!a.emissionImage&&!a.specularImage&&
            a.color==b.color&&a.color==c.color&&a.emissive==b.emissive&&a.emissive==c.emissive&&
            std::all_of(key.begin(),key.end(),[](float value){return std::isfinite(value);});
        if(!uniform){slots.push_back({nextSlot++,true,false});continue;}
        const auto [entry,added]=uniformSlots.try_emplace(key,nextSlot);
        slots.push_back({entry->second,added,true});
        if(added)++nextSlot;
    }
    const unsigned columns=unsigned(std::ceil(std::sqrt(double(nextSlot))));
    const unsigned rows=(nextSlot+columns-1)/columns;
    int tile=maxTile;
    while(tile>=4&&size_t(columns)*rows*tile*tile>16'777'216)--tile;
    if(tile<4)throw std::runtime_error("source surface exceeds 64 MiB atlas budget");
    out->width=columns*tile;out->height=rows*tile;out->atlasTileTexels=tile;
    const size_t bytes=size_t(out->width)*out->height*4;out->rgba.resize(bytes);out->mr_rgba.resize(bytes);
    const bool normal=std::any_of(source.attributes.begin(),source.attributes.end(),[](const auto& v){
        return v.normalImage||v.specularImage||v.specularStrength!=1.f;
    });
    const bool emission=std::any_of(source.attributes.begin(),source.attributes.end(),[](const auto& v){return glm::length(v.emissive)>0;});
    out->hdrEmission=emission&&std::any_of(source.attributes.begin(),source.attributes.end(),
        [](const auto& v){return highEmission(v.emissive);});
    if(normal)out->normal_rgba.resize(bytes);if(emission)out->emissive_rgba.resize(bytes);
    for(size_t i=0;i<bytes;i+=4){out->rgba[i]=74;out->rgba[i+1]=77;out->rgba[i+2]=80;out->rgba[i+3]=255;out->mr_rgba[i]=255;out->mr_rgba[i+1]=204;out->mr_rgba[i+2]=178;out->mr_rgba[i+3]=255;if(normal){out->normal_rgba[i]=128;out->normal_rgba[i+1]=128;out->normal_rgba[i+2]=255;out->normal_rgba[i+3]=255;}}
    out->patches.resize(patches.size());
    const bool referenceAtlas=std::getenv("VSGRAYSIM_REFERENCE_FACADE_ATLAS")!=nullptr;
    auto bake=[&](size_t begin,size_t end){for(size_t k=begin;k<end;++k){const auto& p=patches[k];auto& destination=out->patches[k];destination.cell=p.cell;const auto i=p.triangle;const auto a=source.triangles_[i],e0=source.triangles_[i+1]-a,e1=source.triangles_[i+2]-a;const auto geometric=glm::normalize(glm::cross(e0,e1));
        int axis=0;for(int d=1;d<3;++d)if(std::abs(geometric[d])>std::abs(geometric[axis]))axis=d;const int u=(axis+1)%3,v=(axis+2)%3;
        double loU=1e30,hiU=-1e30,loV=1e30,hiV=-1e30;for(const auto& q:p.points){loU=std::min(loU,q[u]);hiU=std::max(hiU,q[u]);loV=std::min(loV,q[v]);hiV=std::max(hiV,q[v]);}
        // On a broad plane, use one texel lattice per voxel footprint, even
        // when the original triangle clips off most of that footprint.
        // Adjacent charts then sample the same source UV at their shared edge.
        const glm::dvec3 extent(std::max({0.,e0.x,e1.x})-std::min({0.,e0.x,e1.x}),
                              std::max({0.,e0.y,e1.y})-std::min({0.,e0.y,e1.y}),
                              std::max({0.,e0.z,e1.z})-std::min({0.,e0.z,e1.z}));
        const auto& attr=source.attributes[i];
        const bool aligned=!referenceAtlas&&tile>=6&&attr.image&&!attr.blend&&attr.alphaCutoff<0.f&&
            extent[u]>=4*cell&&extent[v]>=4*cell&&
            std::abs(e0[u]*e1[v]-e0[v]*e1[u])>=8*cell*cell;
        if(aligned){
            const std::array<size_t,3> grid{p.cell%size_t(dimensions[0]),
                p.cell/size_t(dimensions[0])%size_t(dimensions[1]),
                p.cell/(size_t(dimensions[0])*dimensions[1])};
            loU=origin[u]+grid[u]*cell;hiU=loU+cell;
            loV=origin[v]+grid[v]*cell;hiV=loV+cell;
        }
        const double width=std::max(cell*1e-12,hiU-loU),height=std::max(cell*1e-12,hiV-loV);const double den=e0[u]*e1[v]-e0[v]*e1[u];
        auto weights=[&](double pu,double pv){const double du=pu-a[u],dv=pv-a[v];const double b=(du*e1[v]-dv*e1[u])/den,c=(e0[u]*dv-e0[v]*du)/den;return glm::dvec3(1-b-c,b,c);};
        auto nAt=[&](const glm::dvec3& w){auto n=glm::dvec3(source.attributes[i].normal)*w.x+glm::dvec3(source.attributes[i+1].normal)*w.y+glm::dvec3(source.attributes[i+2].normal)*w.z;return glm::length(n)>1e-9?glm::normalize(n):geometric;};
        const auto [slot,write,uniform]=slots[k];
        // Fine opaque charts are sampled at LOD 0 in the solid compiler.
        // Keep their endpoints just inside texel centres. A full gutter on
        // each side would leave only two samples on a four-texel chart.
        // Cutouts, transmission and continuous facade lattices keep gutters.
        const bool compact=tile<maxTile&&tile<=5&&!referenceAtlas&&!aligned&&!uniform&&attr.image&&!attr.blend&&
            attr.alphaCutoff<0.f&&attr.transmission<=0.f&&!displayGlass;
        const double border=compact?.501:1.5;
        const double tileU=slot%columns*tile+border,tileV=slot/columns*tile+border,span=tile-2.*border;
        for(const auto& q:p.points){
            const auto w=weights(q[u],q[v]);
            const glm::vec2 uv(float((tileU+(uniform?.5:(q[u]-loU)/width)*span)/out->width),
                               float((tileV+(uniform?.5:(q[v]-loV)/height)*span)/out->height));
            destination.vertices.push_back({q,glm::vec3(nAt(w)),uv});
        }
        if(!write)continue;
        for(int y=0;y<tile;++y)for(int x=0;x<tile;++x){
            const auto chartSample=[&](int t){
                const double coordinate=(t+.5-border)/span;
                return aligned?coordinate:std::clamp(coordinate,0.,1.);
            };
            const auto uvWeights=weights(loU+chartSample(x)*width,loV+chartSample(y)*height);
            auto vertexWeights=glm::dvec3(std::max(0.,uvWeights.x),std::max(0.,uvWeights.y),std::max(0.,uvWeights.z));
            vertexWeights/=vertexWeights.x+vertexWeights.y+vertexWeights.z;
            glm::vec2 uv{};glm::vec4 color{};glm::vec3 emit{};
            for(int j=0;j<3;++j){
                // Filtering near a triangle edge also reads texels outside its
                // footprint. Continue the source UVs into that space so the two
                // charts of a continuous wall do not pull different edge colors.
                uv+=source.attributes[i+j].uv*float(uvWeights[j]);
                color+=source.attributes[i+j].color*float(vertexWeights[j]);
                emit+=source.attributes[i+j].emissive*float(vertexWeights[j]);
            }
            const auto texel=sampleRenderTexture(attr.image.get(),uv,attr.baseEncoding);
            const auto mr=sampleRenderTexture(attr.mrImage.get(),uv,TextureEncoding::Data);
            const size_t d=4*(size_t(slot/columns*tile+y)*out->width+slot%columns*tile+x);
            for(int c=0;c<3;++c)out->rgba[d+c]=srgbByte(texel[c]*color[c]);
            out->rgba[d+3]=atlasOpacity(texel.a*color.a,attr.blend,attr.alphaCutoff);
            // The spare MR alpha tags blend tiles without changing the volume format.
            const float ao=attr.occlusionImage && attr.occlusionImage==attr.mrImage ?
                mr.r : sampleRenderTexture(attr.occlusionImage.get(),uv,TextureEncoding::Data).r;
            out->mr_rgba[d]=atlasOcclusion(ao,attr.occlusionStrength);
            out->mr_rgba[d+1]=unormByte(std::max(attr.roughness*mr.g,.04f));
            out->mr_rgba[d+2]=unormByte(attr.metallic*mr.b);
            out->mr_rgba[d+3]=atlasFinish(attr.blend,attr.transmission);
            if (displayGlass && displayGlass->covers(uv)) {
                out->mr_rgba[d+1]=unormByte(displayGlass->roughness);
                out->mr_rgba[d+2]=0;
                out->mr_rgba[d+3]=atlasFinish(true,displayGlass->transmission);
            }
            if(emission){
                const auto texture=sampleRenderTexture(attr.emissionImage.get(),uv,attr.emissionEncoding);
                bakeEmission(out->emissive_rgba.data()+d,
                    {emit.r*texture.r,emit.g*texture.g,emit.b*texture.b},out->hdrEmission);
            }
            if(normal){
                glm::dvec3 encoded(0,0,1);
                if(attr.normalImage){
                    const auto tex=sampleRenderTexture(attr.normalImage.get(),uv,TextureEncoding::Data);
                    const auto n=nAt(vertexWeights);
                    const auto du=source.attributes[i+1].uv-attr.uv,dv=source.attributes[i+2].uv-attr.uv;
                    const auto tangent=attr.tangent*float(vertexWeights.x)+
                        source.attributes[i+1].tangent*float(vertexWeights.y)+
                        source.attributes[i+2].tangent*float(vertexWeights.z);
                    const auto mapped=applySourceNormal(n,e0,e1,du,dv,tex,tangent,attr.normalScale);
                    glm::dvec3 atlasT{};
                    atlasT[u]=1;atlasT[axis]=-geometric[u]/geometric[axis];
                    atlasT-=n*glm::dot(atlasT,n);
                    if(glm::length(atlasT)>1e-10){
                        atlasT=glm::normalize(atlasT);
                        const auto atlasB=glm::normalize(glm::cross(n,atlasT));
                        encoded={glm::dot(mapped,atlasT),glm::dot(mapped,atlasB),glm::dot(mapped,n)};
                    }
                }
                for(int c=0;c<3;++c)out->normal_rgba[d+c]=unormByte(encoded[c]*.5+.5);
                out->normal_rgba[d+3]=unormByte(attr.specularStrength*
                    sampleRenderTexture(attr.specularImage.get(),uv,TextureEncoding::Data).a);
            }
        }
    }};
    const size_t jobs=std::min<size_t>(std::max(1u,workers),std::max<size_t>(1,patches.size()/128));std::vector<std::future<void>> futures;
    for(size_t j=1;j<jobs;++j)futures.push_back(std::async(std::launch::async,bake,patches.size()*j/jobs,patches.size()*(j+1)/jobs));bake(0,patches.size()/jobs);for(auto& f:futures)f.get();
    return out;
}
}
