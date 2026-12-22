#include "native_voxel_weather_track.h"
#include "native_voxel_coast_display.h"
#include "native_voxel_view_assets.h"

#include <vsgraysim/earth/NativeEarthTileSource.h>
#include <vsgraysim/earth/NativeModelPublication.h>
#include <vsgraysim/earth/NativeVoxelPublication.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsgraysim/render/NativeEarth.h>
#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_MAX_DIMENSIONS 4096
#include <stb_image.h>
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <type_traits>

namespace {
using namespace vsgraysim;

template<class T> T number(std::string_view text) {
    T value{};
    const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
    if(error!=std::errc{}||end!=text.data()+text.size()||!std::isfinite(double(value)))
        throw std::invalid_argument("invalid native snapshot argument");
    return value;
}

void advanceScene(earth::VoxelScene& runtime,uint64_t tick) {
    const auto end=double(tick)*runtime.snapshot()->fixedStep;
    while(runtime.snapshot()->tick<tick) {
        const auto result=runtime.advanceTo(end,128);
        if(!result.steps)throw std::runtime_error("scene export could not advance to the requested tick");
    }
    if(runtime.snapshot()->tick!=tick)throw std::runtime_error("scene export passed the exact requested tick");
}

void reportSolidPages(const earth::NativeVoxelPublication& publisher,const render::NativeVoxelScene& scene) {
    if(scene.solids.empty())return;
    const auto& stats=publisher.stats();
    std::cout<<", solid-instances "<<scene.solids.size()
             <<", solid-pages-built "<<stats.solidPagesBuilt
             <<", solid-pages-reused "<<stats.solidPagesReused;
}

void exportScene(const char* path,const char* output,uint64_t steps,std::string_view section={}) {
    if(steps>100000)throw std::invalid_argument("scene export step limit exceeded");
    auto runtime=earth::VoxelScene::open(path);
    const auto origin=runtime->snapshot()->tick;
    if(steps>UINT64_MAX-origin)throw std::invalid_argument("scene tick overflow");
    if(steps) {
        runtime->setPaused(false);
        advanceScene(*runtime,origin+steps);
        runtime->setPaused(true);
    }
    earth::NativeVoxelPublication publisher;
    if(!section.empty()&&!runtime->snapshot()->objects.contains(std::string(section)))
        throw std::invalid_argument("section object missing from scene");
    const auto& scene=publisher.update(runtime->snapshot(),section);
    if(!section.empty()) {
        const auto* volume=render::nativeSectionTarget(scene,{std::string(section)});
        if(!volume)throw std::invalid_argument("section object has no voxel grid");
        std::cout<<section<<" physical pitch "<<volume->cellSize<<" m\n";
    }
    render::writeNativeVoxelScene(output,scene);
    if(!scene.solids.empty()) {
        std::cout<<std::filesystem::path(output).filename().string()<<" at "<<scene.timeSeconds<<" s";
        reportSolidPages(publisher,scene);
        std::cout<<std::endl;
    }
}

void exportSeries(const char* path,const std::filesystem::path& directory,uint64_t first,uint32_t stride,uint32_t count) {
    if(!stride||!count||count>256||first>100000||uint64_t(stride)*(count-1u)>100000-first)
        throw std::invalid_argument("invalid native scene series steps or count");
    auto runtime=earth::VoxelScene::open(path);
    const auto origin=runtime->snapshot()->tick;
    if(first+uint64_t(stride)*(count-1u)>UINT64_MAX-origin)throw std::invalid_argument("scene series tick overflow");
    std::filesystem::create_directories(directory);
    runtime->setPaused(false);
    earth::NativeVoxelPublication publisher;
    for(uint32_t i=0;i<count;++i) {
        const uint64_t tick=origin+first+uint64_t(stride)*i;
        advanceScene(*runtime,tick);
        auto snapshot=runtime->snapshot();
        std::ostringstream name;
        name<<"tick-"<<std::setw(10)<<std::setfill('0')<<tick<<".vxdraw";
        const auto& scene=publisher.update(snapshot);
        render::writeNativeVoxelScene(directory/name.str(),scene);
        std::cout<<name.str()<<" at "<<snapshot->timeSeconds()<<" s";
        if(snapshot->ocean)std::cout<<", wakes "<<snapshot->ocean->wakes.size()<<", foam "<<snapshot->ocean->foam.size();
        reportSolidPages(publisher,scene);
        std::cout<<std::endl;
    }
}

void exportWeather(const char* path,const std::filesystem::path& directory,std::span<char*> samples) {
    const auto runtime=earth::VoxelScene::open(path);
    const auto snapshot=runtime->snapshot();
    earth::NativeVoxelPublication publisher;
    auto scene=publisher.update(snapshot);
    std::filesystem::create_directories(directory);
    for(size_t index=0;index<samples.size();++index) {
        const auto seconds=number<double>(samples[index]);
        if(seconds<0.||seconds>31536000.)throw std::invalid_argument("weather preview time must be in [0,31536000]");
        scene.timeSeconds=seconds;
        scene.weather=earth::nativeSceneWeather(*snapshot,seconds);
        const auto filename="weather-"+std::to_string(index)+".vxdraw";
        render::writeNativeVoxelScene(directory/filename,scene);
        const auto ground=snapshot->weather.surface(seconds);
        std::cout<<filename<<" at "<<std::setprecision(12)<<seconds<<" s, frozen tick "<<scene.tick
            <<", rain "<<scene.weather.rainMmHour<<" mm/h, snow "<<scene.weather.snowMmHour<<" mm/h"
            <<", water film "<<ground.liquidWaterMm<<" mm, snow water equivalent "<<ground.snowWaterEquivalentMm<<" mm"
            <<", wetness "<<ground.wetness<<", snow cover "<<ground.snowCover<<'\n';
    }
}

void exportWeatherTrack(const char* path,const char* output,double start,double step,uint32_t count) {
    if(start<0.||step<=0.||!count||count>10000||start+step*double(count-1)>31536000.)
        throw std::invalid_argument("invalid weather track start, spacing or sample count");
    std::ifstream source(path);
    if(!source)throw std::runtime_error("cannot open the authored weather scene");
    nlohmann::json document;
    source>>document;
    earth::VoxelSceneSnapshot snapshot;
    if(document.contains("utc_origin"))snapshot.utcOrigin=document.at("utc_origin");
    snapshot.weather=earth::SceneWeather::load(document.at("weather"));
    if(!snapshot.weather.enabled)throw std::invalid_argument("the authored weather system is disabled");

    std::ofstream track(output);
    track.exceptions(std::ios::badbit|std::ios::failbit);
    track<<capture::weatherTrackFormat<<'\n'<<std::setprecision(17);
    for(uint32_t i=0;i<count;++i) {
        const double seconds=start+step*double(i);
        track<<capture::WeatherSample{seconds,earth::nativeSceneWeather(snapshot,seconds),
            snapshot.weather.windTravel(seconds)}<<'\n';
    }
}

void exportGlobe(const char* map,const char* output,double latitude,double longitude,float distance) {
    if(distance<100.f||distance>5.e7f)throw std::invalid_argument("Earth view height is outside supported range");
    auto source=earth::openNativeEarthTileSource(map);
    render::NativeEarth world;
    render::NativeVoxelScene scene;
    scene.anchor={latitude,longitude,0.,0.};
    scene.revision=scene.contentRevision=source->generation();
    constexpr float fov=1.0471975512f;
    const render::NativeVec3 eye{0,distance,distance*.25f};
    const auto camera=render::nativePerspectiveView(eye,{0,0,0},fov,16.f/9.f,1.f,1.e8f);
    const render::NativeEarthView view{camera.viewProjection,eye,900,fov};
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(20);
    render::NativeEarthStats stats;
    do {
        scene.geometry.clear();scene.textures.clear();scene.draws.clear();
        stats=world.append(scene,*source,view);
        if(!stats.requests&&!stats.residentFallbacks)break;
        std::this_thread::sleep_for(std::chrono::milliseconds(40));
    } while(std::chrono::steady_clock::now()<deadline);
    if(!stats.tiles)throw std::runtime_error("native scene has no visible Earth tile coverage");
    render::writeNativeVoxelScene(output,scene);
    std::cout<<"Earth pages "<<stats.tiles<<", triangles "<<stats.triangles
             <<", resident fallback regions "<<stats.residentFallbacks<<'\n';
}

// Keep the original surface and its voxel representation under the same
// object IDs. The capture tool can switch which representation it draws.
void appendModelSurfaces(render::NativeVoxelScene& scene,render::NativeVoxelScene model,
                         const std::string& object) {
    const auto geometryOffset=uint32_t(scene.geometry.size());
    const auto textureOffset=uint32_t(scene.textures.size());
    scene.geometry.insert(scene.geometry.end(),model.geometry.begin(),model.geometry.end());
    scene.textures.insert(scene.textures.end(),model.textures.begin(),model.textures.end());
    for(auto& draw:model.draws) {
        draw.object=object;
        draw.geometry+=geometryOffset;
        for(auto& lod:draw.lod)if(lod.geometry!=UINT32_MAX)lod.geometry+=geometryOffset;
        for(auto* index:{&draw.texture,&draw.normalTexture,&draw.surfaceTexture,&draw.emissiveTexture})
            if(*index!=UINT32_MAX)*index+=textureOffset;
        scene.draws.push_back(std::move(draw));
    }
}

void joinSingleMaterialPages(render::NativeVoxelScene& model) {
    if(model.draws.size()<2)return;
    auto draw=model.draws.front();
    if(std::any_of(model.draws.begin()+1,model.draws.end(),[&](const auto& part) {
        return part.pose!=draw.pose||part.tint!=draw.tint||part.surface!=draw.surface||
            part.transparent!=draw.transparent||part.texture!=draw.texture||part.normalTexture!=draw.normalTexture||
            part.surfaceTexture!=draw.surfaceTexture||part.emissiveTexture!=draw.emissiveTexture;
    }))return;
    auto page=std::make_shared<render::NativeGeometryPage>();
    for(const auto& part:model.draws) {
        const auto& source=*model.geometry.at(part.geometry);
        const auto offset=uint32_t(page->vertices.size());
        page->vertices.insert(page->vertices.end(),source.vertices.begin(),source.vertices.end());
        for(auto index:source.indices)page->indices.push_back(offset+index);
    }
    page->sphere=render::nativePageSphere(*page);
    draw.geometry=0;
    model.geometry={std::move(page)};
    model.draws={std::move(draw)};
}

void appendDisplayAssets(const std::filesystem::path& base,const std::filesystem::path& manifest,
                         const std::filesystem::path& output) {
    if(std::filesystem::exists(output))throw std::invalid_argument("display output already exists");
    if(!std::filesystem::is_regular_file(manifest)||std::filesystem::file_size(manifest)>1024*1024)
        throw std::invalid_argument("display assets require a local manifest of at most 1 MiB");
    std::ifstream input(manifest);
    const auto document=nlohmann::json::parse(input);
    if(document.at("format")!="vsgraysim-display-assets-v1")
        throw std::invalid_argument("unsupported display asset manifest");
    const auto& assets=document.at("assets");
    if(!assets.is_array()||assets.size()>256||
       (assets.empty()&&(!document.contains("remove_display")||document.at("remove_display").empty())))
        throw std::invalid_argument("display manifest requires local assets or a display removal list");
    auto scene=render::readNativeVoxelScene(base);
    if(document.contains("anchor")&&document.at("anchor").get<decltype(scene.anchor)>()!=scene.anchor)
        throw std::invalid_argument("display asset and base anchors differ");
    if(scene.revision==std::numeric_limits<uint64_t>::max()||
       scene.contentRevision==std::numeric_limits<uint64_t>::max())
        throw std::invalid_argument("display asset revision exceeded archive limits");
    std::set<std::string> objects,supplied;
    for(const auto& draw:scene.draws)objects.insert(draw.object);
    for(const auto& solid:scene.solids)objects.insert(solid.object);
    size_t triangles=0;
    bool replacedAny=false;
    if(const auto remove=document.find("remove_display");remove!=document.end()) {
        const auto ids=remove->get<std::set<std::string>>();
        for(const auto& id:ids) {
            if(!objects.contains(id)||
               std::any_of(scene.solids.begin(),scene.solids.end(),[&](const auto& solid){return solid.object==id;})||
               std::any_of(scene.draws.begin(),scene.draws.end(),[&](const auto& draw){return draw.object==id&&draw.terrain;}))
                throw std::invalid_argument("only display-only model surfaces can be removed: "+id);
            objects.erase(id);
        }
        replacedAny=!ids.empty();
        std::erase_if(scene.draws,[&](const auto& draw){return ids.contains(draw.object);});
    }
    for(const auto& asset:assets) {
        const auto id=asset.at("id").get<std::string>();
        const auto replace=asset.value("replace_surface",false);
        if(id.empty()||!supplied.insert(id).second||objects.contains(id)!=replace)
            throw std::invalid_argument("display asset ID does not match its requested operation: "+id);
        auto pose=render::NativeSurfaceDraw{}.pose;
        if(replace) {
            replacedAny=true;
            const auto existing=std::find_if(scene.draws.begin(),scene.draws.end(),[&](const auto& draw) {
                return draw.object==id;
            });
            if(existing==scene.draws.end()||existing->terrain||existing->transparent)
                throw std::invalid_argument("display replacement requires an existing opaque model surface: "+id);
            pose=existing->pose;
            if(std::any_of(scene.draws.begin(),scene.draws.end(),[&](const auto& draw) {
                return draw.object==id&&(draw.pose!=pose||draw.terrain||draw.transparent);
            })||std::any_of(scene.solids.begin(),scene.solids.end(),[&](const auto& solid) {
                return solid.object==id&&(solid.pose!=pose||solid.terrain||solid.glass);
            }))throw std::invalid_argument("display replacement requires one model pose: "+id);
            // This command edits a display archive, not the scene's authored
            // meshes, voxel occupancy, collision state or sensor data.
            std::erase_if(scene.draws,[&](const auto& draw){return draw.object==id;});
            std::erase_if(scene.solids,[&](const auto& solid){return solid.object==id;});
        }
        const auto source=manifest.parent_path()/asset.at("path").get<std::string>();
        const auto up=asset.value("up_axis",std::string("y"));
        auto model=earth::publishNativeModel(source,up);
        if(replace||asset.contains("lod_path"))joinSingleMaterialPages(model);
        for(auto& draw:model.draws)draw.pose=render::multiplyNativeMatrices(pose,draw.pose);
        for(const auto& page:model.geometry)triangles+=page->indices.size()/3;
        if(asset.contains("lod_path")) {
            const float error=asset.at("lod_error_m").get<float>();
            if(!(error>0.f&&std::isfinite(error)))throw std::invalid_argument("invalid display LOD error: "+id);
            auto lod=earth::publishNativeModel(manifest.parent_path()/asset.at("lod_path").get<std::string>(),up);
            joinSingleMaterialPages(lod);
            if(model.draws.size()!=lod.draws.size())
                throw std::invalid_argument("display LOD uses a different number of material parts: "+id);
            for(size_t i=0;i<model.draws.size();++i) {
                auto& fine=model.draws[i];
                const auto& coarse=lod.draws[i];
                const auto textureMatches=[&](uint32_t a,uint32_t b) {
                    if(a==UINT32_MAX||b==UINT32_MAX)return a==b;
                    const auto& x=*model.textures.at(a);
                    const auto& y=*lod.textures.at(b);
                    return x.width==y.width&&x.height==y.height&&x.encoding==y.encoding&&x.rgba==y.rgba;
                };
                if(fine.tint!=coarse.tint||fine.surface!=coarse.surface||fine.transparent!=coarse.transparent||
                   fine.pose!=render::multiplyNativeMatrices(pose,coarse.pose)||
                   !textureMatches(fine.texture,coarse.texture)||!textureMatches(fine.normalTexture,coarse.normalTexture)||
                   !textureMatches(fine.surfaceTexture,coarse.surfaceTexture)||!textureMatches(fine.emissiveTexture,coarse.emissiveTexture))
                    throw std::invalid_argument("display LOD materials or model coordinates differ: "+id);
                fine.lod[0]={uint32_t(model.geometry.size()),error};
                model.geometry.push_back(lod.geometry.at(coarse.geometry));
            }
        }
        appendModelSurfaces(scene,std::move(model),id);
    }
    const auto retainReferenced=[](auto& pages,const auto& visit) {
        std::vector<uint32_t> remap(pages.size(),UINT32_MAX);
        std::decay_t<decltype(pages)> retained;
        visit([&](uint32_t& index) {
            if(index==UINT32_MAX)return;
            auto& mapped=remap.at(index);
            if(mapped==UINT32_MAX) {
                mapped=uint32_t(retained.size());
                retained.push_back(pages.at(index));
            }
            index=mapped;
        });
        pages=std::move(retained);
    };
    if(replacedAny) {
        retainReferenced(scene.geometry,[&](const auto& retain) {
            for(auto& draw:scene.draws) {
                retain(draw.geometry);
                for(auto& lod:draw.lod)retain(lod.geometry);
            }
        });
        retainReferenced(scene.textures,[&](const auto& retain) {
            for(auto& draw:scene.draws)for(auto* page:{&draw.texture,&draw.normalTexture,&draw.surfaceTexture,&draw.emissiveTexture})
                retain(*page);
        });
    }
    ++scene.revision;
    ++scene.contentRevision;
    render::writeNativeVoxelScene(output,scene);
    std::cout<<"Display objects "<<assets.size()<<", triangles "<<triangles
             <<", retained solid instances "<<scene.solids.size()<<'\n';
}

void replaceTerrainImagery(const std::filesystem::path& base,const std::filesystem::path& manifest,
                           const std::filesystem::path& output) {
    if(std::filesystem::exists(output))throw std::invalid_argument("terrain imagery output already exists");
    if(!std::filesystem::is_regular_file(manifest)||std::filesystem::file_size(manifest)>1024*1024)
        throw std::invalid_argument("terrain imagery requires a local manifest of at most 1 MiB");
    std::ifstream input(manifest);
    const auto document=nlohmann::json::parse(input);
    if(document.at("format")!="vsgraysim-terrain-imagery-v1")
        throw std::invalid_argument("unsupported terrain imagery manifest");
    const auto& assets=document.at("assets");
    if(!assets.is_array()||assets.empty()||assets.size()>256)
        throw std::invalid_argument("terrain imagery requires 1–256 surface assets");
    auto scene=render::readNativeVoxelScene(base);
    if(document.at("anchor").get<decltype(scene.anchor)>()!=scene.anchor)
        throw std::invalid_argument("terrain imagery anchor differs from the terrain archive");
    if(scene.revision==UINT64_MAX||scene.contentRevision==UINT64_MAX)
        throw std::invalid_argument("terrain imagery revision exceeded archive limits");

    struct TextureInput {
        std::filesystem::path path;
        uint32_t index=UINT32_MAX;
        int width=0,height=0,channels=0;

        uint64_t bytes() const {return uint64_t(width)*height*4;}
    };
    struct Patch {
        TextureInput color;
        std::optional<TextureInput> surface;
        std::vector<render::NativeSurfaceDraw*> draws;
        bool allowEmpty=false;
    };
    std::map<std::string,Patch> patches;
    for(const auto& asset:assets) {
        const auto id=asset.at("id").get<std::string>();
        const auto path=manifest.parent_path()/asset.at("path").get<std::string>();
        if(id.empty()||patches.contains(id)||!std::filesystem::is_regular_file(path))
            throw std::invalid_argument("terrain imagery needs a unique object ID and a local PNG: "+id);
        auto& patch=patches[id];
        patch.color.path=path;
        if(asset.contains("orm_path")) {
            patch.surface=TextureInput{manifest.parent_path()/asset.at("orm_path").get<std::string>()};
            if(!std::filesystem::is_regular_file(patch.surface->path))
                throw std::invalid_argument("terrain material requires a local ORM PNG: "+id);
        }
        patch.allowEmpty=asset.value("allow_empty",false);
    }
    for(const auto& solid:scene.solids)if(patches.contains(solid.object))
        throw std::invalid_argument("terrain imagery requires a raster cap draw; native solid cells have separate color data: "+solid.object);

    std::vector<size_t> textureReferences(scene.textures.size());
    for(auto& draw:scene.draws) {
        for(auto index:{draw.texture,draw.normalTexture,draw.surfaceTexture,draw.emissiveTexture})
            if(index!=UINT32_MAX)++textureReferences.at(index);
        const auto found=patches.find(draw.object);
        if(found==patches.end())continue;
        auto& patch=found->second;
        if(!draw.terrain||draw.transparent||(!patch.draws.empty()&&patch.color.index!=draw.texture))
            throw std::invalid_argument("terrain imagery requires one opaque terrain material per object: "+draw.object);
        patch.color.index=draw.texture;
        patch.draws.push_back(&draw);
    }
    std::erase_if(patches,[](const auto& item) {
        if(!item.second.allowEmpty||!item.second.draws.empty())return false;
        std::cout<<"No terrain cap after seawater masking: "<<item.first<<'\n';
        return true;
    });
    if(patches.empty())throw std::invalid_argument("terrain imagery contains no active terrain surfaces");

    constexpr uint64_t archiveByteLimit=2ULL*1024*1024*1024;
    uint64_t archiveBytes=std::filesystem::file_size(base);
    size_t appended=0;
    const auto planTexture=[&](TextureInput& texture,size_t drawCount) {
        const auto path=texture.path.string();
        if(!stbi_info(path.c_str(),&texture.width,&texture.height,&texture.channels)||texture.width<2||texture.height<2||
           texture.width>STBI_MAX_DIMENSIONS||texture.height>STBI_MAX_DIMENSIONS||
           (texture.channels!=3&&texture.channels!=4)||stbi_is_16_bit(path.c_str()))
            throw std::invalid_argument("terrain imagery requires an 8-bit RGB or RGBA PNG between 2 and 4096 pixels: "+path);
        if(texture.index!=UINT32_MAX&&textureReferences.at(texture.index)==drawCount) {
            archiveBytes-=scene.textures.at(texture.index)->rgba.size();
        } else {
            texture.index=uint32_t(scene.textures.size()+appended++);
            archiveBytes+=32;
        }
        archiveBytes+=texture.bytes();
    };
    for(auto& [id,patch]:patches) {
        if(patch.draws.empty())throw std::invalid_argument("terrain imagery names an unavailable terrain object: "+id);
        std::set<uint32_t> pages;
        for(const auto* draw:patch.draws) {
            pages.insert(draw->geometry);
            for(const auto& tier:draw->lod)if(tier.geometry!=UINT32_MAX)pages.insert(tier.geometry);
        }
        for(auto index:pages)for(const auto& vertex:scene.geometry.at(index)->vertices)
            if(std::any_of(vertex.uv.begin(),vertex.uv.end(),[](float uv){return uv<-.0001f||uv>1.0001f;}))
                throw std::invalid_argument("terrain imagery requires normalized terrain UV coordinates: "+id);

        planTexture(patch.color,patch.draws.size());
        if(patch.surface)planTexture(*patch.surface,patch.draws.size());
    }
    if(archiveBytes>archiveByteLimit)throw std::invalid_argument("full-resolution terrain imagery would exceed the 2 GiB archive limit");

    size_t boundDraws=0;
    uint64_t newImageryBytes=0;
    scene.textures.resize(scene.textures.size()+appended);
    const auto loadTexture=[&](const TextureInput& texture,render::NativeTextureEncoding encoding) {
        int width=0,height=0,channels=0;
        const auto path=texture.path.string();
        std::unique_ptr<stbi_uc,decltype(&stbi_image_free)> pixels(
            stbi_load(path.c_str(),&width,&height,&channels,STBI_rgb_alpha),stbi_image_free);
        if(!pixels||width!=texture.width||height!=texture.height||channels!=texture.channels)
            throw std::runtime_error("terrain imagery PNG read failed or dimensions changed: "+path);
        auto page=std::make_shared<render::NativeTexturePage>();
        page->width=uint32_t(width);
        page->height=uint32_t(height);
        page->encoding=encoding;
        page->rgba.assign(pixels.get(),pixels.get()+texture.bytes());
        for(size_t offset=3;offset<page->rgba.size();offset+=4)
            if(page->rgba[offset]!=255)throw std::invalid_argument("terrain imagery cannot add transparent ground: "+path);
        scene.textures.at(texture.index)=std::move(page);
        newImageryBytes+=texture.bytes();
    };
    for(const auto& [id,patch]:patches) {
        (void)id;
        loadTexture(patch.color,render::NativeTextureEncoding::Srgb);
        if(patch.surface)loadTexture(*patch.surface,render::NativeTextureEncoding::Linear);
        for(auto* draw:patch.draws) {
            draw->texture=patch.color.index;
            if(patch.surface) {
                draw->surfaceTexture=patch.surface->index;
                draw->surface[0]=draw->surface[1]=draw->surface[2]=1.f;
            }
        }
        boundDraws+=patch.draws.size();
    }
    ++scene.revision;
    ++scene.contentRevision;
    render::writeNativeVoxelScene(output,scene);
    std::cout<<"Terrain imagery tiles "<<patches.size()<<", source bytes "<<newImageryBytes<<", terrain draws "<<boundDraws<<'\n';
}

void exportObliquePatch(const std::filesystem::path& manifest,const std::filesystem::path& output) {
    using nlohmann::json;
    using render::NativeVoxelScene;
    const auto path=std::filesystem::absolute(manifest);
    if(!std::filesystem::is_regular_file(path)||std::filesystem::file_size(path)>1024*1024)
        throw std::invalid_argument("oblique patch requires a local manifest of at most 1 MiB");
    std::ifstream input(path);
    const auto patch=json::parse(input);
    if(patch.at("format")!="vsgraysim-oblique-patch-v1")
        throw std::invalid_argument("unsupported oblique patch manifest");

    NativeVoxelScene baseline;
    baseline.revision=baseline.contentRevision=1;
    baseline.anchor=patch.at("anchor").get<std::array<double,4>>();
    const auto [latitude,longitude,height,heading]=baseline.anchor;
    const auto bounds=patch.at("bounds_xz_m").get<std::array<double,4>>();
    if(!std::all_of(baseline.anchor.begin(),baseline.anchor.end(),[](double value){return std::isfinite(value);})||
       !std::all_of(bounds.begin(),bounds.end(),[](double value){return std::isfinite(value);})||
       std::abs(latitude)>=90||std::abs(longitude)>180||std::abs(height)>12000||std::abs(heading)>360||
       bounds[0]>=bounds[2]||bounds[1]>=bounds[3])
        throw std::invalid_argument("oblique patch needs a finite geodetic anchor and ordered local bounds");
    if(const auto reference=patch.find("environment_snapshot");reference!=patch.end()) {
        const auto environment=render::readNativeVoxelScene(path.parent_path()/reference->get<std::string>());
        if(environment.anchor!=baseline.anchor)
            throw std::invalid_argument("environment snapshot and oblique patch anchors differ");
        baseline.weather=environment.weather;
        baseline.ocean=environment.ocean;
        baseline.timeSeconds=environment.timeSeconds;
    }
    const auto& assets=patch.at("assets");
    if(!assets.is_array()||assets.empty()||assets.size()>64)
        throw std::invalid_argument("oblique patch requires 1–64 local asset tiles");
    for(const auto* name:{"current.vxdraw","reality.vxdraw"})
        if(std::filesystem::exists(output/name))
            throw std::invalid_argument("oblique output already exists: "+(output/name).string());
    auto reality=baseline;
    json authored={{"format","voxel-scene-v1"},{"fixed_step_seconds",.02},
        {"geo_anchor",{{"lat",latitude},{"lon",longitude},{"alt",height},{"heading_deg",heading}}},
        {"objects",json::array()}};
    std::set<std::string> ids;
    size_t triangles=0,pagesBuilt=0;
    for(const auto& asset:assets) {
        const auto id=asset.at("id").get<std::string>();
        const auto source=path.parent_path()/asset.at("path").get<std::string>();
        const auto cell=asset.at("voxel_cell_m").get<double>();
        const auto subdivision=asset.value("visual_subdivision",1u);
        if(!ids.insert(id).second||!std::isfinite(cell)||cell<=0||cell>10)
            throw std::invalid_argument("oblique asset has a duplicate ID or invalid voxel cell size");
        auto model=earth::publishNativeModel(source,"y");
        if(std::any_of(model.draws.begin(),model.draws.end(),[](const auto& draw){return draw.texture==UINT32_MAX;}))
            throw std::runtime_error("oblique source has an undecoded base-color texture: "+source.string());
        for(const auto& page:model.geometry) {
            triangles+=page->indices.size()/3;
            for(const auto& vertex:page->vertices) {
                const auto& p=vertex.position;
                constexpr double roundingMargin=.025;
                if(p[0]<bounds[0]-roundingMargin||p[0]>bounds[2]+roundingMargin||
                   p[2]<bounds[1]-roundingMargin||p[2]>bounds[3]+roundingMargin)
                    throw std::invalid_argument("oblique asset must be clipped in the patch's east/up/south chart: "+id);
            }
        }
        appendModelSurfaces(reality,std::move(model),id);
        // Compile each visual tile in isolation. A camera patch can use more
        // source imagery than a simulation world keeps resident for physics.
        authored["objects"]=json::array({{{"id",id},{"role","structure"},{"native_voxel_surface",true},
            {"visual_surface_texels",asset.value("visual_surface_texels",false)},
            {"visual_surface_fine_texels",asset.value("visual_surface_fine_texels",false)},
            {"visual_voxel_subdivision",subdivision},{"physics",{{"motion","static"},{"support","none"},{"fracture",false}}},
            {"source",{{"type","mesh"},{"path",source.string()},{"up_axis","y"},{"max_dimension",512},
                       {"fill_interior",false},{"voxel_size_m",cell},{"surface_detail","source_clipped"}}}}});
        const auto runtime=earth::VoxelScene::load(authored,path.string());
        earth::NativeVoxelPublication publication;
        const auto& compiled=publication.update(runtime->snapshot());
        if(compiled.solids.size()!=1||compiled.solids.front().object!=id||compiled.anchor!=baseline.anchor)
            throw std::runtime_error("oblique publication did not preserve the anchor and object ID: "+id);
        const auto& solid=compiled.solids.front();
        if(std::none_of(solid.pages.begin(),solid.pages.end(),[](const auto& page){return bool(page);}))
            throw std::runtime_error("oblique tile has no native voxel pages: "+solid.object);
        reality.solids.push_back(solid);
        pagesBuilt+=publication.stats().solidPagesBuilt;
    }
    std::filesystem::create_directories(output);
    render::writeNativeVoxelScene(output/"current.vxdraw",baseline);
    render::writeNativeVoxelScene(output/"reality.vxdraw",reality);
    std::cout<<"Oblique source triangles "<<triangles<<", material pages "<<reality.textures.size()
             <<", solid-instances "<<reality.solids.size()<<", solid-pages-built "<<pagesBuilt<<'\n';
}

// Update the presentation archive of previously cooked survey buildings.
// Materials of unrelated assets and true optical interfaces are preserved.
void matteSurveyBuildings(const std::filesystem::path& base,const std::filesystem::path& manifest,
                          const std::filesystem::path& output) {
    if(std::filesystem::exists(output))throw std::invalid_argument("material output already exists");
    if(!std::filesystem::is_regular_file(manifest)||std::filesystem::file_size(manifest)>16*1024*1024)
        throw std::invalid_argument("expected a local survey-building manifest of at most 16 MiB");
    std::ifstream input(manifest);
    const auto buildings=nlohmann::json::parse(input);
    auto scene=render::readNativeVoxelScene(base);
    if(buildings.at("anchor").get<decltype(scene.anchor)>()!=scene.anchor)
        throw std::invalid_argument("survey buildings and archive anchors differ");
    std::set<std::string> bodies,trim;
    for(const auto& entry:buildings.at("objects"))bodies.insert(entry.at("id").get<std::string>());
    for(const auto& entry:buildings.at("display_trim"))trim.insert(entry.at("id").get<std::string>());
    if(scene.revision==UINT64_MAX||scene.contentRevision==UINT64_MAX)
        throw std::invalid_argument("survey material revision exhausted");
    ++scene.revision;
    ++scene.contentRevision;
    size_t instances=0,pages=0,draws=0;
    for(auto& solid:scene.solids) {
        if(!bodies.contains(solid.object)||solid.terrain)continue;
        ++instances;
        for(auto& stored:solid.pages) {
            if(!stored)continue;
            auto page=std::make_shared<render::NativeSolidPage>(*stored);
            const auto adjust=[](render::NativeSolidCell& cell) {
                const uint32_t flags=cell.surface>>24u;
                if((flags&render::NativeSolidCell::Occupied)==0u||
                   (flags&(render::NativeSolidCell::Glass|render::NativeSolidCell::AuthoredTransmission))!=0u||
                   (cell.surface&0xff00u)!=0u)return;
                const uint32_t up=(cell.normal>>8u)&255u;
                const bool roof=up>=70u&&up<=127u;
                const uint32_t roughness=roof?189u:217u, inverseSpecular=roof?92u:143u;
                cell.surface=(cell.surface&0xffffff00u)|std::max(cell.surface&255u,roughness);
                cell.shadingNormal=(cell.shadingNormal&0x00ffffffu)|
                    (std::max(cell.shadingNormal>>24u,inverseSpecular)<<24u);
            };
            for(auto& cell:page->cells)adjust(cell);
            // The first block holds base patch descriptors. Material cells
            // and descriptors alternate in the rest of the array.
            for(size_t i=render::NativeSolidPage::cellCount;i<page->displayCells.size();i+=2)
                adjust(page->displayCells[i]);
            stored=std::move(page);
            ++pages;
        }
    }
    std::array<uint32_t,2> normalMaps{UINT32_MAX,UINT32_MAX};
    for(auto& draw:scene.draws) {
        const bool isTrim=trim.contains(draw.object);
        if(draw.terrain||draw.transparent||(!isTrim&&!bodies.contains(draw.object)))continue;
        if(draw.surfaceTexture!=UINT32_MAX||draw.surface[2]!=0.f)continue;
        draw.surface[1]=std::max(draw.surface[1],isTrim?.78f:.82f);
        if(draw.normalTexture==UINT32_MAX) {
            auto& index=normalMaps[isTrim?1:0];
            if(index==UINT32_MAX) {
                auto flat=std::make_shared<render::NativeTexturePage>();
                flat->width=flat->height=1;
                flat->encoding=render::NativeTextureEncoding::Linear;
                flat->rgba={128,128,255,uint8_t(isTrim?133:120)};
                index=uint32_t(scene.textures.size());
                scene.textures.push_back(std::move(flat));
            }
            draw.normalTexture=index;
        }
        ++draws;
    }
    render::writeNativeVoxelScene(output,scene);
    std::cout<<"Survey building materials: "<<instances<<" solid instances, "<<pages
             <<" material pages, "<<draws<<" compatible surface draws\n";
}

void composeDisplayPatch(const std::filesystem::path& basePath,const std::filesystem::path& patchPath,
                         const std::filesystem::path& manifest,const std::filesystem::path& output) {
    if(!std::filesystem::is_regular_file(manifest)||std::filesystem::file_size(manifest)>1024*1024)
        throw std::invalid_argument("display composition requires a local manifest of at most 1 MiB");
    std::ifstream input(manifest);
    const auto document=nlohmann::json::parse(input);
    if(document.at("format")!="vsgraysim-display-replacement-v1")
        throw std::invalid_argument("unsupported display replacement manifest");
    const auto replaced=document.at("replace").get<std::set<std::string>>();
    const auto foreground=document.at("reference").get<std::set<std::string>>();
    if(foreground.empty())throw std::invalid_argument("display replacement has no reference objects");
    for(const auto* name:{"semantic.voxel.vxdraw","semantic.reference.vxdraw"})
        if(std::filesystem::exists(output/name))throw std::invalid_argument("display composition already exists");

    const auto base=render::readNativeVoxelScene(basePath);
    const auto patch=render::readNativeVoxelScene(patchPath);
    if(base.anchor!=patch.anchor||base.tick!=patch.tick||base.timeSeconds!=patch.timeSeconds)
        throw std::invalid_argument("display replacement archives have different charts or times");
    const auto identifiers=[](const render::NativeVoxelScene& scene) {
        std::set<std::string> ids;
        for(const auto& draw:scene.draws)ids.insert(draw.object);
        for(const auto& solid:scene.solids)ids.insert(solid.object);
        return ids;
    };
    const auto baseIds=identifiers(base);
    const auto patchIds=identifiers(patch);
    for(const auto& id:replaced)
        if(!baseIds.contains(id))throw std::invalid_argument("display replacement names an unavailable object: "+id);
    for(const auto& id:patchIds)
        if(baseIds.contains(id)&&!replaced.contains(id))throw std::invalid_argument("duplicate display object: "+id);
    for(const auto& id:foreground)
        if(!std::any_of(patch.draws.begin(),patch.draws.end(),[&](const auto& draw){return draw.object==id;})||
           !std::any_of(patch.solids.begin(),patch.solids.end(),[&](const auto& solid){return solid.object==id;}))
            throw std::invalid_argument("reference object requires matching source and voxel surfaces: "+id);

    std::set<std::string> patchSolids;
    for(const auto& solid:patch.solids)patchSolids.insert(solid.object);
    const auto revision=std::max({base.revision,base.contentRevision,patch.revision,patch.contentRevision});
    if(revision==UINT64_MAX)throw std::invalid_argument("display composition revision exceeded archive limits");
    std::filesystem::create_directories(output);
    for(const bool reference:{false,true}) {
        auto scene=base;
        scene.revision=scene.contentRevision=revision+1;
        scene.geometry.clear();
        scene.textures.clear();
        scene.draws.clear();
        scene.solids.clear();
        const auto append=[&](const render::NativeVoxelScene& source,bool isPatch) {
            std::map<uint32_t,uint32_t> geometry,texture;
            const auto remap=[](uint32_t& id,auto& mapping,auto& destination,const auto& pages) {
                if(id==UINT32_MAX)return;
                const auto [entry,inserted]=mapping.try_emplace(id,uint32_t(destination.size()));
                if(inserted)destination.push_back(pages.at(id));
                id=entry->second;
            };
            for(auto draw:source.draws) {
                const auto& id=draw.object;
                if(isPatch?(patchSolids.contains(id)&&!(reference&&foreground.contains(id))):replaced.contains(id))continue;
                remap(draw.geometry,geometry,scene.geometry,source.geometry);
                for(auto& tier:draw.lod)remap(tier.geometry,geometry,scene.geometry,source.geometry);
                for(auto* page:{&draw.texture,&draw.normalTexture,&draw.surfaceTexture,&draw.emissiveTexture})
                    remap(*page,texture,scene.textures,source.textures);
                scene.draws.push_back(std::move(draw));
            }
            for(const auto& solid:source.solids)
                if(isPatch?!(reference&&foreground.contains(solid.object)):!replaced.contains(solid.object))
                    scene.solids.push_back(solid);
        };
        append(base,false);
        append(patch,true);
        const auto name=reference?"semantic.reference.vxdraw":"semantic.voxel.vxdraw";
        render::writeNativeVoxelScene(output/name,scene);
        std::cout<<name<<": solids "<<scene.solids.size()<<", source draws "<<scene.draws.size()
                 <<", replaced objects "<<replaced.size()<<'\n';
    }
}
}

int main(int argc,char** argv) try {
    const auto command=argc>1?std::string_view(argv[1]):std::string_view{};
    if(command=="scene"&&(argc==4||argc==5)) {
        exportScene(argv[2],argv[3],argc==5?number<uint64_t>(argv[4]):0);
    } else if(command=="scene-section"&&(argc==5||argc==6)) {
        exportScene(argv[2],argv[3],argc==6?number<uint64_t>(argv[5]):0,argv[4]);
    } else if(command=="model"&&(argc==4||argc==5)) {
        const auto model=earth::publishNativeModel(argv[2],argc==5?argv[4]:"y");
        render::writeNativeVoxelScene(argv[3],model);
        std::cout<<"Model surface pages "<<model.geometry.size()<<", textures "<<model.textures.size()<<'\n';
    } else if(command=="series"&&argc==7) {
        exportSeries(argv[2],argv[3],number<uint64_t>(argv[4]),number<uint32_t>(argv[5]),number<uint32_t>(argv[6]));
    } else if(command=="weather-preview"&&argc>=5&&argc<=20) {
        exportWeather(argv[2],argv[3],std::span(argv+4,size_t(argc-4)));
    } else if(command=="weather-track"&&argc==7) {
        exportWeatherTrack(argv[2],argv[3],number<double>(argv[4]),number<double>(argv[5]),number<uint32_t>(argv[6]));
    } else if(command=="earth"&&argc==7) {
        exportGlobe(argv[2],argv[3],number<double>(argv[4]),number<double>(argv[5]),number<float>(argv[6]));
    } else if(command=="oblique"&&argc==4) {
        exportObliquePatch(argv[2],argv[3]);
    } else if(command=="append-display"&&argc==5) {
        appendDisplayAssets(argv[2],argv[3],argv[4]);
    } else if(command=="matte-survey-buildings"&&argc==5) {
        matteSurveyBuildings(argv[2],argv[3],argv[4]);
    } else if(command=="assemble-overlays"&&argc>=5) {
        if(std::filesystem::exists(argv[2]))
            throw std::invalid_argument("native assembly output already exists");
        auto scene=render::readNativeVoxelScene(argv[3]);
        for(int i=4;i<argc;++i)
            capture::appendObjectOverlay(scene,render::readNativeVoxelScene(argv[i]));
        render::writeNativeVoxelScene(argv[2],scene);
        std::cout<<"Native assembly: "<<scene.draws.size()<<" surface draws, "
                 <<scene.solids.size()<<" solid instances\n";
    } else if(command=="terrain-imagery"&&argc==5) {
        replaceTerrainImagery(argv[2],argv[3],argv[4]);
    } else if(command=="terrain-lods"&&argc==4) {
        if(std::filesystem::exists(argv[3]))throw std::invalid_argument("terrain LOD output already exists");
        auto scene=render::readNativeVoxelScene(argv[2]);
        const auto tiers=earth::appendNativeTerrainLods(scene);
        render::writeNativeVoxelScene(argv[3],scene);
        std::cout<<"Coarse terrain geometry pages "<<tiers<<'\n';
    } else if(command=="terrain-coast-cap"&&argc==5) {
        render::exportCoastDisplay(argv[2],argv[3],argv[4]);
    } else if(command=="compose-display-patch"&&argc==6) {
        composeDisplayPatch(argv[2],argv[3],argv[4],argv[5]);
    } else {
        std::cerr<<"Usage: vsgraysim_native_export scene SCENE OUTPUT.vxdraw [STEPS]\n"
                    "       vsgraysim_native_export scene-section SCENE OUTPUT.vxdraw OBJECT [STEPS]\n"
                 <<"       vsgraysim_native_export model MODEL OUTPUT.vxdraw [y|z]\n"
                 <<"       vsgraysim_native_export series SCENE DIRECTORY FIRST_STEP STRIDE COUNT\n"
                 <<"       vsgraysim_native_export weather-preview SCENE DIRECTORY SECONDS...\n"
                 <<"       vsgraysim_native_export weather-track SCENE OUTPUT START STEP COUNT\n"
                 <<"       vsgraysim_native_export earth MAP OUTPUT.vxdraw LAT LON VIEW_HEIGHT_M\n"
                 <<"       vsgraysim_native_export terrain-imagery BASE.vxdraw IMAGERY.json OUTPUT.vxdraw\n"
                 <<"       vsgraysim_native_export terrain-lods BASE.vxdraw OUTPUT.vxdraw\n"
                 <<"       vsgraysim_native_export terrain-coast-cap BASE.vxdraw SCENE.vscene.json OUTPUT.vxdraw\n"
                 <<"       vsgraysim_native_export oblique PATCH.json OUTPUT_DIRECTORY\n"
                 <<"       vsgraysim_native_export compose-display-patch BASE.vxdraw PATCH.vxdraw REPLACEMENT.json OUTPUT_DIRECTORY\n"
                 <<"       vsgraysim_native_export append-display BASE.vxdraw ASSETS.json OUTPUT.vxdraw\n";
        std::cerr<<"       vsgraysim_native_export assemble-overlays OUTPUT.vxdraw BASE.vxdraw OVERLAY.vxdraw...\n";
        std::cerr<<"       vsgraysim_native_export matte-survey-buildings BASE.vxdraw BUILDINGS.json OUTPUT.vxdraw\n";
        return 2;
    }
    return 0;
} catch(const std::exception& error) {
    std::cerr<<"vsgraysim_native_export: "<<error.what()<<'\n';
    return 1;
}
