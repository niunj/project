#include <vsgraysim/earth/VoxelSceneSensors.h>
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include "VoxelTerrain.h"
#include "VoxelSensorMaterials.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <stdexcept>
namespace vsgraysim::earth {
namespace {
constexpr size_t sensorImageBudget = 128ULL*1024*1024;
using TextureKey = std::pair<const void*, std::string>;

const std::array<double,256>& linearAlbedo() {
    static const auto linear=[] {
        std::array<double,256> result{};
        for(size_t i=0;i<result.size();++i) {
            const double c=i/255.;
            result[i]=c<=.04045?c/12.92:std::pow((c+.055)/1.055,2.4);
        }
        return result;
    }();
    return linear;
}

TextureKey textureKey(const VoxelSceneObject& object) {
    const auto* appearance = object.volume->appearance().get();
    const void* identity = !object.earth && appearance ? static_cast<const void*>(appearance) : &object.surface();
    return {identity, object.material.at("color_rgba").dump()};
}

struct PackedTexture {
    const EarthSurfaceSnapshot* surface;
    glm::vec4 tint;
    uint32_t page=0, x=0, y=0;
};

void packSensorTextures(std::map<TextureKey,PackedTexture>& textures, uint32_t width, uint32_t height,
                        rockyenv::sensor::SensorTextures& output,bool coastal) {
    // Large textured ships and aircraft share the same layer dimensions
    // with the chart. Search for a compact layout before committing pages.
    const auto budget=coastal?2*sensorImageBudget:sensorImageBudget;
    struct Shelf { uint32_t y, used, height; };
    struct Page { std::vector<Shelf> shelves; uint32_t used=0; };
    std::vector<PackedTexture*> sorted;
    for(auto& [key,region]:textures)sorted.push_back(&region);
    std::stable_sort(sorted.begin(),sorted.end(),[](const auto* a,const auto* b){
        const auto extent=[](const auto* texture){return std::make_pair(texture->surface->imagery_height,texture->surface->imagery_width);};
        return extent(a)>extent(b);
    });
    // One replicated texel protects each chart from its neighbour with the
    // existing single-mip linear sampler.
    auto layout = [&](uint32_t pageWidth, uint32_t pageHeight) -> size_t {
        const auto layerBytes = uint64_t(pageWidth)*pageHeight*4;
        std::vector<Page> pages;
        for(auto* region:sorted) {
            const uint32_t w=region->surface->imagery_width+2,h=region->surface->imagery_height+2;
            const auto fits=[&](const Shelf& shelf){return shelf.height>=h && shelf.used+w<=pageWidth;};
            const auto pageFor=[&](const Page& page){
                return page.used+h<=pageHeight || std::any_of(page.shelves.begin(),page.shelves.end(),fits);
            };
            const size_t index=std::distance(pages.begin(),std::find_if(pages.begin(),pages.end(),pageFor));
            if(index==pages.size()) {
                if((pages.size()+1)*layerBytes>budget) return 0;
                pages.emplace_back();
            }
            auto& page=pages[index];
            auto shelf=std::find_if(page.shelves.begin(),page.shelves.end(),fits);
            if(shelf==page.shelves.end()) {
                page.shelves.push_back({page.used,0,h});
                page.used+=h;
                shelf=std::prev(page.shelves.end());
            }
            region->page=uint32_t(index);
            region->x=shelf->used+1;
            region->y=shelf->y+1;
            shelf->used+=w;
        }
        return pages.size();
    };
    auto layers=layout(width,height);
    if(!layers || uint64_t(width)*height*4*layers>sensorImageBudget) {
        // A large body atlas plus several small part atlases can leave almost
        // empty equal-size layers. Try wider/taller pages within the same budget.
        uint32_t bestWidth=width,bestHeight=height;
        uint64_t bestBytes=budget+1;
        for(uint32_t scaleX:{4,5,6,7,8}) for(uint32_t scaleY:{4,5,6,7,8}) {
            const auto w=std::min(8192u,(width*scaleX+3)/4);
            const auto h=std::min(8192u,(height*scaleY+3)/4);
            const auto bytes=uint64_t(w)*h*4;
            if(w<width||h<height||bytes>=bestBytes)continue;
            const auto pages=layout(w,h);
            if(pages&&bytes*pages<bestBytes) {
                bestBytes=bytes*pages;
                bestWidth=w;
                bestHeight=h;
            }
        }
        width=bestWidth;
        height=bestHeight;
        layers=layout(width,height);
    }
    if(!layers)throw std::runtime_error("packed voxel scene exceeds "+std::to_string(budget>>20)+
        " MiB sensor imagery budget ("+std::to_string(width)+"x"+std::to_string(height)+", "+std::to_string(sorted.size())+" charts)");
    std::vector<std::shared_ptr<rockyenv::sensor::SensorTexture>> images;
    for(size_t i=0;i<layers;++i) {
        auto page=std::make_shared<rockyenv::sensor::SensorTexture>(width,height);
        images.push_back(page);
        output.layers.push_back(page);
        output.slotData.emplace_back(1,1,1,1);
    }
    const auto& linear=linearAlbedo();
    for(const auto& [key,region]:textures) {
        const auto& source=*region.surface;
        auto& image=*images[region.page];
        const int w=int(source.imagery_width),h=int(source.imagery_height);
        for(int y=-1;y<=h;++y)for(int x=-1;x<=w;++x) {
            const auto offset=4*(size_t(std::clamp(y,0,h-1))*w+std::clamp(x,0,w-1));
            glm::u8vec4 pixel(0,0,0,255);
            for(int c=0;c<3;++c)
                pixel[c]=uint8_t(std::clamp(std::lround(linear[source.imagery_rgba[offset+c]]*region.tint[c]*255),0L,255L));
            image(int(region.x)+x,int(region.y)+y)=pixel;
        }
    }
}

template<class T>
void gatherVertices(std::vector<T>& dest,const std::vector<T>& source,const std::vector<uint32_t>& order) {
    if(source.empty())return;
    dest.reserve(order.size());
    for(auto i:order)dest.push_back(source.at(i));
}

void appendTerrainBlocks(const VoxelEarthTriangleBlocks& blocks,const rockyenv::sensor::SceneInstance& object,
                         std::vector<rockyenv::sensor::SceneInstance>& instances) {
    const auto& source=*object.geometry;
    const auto& indices=source.indices;
    constexpr auto unseen=std::numeric_limits<uint32_t>::max();
    std::vector<uint32_t> remap(source.positions.size(),unseen),order;
    for(size_t part=0;part<blocks.size();++part) {
        if(blocks[part].empty())continue;
        size_t count=0;
        for(const auto& range:blocks[part])count+=range.count;
        auto draw=std::make_shared<rockyenv::sensor::SensorMesh>();
        draw->indices.resize(count*3);
        order.clear();
        size_t write=0;
        for(const auto& range:blocks[part])for(size_t i=size_t(range.first)*3;i<(size_t(range.first)+range.count)*3;++i) {
            const auto original=indices[i];
            if(remap[original]==unseen){remap[original]=uint32_t(order.size());order.push_back(original);}
            draw->indices[write++]=remap[original];
        }
        gatherVertices(draw->positions,source.positions,order);
        gatherVertices(draw->thermal,source.thermal,order);
        gatherVertices(draw->material,source.material,order);
        gatherVertices(draw->uv,source.uv,order);
        gatherVertices(draw->slot,source.slot,order);
        gatherVertices(draw->normals,source.normals,order);
        instances.push_back({object.id,draw,object.transform,object.visible,uint32_t(part+1),object.topology});
        for(auto original:order)remap[original]=unseen;
    }
}
}

VoxelSceneSensorData makeVoxelSceneSensorData(VoxelSceneSnapshotPtr snapshot,bool splitTerrain) {
    if(!snapshot)throw std::invalid_argument("missing voxel scene snapshot");
    VoxelSceneSensorData result;result.snapshot=std::move(snapshot);
    result.textures.slotData.emplace_back(1,1,1,0);
    struct Texture {const EarthSurfaceSnapshot* surface;glm::vec4 tint;};
    std::vector<Texture> textures;
    std::map<TextureKey,uint32_t> earthSlots;
    std::map<TextureKey,PackedTexture> packedTextures;
    uint32_t width=0,height=0,flatColors=0;
    for(const auto& [id,o]:result.snapshot->objects) {
        const auto& surface=o.surface();
        if(surface.imagery_rgba.empty()) {++flatColors;continue;}
        width=std::max(width,surface.imagery_width);height=std::max(height,surface.imagery_height);
        const auto& color=o.material.at("color_rgba");
        packedTextures.try_emplace(textureKey(o),PackedTexture{&surface,{color[0].get<float>(),color[1].get<float>(),color[2].get<float>(),0.f}});
    }
    const bool usePacking=size_t(width)*height*4*(packedTextures.size()+flatColors)>sensorImageBudget;
    if(usePacking)packSensorTextures(packedTextures,width+2,height+2,result.textures,bool(result.snapshot->ocean));
    for(const auto& [id,o]:result.snapshot->objects) {
        auto convert=[&](const nlohmann::json& m){
            rockyenv::sensor::RadarMaterial material;
            material.terrain=o.parentId.empty()&&(o.role=="terrain"||(o.role=="structure"&&o.body.motion=="static"));
            material.emissivity=m.at("emissivity").get<float>();
            material.rho_tv=m.at("rho_tv").get<float>();material.rho_swir=m.at("rho_swir").get<float>();
            material.eps_mwir=m.value("eps_mwir",material.emissivity);material.eps_lwir=m.value("eps_lwir",material.emissivity);
            if (const auto response = m.find("thermal_response"); response != m.end()) {
                auto field = [&](const char* key) { return response->at(key).get<float>(); };
                // Two exact binary fractions carry independent opt-ins in the
                // existing ABI. Integer modes >=2 remain reserved for terrain.
                const float thermalModel = o.earth ? (o.parentId.empty()?2.f:1.f) :
                    1.f + (response->value("smooth_source",false)?.25f:0.f) +
                    (response->value("infer_absorption",false)?.125f:0.f);
                material.thermal_surface = {thermalModel,field("solar_gain_k"),field("inertia_h"),field("wet_cooling_k")};
                material.thermal_source = {field("source_gain_k"),field("source_start_s"),
                                           field("source_run_s"),field("source_tau_s")};
            }
            if(o.earth){const auto& parameters=o.earth->materials();const auto& radar=parameters.at("radar_x_params");
                material.dielectric_real=radar.at("dielectric_real").get<float>();material.dielectric_imag=radar.at("dielectric_imag").get<float>();
                material.surface_rough=radar.at("surface_rough").get<float>();material.sigma0_db=parameters.at("sar_c_params").at("sigma0_db").get<float>();}
            if(m.contains("radar")){const auto& r=m.at("radar");material.dielectric_real=r.at("dielectric_real");material.dielectric_imag=r.at("dielectric_imag");material.dielectric_model=r.at("dielectric_model");material.surface_rough=r.at("surface_rough");
                const double scale=r.at("rcs_scale");material.sigma0_db=r.at("sigma0_db").get<float>()+(scale>0?float(10*std::log10(scale)):0.f);
                if(scale==0){material.dielectric_real=1;material.dielectric_imag=0;material.dielectric_model=0;}}
            return material;
        };
        const auto material=convert(o.material);
        const auto& color=o.material.at("color_rgba");
        uint32_t colorSlot=uint32_t(result.textures.slotData.size());
        const glm::vec4 tint(color[0].get<float>(),color[1].get<float>(),color[2].get<float>(),0.f);
        const auto& surface=o.surface();const bool textured=!surface.imagery_rgba.empty();
        if(textured && surface.imagery_uv.size()!=surface.vertices().size())
            throw std::invalid_argument("sensor texture UV count does not match the surface");
        const auto key=textureKey(o);auto previous=earthSlots.find(key);
        const PackedTexture* region=usePacking&&textured?&packedTextures.at(key):nullptr;
        if(region)colorSlot=region->page+1;
        else if(textured&&previous!=earthSlots.end())colorSlot=previous->second;
        else {
            result.textures.slotData.emplace_back(tint.r,tint.g,tint.b,textured?1.f:0.f);
            if(!usePacking)textures.push_back({textured?&surface:nullptr,tint});
            if(textured)earthSlots.emplace(key,colorSlot);
        }
        const auto materialId=uint32_t(result.materials.size());
        const std::vector<uint8_t>* roles=nullptr;
        uint32_t soilId=0;
        if(o.sensorMaterials) {
            const auto& palette=o.sensorMaterials->palette();
            // Keep subcell thermal mixing after a radar-only or TV-only paint.
            // Explicit thermal overrides and detached pieces retain cell values.
            const bool subcell=o.earth && o.parentId.empty() && textured && palette.size()>=5 &&
                o.provenance.value("thermal_classification","")=="rgb-inferred-v2";
            for(size_t i=0;i<palette.size();++i) {
                auto entry=convert(palette[i]);
                if(subcell) {
                    const auto sameHeat=[&](const auto& original) {
                        for(const char* key:{"temperature_k","emissivity","eps_mwir","eps_lwir","thermal_response"})
                            if(!palette[i].contains(key)||!original.contains(key)||palette[i].at(key)!=original.at(key))
                                return false;
                        return true;
                    };
                    if(i<5 || std::any_of(palette.begin(),palette.begin()+5,sameHeat))
                        entry.thermal_surface[0]=3.f+float(i);
                }
                result.materials.push_back(entry);
            }
            if(subcell && (roles=voxelEarthVertexRoles(surface))) {
                soilId=uint32_t(result.materials.size());
                result.materials.push_back(convert(palette.front()));
            }
        }
        else result.materials.push_back(material);
        if(surface.indices().empty())continue;
        auto draw=std::make_shared<rockyenv::sensor::SensorMesh>();
        auto& uv=draw->uv;
        // Preserve the authored surface normal for radiometry, including curved
        // vehicle skins. Geometric hit normals and occupied-volume collision stay unchanged.
        const bool smoothHeat = surface.surface_normals.size()==surface.vertices().size();
        auto& heatNormals=draw->normals;
        if(o.sensorMaterials){
            if(surface.triangleCells().size()*3!=surface.indices().size())throw std::invalid_argument("cell sensor materials require canonical triangle ownership");
            const auto dims=o.volume->dimensions();const auto origin=o.volume->gridOrigin();const auto cell=o.volume->resolution_m;
            // A model-local vertex field, rebuilt only with the sensor mesh.
            // Ignore empty neighbours, detached material and sources on another
            // duty cycle. Never interpolate arbitrary painted cell temperatures.
            const bool smoothLoad=!o.earth && std::any_of(result.materials.begin()+materialId,
                result.materials.end(),[](const auto& mat){return mat.thermal_surface[0]>=1.25f && mat.thermal_surface[0]<1.5f;});
            const auto vertexLoad=[&](glm::dvec3 point,uint16_t palette) {
                const auto& owner=result.materials[materialId+palette];
                if(owner.thermal_surface[0]<1.25f)return 0.f;
                const auto q=(point-origin)/cell-.5;
                const glm::ivec3 lo(glm::floor(q));
                const auto frac=glm::fract(q);
                double sum=0,weight=0;
                for(int corner=0;corner<8;++corner) {
                    const auto delta=glm::ivec3(corner&1,(corner>>1)&1,(corner>>2)&1);
                    const auto index=lo+delta;
                    if(index.x<0||index.y<0||index.z<0||index.x>=dims[0]||index.y>=dims[1]||index.z>=dims[2])continue;
                    if(!o.volume->cells()[(size_t(index.z)*dims[1]+index.y)*dims[0]+index.x])continue;
                    const auto near=o.sensorMaterials->index(origin+(glm::dvec3(index)+.5)*cell);
                    const auto& sample=result.materials[materialId+near];
                    if(sample.thermal_surface[0]<1.25f ||
                       !std::equal(owner.thermal_source.begin()+1,owner.thermal_source.end(),sample.thermal_source.begin()+1))
                        continue;
                    const auto w=glm::mix(1.-frac,frac,glm::dvec3(delta));
                    sum+=w.x*w.y*w.z*sample.thermal_source[0];weight+=w.x*w.y*w.z;
                }
                // Zero is reserved for receivers with no vertex heat stream.
                return 1.f+(weight>1.e-8?float(sum/weight):owner.thermal_source[0]);
            };
            auto& positions=draw->positions;auto& thermal=draw->thermal;auto& coords=uv;
            auto& materials=draw->material;auto& layers=draw->slot;
            std::map<uint64_t,uint32_t> remap;draw->indices.resize(surface.indices().size());size_t at=0;
            for(size_t triangle=0;triangle<surface.triangleCells().size();++triangle){const auto owner=surface.triangleCells()[triangle];
                const auto centre=origin+glm::dvec3(owner%dims[0]+.5,owner/dims[0]%dims[1]+.5,owner/(size_t(dims[0])*dims[1])+.5)*cell;
                const auto palette=o.sensorMaterials->index(centre);const auto& m=o.sensorMaterials->palette()[palette];
                for(size_t j=0;j<3;++j) {
                    const auto original=surface.indices()[triangle*3+j];
                    const uint64_t key=(uint64_t(original)<<16)+palette;
                    auto [where,added]=remap.emplace(key,uint32_t(positions.size()));
                    if(added) {
                        positions.emplace_back(surface.vertices().at(original));
                        thermal.emplace_back(m.at("temperature_k").get<float>(),m.at("emissivity").get<float>());
                        // Surface roles use separate vertices, including at shared edges.
                        const bool cut=roles && (*roles)[original]!=0 && palette<5;
                        materials.push_back(cut?soilId:materialId+palette);
                        coords.push_back(textured?surface.imagery_uv.at(original):glm::vec2{});
                        layers.push_back(colorSlot);
                        if(smoothHeat||smoothLoad) {
                            const glm::vec3 n=smoothHeat?glm::vec3(surface.surface_normals.at(original)):glm::vec3{};
                            heatNormals.emplace_back(n,smoothLoad?vertexLoad(surface.vertices().at(original),palette):0.f);
                        }
                    }
                    draw->indices[at++]=where->second;
                }
            }
        }else{
            const auto count=surface.vertices().size();
            draw->positions.assign(surface.vertices().begin(),surface.vertices().end());
            draw->indices.assign(surface.indices().begin(),surface.indices().end());
            draw->thermal.assign(count,{o.material.at("temperature_k").get<float>(),material.emissivity});
            draw->material.assign(count,materialId);
            uv.resize(count);
            if(textured)std::copy(surface.imagery_uv.begin(),surface.imagery_uv.end(),uv.begin());
            draw->slot.assign(count,colorSlot);
            if(smoothHeat)for(const auto& normal:surface.surface_normals)heatNormals.emplace_back(normal,0.f);
        }
        if(region) {
            const auto& page=*result.textures.layers.at(region->page);
            for(auto& coord:uv) {
                coord.x=(region->x+std::clamp(coord.x,0.f,1.f)*surface.imagery_width)/page.width;
                coord.y=(region->y+std::clamp(coord.y,0.f,1.f)*surface.imagery_height)/page.height;
            }
        }
        rockyenv::sensor::SceneInstance instance{id,draw,o.pose(result.snapshot->tick,result.snapshot->fixedStep),true};
        // Per-cell material palettes can split vertices, making their chart
        // part of the topology. Those draws retain the exact comparison path.
        if(!o.sensorMaterials)instance.topology=o.geometry?o.geometry:o.volume;
        const auto* blocks=splitTerrain&&o.body.motion=="static"?voxelEarthTriangleBlocks(surface):nullptr;
        if(blocks)appendTerrainBlocks(*blocks,instance,result.instances);
        else result.instances.push_back(std::move(instance));
    }
    // The sensor texture pool consumes linear UNORM albedo. Display consumes
    // the same source bytes through an sRGB image. Decode BEFORE filtering;
    // treating sRGB bytes as reflectance would brighten measurement results.
    if(width&&height&&!usePacking) {
        const auto& linear=linearAlbedo();
        for(const auto& texture:textures) {
            auto layer=std::make_shared<rockyenv::sensor::SensorTexture>(width,height);
            const auto* s=texture.surface;
            if(s&&s->imagery_width==width&&s->imagery_height==height) {
                // Matching charts sample their texel centers exactly. Reuse
                // the same sRGB-to-linear quantization without resampling.
                std::array<std::array<uint8_t,256>,3> lookup{};
                for(int c=0;c<3;++c)for(size_t i=0;i<linear.size();++i)
                    lookup[c][i]=uint8_t(std::clamp(std::lround(linear[i]*texture.tint[c]*255),0L,255L));
                for(size_t i=0;i<size_t(width)*height;++i) {
                    const auto* pixel=s->imagery_rgba.data()+4*i;
                    layer->pixels[i]=glm::u8vec4(lookup[0][pixel[0]],lookup[1][pixel[1]],lookup[2][pixel[2]],255);
                }
            } else if(s)for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x) {
                const double px=(x+.5)*s->imagery_width/width-.5,py=(y+.5)*s->imagery_height/height-.5;
                const int ix=int(std::floor(px)),iy=int(std::floor(py));const double u=px-ix,v=py-iy;glm::u8vec4 pixel(0,0,0,255);
                for(int c=0;c<3;++c) {
                    double value=0;
                    for(int j=0;j<2;++j)for(int i=0;i<2;++i) {
                        const auto a=std::clamp(ix+i,0,int(s->imagery_width)-1),b=std::clamp(iy+j,0,int(s->imagery_height)-1);
                        value+=linear[s->imagery_rgba[4*(size_t(b)*s->imagery_width+a)+c]]*(i?u:1-u)*(j?v:1-v);
                    }
                    pixel[c]=uint8_t(std::clamp(std::lround(value*texture.tint[c]*255),0L,255L));
                }
                (*layer)(x,y)=pixel;
            }
            result.textures.layers.push_back(layer);
        }
    }
    return result;
}
}
