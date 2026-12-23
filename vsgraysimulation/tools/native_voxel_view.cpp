#include <vsgraysim/render/NativeMountedLight.h>
#include <vsgraysim/nature/Landscape.h>
#include "native_voxel_view.h"
#include "earth/coastal_edge_profile.h"
#include "native_voxel_view_assets.h"
#include "native_display_track.h"
#include <vsgraysim/terrain/TerrainImageryStream.h>
#include "native_voxel_weather_track.h"
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <vsgraysim/render/VoxelTaskScheduler.h>
#include <vsgraysim/render/NativeCloud.h>
#include <vsgraysim/render/NativeEarth.h>
#include <vsgraysim/render/NativeEnvironment.h>
#ifdef VSGRAYSIM_CAPTURE_EARTH_CATALOG
#include <vsgraysim/adapters/WaterAppearance.h>
#include <vsgraysim/adapters/NatureProfile.h>
#include <vsgraysim/earth/NativeEarthTileSource.h>
#include <vsgraysim/render/NativeVoxelQuery.h>
#endif
#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <functional>
#include <iomanip>
#include <iostream>
#include <limits>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <tmmintrin.h>
#endif

namespace {
using namespace vsgraysim::render;

enum class Component {Combined,Earth,Target,Atmosphere,Cloud,Ocean};
constexpr std::array<std::string_view,6> components{"combined","earth","target","atmosphere","cloud","ocean"};
struct RouteFrame {double time;NativeVec3 eye,target;std::optional<float> exposure;};
struct CloudVariation {float densityScale=1.f,altitudeOffsetM=0.f,footprintAreaScale=1.f;};

#ifdef VSGRAYSIM_CAPTURE_EARTH_CATALOG
struct TerrainRectangle {
    double minX,maxX,minZ,maxZ,low,high;
};

bool mergeTerrainRectangles(TerrainRectangle& first,const TerrainRectangle& second) {
    const auto equal=[](double a,double b){return std::abs(a-b)<=.001;};
    const bool touchingX=(equal(first.minX,second.maxX)||equal(first.maxX,second.minX))&&
        equal(first.minZ,second.minZ)&&equal(first.maxZ,second.maxZ);
    const bool touchingZ=(equal(first.minZ,second.maxZ)||equal(first.maxZ,second.minZ))&&
        equal(first.minX,second.minX)&&equal(first.maxX,second.maxX);
    if(!touchingX&&!touchingZ)return false;
    first={std::min(first.minX,second.minX),std::max(first.maxX,second.maxX),
        std::min(first.minZ,second.minZ),std::max(first.maxZ,second.maxZ),
        std::min(first.low,second.low),std::max(first.high,second.high)};
    return true;
}

NativeEarthSettings captureTerrainMasks(const NativeVoxelScene& scene) {
    NativeVoxelScene terrain;
    std::vector<TerrainRectangle> rectangles;
    constexpr NativeMatrix identity{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1};
    for(const auto& solid:scene.solids) {
        if(!solid.terrain)continue;
        if(!std::equal(solid.pose.begin(),solid.pose.begin()+12,identity.begin()))
            throw std::invalid_argument("Earth context requires terrain aligned with the snapshot chart");
        terrain.solids.push_back(solid);
        const double x=double(solid.pose[12])+solid.origin[0];
        const double y=double(solid.pose[13])+solid.origin[1];
        const double z=double(solid.pose[14])+solid.origin[2];
        rectangles.push_back({x,x+double(solid.cellSize)*solid.dimensions[0],
            z,z+double(solid.cellSize)*solid.dimensions[2],y,y+double(solid.cellSize)*solid.dimensions[1]});
    }
    for(const auto& draw:scene.draws)
        if(draw.terrain&&std::none_of(terrain.solids.begin(),terrain.solids.end(),[&](const auto& solid) {
            return draw.object==solid.object;
        }))throw std::invalid_argument("Earth context requires solid coverage for rendered local terrain");

    // Adjacent rectangular district pages share their internal edges. Conform
    // the map at the outside of their union to avoid building internal skirts.
    for(bool merged=true;merged;) {
        merged=false;
        for(size_t a=0;a<rectangles.size()&&!merged;++a)
            for(size_t b=a+1;b<rectangles.size();++b) {
                if(!mergeTerrainRectangles(rectangles[a],rectangles[b]))continue;
                rectangles.erase(rectangles.begin()+b);
                merged=true;
                break;
            }
    }

    NativeEarthSettings settings;
    using ChartSurface=NativeEarthSettings::ChartSurface;
    const auto chart=nativeEarthChart(scene.anchor);
    for(const auto& rect:rectangles) {
        auto edges=std::make_shared<ChartSurface::EdgeProfiles>();
        const double spanX=rect.maxX-rect.minX,spanZ=rect.maxZ-rect.minZ;
        const auto bias=std::min({.002,spanX*.25,spanZ*.25});
        const auto top=float(rect.high+1.);
        for(size_t edge=0;edge<edges->size();++edge) {
            const bool eastWest=edge<2;
            const auto count=unsigned(std::clamp(std::ceil((eastWest?spanZ:spanX)/16.)+1.,2.,257.));
            auto& samples=(*edges)[edge];
            samples.reserve(count);
            for(unsigned i=0;i<count;++i) {
                const auto f=double(i)/(count-1);
                const auto x=eastWest?(edge==0?rect.minX+bias:rect.maxX-bias):
                    std::lerp(rect.minX+bias,rect.maxX-bias,f);
                const auto z=eastWest?std::lerp(rect.minZ+bias,rect.maxZ-bias,f):
                    (edge==2?rect.minZ+bias:rect.maxZ-bias);
                const auto hit=nativeQuerySolid(terrain,{{float(x),top,float(z)},{0,-1,0},0.f,
                    float(rect.high-rect.low+2.)});
                NativeVec3 normal{0,1,0};
                if(hit&&((hit->cell.surface>>24)&NativeSolidCell::Contour)) {
                    for(size_t axis=0;axis<normal.size();++axis) {
                        const int bits=int((hit->cell.normal>>(8*axis))&255u);
                        normal[axis]=std::max(-1.f,float(bits<128?bits:bits-256)/127.f);
                    }
                }
                samples.push_back({hit?top-hit->distance:std::numeric_limits<float>::quiet_NaN(),normal});
            }
        }
        settings.localTerrain.push_back({chart,rect.minX,rect.maxX,rect.minZ,rect.maxZ,
            std::min(-20000.,rect.low),std::clamp(std::min(spanX,spanZ)*.12,40.,600.),
            scene.contentRevision,std::move(edges)});
    }
    return settings;
}

NativeEarthStats appendCaptureEarth(NativeVoxelScene& scene,NativeEarth& earth,NativeEarthTileSource& source,
                                    const NativeEarthView& view,const NativeEarthSettings& settings,
                                    std::chrono::milliseconds tileWait,const std::function<void()>& drain) {

    const auto start=std::chrono::steady_clock::now(),deadline=start+tileWait;
    double ioMs=0.;
    for(uint32_t retries=0;;++retries) {
        const bool expired=std::chrono::steady_clock::now()>=deadline;
        auto stats=expired?earth.append(scene,source,view,settings):earth.appendWhenReady(scene,source,view,settings);
        const auto now=std::chrono::steady_clock::now();
        if(!stats.requests||expired) {
            stats.selectionRetries=retries;
            stats.ioWaitMs=ioMs;
            stats.selectionMs=std::chrono::duration<double,std::milli>(now-start).count();
            return stats;
        }
        drain();
        const auto ioStart=std::chrono::steady_clock::now();
        if(!source.pumpRequests(deadline))
            std::this_thread::sleep_until(std::min(deadline,now+std::chrono::milliseconds(2)));
        ioMs+=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-ioStart).count();
    }
}
#endif

// A row is seconds, eye XYZ, target XYZ, then optional linear exposure.
std::vector<RouteFrame> readRoute(const std::filesystem::path& path) {
    std::ifstream stream(path);
    if(!stream)throw std::invalid_argument("cannot read the native Earth route");
    std::vector<RouteFrame> frames;
    std::string line;
    size_t row=0;
    while(std::getline(stream,line)) {
        ++row;
        std::istringstream fields(line.substr(0,line.find('#')));
        fields>>std::ws;
        if(fields.eof())continue;
        RouteFrame frame{};
        fields>>frame.time>>frame.eye[0]>>frame.eye[1]>>frame.eye[2]>>frame.target[0]>>frame.target[1]>>frame.target[2];
        const auto valid=[](const NativeVec3& v){return std::all_of(v.begin(),v.end(),[](float x){return std::isfinite(x);});};
        if(!fields||!std::isfinite(frame.time)||frame.time<0.||(!frames.empty()&&frames.back().time>=frame.time)||
            !valid(frame.eye)||!valid(frame.target)||frame.eye==frame.target)
            throw std::invalid_argument("invalid native Earth route row "+std::to_string(row));
        fields>>std::ws;
        // Legacy routes inherit the camera exposure. An optional final column
        // specifies linear exposure for astronomical time-lapse photography.
        if(!fields.eof()) {
            float value;
            if(!(fields>>value)||!std::isfinite(value)||value<=0.f)
                throw std::invalid_argument("invalid native Earth route exposure at row "+std::to_string(row));
            frame.exposure=value;
            fields>>std::ws;
        }
        if(!fields.eof()||frames.size()>=10000)throw std::invalid_argument("invalid native Earth route tail or length");
        frames.push_back(frame);
    }
    if(frames.empty())throw std::invalid_argument("the native Earth route is empty");
    return frames;
}

std::vector<vsgraysim::capture::WeatherSample> readWeatherTrack(const std::filesystem::path& path) {
    using namespace vsgraysim::capture;
    std::ifstream stream(path);
    std::string signature;
    if(!std::getline(stream,signature)||signature!=weatherTrackFormat)
        throw std::invalid_argument("invalid native weather track format");
    std::vector<WeatherSample> samples;
    std::string line;
    while(std::getline(stream,line)) {
        std::istringstream fields(line);
        WeatherSample sample;
        if(!(fields>>sample)||!std::isfinite(sample.seconds)||sample.seconds<0.||
           (samples.size()&&sample.seconds<=samples.back().seconds)||samples.size()>=10000)
            throw std::invalid_argument("invalid native weather track sample "+std::to_string(samples.size()+1));
        fields>>std::ws;
        if(!fields.eof())throw std::invalid_argument("unexpected trailing native weather data");
        const auto& w=sample.weather;
        if(!std::isfinite(w.rainMmHour)||w.rainMmHour<0.f||w.rainMmHour>300.f||
           !std::isfinite(w.snowMmHour)||w.snowMmHour<0.f||w.snowMmHour>300.f||
           !std::isfinite(w.surfaceWetness)||w.surfaceWetness<0.f||w.surfaceWetness>1.f)
            throw std::invalid_argument("invalid weather track precipitation or wetness");
        samples.push_back(sample);
    }
    if(samples.empty())throw std::invalid_argument("the native weather track is empty");
    return samples;
}

void advanceDisplayTime(NativeVoxelScene& scene,double seconds) {
    using namespace std::chrono;
    if(std::abs(seconds-scene.timeSeconds)>86400.0)
        throw std::invalid_argument("a shared display snapshot can be advanced by at most one day");
    auto& [y,m,d]=scene.weather.utcDate;
    const auto absoluteHour=scene.weather.utcHours+(seconds-scene.timeSeconds)/3600.;
    const auto shift=int(std::floor(absoluteHour/24.));
    if(shift) {
        const auto date=year_month_day{sys_days{year(y)/unsigned(m)/unsigned(d)}+days(shift)};
        y=int(date.year());m=int(unsigned(date.month()));d=int(unsigned(date.day()));
    }
    scene.weather.utcHours=absoluteHour-24.*shift;
    scene.timeSeconds=seconds;
}

void setCaptureWeather(NativeSceneWeather& weather,std::string_view name) {
    struct Preset {
        std::string_view name;
        float cover,rain,snow,humidity,wind,visibility,overcast,wetness,snowCover;
    };
    constexpr std::array presets{
        Preset{"clear",.12f,0,0,.48f,4,42000,.0f,0,0},
        Preset{"overcast",.92f,0,0,.79f,6,20000,.94f,.13f,0},
        Preset{"light-rain",.84f,2,0,.84f,6,15000,.84f,.39f,0},
        Preset{"rain",.93f,12,0,.93f,9,8700,.97f,.69f,0},
        Preset{"storm",.98f,35,0,.99f,16,3800,1.0f,.88f,0},
        Preset{"thunderstorm",.96f,32,0,.94f,14,4500,.94f,1.f,0},
        Preset{"light-snow",.78f,0,.7f,.76f,3,12500,.82f,.10f,.24f},
        Preset{"snow",.90f,0,2.3f,.88f,5,7400,.93f,.12f,.55f},
        Preset{"blizzard",.97f,0,6.3f,.98f,14,2400,.99f,.21f,.83f}};
    const auto preset=std::find_if(presets.begin(),presets.end(),[name](const auto& p){return p.name==name;});
    if(preset==presets.end())throw std::invalid_argument("unknown capture weather preset");
    weather.cloudCover=preset->cover;
    weather.rainMmHour=preset->rain;
    weather.snowMmHour=preset->snow;
    weather.humidity=preset->humidity;
    weather.windSpeedMps=preset->wind;
    weather.visibilityM=preset->visibility;
    weather.overcast=preset->overcast;
    weather.surfaceWetness=preset->wetness;
    weather.snowCover=preset->snowCover;
    weather.lightningActivity=name=="thunderstorm"?1.f:0.f;
    if(weather.lightningActivity>0.f) {
        weather.cloudBaseM=640.f;
        weather.cloudTopM=8100.f;
    }
}

template<class T> T number(std::string_view text) {
    T value{};
    const auto [end,error]=std::from_chars(text.data(),text.data()+text.size(),value);
    if(error!=std::errc{}||end!=text.data()+text.size()||!std::isfinite(double(value)))
        throw std::invalid_argument("invalid numeric option");
    return value;
}

std::ofstream output(const std::filesystem::path& path) {
    std::ofstream out;
    out.exceptions(std::ios::badbit|std::ios::failbit);
    out.open(path,std::ios::binary);
    return out;
}

#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
// Use complete cache lines on mapped readback memory. Each shuffle drops
// four alpha bytes, then three unaligned stores emit exactly 16 RGB pixels.
__attribute__((target("ssse3")))
size_t packDisplayBlocks(const uint8_t* in,uint8_t* out,size_t pixels) {
    const auto mask=_mm_setr_epi8(0,1,2,4,5,6,8,9,10,12,13,14,-1,-1,-1,-1);
    size_t i=0;
    for(;i+16<=pixels;i+=16) {
        const auto* p=reinterpret_cast<const __m128i*>(in+4*i);
        auto* dst=reinterpret_cast<__m128i*>(out+3*i);
        const auto a=_mm_shuffle_epi8(_mm_loadu_si128(p),mask);
        const auto b=_mm_shuffle_epi8(_mm_loadu_si128(p+1),mask);
        const auto c=_mm_shuffle_epi8(_mm_loadu_si128(p+2),mask);
        const auto d=_mm_shuffle_epi8(_mm_loadu_si128(p+3),mask);
        _mm_storeu_si128(dst,_mm_or_si128(a,_mm_slli_si128(b,12)));
        _mm_storeu_si128(dst+1,_mm_or_si128(_mm_srli_si128(b,4),_mm_slli_si128(c,8)));
        _mm_storeu_si128(dst+2,_mm_or_si128(_mm_srli_si128(c,8),_mm_slli_si128(d,4)));
    }
    return i;
}
#endif

void writeCapture(const std::filesystem::path& directory,NativeVoxelFrame& frame,
                  const NativeVoxelView& view,const NativeVoxelScene& scene,Component component,
                  const std::string& device,double elapsed,double displayReady,double cadence,double writerWait,double pacingMs,
                  NativeVoxelReadback readbackMode,std::vector<uint8_t>& rgb,
                  const std::optional<NativeEarthStats>& earth,std::size_t terrainMasks,
                  const std::optional<vsgraysim::terrain::TerrainImageryStream::Stats>& imagery) {
    std::filesystem::create_directories(directory);
    const auto [width,height]=frame.extent;
    const auto pixels=size_t(width)*height;
    const bool diagnostic=readbackMode==NativeVoxelReadback::AllAttachments;
    const bool mapped=bool(frame.mappedDisplay);
    if(diagnostic&&(frame.rgba.size()!=pixels*4||frame.depth.size()!=pixels||frame.objectIds.size()!=pixels||
       frame.motion.size()!=pixels*4))throw std::runtime_error("incomplete native framebuffer");
    if(isDisplayReadback(readbackMode)) {
        const auto rgba=frame.displayBytes();
        if(rgba.size()!=pixels*4)throw std::runtime_error("incomplete native display framebuffer");
        rgb.resize(pixels*3);
        size_t pixel=0;
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
        if(__builtin_cpu_supports("ssse3"))pixel=packDisplayBlocks(rgba.data(),rgb.data(),pixels);
#endif
        for(;pixel<pixels;++pixel)
            std::copy_n(rgba.data()+4*pixel,3,rgb.data()+3*pixel);
        // The writer now owns the packed RGB bytes. Return mapped memory
        // before the first blocking file write so the next frame can reuse it.
        frame.mappedDisplay.reset();
    }
    {
        auto ppm=output(directory/"color.ppm");
        ppm<<"P6\n"<<width<<' '<<height<<"\n255\n";
        ppm.write(reinterpret_cast<const char*>(rgb.data()),std::streamsize(rgb.size()));
    }
    // PFM stores its rows bottom-first. Keep the science output scene-linear.
    if(diagnostic) {
        auto pfm=output(directory/"linear-color.pfm");
        pfm<<"PF\n"<<width<<' '<<height<<"\n-1.0\n";
        std::vector<float> row(size_t(width)*3);
        for(uint32_t y=height;y--;) {
            for(uint32_t x=0;x<width;++x)for(int channel=0;channel<3;++channel)
                row[size_t(x)*3+channel]=frame.rgba[4*(size_t(y)*width+x)+channel];
            pfm.write(reinterpret_cast<const char*>(row.data()),std::streamsize(row.size()*sizeof(float)));
        }
    }
    const auto raw=[&](const char* name,const auto& values) {
        auto file=output(directory/name);
        file.write(reinterpret_cast<const char*>(values.data()),std::streamsize(values.size()*sizeof(values.front())));
    };
    if(diagnostic) {
        raw("depth-reverse-z.f32",frame.depth);
        raw("objects.u32",frame.objectIds);
        raw("motion-rgba.f32",frame.motion);
    }
    auto info=output(directory/"frame.txt");
    info<<"device "<<device<<"\nserial "<<frame.serial<<"\nsnapshot "<<frame.revision
        <<"\ncontent "<<frame.contentRevision<<"\ntick "<<frame.tick<<"\nsize "<<width<<' '<<height
        <<"\nframes-in-flight "<<frame.framesInFlight<<"\ngpu-allocated-bytes "<<frame.gpuAllocatedBytes
        <<"\ngpu-reserved-bytes "<<frame.gpuReservedBytes<<"\ngpu-peak-reserved-bytes "<<frame.gpuPeakReservedBytes
        <<"\ngpu-memory-blocks "<<frame.gpuMemoryBlocks<<"\ngpu-suballocations "<<frame.gpuSuballocations
        <<"\ndraws "<<frame.draws<<"\nuploaded-geometry-pages "<<frame.uploadedGeometryPages
        <<"\ntransfer-family "<<frame.transferFamily<<"\ntransfer-queue-bytes "<<frame.transferQueueBytes
        <<"\nculled-passes "<<frame.culledPasses<<"\nshared-attachment-bytes "<<frame.sharedAttachmentBytes
        <<"\nspatial-leaves "<<frame.spatialLeaves<<"\nspatial-rejected "<<frame.spatialRejected<<"\nspatial-refits "<<frame.spatialRefits
        <<"\nspatial-gpu-tier-requests "<<frame.gpuTierRequests<<"\nspatial-gpu-visible "<<frame.spatialGpuVisible<<"\nspatial-upload-bytes "<<frame.spatialUploadBytes
        <<"\ncluster-upload-bytes "<<frame.clusterUploadBytes<<"\ngpu-resident-lod-draws "<<frame.gpuResidentLodDraws
        <<"\nearth-nodes-rebuilt "<<frame.earthNodesRebuilt
        <<"\nearth-levels-updated "<<frame.earthLevelsUpdated<<"\nearth-levels-classified "<<frame.earthLevelsClassified
        <<"\nreadback-mapped "<<mapped
        <<"\nterrain-device-pages "<<frame.terrainDevicePages<<"\nterrain-device-misses "<<frame.terrainDeviceMisses
        <<"\nterrain-device-evicted "<<frame.terrainDeviceEvicted<<"\nterrain-device-resident "<<frame.terrainDeviceResident
        <<"\nterrain-average-bytes "<<frame.terrainAverageBytes<<"\nterrain-elevation-bytes "<<frame.terrainElevationBytes<<"\nterrain-request-bytes "<<frame.terrainRequestBytes
        <<"\nterrain-generated-bricks "<<frame.generatedTerrainBricks
        <<"\nterrain-build-input-bytes "<<frame.terrainBuildInputBytes
        <<"\nterrain-texture-uploads "<<frame.terrainTextureUploads
        <<"\nterrain-texture-reused "<<frame.terrainTextureReused
        <<"\nterrain-texture-feedback "<<frame.terrainTextureFeedback
        <<"\nterrain-device-mapping "<<frame.terrainDeviceMapping<<"\nterrain-texture-evictions "<<frame.terrainTextureEvictions
        <<"\nterrain-candidate-bytes "<<frame.terrainCandidateBytes<<"\nterrain-strip-bytes "<<frame.terrainStripBytes
        <<"\nterrain-cover-substitutions "<<frame.terrainCoversBound
        <<"\nterrain-projected-textures "<<frame.terrainProjectedTextures
        <<"\nterrain-texture-bytes "<<frame.terrainTextureBytes
        <<"\nterrain-texture-capacity "<<frame.terrainTextureCapacity
        <<"\nterrain-height-bricks "<<frame.terrainHeightBricks
        <<"\nuploaded-geometry-bytes "<<frame.geometryUploadBytes<<"\nuploaded-texture-pages "<<frame.uploadedTexturePages
        <<"\nuploaded-texture-bytes "<<frame.textureUploadBytes<<"\nretired-geometry-pages "<<frame.retiredGeometryPages
        <<"\nretired-texture-pages "<<frame.retiredTexturePages<<"\ngpu-ms "<<frame.gpuMs
        <<"\nrender-readback-wall-ms "<<elapsed<<"\ncapture-completion-interval-ms "<<cadence
        <<"\ncapture-pacing-ms "<<pacingMs<<"\ncapture-prepared-to-ready-ms "<<elapsed+pacingMs
        <<"\nowner-collect-wall-ms "<<displayReady<<"\ndisplay-ready-wall-ms "<<(mapped?elapsed:displayReady)<<"\ncapture-writer-wait-ms "<<writerWait
        <<"\nhost-readback-bytes "<<frame.hostReadbackBytes
        <<"\ngpu-display-conversion "<<frame.gpuDisplayConversion
        <<"\nsolid-instances "<<frame.solidInstances<<"\nsolid-hierarchy-nodes "<<frame.solidHierarchyNodes
        <<"\nsolid-pages-uploaded "<<frame.solidPagesUploaded
        <<"\nsolid-pages-reused "<<frame.solidPagesReused<<"\nsolid-upload-bytes "<<frame.solidUploadBytes
        <<"\nsolid-pool-bytes "<<frame.solidPoolBytes<<"\nsolid-pool-peak-bytes "<<frame.solidPoolPeakBytes
        <<"\nsolid-working-set-bytes "<<frame.solidWorkingSetBytes<<"\nsolid-page-budget-bytes "<<frame.solidPageBudgetBytes
        <<"\nsolid-hit-buffer-bytes "<<frame.solidHitBufferBytes<<"\nsolid-pool-copy-bytes "<<frame.solidPoolCopyBytes
        <<"\nglass-tiles-submitted "<<frame.glassTilesSubmitted<<"\nvisible-material-groups "<<frame.visibleMaterialGroups
        <<"\nreceiver-history-bytes "<<frame.receiverHistoryBytes<<"\nreceiver-history-eligible "<<frame.receiverHistoryEligible
        <<"\nglass-visibility-bytes "<<frame.glassVisibilityBytes<<"\npoint-visibility-bytes "<<frame.pointVisibilityBytes<<"\npoint-visibility-reused "<<frame.pointVisibilityReused
        <<"\nsolid-primary-reused "<<frame.solidPrimaryReused<<"\nmaterial-fit-bytes "<<frame.materialFitBytes<<"\nmaterial-fit-reused "<<frame.materialFitReused
        <<"\nopaque-order-reused "<<frame.opaqueOrderReused<<"\nsurface-tile-capacity "<<frame.surfaceTileCapacity<<"\nsurface-queue-reused "<<frame.surfaceQueueReused
        <<"\ngpu-material-tables "<<frame.gpuMaterialTables<<"\ngpu-tables-reused "<<frame.gpuTablesReused
        <<"\ngpu-material-images "<<frame.gpuMaterialImages<<"\ngpu-material-instances "<<frame.gpuMaterialInstances
        <<"\nwater-gpu-steps "<<frame.waterGpuSteps<<"\nwater-shoal "<<frame.waterShoal<<"\nwater-hulls "<<frame.waterHulls<<"\nwater-trail-segments "<<frame.waterTrailSegments
        <<"\nwater-sprays "<<frame.waterSprays<<"\nwater-zones "<<frame.waterZones
        <<"\nocean-workgroups "<<frame.oceanWorkgroups<<"\nocean-indirect "<<frame.oceanIndirect<<"\nocean-compute "<<frame.oceanCompute<<"\nocean-history-eligible "<<frame.oceanHistoryEligible
        <<"\nsolid-terrain-tiles "<<frame.solidTileClasses[0]<<"\nsolid-model-tiles "<<frame.solidTileClasses[1]
        <<"\nsolid-mixed-tiles "<<frame.solidTileClasses[2]<<"\nsolid-cached-model-tiles "<<frame.cachedModelTiles
        <<"\nsolid-tiles-submitted "<<frame.solidTilesSubmitted<<"\nocean-tiles-submitted "<<frame.oceanTilesSubmitted
        <<"\nsolid-directory-reused "<<frame.solidDirectoryReused
        <<"\nsolid-pages-resident "<<frame.solidPagesResident<<"\nsolid-pages-evicted "<<frame.solidPagesEvicted
        <<"\nsolid-surface-fallback-objects "<<frame.solidFallbackObjects.size()
        <<"\nshadow-pages-requested "<<frame.shadowPagesRequested<<"\nshadow-pages-redrawn "<<frame.shadowPagesRedrawn
        <<"\nshadow-pages-reused "<<frame.shadowPagesReused<<"\nshadow-pages-evicted "<<frame.shadowPagesEvicted
        <<"\nshadow-pages-lit "<<frame.shadowPagesLit<<"\nshadow-pages-missing "<<frame.shadowPagesMissing
        <<"\nshadow-triangles-submitted "<<frame.shadowTrianglesSubmitted
        <<"\nvoxel-shadow-casters "<<frame.voxelShadowCasters<<"\nvoxel-shadow-page-draws "<<frame.voxelShadowPageDraws
        <<"\ngpu-cluster-candidates "<<frame.gpuClusterCandidates<<"\nplanned-geometry-upload-bytes "<<frame.plannedGeometryUploadBytes
        <<"\ngeometry-upload-budget-bytes "<<frame.geometryUploadBudgetBytes
        <<"\ncloud-transport-bytes "<<frame.cloudTransportBytes<<"\nresident-page-bytes "<<frame.residentPageBytes<<"\npage-budget-bytes "<<frame.pageBudgetBytes
        <<"\ngpu-projection-reuses "<<frame.gpuProjectionReuses<<"\ngpu-commands-reused "<<frame.gpuCommandsReused<<"\ngpu-indirect-batches "<<frame.gpuIndirectBatches<<"\ngpu-indirect-slots "<<frame.gpuIndirectSlots<<"\ngpu-counted-slots "<<frame.gpuCountedSlots<<"\ngeometry-budget-overflow "<<frame.geometryBudgetOverflow
        <<"\npending-geometry-promotions "<<frame.pendingGeometryPromotions<<"\nhybrid-lighting "<<frame.hybridLighting
        <<"\nradiance-history-bound "<<frame.radianceHistoryBound
        <<"\nworld-radiance-patches "<<frame.worldRadiancePatches
        <<"\ncloud-visible-objects "<<frame.cloudVisibleObjects<<"\ncloud-field-objects "<<frame.cloudFieldObjects
        <<"\ncloud-field-updates "<<frame.cloudFieldUpdates
        <<"\ncloud-shadow-tiles-updated "<<frame.cloudShadowTilesUpdated
        <<"\ncloud-coarse-light-objects "<<frame.cloudCoarseLightObjects
        <<"\ncloud-ray-queue-bytes "<<frame.cloudRayQueueBytes<<"\ncloud-rays-integrated "<<frame.cloudRaysIntegrated
        <<"\ncloud-rays-opaque "<<frame.cloudRayReasons[0]<<"\ncloud-rays-border "<<frame.cloudRayReasons[1]
        <<"\ncloud-rays-silhouette "<<frame.cloudRayReasons[2]<<"\ncloud-rays-depth "<<frame.cloudRayReasons[3]
        <<"\ncloud-rays-support "<<frame.cloudRayReasons[4]<<"\ncloud-rays-curvature "<<frame.cloudRayReasons[5]
        <<"\nfog-history-reused "<<frame.fogHistoryReused<<"\ncloud-temporal "<<frame.cloudTemporalResolved<<"\ncloud-history-reused "<<frame.cloudHistoryReused
        <<"\ncloud-checkerboard "<<frame.cloudCheckerboard
        <<"\npending-lighting-probes "<<frame.pendingLightingProbes<<"\nrefreshed-lighting-probes "<<frame.refreshedLightingProbes
        <<"\npending-lighting-geometry "<<frame.pendingLightingGeometry<<"\ndeferred-lighting-geometry "<<frame.deferredLightingGeometry
        <<"\ndeferred-lighting-triangles "<<frame.deferredLightingTriangles
        <<"\nsolid-probe-pending "<<frame.solidProbePending<<"\nsolid-probe-refreshed "<<frame.solidProbeRefreshed
        <<"\nexposure "<<view.exposure<<"\nlayer "<<uint32_t(view.layer)
        <<"\ncomponent "<<components[size_t(component)]<<"\nscene-seconds "<<scene.timeSeconds
        <<"\nutc "<<scene.weather.utcDate[0]<<' '<<scene.weather.utcDate[1]<<' '<<scene.weather.utcDate[2]
        <<' '<<std::setprecision(12)<<scene.weather.utcHours
        <<"\nrain-mm-hour "<<scene.weather.rainMmHour<<"\nsnow-mm-hour "<<scene.weather.snowMmHour
        <<"\nwind-speed-mps "<<scene.weather.windSpeedMps
        <<"\nvisibility-m "<<scene.weather.visibilityM<<"\ncloud-cover "<<scene.weather.cloudCover
        <<"\ncloud-base-m "<<scene.weather.cloudBaseM<<"\ncloud-top-m "<<scene.weather.cloudTopM
        <<"\novercast "<<scene.weather.overcast<<"\nsurface-wetness "<<scene.weather.surfaceWetness
        <<"\nsnow-cover "<<scene.weather.snowCover
        <<"\nlightning-activity "<<scene.weather.lightningActivity
        <<"\nlightning-radiance "<<view.lightning.radiance<<'\n';
    if(frame.cpuTiming) {
        const auto& cpu=*frame.cpuTiming;
        info<<"cpu-setup-ms "<<cpu.setupMs<<"\ncpu-prepare-ms "<<cpu.prepareMs
            <<"\ncpu-page-index-ms "<<cpu.pageIndexMs<<"\ncpu-geometry-plan-ms "<<cpu.geometryPlanMs
            <<"\ncpu-lighting-ms "<<cpu.lightingMs<<"\ncpu-solid-demand-ms "<<cpu.solidDemandMs<<"\ncpu-solid-trace-ms "<<cpu.solidTraceMs
            <<"\ncpu-shadow-plan-ms "<<cpu.shadowPlanMs<<"\ncpu-uploads-ms "<<cpu.uploadsMs
            <<"\ncpu-schedule-ms "<<cpu.scheduleMs<<"\ncpu-record-ms "<<cpu.recordMs
            <<"\ncpu-submit-ms "<<cpu.submitMs<<"\ncpu-fence-wait-ms "<<cpu.fenceWaitMs
            <<"\ncpu-history-ms "<<cpu.historyMs<<"\ncpu-readback-ms "<<cpu.readbackMs
            <<"\ncpu-retire-ms "<<cpu.retireMs<<'\n';
    }
    info<<std::setprecision(std::numeric_limits<float>::max_digits10)<<"clip";
    for(float component:view.viewProjection)info<<' '<<component;
    info<<"\nsun "<<view.sunDirection[0]<<' '<<view.sunDirection[1]<<' '<<view.sunDirection[2]
        <<"\nsunlight "<<view.sunlight[0]<<' '<<view.sunlight[1]<<' '<<view.sunlight[2]
        <<"\nsun-angular-radius "<<view.sunAngularRadius
        <<"\nsky-horizon "<<view.skyHorizon[0]<<' '<<view.skyHorizon[1]<<' '<<view.skyHorizon[2]
        <<"\nsky-zenith "<<view.skyZenith[0]<<' '<<view.skyZenith[1]<<' '<<view.skyZenith[2]
        <<"\nmoon "<<view.moonDirection[0]<<' '<<view.moonDirection[1]<<' '<<view.moonDirection[2]
        <<"\nmoon-normal-irradiance "<<view.moonlight[0]<<' '<<view.moonlight[1]<<' '<<view.moonlight[2]
        <<"\nsky-diffuse-irradiance-over-pi "<<view.skyLight[0]<<' '<<view.skyLight[1]<<' '<<view.skyLight[2]
        <<"\nmoon-angular-radius "<<view.moonAngularRadius
        <<"\nmoon-phase "<<view.moonPhase<<'\n';
    info<<"point-lights "<<view.pointLights.size()<<'\n';
    for(const auto& lamp:view.pointLights)
        info<<"light-position-m "<<lamp.position[0]<<' '<<lamp.position[1]<<' '<<lamp.position[2]<<'\n';
    if(view.section)if(const auto* solid=nativeSectionTarget(scene,*view.section)) {
        info<<"section-origin "<<solid->origin[0]<<' '<<solid->origin[1]<<' '<<solid->origin[2]
            <<"\nsection-dimensions "<<solid->dimensions[0]<<' '<<solid->dimensions[1]<<' '<<solid->dimensions[2]
            <<"\nsection-pose ";
        for(float x:solid->pose)info<<x<<' ';
        info<<'\n';
        info<<"section-object "<<std::quoted(solid->object)<<"\nsection-cell-m "<<solid->cellSize
            <<"\nsection-occupancy "<<view.section->occupancy<<'\n';
#ifdef VSGRAYSIM_CAPTURE_EARTH_CATALOG
        // Report the centre pick only. Never substitute another voxel when
        // the camera looks through a cavity or the cut is occluded.
        const auto plane=nativeSectionPlane(*solid,*view.section);
        NativeVec3 direction{};
        for(size_t i=0;i<3;++i)direction[i]=view.viewProjection[i*4+3];
        const float length=std::hypot(direction[0],direction[1],direction[2]);
        if(length>0.f) {
            for(float& d:direction)d/=length;
            const auto hit=nativeQuerySolid(scene,{view.eye,direction,.1f,5.e7f},
                NativeVoxelQuerySection{solid->object,{plane[0],plane[1],plane[2]},plane[3],view.section->occupancy});
            if(hit&&hit->cap&&solid==&scene.solids[hit->instance]) {
                if(const auto span=nativeOccupiedSpan(*solid,hit->coordinate))
                    info<<"section-centre-span-local-m "<<(*span)[0]<<' '<<(*span)[1]<<' '<<(*span)[2]<<'\n';
            }
        }
#endif
    }
    info<<"lunar-prime";
    for(float v:view.lunarSurface.primeMeridian)info<<' '<<v;
    info<<"\nlunar-pole";
    for(float v:view.lunarSurface.northPole)info<<' '<<v;
    info<<"\nlunar-observer-range-ratio "<<view.lunarSurface.moonToSunRangeRatio<<'\n';
    info<<"solar-irradiance-scale "<<view.solarIrradianceScale
        <<"\nplanetary-blend "<<view.planetaryBlend<<"\nplanetary-cloud-cover "<<view.planetaryCloud.cover<<'\n';
    if(earth)info<<"earth-context-tiles "<<earth->tiles
        <<"\nearth-activated-tiles "<<earth->activatedTiles<<"\nearth-deferred-splits "<<earth->deferredSplits
        <<"\nearth-gpu-priority-tiles "<<earth->gpuPriorityTiles
        <<"\nearth-context-mask-regions "<<terrainMasks
        <<"\nearth-gpu-groups "<<earth->gpuGroups<<"\nearth-gpu-branches "<<earth->gpuBranches<<"\nearth-gpu-resolved "<<earth->gpuResolved<<"\nearth-prepared-charts "<<earth->preparedChartTiles
        <<"\nearth-gpu-interior "<<earth->gpuInterior<<"\nearth-gpu-retained "<<earth->gpuRetained
        <<"\nearth-context-tile-requests "<<earth->requests
        <<"\nearth-context-forecast-hits "<<earth->forecastHits
        <<"\nearth-history-hits "<<earth->historyHits<<"\nearth-history-bytes "<<earth->historyBytes
        <<"\nearth-retained-groups "<<earth->retainedSiblingGroups
        <<"\nearth-context-column-tiles "<<earth->columnTiles
        <<"\nearth-context-column-pages "<<earth->columnPages
        <<"\nearth-context-column-bytes "<<earth->columnBytes
        <<"\nearth-context-gpu-culled "<<earth->gpuCulled<<"\nearth-cover-reused "<<earth->reusedCover
        <<"\nearth-context-gpu-lod-stops "<<earth->gpuLodStops
        <<"\nearth-context-gpu-lod-splits "<<earth->gpuLodSplits
        <<"\nearth-context-gpu-candidates "<<earth->gpuCandidates
        <<"\nearth-context-gpu-requests "<<earth->gpuRequests
        <<"\nearth-context-retries "<<earth->selectionRetries
        <<"\nearth-geometry-build-ms "<<earth->geometryBuildMs
        <<"\nearth-async-build "<<earth->asyncBuild<<"\nearth-publish-wait-ms "<<earth->publishWaitMs
        <<"\nearth-context-selection-ms "<<earth->selectionMs<<"\nearth-context-io-wait-ms "<<earth->ioWaitMs
        <<"\nearth-context-resident-fallbacks "<<earth->residentFallbacks
        <<"\nearth-context-budget-fallbacks "<<earth->budgetFallbacks
        <<"\nearth-context-seam-fallbacks "<<earth->seamFallbacks
        <<"\nearth-context-direct-sea-tiles "<<earth->directSeaTiles
        <<"\nearth-context-reused-meshes "<<earth->reusedMeshes<<'\n';
    if(imagery)info<<"imagery-low-pages "<<imagery->lowPages
        <<"\nimagery-medium-pages "<<imagery->mediumPages<<"\nimagery-detail-pages "<<imagery->detailPages
        <<"\nimagery-high-pages "<<imagery->highPages
        <<"\nimagery-decoded-bytes "<<imagery->decodedBytes<<"\nimagery-budget-bytes "<<imagery->budgetBytes<<"\nimagery-selected-bytes "<<imagery->selectedBytes
        <<"\nimagery-rebound-color-bytes "<<imagery->reboundBytes<<"\nimagery-pending-pages "<<imagery->pendingPages
        <<"\nimagery-cache-bytes "<<imagery->cacheBytes<<"\nimagery-prepare-ms "<<imagery->prepareMs<<'\n';
    if(component==Component::Cloud&&view.clouds&&view.clouds->objects.size()==1) {
        const auto& cloud=view.clouds->objects.front();
        info<<"cloud-center-east-up-north-m "<<cloud.centerAndDensity[0]<<' '
            <<cloud.centerAndDensity[1]<<' '<<cloud.centerAndDensity[2]<<'\n'
            <<"cloud-density-coefficient "<<cloud.centerAndDensity[3]<<'\n'
            <<"cloud-radii-m "<<cloud.radiiAndReach[0]<<' '<<cloud.radiiAndReach[1]<<' '<<cloud.radiiAndReach[2]<<'\n';
    }
    if(!frame.gpuPassTimings.empty())
        info<<"opaque-surface-ms "<<frame.opaqueStagesMs[0]<<"\nopaque-solid-ms "<<frame.opaqueStagesMs[1]
            <<"\nopaque-sky-ms "<<frame.opaqueStagesMs[2]<<'\n';
    for(const auto& pass:frame.gpuPassTimings) {
        auto key=pass.name;
        std::replace(key.begin(),key.end(),' ','-');
        info<<"gpu-pass-"<<key<<"-ms "<<pass.gpuMs<<'\n';
    }
    if(scene.ocean)info<<"water-datum "<<scene.ocean->meanHeightM<<"\nwater-wind "<<scene.ocean->windSpeedMps<<"\nwater-waves "<<scene.ocean->waves.size()<<"\nwater-wakes "<<scene.ocean->wakes.size()<<"\nwater-foam "<<scene.ocean->foam.size()<<'\n';
    for(size_t id=1;id<frame.objects.size();++id)info<<"id "<<id<<' '<<std::quoted(frame.objects[id])<<'\n';
}

NativeVoxelLayer layer(std::string_view name) {
    constexpr std::array<std::string_view,9> labels{
        "combined","direct","indirect","specular","transmission","emissive","base-color","normal","roughness-metallic"};
    const auto found=std::find(labels.begin(),labels.end(),name);
    if(found==labels.end())throw std::invalid_argument("unknown native voxel lighting layer");
    return NativeVoxelLayer(found-labels.begin());
}

Component component(std::string_view name) {
    const auto found=std::find(components.begin(),components.end(),name);
    if(found==components.end())throw std::invalid_argument("unknown native component");
    return Component(found-components.begin());
}

void isolateScene(NativeVoxelScene& scene,Component selected,const std::optional<std::string>& object) {
    if(selected!=Component::Combined&&selected!=Component::Ocean)scene.ocean.reset();
    if(selected==Component::Ocean&&!scene.ocean)throw std::invalid_argument("ocean capture requires an ocean snapshot");
    if(selected==Component::Ocean&&object) {
        std::erase_if(scene.draws,[&](const NativeSurfaceDraw& draw){return draw.object!=*object;});
        std::erase_if(scene.solids,[&](const NativeSolidInstance& solid){return solid.object!=*object;});
        if(scene.draws.empty()&&scene.solids.empty())throw std::invalid_argument("the ocean snapshot does not contain the selected vessel");
        return;
    }
    if(selected>=Component::Atmosphere) {
        if(object)throw std::invalid_argument("--object requires combined, earth or target");
        scene.draws.clear();
        scene.solids.clear();
        scene.geometry.clear();
        scene.textures.clear();
        return;
    }
    std::erase_if(scene.draws,[&](const NativeSurfaceDraw& draw) {
        if(object)return draw.object!=*object;
        return (selected==Component::Earth&&!draw.terrain)||(selected==Component::Target&&draw.terrain);
    });
    std::erase_if(scene.solids,[&](const NativeSolidInstance& solid) {
        if(object)return solid.object!=*object;
        return (selected==Component::Earth&&!solid.terrain)||(selected==Component::Target&&solid.terrain);
    });
    if(scene.draws.empty()&&scene.solids.empty()&&(object||selected!=Component::Combined))
        throw std::invalid_argument("the snapshot contains no matching visible object or terrain");
    // The exact object also selects legacy local terrain whose older archive
    // did not record the terrain role.
    if(selected==Component::Earth)for(auto& draw:scene.draws)draw.terrain=true;
}

NativeVec3 cloudCenter(const NativeCloudView& view,const NativeCloudObject& cloud) {
    auto result=view.origin;
    for(size_t i=0;i<result.size();++i)
        result[i]+=cloud.centerAndDensity[0]*view.east[i]+cloud.centerAndDensity[1]*view.up[i]+
            cloud.centerAndDensity[2]*view.north[i];
    return result;
}

std::pair<std::shared_ptr<const NativeCloudView>,NativeVec3> isolateCloud(const NativeEnvironmentState& environment,
    NativeVec3 target,std::optional<uint32_t> index,CloudVariation variation) {
    if(!environment.clouds||environment.clouds->objects.empty())
        throw std::invalid_argument("the snapshot weather does not contain any clouds");
    const auto& cloud=*environment.clouds;
    const auto distance=[&](const NativeCloudObject& c) {
        const auto center=cloudCenter(cloud,c);
        return std::hypot(center[0]-target[0],center[1]-target[1],center[2]-target[2]);
    };
    const auto& selected=index?cloud.objects.at(*index):
        *std::min_element(cloud.objects.begin(),cloud.objects.end(),[&](const auto& a,const auto& b){return distance(a)<distance(b);});
    auto output=std::make_shared<NativeCloudView>();
    output->origin=cloud.origin;output->east=cloud.east;output->up=cloud.up;output->north=cloud.north;
    output->wind=cloud.wind;
    output->objects.push_back(selected);
    auto& isolated=output->objects.front();
    isolated.centerAndDensity[3]*=variation.densityScale;
    isolated.centerAndDensity[1]+=variation.altitudeOffsetM;
    const float horizontalScale=std::sqrt(variation.footprintAreaScale);
    isolated.radiiAndReach[0]*=horizontalScale;
    isolated.radiiAndReach[2]*=horizontalScale;
    isolated.radiiAndReach[3]*=horizontalScale;
    const auto center=cloudCenter(cloud,isolated);
    return {std::move(output),center};
}
}

void configureNativeCaptureWeather(vsgraysim::render::NativeSceneWeather& weather,std::string_view name) {
    setCaptureWeather(weather,name);
}

int captureNativeEarth(int argc,char** argv) try {
    if(argc<11) {
        std::cerr<<"Usage: vsgraysim_native_view OUTPUT WIDTH HEIGHT EYE_X EYE_Y EYE_Z TARGET_X TARGET_Y TARGET_Z "
            "[--component combined|earth|target|atmosphere|cloud|ocean] [--object ID] [--cloud-index N] "
            "[--cloud-variation DENSITY_SCALE ALTITUDE_OFFSET_M FOOTPRINT_AREA_SCALE] "
            "[--aim-cloud] [--no-regional-cloud-shadow] [--utc-date YEAR MONTH DAY] [--utc-hour HOURS] [--elapsed SECONDS] [--warmup N] [--pipeline|--serial] [--route FILE] "
            "[--fov DEGREES] [--exposure EV_SCALE] [--layer NAME] [--sun X Y Z] [--triangle-primary] [--linear-solid-instances] "
            "[--readback all|hdr-color|display|display-copy] [--render-scale 0.5..1] [--solid-lod-pixels PX] [--solid-budget-mib MIB] [--object-light OBJECT X Y Z R G B RADIUS RANGE] "
            "[--planetary] [--earth-map GEODETIC_TILE_CATALOG] [--earth-voxel-columns|--earth-reference-surface] [--earth-patch-bounds X0 Z0 X1 Z1] "
            "[--earth-patch-blend-m M] [--earth-tile-wait-ms N] [--earth-activation-budget N] "
            "[--cloud-layer BASE_M TOP_M COVER] [--earth-visible-tiles N] [--terrain-imagery-tiers MANIFEST] [--water-appearance MANIFEST] [--nature PROFILE.json] [--water-zones LANDSCAPE.json] [--water-impact X Z BIRTH_S RADIUS_M SPEED_MPS] "
            "[--estimated-shore-floor-cutoff M] [--ocean-render-half-extent M] "
            "[--weather clear|overcast|light-rain|rain|storm|thunderstorm|light-snow|snow|blizzard] "
            "[--weather-track FILE] [--wind-speed-mps N] [--object-overlay FRAME.vxdraw] [--display-track FILE [--water-hull]] [--foliage-bindings FILE] "
            "[--rain-mm-hour N] [--snow-mm-hour N] [--section OBJECT AXIS POSITION] [--section-reverse] [--section-occupancy] FRAME.vxdraw...\n";
        return 2;
    }
    const VkExtent2D extent{number<uint32_t>(argv[2]),number<uint32_t>(argv[3])};
    if(!extent.width||!extent.height||extent.width>4096||extent.height>4096)
        throw std::invalid_argument("capture extent must be between 1 and 4096 pixels");
    const auto vec=[&](int i){return NativeVec3{number<float>(argv[i]),number<float>(argv[i+1]),number<float>(argv[i+2])};};
    const auto eye=vec(4),target=vec(7);
    NativeVoxelView view;
    std::vector<NativeMountedLight> lamps;
    float renderScale=1.f;
    auto readbackMode=NativeVoxelReadback::AllAttachments;
    float fovDegrees=60.f;
    Component selected=Component::Combined;
    std::optional<std::string> object;
    std::optional<uint32_t> cloudIndex;
    std::optional<CloudVariation> cloudVariation;
    std::vector<NativeCloudLayer> additionalLayers;
    std::optional<double> utcHour,elapsed;
    std::optional<std::array<int32_t,3>> utcDate;
    std::optional<float> rainRate,snowRate;
    std::optional<float> windSpeed;
    std::optional<std::array<float,5>> waterImpact;
    std::optional<std::string_view> weatherPreset;
    std::optional<std::filesystem::path> earthMap,imageryManifest;
    std::vector<vsgraysim::capture::NativeDisplayTrack> displayTracks;
    std::optional<std::filesystem::path> objectOverlay,foliagePath;
    // Flights publish the best complete cover available at the frame boundary.
    // Offline captures can still demand full detail with --earth-tile-wait-ms.
    uint32_t earthTileWaitMs=0;
    bool earthVoxelColumns=true;
    uint32_t earthActivationBudget=96;
    uint32_t earthVisibleTiles=NativeEarthSettings{}.maxVisibleTiles;
    std::optional<std::array<double,4>> earthPatchBounds;
    std::optional<double> earthPatchBlend;
    std::vector<RouteFrame> route;
    std::vector<vsgraysim::capture::WeatherSample> weatherTrack;
    std::optional<bool> requestedPipeline;
    uint32_t warmup=0;
    bool aimCloud=false,reverseSection=false,occupancySection=false,planetary=false,disableRegionalShadow=false;
    std::optional<NativeVec3> overrideSun;
    int input=10;
    while(input<argc&&std::string_view(argv[input]).starts_with("--")) {
        const std::string_view option=argv[input++];
        if(option=="--exposure"&&input<argc) {
            view.exposure=number<float>(argv[input++]);
            if(view.exposure<=0.f)throw std::invalid_argument("exposure must be positive");
        } else if(option=="--fov"&&input<argc) {
            fovDegrees=number<float>(argv[input++]);
            if(fovDegrees<.25f||fovDegrees>165.f)throw std::invalid_argument("field of view must be between .25 and 165 degrees");
        } else if(option=="--layer"&&input<argc) {
            view.layer=layer(argv[input++]);
        } else if(option=="--sun"&&input+2<argc) {
            overrideSun=vec(input);input+=3;
        } else if(option=="--component"&&input<argc) {
            selected=component(argv[input++]);
        } else if(option=="--no-regional-cloud-shadow") {
            disableRegionalShadow=true;
        } else if(option=="--object"&&input<argc) {
            object=argv[input++];
        } else if(option=="--cloud-layer"&&input+2<argc) {
            additionalLayers.push_back({number<float>(argv[input]),number<float>(argv[input+1]),number<float>(argv[input+2])});
            input+=3;
        } else if(option=="--cloud-index"&&input<argc) {
            cloudIndex=number<uint32_t>(argv[input++]);
        } else if(option=="--cloud-variation"&&input+2<argc) {
            cloudVariation=CloudVariation{number<float>(argv[input]),number<float>(argv[input+1]),number<float>(argv[input+2])};
            input+=3;
            const auto [density,altitude,area]=*cloudVariation;
            if(density<.05f||density>5.f||std::abs(altitude)>9000.f||area<.1f||area>10.f)
                throw std::invalid_argument("cloud variation requires density scale [.05,5], altitude offset +/-9000 m and area scale [.1,10]");
        } else if(option=="--aim-cloud") {
            aimCloud=true;
        } else if(option=="--pipeline"||option=="--serial") {
            if(requestedPipeline.has_value())throw std::invalid_argument("choose one frame delivery mode");
            requestedPipeline=option=="--pipeline";
        } else if(option=="--warmup"&&input<argc) {
            warmup=number<uint32_t>(argv[input++]);
            if(warmup>64)throw std::invalid_argument("capture warmup limit is 64 frames");
        } else if(option=="--utc-hour"&&input<argc) {
            utcHour=number<double>(argv[input++]);
            if(*utcHour<0.||*utcHour>=24.)throw std::invalid_argument("UTC hour must be in [0,24)");
        } else if(option=="--utc-date"&&input+2<argc) {
            utcDate=std::array{number<int32_t>(argv[input]),number<int32_t>(argv[input+1]),number<int32_t>(argv[input+2])};
            input+=3;
        } else if(option=="--elapsed"&&input<argc) {
            elapsed=number<double>(argv[input++]);
        } else if(option=="--weather"&&input<argc) {
            weatherPreset=argv[input++];
        } else if(option=="--wind-speed-mps"&&input<argc) {
            windSpeed=number<float>(argv[input++]);
            if(*windSpeed<0.f||*windSpeed>100.f)throw std::invalid_argument("capture wind speed must be in [0,100] m/s");
        } else if(option=="--display-track"&&input<argc) {
            displayTracks.push_back(vsgraysim::capture::readNativeDisplayTrack(argv[input++]));
        } else if(option=="--water-hull"&&!displayTracks.empty()) {
            displayTracks.back().waterHull=true;
        } else if(option=="--object-overlay"&&input<argc) {
            if(objectOverlay)throw std::invalid_argument("select one native object overlay");
            objectOverlay=argv[input++];
        } else if(option=="--foliage-bindings"&&input<argc) {
            if(foliagePath)throw std::invalid_argument("select one set of foliage bindings");
            foliagePath=argv[input++];
        } else if((option=="--rain-mm-hour"||option=="--snow-mm-hour")&&input<argc) {
            auto& rate=option=="--rain-mm-hour"?rainRate:snowRate;
            rate=number<float>(argv[input++]);
            if(*rate<0.f||*rate>300.f)throw std::invalid_argument("capture precipitation must be in [0,300] mm/hour");
        } else if(option=="--route"&&input<argc) {
            if(!route.empty())throw std::invalid_argument("select one native Earth route");
            route=readRoute(argv[input++]);
        } else if(option=="--weather-track"&&input<argc) {
            if(!weatherTrack.empty())throw std::invalid_argument("select one native weather track");
            weatherTrack=readWeatherTrack(argv[input++]);
        } else if(option=="--triangle-primary") {
            view.traceSolidVoxels=false;
        } else if(option=="--solid-budget-mib"&&input<argc) {
            view.solidPageBudgetBytes=uint64_t(number<uint32_t>(argv[input++]))<<20;
        } else if(option=="--solid-lod-pixels"&&input<argc) {
            view.minimumSolidCellPixels=number<float>(argv[input++]);
            if(view.minimumSolidCellPixels<0.f||view.minimumSolidCellPixels>128.f)
                throw std::invalid_argument("solid LOD threshold must be in [0,128] pixels");
        } else if(option=="--linear-solid-instances") {
            view.accelerateSolidInstances=false;
        } else if(option=="--planetary") {
            planetary=true;
        } else if(option=="--earth-voxel-columns") {
            earthVoxelColumns=true;
        } else if(option=="--earth-reference-surface") {
            earthVoxelColumns=false;
        } else if(option=="--earth-map"&&input<argc) {
            if(earthMap)throw std::invalid_argument("select one Earth context catalog");
            earthMap=argv[input++];
        } else if(option=="--earth-activation-budget"&&input<argc) {
            earthActivationBudget=number<uint32_t>(argv[input++]);
            if(earthActivationBudget>4096)throw std::invalid_argument("Earth activation budget exceeds 4096");
        } else if(option=="--earth-tile-wait-ms"&&input<argc) {
            earthTileWaitMs=number<uint32_t>(argv[input++]);
            if(earthTileWaitMs>30000)throw std::invalid_argument("Earth tile wait must be at most 30000 ms");
        } else if(option=="--terrain-imagery-tiers"&&input<argc) {
            if(imageryManifest)throw std::invalid_argument("select one terrain imagery manifest");
            imageryManifest=argv[input++];
#ifdef VSGRAYSIM_CAPTURE_EARTH_CATALOG
        } else if(option=="--water-impact"&&input+5<=argc) {
            for(auto& value:waterImpact.emplace())value=number<float>(argv[input++]);
        } else if(option=="--water-zones"&&input<argc) {
            std::ifstream zones(argv[input++]);
            if(!zones)throw std::invalid_argument("cannot read water zones");
            vsgraysim::nature::Landscape landscape;
            std::string doc{std::istreambuf_iterator<char>(zones),{}};
            landscape.load(landscape.snapshot(),doc);
            view.waterZones=landscape.snapshot().waterZones();
        } else if(option=="--nature"&&input<argc) {
            std::ifstream profile(argv[input++]);
            if(!profile)throw std::runtime_error("cannot open nature profile");
            view.nature=vsgraysim::adapters::natureProfile(nlohmann::json::parse(profile));
        } else if(option=="--water-appearance"&&input<argc) {
            if(view.waterAppearance)throw std::invalid_argument("select one water appearance manifest");
            view.waterAppearance=vsgraysim::adapters::readWaterAppearance(argv[input++]);
#endif
        } else if(option=="--earth-visible-tiles"&&input<argc) {
            earthVisibleTiles=number<uint32_t>(argv[input++]);
            if(earthVisibleTiles<2||earthVisibleTiles>1024)
                throw std::invalid_argument("Earth visible tile budget must be in [2,1024]");
        } else if(option=="--earth-patch-bounds"&&input+3<argc) {
            if(earthPatchBounds)throw std::invalid_argument("select one local Earth replacement patch");
            std::array<double,4> bounds;
            for(auto& coordinate:bounds)coordinate=number<double>(argv[input++]);
            if(bounds[0]>=bounds[2]||bounds[1]>=bounds[3])
                throw std::invalid_argument("invalid local Earth replacement bounds");
            earthPatchBounds=bounds;
        } else if(option=="--earth-patch-blend-m"&&input<argc) {
            earthPatchBlend=number<double>(argv[input++]);
            if(!std::isfinite(*earthPatchBlend)||*earthPatchBlend<0.)
                throw std::invalid_argument("invalid Earth patch blend distance");
        } else if(option=="--estimated-shore-floor-cutoff"&&input<argc) {
            view.estimatedShoreFloorCutoffM=number<float>(argv[input++]);
            if(view.estimatedShoreFloorCutoffM<0.f)throw std::invalid_argument("invalid estimated shore floor cutoff");
        } else if(option=="--ocean-render-half-extent"&&input<argc) {
            view.minimumOceanRenderHalfExtentM=number<float>(argv[input++]);
            if(view.minimumOceanRenderHalfExtentM<0.f)throw std::invalid_argument("invalid ocean render extent");
        } else if(option=="--render-scale"&&input<argc) {
            renderScale=number<float>(argv[input++]);
            if(!(renderScale>=.5f&&renderScale<=1.f))throw std::invalid_argument("render scale must be in [0.5,1]");
        } else if(option=="--readback"&&input<argc) {
            const std::string_view value=argv[input++];
            if(value=="all")readbackMode=NativeVoxelReadback::AllAttachments;
            else if(value=="hdr-color")readbackMode=NativeVoxelReadback::ColorOnly;
            else if(value=="display")readbackMode=NativeVoxelReadback::MappedDisplay;
            else if(value=="display-copy")readbackMode=NativeVoxelReadback::DisplayRgba8;
            else throw std::invalid_argument("unknown native voxel readback mode");
        } else if(option=="--object-light"&&input+8<argc) {
            auto& lamp=lamps.emplace_back();
            lamp.object=argv[input++];
            for(auto& v:lamp.source.position)v=number<float>(argv[input++]);
            for(auto& v:lamp.source.intensity)v=number<float>(argv[input++]);
            lamp.source.radiusM=number<float>(argv[input++]);
            lamp.source.rangeM=number<float>(argv[input++]);
        } else if(option=="--section"&&input+2<argc) {
            const std::string id=argv[input++];
            const auto axis=number<uint32_t>(argv[input++]);
            const auto position=number<float>(argv[input++]);
            if(axis>2||position<0.f||position>1.f)throw std::invalid_argument("invalid section plane");
            view.section=NativeVoxelSection{id,axis,position};
        } else if(option=="--section-reverse") {
            reverseSection=true;
        } else if(option=="--section-occupancy") {
            occupancySection=true;
        } else throw std::invalid_argument("unknown or incomplete view option");
    }
    if(input==argc)throw std::invalid_argument("a native scene snapshot is required");
    if((reverseSection||occupancySection)&&!view.section)throw std::invalid_argument("section options require --section");
    if(view.section) {
        if(!view.traceSolidVoxels)throw std::invalid_argument("section requires the native voxel query");
        view.section->reverse=reverseSection;
        view.section->occupancy=occupancySection;
    }
    if((aimCloud||cloudIndex||cloudVariation)&&selected!=Component::Cloud)
        throw std::invalid_argument("cloud selection requires --component cloud");
    if(cloudVariation&&planetary)throw std::invalid_argument("cloud variation requires the regional cloud renderer");
    if(elapsed&&(selected!=Component::Cloud&&selected!=Component::Ocean))
        throw std::invalid_argument("elapsed time override is for isolated cloud and ocean captures");
    if(elapsed&&!route.empty())throw std::invalid_argument("use the time from the native Earth route");
    if(!displayTracks.empty()&&(selected!=Component::Combined||route.empty()))
        throw std::invalid_argument("display tracks require a combined view and a camera route");
    const auto snapshotCount=size_t(argc-input);
    const bool sharedSnapshot=snapshotCount==1;
    if(!weatherTrack.empty()) {
        if(!sharedSnapshot||route.size()!=weatherTrack.size()||weatherPreset||rainRate||snowRate||windSpeed||utcDate||utcHour)
            throw std::invalid_argument("a weather track requires one snapshot, matching route samples, and no weather or UTC overrides");
        for(size_t i=0;i<route.size();++i)
            if(std::abs(route[i].time-weatherTrack[i].seconds)>1.e-6)
                throw std::invalid_argument("weather track and route timestamps differ at sample "+std::to_string(i+1));
    }
    if(!route.empty()&&!sharedSnapshot&&route.size()!=snapshotCount)
        throw std::invalid_argument("native Earth route requires one shared snapshot or one snapshot per route sample");
    if((objectOverlay||foliagePath)&&!sharedSnapshot)
        throw std::invalid_argument("object overlays and foliage bindings require one shared snapshot");
    if(imageryManifest&&(!sharedSnapshot||selected!=Component::Combined||object))
        throw std::invalid_argument("terrain imagery streaming requires one combined snapshot");
    if(earthMap&&(selected!=Component::Combined&&selected!=Component::Earth))
        throw std::invalid_argument("Earth context requires --component combined or earth");
    if(earthPatchBounds&&(!earthMap||selected!=Component::Combined||object))
        throw std::invalid_argument("local Earth replacement requires an Earth map and the combined scene");
#ifdef VSGRAYSIM_CAPTURE_EARTH_CATALOG
    std::unique_ptr<NativeEarthTileSource> earthSource;
    std::optional<NativeEarth> earth;
    std::optional<NativeEarthSettings> terrainMasks;
    if(earthMap) {
        earthSource=vsgraysim::earth::openNativeEarthTileSource(*earthMap);
        earth.emplace();
    }
#else
    if(earthMap||imageryManifest)throw std::invalid_argument("Earth catalogs and imagery require the full Earth data build");
#endif
    const float fov=fovDegrees*std::numbers::pi_v<float>/180.f;
    view.viewProjection=nativePerspectiveView(eye,target,fov,float(extent.width)/extent.height,.1f,5.e7f).viewProjection;
    view.eye=eye;
    // A route can cross dusk. Select HDR precision once, before creating
    // attachments, without changing the exposure of individual samples.
    float peakExposure=view.exposure;
    for(const auto& sample:route)peakExposure=std::max(peakExposure,sample.exposure.value_or(view.exposure));
    if(renderScale<1.f) {
        if(!isDisplayReadback(readbackMode)||view.layer!=NativeVoxelLayer::Combined)
            throw std::invalid_argument("render-scale requires combined display output");
        readbackMode=NativeVoxelReadback::DisplayRgba8;
    }
    const VkExtent2D internal{uint32_t(std::ceil(extent.width*renderScale)),uint32_t(std::ceil(extent.height*renderScale))};
    NativeVoxelRenderer renderer(internal,peakExposure,extent);
    const std::filesystem::path directory=argv[1];
    const auto count=route.empty()?snapshotCount:route.size();
    std::optional<NativeVoxelScene> retained;
    if(sharedSnapshot)retained=readNativeVoxelScene(argv[input]);
    if(objectOverlay)vsgraysim::capture::appendObjectOverlay(*retained,readNativeVoxelScene(*objectOverlay));
    const auto foliage=foliagePath?vsgraysim::capture::readFoliageBindings(*foliagePath):vsgraysim::capture::FoliageBindings{};
    if(foliagePath)vsgraysim::capture::validateFoliageBindings(*retained,foliage);
#ifdef VSGRAYSIM_CAPTURE_EARTH_CATALOG
    std::optional<vsgraysim::terrain::TerrainImageryStream> imagery;
    if(imageryManifest)imagery.emplace(*retained,*imageryManifest);
#endif
    struct Capture {
        NativeVoxelView view;
        NativeVoxelScene scene;
        std::optional<NativeEarthStats> earth;
        std::optional<vsgraysim::terrain::TerrainImageryStream::Stats> imagery;
        size_t masks;
        std::chrono::steady_clock::time_point start,submitted{};
        double pacingMs=0.;
        std::shared_future<NativeDisplayCompletion> completion;
    };
    const bool pipeline=requestedPipeline.value_or(isDisplayReadback(readbackMode)&&!route.empty()&&count>1);
    // Auto balances latency and throughput. Explicit --pipeline keeps
    // the two slots saturated, --serial is the single-frame reference.
    const bool paced=pipeline&&!requestedPipeline.has_value();
    double recentGpuMs=0.,recentSubmitMs=0.;
    std::optional<Capture> prior;
    std::optional<std::chrono::steady_clock::time_point> lastCompletion;
    const auto* forecast=std::getenv("VSGRAYSIM_NATIVE_ROUTE_LOOKAHEAD");
    const bool routeLookahead=forecast&&std::string_view(forecast)=="1";
    // Limit queued RGBA + RGB buffers to 64 MiB (one frame minimum).
    // Do not block the next GPU submission on a single slow disk write.
    const size_t writerLimit=std::clamp<size_t>((64ull<<20)/std::max<uint64_t>(1,7ull*extent.width*extent.height),1,3);
    // Packing and disk I/O may not occupy the shared terrain/lighting workers.
    // Bound both the worker count and the number of outstanding leases.
    std::optional<VoxelTaskScheduler> delivery;
    if(isDisplayReadback(readbackMode)&&count>1)delivery.emplace(std::min<size_t>(2,writerLimit));
    std::deque<std::future<std::vector<uint8_t>>> writers;
    double previousWriterWait=0.;
    auto save=[&](Capture& capture,std::optional<NativeVoxelFrame> ready=std::nullopt) {
        auto frame=ready?std::move(*ready):renderer.collect();
        const auto collected=std::chrono::steady_clock::now();
        const auto done=capture.completion.valid()?capture.completion.get().ready:collected;
        if(capture.completion.valid()&&(capture.completion.get().serial!=frame.serial||
           capture.completion.get().pixels!=frame.mappedDisplay))throw std::logic_error("display lease mismatch");
        capture.completion={};
        const auto time=std::chrono::duration<double,std::milli>(done-capture.start).count();
        const auto cadence=lastCompletion?std::chrono::duration<double,std::milli>(done-*lastCompletion).count():0.;
        lastCompletion=done;
        if(frame.gpuMs>0.)recentGpuMs=recentGpuMs>0.?std::lerp(recentGpuMs,frame.gpuMs,.4):frame.gpuMs;
        auto rgb=isDisplayReadback(readbackMode)?std::vector<uint8_t>{}:nativeSrgbPreview(frame,capture.view.exposure);
        const auto displayReady=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-capture.start).count();
        // Attribute backpressure to the delivery interval it delayed.
        const double writerWait=std::exchange(previousWriterWait,0.);
        if(writers.size()>=writerLimit) {
            const auto start=std::chrono::steady_clock::now();
            rgb=writers.front().get();
            writers.pop_front();
            previousWriterWait=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        }
        auto write=[dir=directory/("frame-"+std::to_string(frame.serial)),device=renderer.deviceName(),
                    frame=std::move(frame),capture=std::move(capture),selected,time,displayReady,
                    cadence,writerWait,readbackMode,rgb=std::move(rgb)]() mutable {
            writeCapture(dir,frame,capture.view,capture.scene,selected,device,time,displayReady,cadence,writerWait,capture.pacingMs,
                         readbackMode,rgb,capture.earth,capture.masks,capture.imagery);
            capture.scene={};
            return std::move(rgb); // reuse the same packing buffer on the next job
        };
        if(delivery)
            writers.push_back(delivery->submit(VoxelTaskScheduler::Kind::Upload,std::move(write)));
        else write();
    };
    // Poll at stage boundaries, including camera cuts with zero IO waits.
    // Retire an already-complete slot before building the next directory.
    const auto retireReady=[&](uint64_t timeoutNs=0) {
        if(prior)if(auto ready=renderer.collectFor(timeoutNs)) {
            save(*prior,std::move(ready));
            prior.reset();
        }
    };
    // One owner for the Earth selector, tile source and imagery residency.
    // Its worker can join geometry slices on the shared pool. It never
    // invokes Vulkan or touches the render thread's readback queue.
    const bool overlap=earthMap&&sharedSnapshot&&count>1&&!aimCloud&&
        !std::getenv("VSGRAYSIM_SERIAL_EARTH_BUILD");
    const bool syncImagery=std::getenv("VSGRAYSIM_SYNC_IMAGERY")!=nullptr;
    const auto buildCapture=[&](size_t i,uint64_t imageryBudget) {
        auto scene=retained?*retained:readNativeVoxelScene(argv[input+i]);
        if(view.waterAppearance&&view.waterAppearance->anchor!=scene.anchor)
            throw std::invalid_argument("water appearance and capture anchors differ");
        isolateScene(scene,selected,object);
        if(waterImpact) {
            if(!scene.ocean||scene.ocean->wakes.size()>=NativeSceneOcean::maximumWakes||
                scene.ocean->foam.size()>=NativeSceneOcean::maximumFoam)
                throw std::invalid_argument("water impact requires an available water packet");
            const auto [x,z,t,radius,speed]=*waterImpact;
            const auto event=vsgraysim::water::impact(view.nature.water,{x,z},t,radius,speed,1);
            scene.ocean->wakes.push_back(event.wave);
            scene.ocean->foam.push_back(event.bubbles);
        }
        if(view.section&&!nativeSectionTarget(scene,*view.section))
            throw std::invalid_argument("section target is unavailable in the selected scene");
        auto frameEye=eye,frameTarget=target;
        if(!route.empty()) {
            const auto& sample=route[i];
            frameEye=sample.eye;frameTarget=sample.target;
            if(!weatherTrack.empty()) {
                scene.timeSeconds=sample.time;
                scene.weather=weatherTrack[i].weather;
            } else if(sharedSnapshot)advanceDisplayTime(scene,sample.time);
            else if(std::abs(sample.time-scene.timeSeconds)>1.e-6)
                throw std::invalid_argument("route sample does not match its authoritative snapshot time");
        }
        if(utcDate)scene.weather.utcDate=*utcDate;
        if(utcHour)scene.weather.utcHours=*utcHour;
        if(elapsed)scene.timeSeconds=*elapsed;
        if(weatherPreset)configureNativeCaptureWeather(scene.weather,*weatherPreset);
        if(rainRate)scene.weather.rainMmHour=*rainRate;
        if(snowRate)scene.weather.snowMmHour=*snowRate;
        if(windSpeed)scene.weather.windSpeedMps=*windSpeed;
        vsgraysim::capture::animateFoliage(scene,foliage);
        auto frameView=view;
        if(!route.empty()&&route[i].exposure)frameView.exposure=*route[i].exposure;
        frameView.eye=frameEye;
        auto weather=nativeEnvironmentInput(scene,frameView.exposure);
        weather.additionalCloudLayers=additionalLayers;
        if(!weatherTrack.empty())weather.windTravelEastNorthM=weatherTrack[i].windTravelEastNorthM;
        weather.observerHeightM=frameEye[1]+float(scene.anchor[2]);
        if(planetary||earthMap) {
            const auto observer=nativeEarthChart(scene.anchor).toEcef({frameEye[0],frameEye[1],frameEye[2]});
            weather.observerHeightM=float(std::sqrt(observer[0]*observer[0]+observer[1]*observer[1]+
                1.00673949674*observer[2]*observer[2])-6378137.);
            weather.planetaryContext=true;
        }
        weather.drawClouds=selected==Component::Combined||selected==Component::Cloud||selected==Component::Ocean;
        const auto environment=evaluateNativeEnvironment(weather);
        std::shared_ptr<const NativeCloudView> singleCloud;
        if(selected==Component::Cloud) {
            const auto [cloud,center]=isolateCloud(environment,target,cloudIndex,cloudVariation.value_or(CloudVariation{}));
            singleCloud=cloud;
            if(aimCloud)frameTarget=center;
            const auto& radii=singleCloud->objects.front().radiiAndReach;
            std::cout<<"cloud centre (m) "<<center[0]<<' '<<center[1]<<' '<<center[2]
                <<" radii (m) "<<radii[0]<<' '<<radii[1]<<' '<<radii[2]<<'\n';
        }
        frameView.viewProjection=nativePerspectiveView(frameEye,frameTarget,fov,
            float(extent.width)/extent.height,.1f,5.e7f).viewProjection;
        applyNativeEnvironment(frameView,environment);
        const auto previousLights=frameView.pointLights.size();
        appendNativeLights(frameView,scene,lamps);
        if(frameView.pointLights.size()!=previousLights+lamps.size())
            throw std::invalid_argument("no solid for requested object light");
        if(disableRegionalShadow&&frameView.sunlightBeforeClouds) {
            frameView.sunlight=*frameView.sunlightBeforeClouds;
            frameView.sunlightBeforeClouds.reset();
        }
        if(singleCloud)frameView.clouds=std::move(singleCloud);
        if(overrideSun)frameView.sunDirection=*overrideSun;
        std::optional<NativeEarthStats> earthStats;
        std::optional<vsgraysim::terrain::TerrainImageryStream::Stats> imageryStats;
        size_t terrainMaskCount=0;
#ifdef VSGRAYSIM_CAPTURE_EARTH_CATALOG
        // The first reference view is fully prepared before warm-up. Moving
        // cameras use the same asynchronous decode/publication policy as roam.
        if(imagery)imageryStats=imagery->apply(scene,frameView,extent.width,extent.height,i>0&&!route.empty()&&!syncImagery,imageryBudget);
        if(earth) {
            if(!terrainMasks||!sharedSnapshot) {
                if(earthPatchBounds) {
                    if(scene.draws.empty()&&scene.solids.empty())
                        throw std::invalid_argument("local Earth replacement has no source surface");
                    const auto [west,north,east,south]=*earthPatchBounds;
                    const auto blend=earthPatchBlend.value_or(view.estimatedShoreFloorCutoffM>0.f?100.:0.);
                    const auto edges=blend>0.?
                        vsgraysim::capture::coastalEdgeProfiles(scene,*earthPatchBounds):nullptr;
                    terrainMasks.emplace();
                    terrainMasks->localTerrain.push_back({nativeEarthChart(scene.anchor),west,east,north,south,
                        -20000.,edges?blend:0.,scene.contentRevision,edges});
                } else terrainMasks=captureTerrainMasks(scene);
                terrainMasks->maxVisibleTiles=earthVisibleTiles;
                terrainMasks->activationBudget=earthTileWaitMs?0u:earthActivationBudget;
                terrainMasks->voxelColumns=earthVoxelColumns&&view.traceSolidVoxels;
            }
            const NativeEarthView earthView{frameView.viewProjection,frameEye,extent.height,fov};
            const auto tileWait=std::chrono::milliseconds(i==0?std::max(18000u,earthTileWaitMs):earthTileWaitMs);
            earthStats=appendCaptureEarth(scene,*earth,*earthSource,earthView,*terrainMasks,tileWait,[&]{if(!overlap)retireReady();});
            terrainMaskCount=terrainMasks->localTerrain.size();
            // Spend idle I/O on the next abrupt descent. Forecast only one
            // cover and never substitute it for the active view.
            if(sharedSnapshot&&!earthStats->requests&&!aimCloud&&routeLookahead) {
                for(size_t j=i+1;j<std::min(i+33,route.size());++j) {
                    const auto& future=route[j];
                    if(frameEye[1]-future.eye[1]<std::max(1000.f,.6f*std::abs(frameEye[1])))continue;
                    const auto clip=nativePerspectiveView(future.eye,future.target,fov,
                        float(extent.width)/extent.height,.1f,5.e7f).viewProjection;
                    earth->prefetch(scene,*earthSource,{clip,future.eye,extent.height,fov},*terrainMasks);
                    break;
                }
            }
        }
#endif
        if(!displayTracks.empty()) {
            for(const auto& track:displayTracks)track.append(scene,frameView,environment.windVelocityMps);
            const auto distanceSquared=[&](const auto& m) {
                float distance=0;
                for(size_t j=0;j<3;++j) {
                    float delta=m[j]+.5f*m[7]*m[j+4]-frameEye[j];
                    distance+=delta*delta;
                }
                return distance;
            };
            std::stable_sort(frameView.exhaustMedia.begin(),frameView.exhaustMedia.end(),
                [&](const auto& a,const auto& b){return distanceSquared(a)>distanceSquared(b);});
        }
        return Capture{std::move(frameView),std::move(scene),earthStats,imageryStats,terrainMaskCount,{}};
    };
    // At most one unpublished snapshot. The worker joins before any captured
    // catalog, mask or source is destroyed, including on a failed submission.
    std::optional<VoxelTaskScheduler> producer;
    if(overlap)producer.emplace(1);
    std::future<Capture> pending;
    for(size_t i=0;i<count;++i) {
        retireReady();
        const auto waitStart=std::chrono::steady_clock::now();
        const bool prepared=pending.valid();
        // While the producer owns the next snapshot, wait on the actual
        // GPU fence. A ready snapshot preempts the wait within 250 us.
        if(prepared)while(prior&&pending.wait_for(std::chrono::seconds(0))!=std::future_status::ready)
            retireReady(250'000);
        Capture current=prepared?pending.get():buildCapture(i,renderer.terrainImageryBudgetBytes());
        if(current.earth&&prepared) {
            current.earth->asyncBuild=true;
            current.earth->publishWaitMs=std::chrono::duration<double,std::milli>(
                std::chrono::steady_clock::now()-waitStart).count();
        }
        auto& scene=current.scene;
        auto& frameView=current.view;
        const auto warmupMode=readbackMode==NativeVoxelReadback::AllAttachments?NativeVoxelReadback::ColorOnly:readbackMode;
        if((i==0||route.empty())&&warmup) {
            if(prior){save(*prior);prior.reset();}
            for(uint32_t j=0;j<warmup;++j)renderer.render(scene,frameView,warmupMode);
        }
        retireReady();
        const auto produceNext=[&] {
            if(producer&&i+1<count)
                pending=producer->submit(VoxelTaskScheduler::Kind::Terrain,
                    [&,index=i+1,budget=renderer.terrainImageryBudgetBytes()]{return buildCapture(index,budget);});
        };
        // In auto mode start the next snapshot only when the current frame
        // has been submitted. Otherwise a cut can prepare two views ahead
        // using stale residency and compete with the current upload.
        if(!paced)produceNext();
        if(prior&&paced) {
            const auto begin=std::chrono::steady_clock::now();
            const auto& last=prior->view;
            const auto& eye=frameView.eye;
            const float travel=std::hypot(eye[0]-last.eye[0],eye[1]-last.eye[1],eye[2]-last.eye[2]);
            float turn=0.f;
            for(unsigned axis=0;axis<3;++axis) {
                const auto index=4*axis+3;
                turn+=std::abs(frameView.viewProjection[index]-last.viewProjection[index]);
            }
            // Start the transfer for a cut early, without draining the
            // previous slot or blocking the independent image writer.
            const bool cut=travel>40.f||turn>.28f;
            if(recentGpuMs<=0.) {
                save(*prior);
                prior.reset();
            } else {
                const auto gpuStart=std::max(prior->submitted,lastCompletion.value_or(prior->submitted));
                const auto age=std::chrono::duration<double,std::milli>(begin-gpuStart).count();
                const double lead=cut?std::min(1.15*recentSubmitMs,.65*recentGpuMs):
                    std::min(.75*recentSubmitMs,.45*recentGpuMs);
                const auto waitMs=std::clamp(recentGpuMs-age-lead,0.,100.);
                if(waitMs>0.)retireReady(uint64_t(waitMs*1.e6));
            }
            current.pacingMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count();
        }
        current.start=std::chrono::steady_clock::now();
        renderer.enqueue(scene,frameView,readbackMode);
        if(pipeline)current.completion=renderer.displayCompletion();
        current.submitted=std::chrono::steady_clock::now();
        const double cost=std::chrono::duration<double,std::milli>(current.submitted-current.start).count();
        recentSubmitMs=recentSubmitMs>0.?std::lerp(recentSubmitMs,cost,.35):cost;
        if(paced)produceNext();
        if(prior)save(*prior);
        prior.emplace(std::move(current));
        if(!pipeline){save(*prior);prior.reset();}
    }
    if(prior)save(*prior);
    for(auto& writer:writers)writer.get();
    return 0;
} catch(const std::exception& error) {
    std::cerr<<"vsgraysim_native_view: "<<error.what()<<'\n';
    return 1;
}
