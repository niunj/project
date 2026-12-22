#include <vsgraysim/engine/ComputedResources.h>
#include <vsgraysim/scene_runtime/NativeContentKey.h>
#include "GroundDetails.h"
#include "ProceduralLayer.h"
#include "FacadeRelief.h"
#include <bit>
#include <vsgraysim/terrain_runtime/SurveyRing.h>
#include <vsgraysim/vegetation_runtime/TreePart.h>
#include <vsgraysim/terrain_runtime/TerrainRuntime.h>
#include <vsgraysim/terrain/TerrainImageryStream.h>
#include <vsgraysim/render/NativeFoliage.h>
#include <vsgraysim/scene_runtime/ProjectedBounds.h>
#include <vsgraysim/scene_runtime/VegetationDraws.h>
#include <vsgraysim/render/VoxelTaskScheduler.h>

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_MAX_DIMENSIONS 4096
#include <stb_image.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <future>
#include <map>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace vsgraysim::terrain {
namespace {

using namespace render;
using Texture=std::shared_ptr<const NativeTexturePage>;
constexpr uint64_t maxSelectedBudget=192ULL<<20u;
constexpr uint64_t cacheBudget=320ULL<<20u;
constexpr uint64_t framePromotionBudget=16ULL<<20u;
constexpr size_t maximumJobs=2;
constexpr unsigned mediumTier=1,detailTier=2,highTier=3;

// Shared only by siblings forked from the same immutable manifest.
// Do not retain a decoded page after every camera has evicted it.
using DecodeJob=std::shared_future<Texture>;
struct DecodedPage {
    // Submission never waits for the decoder holding mutex. The last
    // interested camera releases the result when it consumes its future.
    std::mutex submission;
    std::weak_ptr<DecodeJob> job;
    std::mutex mutex;
    std::weak_ptr<const NativeTexturePage> texture;
};
struct ImageSource {
    std::filesystem::path path;
    uint32_t width=0,height=0;
    std::shared_ptr<DecodedPage> decoded=std::make_shared<DecodedPage>();
    uint64_t bytes() const {return uint64_t(width)*height*4u;}
};

ImageSource inspect(std::filesystem::path path,bool requireAlpha=false) {
    int width=0,height=0,channels=0;
    const auto filename=path.string();
    if(!stbi_info(filename.c_str(),&width,&height,&channels)||width<2||height<2||
       width>STBI_MAX_DIMENSIONS||height>STBI_MAX_DIMENSIONS||(channels!=3&&channels!=4)||
       stbi_is_16_bit(filename.c_str()))
        throw std::invalid_argument("terrain imagery needs a local 8-bit RGB or RGBA PNG/JPEG: "+filename);
    if(requireAlpha&&channels!=4)
        throw std::invalid_argument("biome coverage requires four independent channels: "+filename);
    return {std::move(path),uint32_t(width),uint32_t(height)};
}

Texture decode(const ImageSource& source,NativeTextureEncoding encoding=NativeTextureEncoding::Srgb,bool ortho=true) {
    int width=0,height=0,channels=0;
    std::lock_guard guard(source.decoded->mutex);
    if(auto resident=source.decoded->texture.lock();resident&&resident->encoding==encoding)return resident;
    const auto path=source.path.string();
    NativeTexturePage page;
    page.width=source.width;
    page.height=source.height;
    page.encoding=encoding;
    const bool sharpen=ortho&&encoding==NativeTextureEncoding::Srgb&&std::max(page.width,page.height)>=1024;
    const auto variant=std::to_string(page.width)+"x"+std::to_string(page.height)+
        (encoding==NativeTextureEncoding::Srgb?"/srgb":"/linear");
    auto build=[&]{
        std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> pixels(
            stbi_load(path.c_str(),&width,&height,&channels,STBI_rgb_alpha),stbi_image_free);
        if(!pixels||width!=int(source.width)||height!=int(source.height))
            throw std::runtime_error("terrain imagery cannot decode or changed extent: "+path);
        sdk::Resources::Bytes rgba(pixels.get(),pixels.get()+source.bytes());
        if(sharpen)resolveOrthoDetail(rgba,page.width,page.height);
        return rgba;
    };
    // Keep small pages on the existing lightweight path.
    if(source.bytes()<65536)page.rgba=build();
    else page.rgba=sdk::Resources::shared().reuse(
        {sharpen?"terrain.ortho":"texture.rgba8",sharpen?"stb+ortho":"stb",variant,1,
         {{ortho&&encoding==NativeTextureEncoding::Srgb?"imagery":"texture",source.path}},source.bytes()},build);
    auto result=publishNativeTexturePage(std::move(page));
    source.decoded->texture=result;
    return result;
}

// Small linear material mips cover a cold region until all rows arrive.
// Never use an albedo proxy for ORM or boundary data.
Texture materialCover(const Texture& page,CoverKind kind,const ImageSource& source) {
    if(!page||std::max(page->width,page->height)<=96)return page;
    const auto scale=(std::max(page->width,page->height)+95u)/96u;
    NativeTexturePage mip{(page->width+scale-1)/scale,(page->height+scale-1)/scale,{},page->encoding};
    // The clearance minimum, coverage mean and roughness RMS are not
    // interchangeable, even for byte-identical source images.
    static const compute::Registry recipes({
        {"terrain.materialCover",1,compute::Scope::Persistent,{}}
    });
    const auto identity=render::detail::textureKey(page);
    auto plan=recipes.plan({"terrain.materialCover"},[&](const auto&){
        return compute::Stamp{{identity.digest,identity.second,page->width,page->height,
            uint64_t(kind),scale,uint64_t(page->encoding)}};
    });
    const size_t bytes=size_t(mip.width)*mip.height*4;
    auto recipe=sdk::persistentComputation(plan.jobs.back(),"terrain.materialCover",{{"texture",source.path}},bytes);
    mip.rgba=sdk::Resources::shared().reuse(recipe,[&]{
        sdk::Resources::Bytes out(bytes);
        reduceMaterial(page->rgba,page->width,page->height,out,scale,kind);
        return out;
    });
    return publishNativeTexturePage(std::move(mip));
}

struct Part {
    size_t draw=0;
    NativeVec3 low{},high{};
    std::array<float,2> uvSpan{};
};

Part partFor(size_t draw,const NativeGeometryPage& page) {
    Part result;
    result.draw=draw;
    result.low=result.high=page.vertices.front().position;
    auto uvLow=page.vertices.front().uv,uvHigh=uvLow;
    for(const auto& vertex:page.vertices) {
        for(size_t axis=0;axis<3;++axis) {
            result.low[axis]=std::min(result.low[axis],vertex.position[axis]);
            result.high[axis]=std::max(result.high[axis],vertex.position[axis]);
        }
        for(size_t axis=0;axis<2;++axis) {
            if(vertex.uv[axis]<-.0001f||vertex.uv[axis]>1.0001f)
                throw std::invalid_argument("streamed terrain color requires normalized terrain UVs");
            uvLow[axis]=std::min(uvLow[axis],vertex.uv[axis]);
            uvHigh[axis]=std::max(uvHigh[axis],vertex.uv[axis]);
        }
    }
    for(size_t axis=0;axis<2;++axis)result.uvSpan[axis]=std::max(.001f,uvHigh[axis]-uvLow[axis]);
    return result;
}


}

// Display-only survey continuation. Immutable pages, including the replacement
// extent, are shared between cameras. Physics still sees the original survey.
struct SurveyBackdrop {
    NativeEarthSettings::ChartSurface boundary;
    std::array<Texture,4> colour;
    std::array<std::vector<std::shared_ptr<const NativeGeometryPage>>,4> pages;
    SurveyBackdrop(const nlohmann::json& spec,const std::filesystem::path& root,const NativeVoxelScene& seed) {
        using Surface=NativeEarthSettings::ChartSurface;
        const auto radii=spec.at("radii_m").get<std::vector<float>>();
        const auto cols=spec.at("columns").get<unsigned>();
        const auto rows=unsigned(radii.size());
        if(spec.at("format")!="survey-ring-v1"||cols<3||cols>2049||rows<2||rows>1025||
           spec.at("sides").size()!=4||uint64_t(cols)*rows>500000)
            throw std::invalid_argument("invalid survey backdrop");
        const auto r=radii.back();
        auto edges=std::make_shared<Surface::EdgeProfiles>();
        boundary=Surface{nativeEarthChart(seed.anchor),-r,r,-r,r,-20000.,std::min(1800.,r*.25),
                         spec.at("revision").get<uint64_t>(),edges};
        uint64_t bytes=0;
        std::array<std::vector<float>,4> heights;
        for(unsigned side=0;side<4;++side) {
            const auto& s=spec.at("sides").at(side);
            auto source=inspect(root/s.at("colour").get<std::string>());
            bytes+=source.bytes();
            if(bytes>(48ull<<20))throw std::invalid_argument("survey backdrop exceeds texture limit");
            colour[side]=decode(source,NativeTextureEncoding::Srgb,false);
            auto& samples=heights[side];
            samples.resize(cols*rows);
            std::ifstream input(root/s.at("heights").get<std::string>(),std::ios::binary);
            static_assert(sizeof(float)==4 && std::endian::native==std::endian::little);
            if(!input.read(reinterpret_cast<char*>(samples.data()),samples.size()*sizeof(float))||
               input.peek()!=std::char_traits<char>::eof())throw std::invalid_argument("invalid survey heights");
            if(side>=2)for(unsigned x=0;x<2;++x)for(unsigned j=0;j<rows;++j) {
                auto& at=samples[j*cols+x*(cols-1)];
                float shared=heights[x][j*cols+(side-2)*(cols-1)];
                if(std::abs(at-shared)>.01f)throw std::invalid_argument("disconnected survey corners");
                at=shared;
            }
            const auto grid=surveySide(side,cols,radii,samples);
            auto& edge=(*edges)[side];
            for(unsigned i=0;i<cols;++i) {
                const auto& v=grid[(rows-1)*cols+i];
                edge.push_back({v.position[1],v.normal});
            }
            constexpr unsigned step=64;
            for(unsigned y=0;y<rows-1;y+=step)for(unsigned x=0;x<cols-1;x+=step) {
                const auto w=std::min(step,cols-1-x),h=std::min(step,rows-1-y);
                auto page=std::make_shared<NativeGeometryPage>();
                page->vertices.reserve((w+1)*(h+1));
                page->indices.reserve(w*h*6);
                for(unsigned j=y;j<=y+h;++j)for(unsigned i=x;i<=x+w;++i) {
                    const auto& p=grid[j*cols+i];
                    const auto uv=[](unsigned k,unsigned n,unsigned pixels){
                        return (.5f+float(k)/(n-1)*(pixels-1))/pixels;
                    };
                    page->vertices.push_back({p.position,p.normal,{uv(i,cols,source.width),uv(j,rows,source.height)}});
                    if(i==x+w||j==y+h)continue;
                    const unsigned a=(j-y)*(w+1)+i-x,b=a+w+1;
                    if(side==1||side==2)page->indices.insert(page->indices.end(),{a,a+1,b,b,a+1,b+1});
                    else page->indices.insert(page->indices.end(),{a,b,a+1,b,b+1,a+1});
                }
                page->sphere=nativePageSphere(*page);
                pages[side].push_back(std::move(page));
            }
        }
    }
    void append(NativeVoxelScene& scene) const {
        for(unsigned side=0;side<4;++side) {
            NativeSurfaceDraw draw;
            draw.object="survey-context-"+std::to_string(side);
            draw.terrain=true;
            draw.groundMaterialDetail=8; // distant survey, anisotropic albedo, no material map
            draw.surface={1,.85f,0,0};
            draw.texture=uint32_t(scene.textures.size());
            scene.textures.push_back(colour[side]);
            for(const auto& page:pages[side]) {
                draw.geometry=uint32_t(scene.geometry.size());
                scene.geometry.push_back(page);
                scene.draws.push_back(draw);
            }
        }
    }
};

struct TerrainImageryStream::State {
    std::shared_ptr<const SurveyBackdrop> backdrop;
    std::shared_ptr<const ProceduralLayer> procedural;
    std::shared_ptr<const FacadeRelief> facades;
    struct Level {
        std::optional<ImageSource> source;
        Texture texture;
        std::shared_ptr<DecodeJob> pending;
        uint64_t prediction=0;
        Level()=default;
        Level(const Level& other):source(other.source),texture(other.texture){}
        Level(Level&&)=default;
        Level& operator=(Level&&)=default;
        uint64_t touched=0;
        bool failed=false;
    };
    struct Tile : NativePlantCover {
        MeadowCache meadow;
        std::string object;
        uint32_t proxy=UINT32_MAX;
        std::vector<Part> parts;
        std::array<Level,4> tiers;
        Texture ground;
        Texture groundBoundary,groundCover,boundaryCover;
        uint32_t groundMaterialDetail=0;
        unsigned previous=0,presented=0,demotionFrames=0;
        uint64_t lastVisible=0;
    };
    std::vector<Tile> tiles;
    std::array<double,4> anchor;
    size_t seedTextures=0;
    Texture turfDetail,surfaceDetail;
    std::array<float,4> standChart{};
    GroundDetails details;
    std::map<size_t,StoneCache> stones;
    uint64_t serial=0,bytes=0,budget=maxSelectedBudget;
    NativeVec3 lastEye{};
    NativeMatrix lastClip{};
};

TerrainImageryStream::TerrainImageryStream(const NativeVoxelScene& seed,const std::filesystem::path& manifest)
    :state_(std::make_unique<State>()) {
    std::ifstream input(manifest);
    const auto document=nlohmann::json::parse(input);
    if(document.at("format")!="vsgraysim-terrain-imagery-v1"||document.at("anchor").get<decltype(seed.anchor)>()!=seed.anchor)
        throw std::invalid_argument("terrain imagery manifest and scene must share a geodetic chart");
    state_->anchor=seed.anchor;
    if(document.contains("facade_relief")&&!std::getenv("VSGRAYSIM_DISABLE_FACADE_RELIEF"))
        state_->facades=std::make_shared<FacadeRelief>(manifest.parent_path()/document.at("facade_relief").get<std::string>(),seed,
            [](const auto& path,NativeTextureEncoding encoding){
                const auto image=inspect(path);
                if(image.width>2048||image.height>2048)throw std::invalid_argument("oversize facade atlas");
                return decode(image,encoding,false);
            });
    if(document.contains("procedural_world")) {
        state_->procedural=std::make_shared<ProceduralLayer>(
            manifest.parent_path()/document.at("procedural_world").get<std::string>(),seed.anchor,
            [](const auto& path){
                auto image=inspect(path);
                if(image.width>1024||image.height>1024)throw std::invalid_argument("oversize procedural texture");
                return decode(image,NativeTextureEncoding::Srgb,false);
            });
    }
    if(document.contains("survey_ring"))
        state_->backdrop=std::make_shared<SurveyBackdrop>(document.at("survey_ring"),manifest.parent_path(),seed);
    if(auto catalog=document.find("tree_observations_path");catalog!=document.end())
        state_->details.readTrees(manifest.parent_path()/catalog->get<std::string>(),seed.anchor);
    if(auto extra=document.find("display_crowns_path");extra!=document.end())
        state_->details.readTrees(manifest.parent_path()/extra->get<std::string>(),seed.anchor);
    state_->details.resolveStands();
    if(auto library=document.find("woodland_path");library!=document.end()) {
        const auto path=manifest.parent_path()/library->get<std::string>();
        auto wood=nlohmann::json::parse(std::ifstream(path));
        auto chart=[&](const char* key,NativeTextureEncoding encoding){
            const auto image=inspect(path.parent_path()/wood.at(key).get<std::string>());
            if(image.width!=1632||image.height!=1088)throw std::invalid_argument("invalid woodland chart");
            return decode(image,encoding,false);
        };
        state_->details.color=chart("color",NativeTextureEncoding::Srgb);
        state_->details.material=chart("material",NativeTextureEncoding::Linear);
        // A tree is loaded only when a near view first needs its whole set of
        // parts. Forked views share one immutable source and publish atomically.
        const auto bind=[root=path.parent_path()](auto& slot,const nlohmann::json& parts) {
            if(slot)throw std::invalid_argument("duplicate flora profile");
            slot=std::make_shared<TreeModel>();
            slot->load=[root,parts] {
                if(!parts.is_array()||parts.empty()||parts.size()>16)throw std::invalid_argument("invalid tree model");
                std::vector<TreeModel::Part> result;
                std::map<std::string,std::array<Texture,2>> charts;
                for(const auto& part:parts) {
                    std::ifstream file(root/part.at("geometry").get<std::string>(),std::ios::binary);
                    auto mesh=vegetation::readTreePart(file);
                    auto page=std::make_shared<NativeGeometryPage>();
                    page->indices=std::move(mesh.indices);
                    page->vertices.reserve(mesh.vertices.size());
                    for(const auto& v:mesh.vertices)
                        page->vertices.push_back({{v[0]/30000.f,v[1]/30000.f,v[2]/30000.f},
                            {v[3]/30000.f,v[4]/30000.f,v[5]/30000.f},{v[6]/4096.f,v[7]/4096.f}});
                    page->sphere=nativePageSphere(*page);
                    page->sphere[3]+=.16f;
                    const auto key=part.at("map").get<std::string>();
                    auto& images=charts[key];
                    if(!images[0]){
                        images[0]=decode(inspect(root/(key+"-color.png")),NativeTextureEncoding::Srgb,false);
                        images[1]=decode(inspect(root/(key+"-surface.png")),NativeTextureEncoding::Linear,false);
                        if(images[0]->width!=images[1]->width||images[0]->height!=images[1]->height)
                            throw std::invalid_argument("mismatched bark or leaf chart");
                    }
                    result.push_back({page,images[0],images[1],part.at("foliage").get<bool>(),part.value("secondary",false)});
                }
                return result;
            };
        };
        if(wood.contains("nearTrees"))for(const auto& model:wood.at("nearTrees")) {
            auto i=size_t(vegetation::speciesByName(model.at("profile").get<std::string>()));
            bind(state_->details.trees.at(i),model.at("parts"));
            if(model.contains("slices"))bind(state_->details.slices.at(i),model.at("slices"));
        }
        if(wood.contains("understory"))for(const auto& group:wood.at("understory")){
            std::string type=group.at("profile");
            if(type!="meadow"&&type!="pasture"&&type!="fern"&&type!="sward")throw std::invalid_argument("unknown understory type");
            bind(state_->details.flora[type=="meadow"?0:type=="pasture"?1:type=="fern"?2:3],group.at("parts"));
        }
    }
    state_->seedTextures=seed.textures.size();
    std::map<std::string,std::vector<size_t>> objects;
    for(size_t i=0;i<seed.draws.size();++i)if(seed.draws[i].terrain)objects[seed.draws[i].object].push_back(i);
    const auto& assets=document.at("assets");
    if(!assets.is_array()||assets.empty())throw std::invalid_argument("no terrain imagery entries");
    std::map<std::string,State::Tile> tiles;
    uint64_t groundBytes=0, correctedProxyBytes=0, vegetationBytes=0, boundaryBytes=0;
    for(const auto& asset:assets) {
        const auto name=asset.at("id").get<std::string>();
        const auto found=objects.find(name);
        if(found==objects.end()) {
            if(asset.value("allow_empty",false))continue;
            throw std::invalid_argument("no terrain cap draws for imagery object "+name);
        }
        auto [entry,added]=tiles.try_emplace(name);
        if(!added)throw std::invalid_argument("duplicate terrain imagery object "+name);
        auto& tile=entry->second;
        tile.object=name;
        tile.proxy=seed.draws[found->second.front()].texture;
        if(tile.proxy>=seed.textures.size())throw std::invalid_argument("terrain imagery requires a visible baseline page: "+name);
        for(auto index:found->second) {
            const auto& draw=seed.draws[index];
            if(draw.transparent||draw.texture!=tile.proxy)
                throw std::invalid_argument("terrain imagery requires one opaque baseline tile: "+name);
            const auto& page=*seed.geometry.at(draw.geometry);
            if(!page.vertices.empty())tile.parts.push_back(partFor(index,page));
        }
        tile.tiers[highTier].source=inspect(manifest.parent_path()/asset.at("path").get<std::string>());
        if(asset.contains("medium_path"))
            tile.tiers[mediumTier].source=inspect(manifest.parent_path()/asset.at("medium_path").get<std::string>());
        if(asset.contains("detail_path")) {
            auto detail=inspect(manifest.parent_path()/asset.at("detail_path").get<std::string>());
            const auto& high=*tile.tiers[highTier].source;
            const auto& medium=tile.tiers[mediumTier].source;
            if(detail.width>=high.width||detail.height>=high.height||
               (medium&&(detail.width<=medium->width||detail.height<=medium->height)))
                throw std::invalid_argument("intermediate terrain imagery dimensions must be between medium and full pages");
            tile.tiers[detailTier].source=std::move(detail);
        }
        const bool biome=asset.contains("biome_weights_path");
        if(biome&&(asset.contains("ground_orm_path")||asset.contains("ground_boundary_path")||
                   asset.contains("ground_material_profile")))
            throw std::invalid_argument("biome weights and legacy ground profiles share the same texture slot");
        if(biome||asset.contains("ground_orm_path")) {
            const auto source=inspect(manifest.parent_path()/asset.at(biome?"biome_weights_path":"ground_orm_path").get<std::string>(),biome);
            constexpr uint64_t groundBudget=48ULL<<20u;
            if(source.bytes()>groundBudget-groundBytes)
                throw std::invalid_argument("terrain ground material exceeds its 48 MiB residency budget");
            tile.ground=decode(source,NativeTextureEncoding::Linear);
            tile.groundCover=materialCover(tile.ground,biome?CoverKind::LinearCoverage:CoverKind::Surface,source);
            const auto profile=asset.value("ground_material_profile",0);
            // Profile 6 is a linear RGBA coverage map (sand, snow, outcrop, foliage).
            // It does not change voxel occupancy or physical material assignments.
            tile.groundMaterialDetail=biome?6u:(profile>=1&&profile<=4?uint32_t(profile):0u);
            groundBytes+=source.bytes();
        }
        if(asset.contains("ground_boundary_path")) {
            const auto source=inspect(manifest.parent_path()/asset.at("ground_boundary_path").get<std::string>());
            constexpr uint64_t boundaryBudget=40ULL<<20u;
            if(tile.groundMaterialDetail<3||source.width<4||source.height<4||
               source.bytes()>boundaryBudget-boundaryBytes)
                throw std::invalid_argument("invalid terrain boundary page or 40 MiB boundary budget exceeded");
            tile.groundBoundary=decode(source,NativeTextureEncoding::Linear);
            tile.boundaryCover=materialCover(tile.groundBoundary,CoverKind::Clearance,source);
            boundaryBytes+=source.bytes();
        }
        tile.tiers[0].texture=seed.textures[tile.proxy];
        if(asset.contains("low_path")) {
            const auto source=inspect(manifest.parent_path()/asset.at("low_path").get<std::string>());
            constexpr uint64_t proxyBudget=16ULL<<20u;
            if(source.width>256||source.height>256||source.bytes()>proxyBudget-correctedProxyBytes)
                throw std::invalid_argument("corrected terrain preview exceeds its 256px / 16 MiB budget");
            tile.tiers[0].texture=decode(source);
            correctedProxyBytes+=source.bytes();
        }
        if(const auto cover=asset.find("vegetation");cover!=asset.end()) {
            const auto source=inspect(manifest.parent_path()/cover->at("path").get<std::string>());
            constexpr uint64_t budget=40ULL<<20u;
            if(source.bytes()>budget-vegetationBytes)
                throw std::invalid_argument("terrain vegetation exceeds its 40 MiB atlas budget");
            if(tile.groundBoundary&&(source.width!=tile.groundBoundary->width||
               source.height!=tile.groundBoundary->height))
                throw std::invalid_argument("terrain boundary and vegetation atlas must share their sampling grid");
            tile.vegetationBounds=cover->at("bounds_xz_m").get<decltype(tile.vegetationBounds)>();
            tile.vegetationHeight=cover->at("height_range_m").get<decltype(tile.vegetationHeight)>();
            const auto& b=tile.vegetationBounds;
            const auto& h=tile.vegetationHeight;
            if(!(b[0]<b[2]&&b[1]<b[3]&&h[1]>h[0]&&std::isfinite(h[1]-h[0])))
                throw std::invalid_argument("invalid terrain vegetation atlas bounds");
            tile.vegetationPatches=cover->at("patches").get<decltype(tile.vegetationPatches)>();
            if(tile.vegetationPatches.size()>16384)
                throw std::invalid_argument("too many patches for one terrain vegetation atlas");
            for(const auto& p:tile.vegetationPatches) {
                if(!(p[2]>0&&p[3]>0&&p[0]>=b[0]&&p[1]>=b[1]&&p[0]+p[2]<=b[2]+.001f&&
                     p[1]+p[3]<=b[3]+.001f&&p[4]>=h[0]&&p[5]<=h[1]&&p[4]<p[5]))
                    throw std::invalid_argument("terrain vegetation patch is outside its chart");
            }
            tile.vegetation=decode(source,NativeTextureEncoding::Linear);
            const auto count=state_->details.plants.size();
            state_->details.prepareShrubs(tile,tile.groundBoundary.get(),tile.object);
            tile.structuredShrubs=state_->details.plants.size()>count;
            const auto& image=*tile.vegetation;
            if(!tile.vegetationPatches.empty()) {
                // Classify after crown clipping. Equal source files with
                // different neighbouring trees can yield different masks.
                auto id=render::detail::textureKey(tile.vegetation);
                id.add(std::as_bytes(std::span(b)));
                id.add(std::as_bytes(std::span(tile.vegetationPatches)));
                static const compute::Registry recipes({
                    {"terrain.coverClasses",1,compute::Scope::Persistent,{}}
                });
                const auto patches=tile.vegetationPatches.size();
                auto plan=recipes.plan({"terrain.coverClasses"},[&](const auto&){
                    return compute::Stamp{{id.digest,id.second,patches}};
                });
                auto recipe=sdk::persistentComputation(plan.jobs.back(),"terrain.coverClasses",
                    {{"texture",source.path}},patches);
                auto classes=sdk::Resources::shared().reuse(recipe,[&]{
                    sdk::Resources::Bytes result;
                    result.reserve(patches);
                    for(const auto& p:tile.vegetationPatches) {
                        const auto column=[&](float x){return std::clamp(int((x-b[0])/(b[2]-b[0])*image.width),0,int(image.width)-1);};
                        const auto row=[&](float z){return std::clamp(int((z-b[1])/(b[3]-b[1])*image.height),0,int(image.height)-1);};
                        bool shrub=false,turf=false;
                        for(int z=row(p[1]);!(shrub&&turf)&&z<=row(p[1]+p[3]);++z)
                            for(int x=column(p[0]);x<=column(p[0]+p[2]);++x) {
                                const auto texel=(size_t(z)*image.width+size_t(x))*4;
                                shrub|=image.rgba[texel+3]>=45u;
                                turf|=image.rgba[texel+2]>=112u&&image.rgba[texel+3]<38u;
                            }
                        result.push_back(uint8_t(shrub)|(uint8_t(turf)<<1));
                    }
                    return result;
                });
                for(auto label:classes) {
                    tile.shrubPatches.push_back(label&1);
                    tile.turfPatches.push_back(label&2);
                }
            }
            vegetationBytes+=source.bytes();
        }
    }
    state_->details.resolveOptics();
    for(auto& [name,tile]:tiles)state_->tiles.push_back(std::move(tile));
    if(state_->tiles.empty())throw std::invalid_argument("terrain imagery has no drawable tiles");
    if(const auto detail=document.find("surface_detail_path");detail!=document.end()) {
        const auto source=inspect(manifest.parent_path()/detail->get<std::string>());
        if(source.width!=2176||source.height!=2176)
            throw std::invalid_argument("surface detail requires four 1024px charts with 32px gutters");
        state_->surfaceDetail=decode(source,NativeTextureEncoding::Linear);
        // One linear binding for the two chart banks. A v1 survey can opt
        // in via its sibling atlas, without re-authoring its voxel pages.
        const auto natural=document.find("natural_detail_path");
        const auto path=natural==document.end()?source.path.parent_path()/"natural-v1.png":
            manifest.parent_path()/natural->get<std::string>();
        if(natural!=document.end()||(source.path.filename()=="surface-v1.png"&&std::filesystem::is_regular_file(path))) {
            const auto extra=inspect(path);
            if(extra.width!=source.width||extra.height!=source.height)
                throw std::invalid_argument("natural detail must match survey chart layout");
            auto bank=decode(extra,NativeTextureEncoding::Linear);
            NativeTexturePage page;
            page.width=source.width;
            page.height=source.height+extra.height;
            page.encoding=NativeTextureEncoding::Linear;
            page.rgba.reserve(source.bytes()+extra.bytes());
            for(const auto& part:{state_->surfaceDetail,bank})
                page.rgba.insert(page.rgba.end(),part->rgba.begin(),part->rgba.end());
            state_->standChart=state_->details.appendStandChart(page);
            state_->surfaceDetail=publishNativeTexturePage(std::move(page));
        }
    }
    if(vegetationBytes) {
        if(const auto detail=document.find("turf_microstructure_path");detail!=document.end()) {
            const auto source=inspect(manifest.parent_path()/detail->get<std::string>());
            if(source.width>1024||source.height>1024)
                throw std::invalid_argument("terrain turf microstructure must fit a 1024-pixel page");
            state_->turfDetail=decode(source,NativeTextureEncoding::Linear);
        } else state_->turfDetail=nativeTurfTexture();
    }
}

TerrainImageryStream::~TerrainImageryStream()=default;
void TerrainImageryStream::waitForDecodes() const {
    for(auto& tile:state_->tiles)for(auto& level:tile.tiers)
        if(level.pending)level.pending->wait();
}
void TerrainImageryStream::configureBackdrop(NativeEarthSettings& settings) const {
    if(state_->backdrop)settings.localTerrain.assign(1,state_->backdrop->boundary);
}

std::unique_ptr<TerrainImageryStream> TerrainImageryStream::createView() const {
    if(state_->serial)throw std::logic_error("camera history cannot be used as an imagery baseline");
    std::unique_ptr<TerrainImageryStream> view(new TerrainImageryStream);
    view->state_=std::make_unique<State>(*state_);
    return view;
}

TerrainImageryStream::Stats TerrainImageryStream::apply(NativeVoxelScene& frame,const NativeVoxelView& view,
                                                        uint32_t width,uint32_t height,bool nonblocking,uint64_t budgetBytes) {
    const auto begin=std::chrono::steady_clock::now();
    auto& state=*state_;
    if(!width||!height||frame.anchor!=state.anchor||frame.textures.size()<state.seedTextures||
       frame.textures.size()+2*state.tiles.size()>=UINT32_MAX)
        throw std::invalid_argument("terrain imagery frame is incompatible with its baseline");
    // Check the entire binding before mutating a single texture index,
    // advancing the promotion history or starting background work.
    for(const auto& tile:state.tiles)for(const auto& part:tile.parts) {
        if(part.draw>=frame.draws.size())throw std::invalid_argument("missing terrain cap");
        const auto& draw=frame.draws[part.draw];
        if(!draw.terrain||draw.transparent||draw.object!=tile.object||draw.texture!=tile.proxy)
            throw std::invalid_argument("terrain imagery requires a fresh matching publication");
    }
    const auto& eye=view.eye;
    const float travel=std::hypot(eye[0]-state.lastEye[0],eye[1]-state.lastEye[1],eye[2]-state.lastEye[2]);
    float turn=0.f;
    for(auto i:{3,7,11})turn+=std::abs(view.viewProjection[i]-state.lastClip[i]);
    const bool cut=state.serial&&(travel>40.f||turn>.28f);
    // Project a short segment of the current trajectory. Rotate about
    // the eye, not the world origin. This prediction is only a priority
    // hint for idle work, never part of visible LOD selection.
    const bool predict=nonblocking&&state.serial&&!cut&&(travel>.01f||turn>.001f);
    auto forecast=view.viewProjection;
    if(predict){
        const float steps=std::min({8.f,64.f/std::max(.01f,travel),.35f/std::max(.001f,turn)});
        for(int row=0;row<4;++row)for(int axis=0;axis<3;++axis){
            const auto index=axis*4+row;
            const float delta=steps*(forecast[index]-state.lastClip[index]);
            forecast[index]+=delta;
            forecast[12+row]-=delta*eye[axis]+forecast[index]*steps*(eye[axis]-state.lastEye[axis]);
        }
    }
    state.lastEye=eye;
    state.lastClip=view.viewProjection;
    ++state.serial;
    Stats stats;
    // Shed demand immediately under pressure, grow by at most one normal
    // promotion per frame. This allowance covers promoted base colour only.
    const uint64_t selectedBudget=std::min({maxSelectedBudget,budgetBytes,state.budget+framePromotionBudget});
    stats.budgetBytes=state.budget=selectedBudget;
    const auto promotionLimit=std::min(framePromotionBudget,selectedBudget/8);
    size_t jobs=0;
    const auto admit=[&](State::Level& tier,Texture texture) {
        const auto bytes=texture->rgba.size();
        tier.texture=std::move(texture);
        stats.decodedBytes+=bytes;
        state.bytes+=bytes;
    };
    for(auto& tile:state.tiles)for(auto& tier:tile.tiers)if(tier.pending) {
        if(tier.pending->wait_for(std::chrono::seconds(0))!=std::future_status::ready) {++jobs;continue;}
        auto job=std::move(tier.pending);
        try {admit(tier,job->get());}
        catch(const std::exception&) {tier.failed=true;}
    }
    const auto enqueueDecode=[&](State::Level& level) {
        if(jobs>=maximumJobs||level.failed||level.texture||!level.source||level.pending)return;
        auto& shared=*level.source->decoded;
        std::lock_guard guard(shared.submission);
        if(auto job=shared.job.lock()){
            level.pending=std::move(job);
            ++stats.mergedDecodes;
            ++jobs;
            return;
        }
        static VoxelTaskScheduler decoders(maximumJobs);
        auto work=decoders.trySubmit(VoxelTaskScheduler::Kind::Terrain,
            [source=*level.source]{return decode(source,NativeTextureEncoding::Srgb);});
        if(work.valid()){
            level.pending=std::make_shared<DecodeJob>(work.share());
            shared.job=level.pending;
            ++jobs;
        }
    };
    struct Request {size_t index;float priority;unsigned tier,allowed=0;};
    std::vector<Request> requests;
    std::vector<uint32_t> boundaries(state.tiles.size(),UINT32_MAX),surfaces(state.tiles.size(),UINT32_MAX);
    uint32_t detailAtlas=UINT32_MAX;
    const auto offset=uint32_t(frame.textures.size());
    for(const auto& tile:state.tiles) {
        frame.textures.push_back(tile.tiers[0].texture);
    }
    for(size_t i=0;i<state.tiles.size();++i) {
        auto& tile=state.tiles[i];
        // A new view must select the same priority set regardless of the
        // last camera's hysteresis or which PNGs happened to finish first.
        if(cut){
            tile.previous=tile.demotionFrames=0;
            tile.tiers[mediumTier].prediction=0;
        }
        ProjectedCoverage coverage;
        for(const auto& part:tile.parts) {
            auto& draw=frame.draws.at(part.draw);
            draw.texture=offset+uint32_t(i);
            const auto projected=projectedCoverage(part.low,part.high,std::max(part.uvSpan[0],part.uvSpan[1]),multiplyNativeMatrices(view.viewProjection,draw.pose),width,height);
            coverage.pixels=std::max(coverage.pixels,projected.pixels);
            coverage.priority+=projected.priority;
        }
        if(coverage.priority<=0.f) {
            // Never bind an off-screen page, but remember the last published
            // tier across a short excursion. It is still subject to both the
            // current budget and an actual cache hit on return.
            if(!selectedBudget||state.serial-tile.lastVisible>96)
                tile.presented=tile.previous=0;
            tile.demotionFrames=0;
            continue;
        }
        tile.lastVisible=state.serial;
        if(tile.groundBoundary) {
            boundaries[i]=uint32_t(frame.textures.size());
            frame.textures.push_back(tile.groundBoundary);
        }
        if(tile.ground) {
            const auto surface=uint32_t(frame.textures.size());
            frame.textures.push_back(tile.ground);
            surfaces[i]=surface;
            for(const auto& part:tile.parts) {
                auto& draw=frame.draws.at(part.draw);
                draw.surfaceTexture=surface;
                draw.surface[0]=draw.surface[1]=1.f;
                draw.surface[2]=tile.groundMaterialDetail?0.f:1.f;
                draw.groundMaterialDetail=tile.groundMaterialDetail;
                // Profiles 5, 7 and 9 reuse the otherwise empty fourth slot for shared
                // detail. Do not displace an authored light map or change the
                // fixed descriptor layout of non-terrain draws.
                if(state.surfaceDetail&&(tile.groundMaterialDetail==4||tile.groundMaterialDetail==6)&&draw.emissiveTexture==UINT32_MAX&&
                   selectedBudget>=(64ull<<20)&&coverage.pixels>=256.f) {
                    if(detailAtlas==UINT32_MAX) {
                        detailAtlas=uint32_t(frame.textures.size());
                        frame.textures.push_back(state.surfaceDetail);
                    }
                    draw.emissiveTexture=detailAtlas;
                    // Ground and wood use mutually exclusive material lanes.
                    if(tile.groundMaterialDetail==4)draw.woodyProfile=state.standChart;
                    draw.groundMaterialDetail=state.procedural&&tile.groundMaterialDetail==6?9u:tile.groundMaterialDetail+1;
                }
                if(boundaries[i]!=UINT32_MAX) {
                    draw.normalTexture=boundaries[i];
                    draw.groundBoundary=true;
                }
            }
        }
        const auto& low=*tile.tiers[0].texture;
        const auto& high=*tile.tiers[highTier].source;
        const auto& mid=tile.tiers[mediumTier].source;
        const auto& detail=tile.tiers[detailTier].source;
        const float transition=mid?float(std::max(mid->width,mid->height)):
            std::max(float(std::max(low.width,low.height))*1.65f,float(std::max(high.width,high.height))*.26f);
        unsigned requested=0;
        const float fullTransition=detail?float(std::max(detail->width,detail->height)):transition;
        if(coverage.pixels>fullTransition*(tile.previous==highTier?.78f:1.f))requested=highTier;
        else if(detail&&coverage.pixels>transition*(tile.previous>=detailTier?.8f:1.f))requested=detailTier;
        else if(mid&&coverage.pixels>float(std::max(low.width,low.height))*(tile.previous>=mediumTier?.8f:1.f))
            requested=mediumTier;
        // Keep a sharp page through short oscillations at an LOD boundary.
        // Cuts and budget reductions still take effect on this frame.
        if(nonblocking&&requested<tile.previous&&tile.demotionFrames<3&&
           coverage.pixels>.62f*(tile.previous==highTier?fullTransition:
               tile.previous==detailTier?transition:float(std::max(low.width,low.height)))) {
            ++tile.demotionFrames;
            requested=tile.previous;
        } else tile.demotionFrames=0;
        // Residency ranking must not depend on which decoder won the race.
        const bool wasRequested=tile.previous!=0;
        tile.previous=requested;
        // Prefer an already displayed tier when two nearby tiles exchange a
        // few pixels of coverage. A material promotion still wins as soon as
        // its visible coverage is meaningfully larger.
        const float priority=coverage.priority*(wasRequested?1.12f:1.f);
        requests.push_back({i,priority,requested});
    }
    std::stable_sort(requests.begin(),requests.end(),[](const auto& left,const auto& right){return left.priority>right.priority;});
    uint64_t reserved=0;
    // Give visible tiles some measured detail before a few near pages can
    // exhaust residency. The remaining budget still favours nearby surfaces.
    for(auto& request:requests) {
        const auto& mid=state.tiles[request.index].tiers[mediumTier];
        if(request.tier>=mediumTier&&mid.source&&!mid.failed&&mid.source->bytes()<=selectedBudget/4-reserved) {
            request.allowed=mediumTier;
            reserved+=mid.source->bytes();
        }
    }
    for(auto& request:requests) {
        const auto& tile=state.tiles[request.index];
        const uint64_t floorBytes=request.allowed?tile.tiers[request.allowed].source->bytes():0;
        for(auto candidate=request.tier;candidate>request.allowed;--candidate) {
            const auto& level=tile.tiers[candidate];
            if(level.source&&!level.failed&&level.source->bytes()<=selectedBudget-reserved+floorBytes) {
                request.allowed=candidate;
                reserved=reserved-floorBytes+level.source->bytes();
                break;
            }
        }
    }
    // Keep a deterministic publication frontier. A lower-priority large
    // upgrade cannot steal this frame's upload allowance merely because
    // it decoded first. Resident pages and intermediate cover stay available.
    std::array<bool,4> waitingForUpgrade{};
    for(const auto& request:requests) {
        auto& tile=state.tiles[request.index];
        unsigned chosen=0;
        if(!nonblocking&&request.allowed) {
            auto& level=tile.tiers[request.allowed];
            if(!level.texture){
                auto job=std::move(level.pending);
                admit(level,job?job->get():decode(*level.source));
            }
            chosen=request.allowed;
        } else if(request.allowed) {
            // Keep a resident intermediate while its higher-resolution page
            // decodes. Widen coverage quickly by decoding a coarse tier first.
            for(auto t=request.allowed;t>0;--t) {
                const auto& level=tile.tiers[t];
                if(!level.texture||level.source->bytes()>tile.tiers[request.allowed].source->bytes())continue;
                const bool alreadyVisible=t==tile.presented;
                if(waitingForUpgrade[t]&&t>mediumTier&&t>tile.presented)continue;
                // A single indivisible full-resolution page may exceed this
                // allowance. Admit it alone so it cannot starve on a fixed view.
                if(alreadyVisible||stats.reboundBytes==0||
                   stats.reboundBytes+level.source->bytes()<=promotionLimit) {
                    chosen=t;
                    break;
                }
            }
            if(chosen!=request.allowed) {
                ++stats.pendingPages;
                if(request.allowed>mediumTier)waitingForUpgrade[request.allowed]=true;
                if(jobs<maximumJobs&&!tile.tiers[request.allowed].texture) {
                    unsigned load=request.allowed;
                    if(!chosen&&tile.tiers[mediumTier].source&&tile.tiers[mediumTier].source->bytes()<=tile.tiers[load].source->bytes()&&!tile.tiers[mediumTier].failed&&
                       !tile.tiers[mediumTier].texture)load=mediumTier;
                    enqueueDecode(tile.tiers[load]);
                }
            }
        }
        if(chosen&&chosen!=tile.presented)stats.reboundBytes+=tile.tiers[chosen].source->bytes();
        auto& selected=tile.tiers[chosen];
        tile.presented=chosen;
        if(selected.prediction&&state.serial-selected.prediction<=24&&!cut)++stats.predictedHits;
        selected.prediction=0;
        selected.touched=state.serial;
        frame.textures[offset+request.index]=selected.texture;
        if(nonblocking) {
            if(surfaces[request.index]!=UINT32_MAX&&tile.groundCover!=tile.ground)
                frame.orthoCovers.push_back({surfaces[request.index],tile.groundCover});
            if(boundaries[request.index]!=UINT32_MAX&&tile.boundaryCover!=tile.groundBoundary)
                frame.orthoCovers.push_back({boundaries[request.index],tile.boundaryCover});
            if(chosen>0)frame.orthoCovers.push_back({offset+uint32_t(request.index),tile.tiers[0].texture});
        }
        if(chosen>0)stats.selectedBytes+=selected.texture->rgba.size();
        if(chosen==highTier)++stats.highPages;
        else if(chosen==detailTier)++stats.detailPages;
        else if(chosen==mediumTier)++stats.mediumPages;
        else ++stats.lowPages;
    }
    // Warm compact intermediate coverage during idle decoder time only.
    // Limit residency to the spare CPU budget and never prefetch high tiers.
    // This works for arbitrary turns without knowing the future flight path.
    if(nonblocking&&selectedBudget>=64ull<<20&&!jobs&&!stats.pendingPages&&!cut) {
        State::Level* best=nullptr;
        float largest=0;
        for(auto& tile:state.tiles){
            auto& medium=tile.tiers[mediumTier];
            if((tile.lastVisible==state.serial&&tile.presented)||
               !medium.source||medium.failed||medium.texture||
               medium.source->bytes()>cacheBudget-maxSelectedBudget||
               state.bytes+medium.source->bytes()>cacheBudget)continue;
            float priority=0;
            if(predict)for(auto& part:tile.parts){
                const auto clip=multiplyNativeMatrices(forecast,frame.draws[part.draw].pose);
                const auto cover=projectedCoverage(part.low,part.high,std::max(part.uvSpan[0],part.uvSpan[1]),clip,width,height);
                if(cover.pixels>std::max(tile.tiers[0].texture->width,tile.tiers[0].texture->height))
                    priority+=cover.priority;
            }
            if(!best||priority>largest){largest=priority;best=&medium;}
        }
        if(best&&(!predict||largest>0)){
            enqueueDecode(*best);
            if(best->pending&&largest>0){
                best->prediction=state.serial;
                ++stats.predictedPages;
            }
        }
    }
    const auto woodland=state.details.drawPlants(frame,view,width,height);
    std::map<size_t,StoneCache> active;
    for(auto& request:requests) {
        const auto& tile=state.tiles[request.index];
        if(!tile.groundBoundary||!tile.ground||tile.groundMaterialDetail<4)continue;
        for(const auto& part:tile.parts) {
            const auto& a=frame.draws[part.draw].pose;
            bool near=true;
            for(int k=0;k<3;++k) {
                float lo=a[12+k],hi=lo;
                for(int j=0;j<3;++j) {
                    const float l=a[j*4+k]*part.low[j],h=a[j*4+k]*part.high[j];
                    lo+=std::min(l,h);hi+=std::max(l,h);
                }
                if(eye[k]<lo-12||eye[k]>hi+12)near=false;
            }
            if(!near)continue;
            auto node=state.stones.extract(part.draw);
            if(node)active.insert(std::move(node));
            active[part.draw].append(frame,part.draw,eye,*tile.groundBoundary,*tile.ground,&state.details,woodland);
        }
    }
    state.stones.swap(active);
    NativeVegetationBatch vegetation(frame,view,width,height);
    for(const auto& request:requests) {
        auto& tile=state.tiles[request.index];
        if(tile.vegetation&&tile.groundBoundary)
            tile.meadow.append(state.details,frame,view,tile,*tile.groundBoundary,tile.object,width,height);
        if(tile.vegetation)vegetation.append(tile,tile.object,offset+uint32_t(request.index),
                                             boundaries[request.index],state.turfDetail);
    }
    for(auto& tile:state.tiles)if(tile.lastVisible!=state.serial)tile.meadow.clear();
    // A ready forecast enters the GPU's existing spare-bandwidth queue
    // ahead of generic warm-up. UINT32_MAX never binds it to a draw.
    if(predict&&selectedBudget>=64ull<<20&&!stats.pendingPages){
        State::Level* next=nullptr;
        for(auto& tile:state.tiles){
            auto& m=tile.tiers[mediumTier];
            if(tile.lastVisible==state.serial||!m.texture||!m.prediction||state.serial-m.prediction>8)continue;
            if(!next||m.prediction>next->prediction)next=&m;
        }
        if(next){
            frame.orthoCovers.push_back({UINT32_MAX,next->texture});
            ++stats.predictedGpuHints;
        }
    }
    // Spend spare bandwidth on immutable local cover, independent of route.
    // Never decode or request a high-resolution page outside the frustum.
    if(selectedBudget>=64ull<<20&&state.turfDetail)frame.orthoCovers.push_back({UINT32_MAX,state.turfDetail});
    if(selectedBudget>=64ull<<20)for(size_t i=0;i<state.tiles.size();++i) {
        const auto& tile=state.tiles[i];
        if(tile.lastVisible==state.serial)continue;
        if(tile.tiers[0].texture)frame.orthoCovers.push_back({UINT32_MAX,tile.tiers[0].texture});
    }
    std::vector<State::Level*> unused;
    for(auto& tile:state.tiles)for(unsigned i=1;i<tile.tiers.size();++i) {
        auto& tier=tile.tiers[i];
        if(tier.failed)++stats.failedPages;
        if(tier.texture&&tier.touched!=state.serial)unused.push_back(&tier);
    }
    std::stable_sort(unused.begin(),unused.end(),[](const auto* a,const auto* b){return a->touched<b->touched;});
    for(auto* tier:unused) {
        if(state.bytes<=cacheBudget)break;
        state.bytes-=tier->texture->rgba.size();
        tier->texture.reset();
        tier->prediction=0;
    }
    if(state.facades&&selectedBudget>=(32ull<<20))state.facades->append(frame,view);
    if(state.procedural)state.procedural->append(frame,view);
    if(state.backdrop)state.backdrop->append(frame);
    stats.cacheBytes=state.bytes;
    stats.prepareMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
    return stats;
}

}
