#include <vsgraysim/asset_runtime/File.h>
#include <vsgraysim/render/NativeVoxelScene.h>
#include <span>
#include <vsgraysim/render/NativeEnvironment.h>
#include <vsgraysim/scene_runtime/NativeContentKey.h>
#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>
#include <limits>
#include <random>
#include <span>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
// Store the identity with the shared owner. A mutable copy of the page
// automatically loses the stamp, and an alias to another page cannot inherit it.
struct PublishedTextureOwner {
    const NativeTexturePage* page;
    detail::ContentKey content;
    void operator()(const NativeTexturePage* value) const { delete value; }
};

constexpr std::array magicV1{'V','X','D','R','A','W','0','1'};
constexpr std::array magicV2{'V','X','D','R','A','W','0','2'};
constexpr std::array magicV3{'V','X','D','R','A','W','0','3'};
constexpr std::array magicV4{'V','X','D','R','A','W','0','4'};
constexpr std::array magic{'V','X','D','R','A','W','0','5'};
constexpr std::array solidMagic{'V','X','D','R','A','W','0','6'};
constexpr std::array stormMagic{'V','X','D','R','A','W','0','7'};
constexpr std::array solidMaterialMagic{'V','X','D','R','A','W','0','8'};
constexpr std::array solidDisplayMagic{'V','X','D','R','A','W','0','9'};
constexpr std::array solidSurfaceMagic{'V','X','D','R','A','W','1','0'};
constexpr std::array solidFineSurfaceMagic{'V','X','D','R','A','W','1','1'};
using ArchiveSignature=std::array<char,8>;
constexpr size_t maxRecords=1'000'000;
constexpr uint64_t maxArchiveBytes=2ULL*1024*1024*1024;
constexpr uint64_t wakeBytes=7*sizeof(float)+sizeof(double);
constexpr uint64_t foamBytes=8*sizeof(float)+sizeof(double)+sizeof(uint32_t);
static_assert(std::endian::native==std::endian::little);
static_assert(sizeof(NativeSurfaceVertex)==8*sizeof(float));
static_assert(sizeof(NativeSolidCell)==24);
static_assert(sizeof(NativeSolidDisplayPatch)==sizeof(NativeSolidCell));

struct ArchivedSolidCell {
    uint32_t rgba,normal,surface;
    float plane;
    uint32_t shadingNormal;
};
static_assert(sizeof(ArchivedSolidCell)==20);
constexpr size_t solidPageCells=NativeSolidPage::cellCount;

bool solidPageEmits(const NativeSolidPage& page) {
    return std::any_of(page.cells.begin(),page.cells.end(),[](const auto& cell){return cell.emission!=0;});
}

template<class Range> bool finite(const Range& range) {
    return std::all_of(range.begin(),range.end(),[](auto x){return std::isfinite(x);});
}

class Writer {
public:
    explicit Writer(const std::filesystem::path& path):out(path,std::ios::binary|std::ios::trunc) {
        if(!out)throw std::runtime_error("cannot create native voxel snapshot");
    }
    template<class T> void array(std::span<const T> values) {
        if(values.size_bytes()>remaining)throw std::runtime_error("native voxel snapshot exceeds archive budget");
        out.write(reinterpret_cast<const char*>(values.data()),std::streamsize(values.size_bytes()));
        if(!out)throw std::runtime_error("native voxel snapshot write failed");
        remaining-=values.size_bytes();
    }
    template<class T> void value(const T& value) {array(std::span<const T>(&value,1));}
    template<class Range> void vector(const Range& values) {
        value(uint32_t(values.size()));array(std::span(values.data(),values.size()));
    }
    std::ofstream out;
    uint64_t remaining=maxArchiveBytes;
};

class Reader {
public:
    explicit Reader(const std::filesystem::path& path)
        :in(asset::Cache::shared(),asset::File(path),asset::Kind::Voxel,maxArchiveBytes),remaining(in.remaining()) {}
    template<class T> void array(std::span<T> target) {
        if(target.size_bytes()>remaining)throw std::runtime_error("truncated native voxel snapshot");
        in.read(target.data(),target.size_bytes());
        remaining-=target.size_bytes();
    }
    template<class T> T value() {T data{};array(std::span<T>(&data,1));return data;}
    uint32_t count(size_t maximum,size_t stride) {
        const auto count=value<uint32_t>();
        if(count>maximum||count>remaining/stride)throw std::runtime_error("invalid native voxel array size");
        return count;
    }
    template<class T> std::vector<T> vector(size_t maximum=UINT32_MAX) {
        std::vector<T> values(count(maximum,sizeof(T)));array(std::span(values));return values;
    }
    asset::ChunkReader in;
    uint64_t remaining;
};

void writeSolidPage(Writer& writer,const NativeSolidPage& page,bool storeMaterials,bool storeDisplay) {
    std::array<ArchivedSolidCell,solidPageCells> cells;
    for(size_t i=0;i<cells.size();++i) {
        const auto& cell=page.cells[i];
        cells[i]={cell.rgba,cell.normal,cell.surface,cell.plane,cell.shadingNormal};
    }
    writer.value(cells);
    if(!storeMaterials)return;
    const bool hasEmission=solidPageEmits(page);
    writer.value(uint8_t(hasEmission));
    if(hasEmission) {
        std::array<uint32_t,solidPageCells> radiance;
        for(size_t i=0;i<radiance.size();++i)radiance[i]=page.cells[i].emission;
        writer.value(radiance);
    }
    if(storeDisplay)writer.vector(page.displayCells);
}

bool pageHasContinuation(const NativeSolidPage& page) {
    const auto count=std::min(page.displayCells.size(),solidPageCells);
    for(size_t i=0;i<count;++i)
        if(std::bit_cast<NativeSolidDisplayPatch>(page.displayCells[i]).continuation)return true;
    return false;
}

std::shared_ptr<const NativeSolidPage> readSolidPage(Reader& reader,bool storeMaterials,bool storeDisplay,
                                                   bool modernSurface) {
    const auto cells=reader.value<std::array<ArchivedSolidCell,solidPageCells>>();
    auto page=std::make_shared<NativeSolidPage>();
    for(size_t i=0;i<cells.size();++i) {
        const auto& cell=cells[i];
        page->cells[i]={cell.rgba,cell.normal,cell.surface,cell.plane,cell.shadingNormal};
    }
    if(storeMaterials) {
        const auto hasEmission=reader.value<uint8_t>();
        if(hasEmission>1)throw std::runtime_error("invalid native solid emission page flag");
        if(hasEmission) {
            const auto radiance=reader.value<std::array<uint32_t,solidPageCells>>();
            for(size_t i=0;i<radiance.size();++i)page->cells[i].emission=radiance[i];
        }
    }
    if(storeDisplay)page->displayCells=reader.vector<NativeSolidCell>(NativeSolidPage::maximumDisplayCells);
    if(!modernSurface&&pageHasContinuation(*page))throw std::runtime_error("legacy solid page has contour continuation");
    return page;
}

bool validSolidCell(const NativeSolidCell& cell) {
    constexpr uint32_t allowed=NativeSolidCell::Occupied|NativeSolidCell::Contour|NativeSolidCell::Glass|
        NativeSolidCell::Thin|NativeSolidCell::AuthoredTransmission|NativeSolidCell::ColorPatch|NativeSolidCell::HeightPatch;
    const uint32_t flags=cell.surface>>24;
    if((flags&NativeSolidCell::HeightPatch)&&
       ((flags&~NativeSolidCell::ColorPatch)!=(NativeSolidCell::HeightPatch|NativeSolidCell::Occupied|NativeSolidCell::Contour)
        ||cell.plane<0.f||cell.plane>1.f))return false;
    const uint32_t chart=cell.normal>>24;
    constexpr auto chartBits=NativeSolidCell::colorPatchAxisMask|NativeSolidCell::colorPatchFine;
    return std::isfinite(cell.plane)&&(flags&~allowed)==0&&
        (!(flags&NativeSolidCell::AuthoredTransmission)||(flags&NativeSolidCell::Glass))&&
        (!(flags&NativeSolidCell::ColorPatch)||
         ((flags&(NativeSolidCell::Contour|NativeSolidCell::Occupied|NativeSolidCell::Glass))==
          (NativeSolidCell::Contour|NativeSolidCell::Occupied)&&!(chart&~chartBits)&&
          (chart&NativeSolidCell::colorPatchAxisMask)<3&&cell.emission));
}

bool usesFineSurfaceColor(const NativeSolidCell& cell) {
    return (cell.surface&(NativeSolidCell::ColorPatch<<24u))&&
        ((cell.normal>>24u)&NativeSolidCell::colorPatchFine);
}

bool solidPageUsesFineSurfaceColor(const NativeSolidPage& page) {
    if(std::any_of(page.cells.begin(),page.cells.end(),usesFineSurfaceColor))return true;
    for(size_t i=solidPageCells;i<page.displayCells.size();i+=2)
        if(usesFineSurfaceColor(page.displayCells[i]))return true;
    return false;
}

void validateSolidDisplay(const NativeSolidPage& page) {
    const auto& display=page.displayCells;
    if(display.empty())return;
    if(display.size()<solidPageCells||display.size()>NativeSolidPage::maximumDisplayCells||
       (display.size()-solidPageCells)%2)
        throw std::invalid_argument("invalid native render surface page size");
    const auto validPatch=[](const NativeSolidDisplayPatch& patch) {
        const auto byte=[&](uint32_t shift){return (patch.bounds>>shift)&255u;};
        return (!patch.continuation||patch.projectionAxis()==1u)&&patch.projectionAxis()<3&&
            byte(0)<=byte(16)&&byte(8)<=byte(24);
    };
    for(size_t index=0;index<solidPageCells;++index) {
        const auto patch=std::bit_cast<NativeSolidDisplayPatch>(display[index]);
        const auto count=patch.layerCount();
        constexpr auto base=NativeSolidCell::Occupied|NativeSolidCell::Contour;
        if(!validPatch(patch)||count>NativeSolidPage::maximumExtraLayers||
           ((count||(patch.mask[0]|patch.mask[1])!=0||patch.continuation)&&((page.cells[index].surface>>24)&base)!=base)||
           (patch.continuation&&((page.cells[index].surface>>24)&
               (NativeSolidCell::Thin|NativeSolidCell::Glass))!=NativeSolidCell::Thin)||
           (count&&
            (patch.firstLayer<solidPageCells||patch.firstLayer%2||
             uint64_t(patch.firstLayer)+2*count>display.size()))||
           (!count&&patch.firstLayer))
            throw std::invalid_argument("invalid native render surface patch");
        for(uint32_t layer=0;layer<count;++layer) {
            const auto at=patch.firstLayer+2*layer;
            const auto& cell=display[at];
            const auto extra=std::bit_cast<NativeSolidDisplayPatch>(display[at+1]);
            constexpr auto required=NativeSolidCell::Occupied|NativeSolidCell::Contour|NativeSolidCell::Thin;
            if(!validSolidCell(cell)||((cell.surface>>24)&required)!=required||
               !validPatch(extra)||extra.firstLayer||extra.layerCount()||extra.continuation)
                throw std::invalid_argument("invalid native render surface layer");
        }
    }
}

NativeVec3 cross(const NativeVec3& a,const NativeVec3& b) {
    return {a[1]*b[2]-a[2]*b[1],a[2]*b[0]-a[0]*b[2],a[0]*b[1]-a[1]*b[0]};
}
float dot(const NativeVec3& a,const NativeVec3& b) {
    return a[0]*b[0]+a[1]*b[1]+a[2]*b[2];
}
NativeVec3 unit(NativeVec3 v) {
    const auto length=std::sqrt(dot(v,v));
    if(!std::isfinite(length)||length<=1.e-6f)throw std::invalid_argument("degenerate native voxel camera");
    for(auto& x:v)x/=length;
    return v;
}
}

NativeMatrix multiplyNativeMatrices(const NativeMatrix& a,const NativeMatrix& b) {
    NativeMatrix result{};
    for(size_t c=0;c<4;++c)for(size_t r=0;r<4;++r)for(size_t k=0;k<4;++k)
        result[4*c+r]+=a[4*k+r]*b[4*c+k];
    return result;
}

NativeEnvironmentInput nativeEnvironmentInput(const NativeVoxelScene& scene,float exposure) {
    const auto& weather=scene.weather;
    NativeEnvironmentInput input;
    input.anchor=scene.anchor;
    input.utcDate={weather.utcDate[0],weather.utcDate[1],weather.utcDate[2]};
    input.utcHours=weather.utcHours;input.timeSeconds=scene.timeSeconds;input.exposure=exposure;
    input.cloudCover=weather.cloudCover;input.humidity=weather.humidity;
    input.precipitation=std::clamp(weather.rainMmHour/40.f+weather.snowMmHour/8.f,0.f,1.f);
    input.rainMmHour=weather.rainMmHour;input.snowMmHour=weather.snowMmHour;
    input.windSpeedMps=weather.windSpeedMps;input.windAzimuthDegrees=weather.windAzimuthDegrees;
    input.visibilityM=weather.visibilityM;input.snowCover=weather.snowCover;
    input.fogHeightM=weather.fogHeightM;input.overcast=weather.overcast;
    input.cloudBaseM=weather.cloudBaseM;input.cloudTopM=weather.cloudTopM;
    input.surfaceWetness=weather.surfaceWetness;
    input.lightningActivity=weather.lightningActivity;
    return input;
}

NativeVoxelView nativePerspectiveView(NativeVec3 eye,NativeVec3 target,float angle,float aspect,float near,float far) {
    const auto horizontal=std::hypot(target[0]-eye[0],target[2]-eye[2]);
    const auto vertical=std::abs(target[1]-eye[1]);
    const NativeVec3 up=horizontal<=vertical*1.e-4f?NativeVec3{0,0,-1}:NativeVec3{0,1,0};
    return nativePerspectiveView(eye,target,up,angle,aspect,near,far);
}

NativeVoxelView nativePerspectiveView(NativeVec3 eye,NativeVec3 target,NativeVec3 referenceUp,
                                      float angle,float aspect,float near,float far) {
    if(!(std::isfinite(far)&&std::isfinite(aspect)&&angle>0.f&&angle<3.14f&&aspect>0.f&&near>0.f&&far>near))
        throw std::invalid_argument("invalid native voxel perspective");
    const auto forward=unit({target[0]-eye[0],target[1]-eye[1],target[2]-eye[2]});
    const auto right=unit(cross(forward,referenceUp));
    const auto up=cross(right,forward);
    NativeMatrix view{right[0],up[0],-forward[0],0, right[1],up[1],-forward[1],0,
        right[2],up[2],-forward[2],0, -dot(right,eye),-dot(up,eye),dot(forward,eye),1};
    const float f=1.f/std::tan(angle*.5f),z=near/(far-near);
    NativeMatrix projection{f/aspect,0,0,0, 0,-f,0,0, 0,0,z,-1, 0,0,z*far,0};
    NativeVoxelView result{multiplyNativeMatrices(projection,view)};
    result.eye=eye;
    return result;
}

const NativeSolidInstance* nativeSectionTarget(const NativeVoxelScene& scene,const NativeVoxelSection& section) {
    const auto found=std::find_if(scene.solids.begin(),scene.solids.end(),[&](const auto& solid) {
        return section.object.empty()?!solid.terrain:solid.object==section.object;
    });
    return found==scene.solids.end()?nullptr:&*found;
}

std::array<float,4> nativeSectionPlane(const NativeSolidInstance& solid,const NativeVoxelSection& section) {
    if(section.axis>=3||!std::isfinite(section.position)||section.position<0.f||section.position>1.f)
        throw std::invalid_argument("invalid voxel section plane");
    std::array<float,4> plane{};
    plane[section.axis]=section.reverse?-1.f:1.f;
    plane[3]=plane[section.axis]*(solid.origin[section.axis]+
        solid.cellSize*float(solid.dimensions[section.axis])*section.position);
    return plane;
}

std::array<float,4> nativePageSphere(const NativeGeometryPage& page) {
    if(page.vertices.empty())return {0,0,0,-1};
    auto low=page.vertices.front().position,high=low;
    for(const auto& vertex:page.vertices)for(size_t i=0;i<3;++i) {
        low[i]=std::min(low[i],vertex.position[i]); high[i]=std::max(high[i],vertex.position[i]);
    }
    const NativeVec3 center{(low[0]+high[0])*.5f,(low[1]+high[1])*.5f,(low[2]+high[2])*.5f};
    const float radius=std::hypot(high[0]-center[0],high[1]-center[1],high[2]-center[2]);
    return {center[0],center[1],center[2],std::nextafter(radius,std::numeric_limits<float>::infinity())};
}

uint32_t selectNativeGeometry(const NativeVoxelScene& scene,const NativeSurfaceDraw& draw,
                              const NativeVoxelView& view,uint32_t heightPixels) {
    if(draw.lod.front().geometry==UINT32_MAX||view.geometricErrorPixels<=0.f)return draw.geometry;
    const auto& bounds=scene.geometry.at(draw.geometry)->sphere;
    if(bounds[3]<0.f)return draw.geometry;
    const auto transform=multiplyNativeMatrices(view.viewProjection,draw.pose);
    const float centerW=transform[3]*bounds[0]+transform[7]*bounds[1]+transform[11]*bounds[2]+transform[15];
    const float nearestW=centerW-bounds[3]*std::hypot(transform[3],transform[7],transform[11]);
    if(nearestW<=1.e-3f)return draw.geometry;
    const float pixelsPerMetre=.5f*heightPixels*std::max(std::hypot(transform[0],transform[4],transform[8]),
        std::hypot(transform[1],transform[5],transform[9]))/nearestW;
    auto selected=draw.geometry;
    for(const auto& lod:draw.lod)
        if(lod.geometry!=UINT32_MAX&&lod.geometricErrorM*pixelsPerMetre<=view.geometricErrorPixels)selected=lod.geometry;
    return selected;
}

void validateNativeGeometryPage(const NativeGeometryPage& page) {
    if(page.vertices.empty()||page.vertices.size()>UINT32_MAX||page.indices.empty()||
       page.indices.size()>UINT32_MAX||page.indices.size()%3||!finite(page.sphere)||page.sphere[3]<-1.f||
       std::any_of(page.indices.begin(),page.indices.end(),[&](auto i){return i>=page.vertices.size();})||
       std::any_of(page.vertices.begin(),page.vertices.end(),[](const auto& v){
           return !finite(v.position)||!finite(v.normal)||!finite(v.uv);}))
        throw std::invalid_argument("invalid native voxel geometry page");
}

std::shared_ptr<const NativeTexturePage> publishNativeTexturePage(NativeTexturePage page) {
    validateNativeTexturePage(page);
    const auto content=detail::textureKey(page);
    auto* stored=new const NativeTexturePage(std::move(page));
    return std::shared_ptr<const NativeTexturePage>(stored,PublishedTextureOwner{stored,content});
}

detail::ContentKey detail::textureKey(const std::shared_ptr<const NativeTexturePage>& page) {
    const auto* owner=std::get_deleter<PublishedTextureOwner>(page);
    if(owner&&owner->page==page.get())return owner->content;
    return textureKey(*page);
}

void validateNativeTexturePage(const NativeTexturePage& texture) {
    if(!texture.width||!texture.height||texture.width>16384||texture.height>16384||
       texture.rgba.size()!=uint64_t(texture.width)*texture.height*4||
       texture.encoding>NativeTextureEncoding::Rgb9e5||texture.maximumMipLevels>15)
        throw std::invalid_argument("invalid native voxel texture page");
}

void validateNativeVoxelScene(const NativeVoxelScene& scene,bool validatePagePayloads) {
    if(!finite(scene.anchor)||!std::isfinite(scene.timeSeconds)||scene.geometry.size()>maxRecords||
       scene.textures.size()>maxRecords||scene.draws.size()>maxRecords)
        throw std::invalid_argument("invalid native voxel snapshot header");
    const auto& weather=scene.weather;
    const std::array quantities{weather.cloudCover,weather.rainMmHour,weather.snowMmHour,weather.humidity,
        weather.windSpeedMps,weather.windAzimuthDegrees,weather.visibilityM,weather.cloudBaseM,weather.cloudTopM,
        weather.surfaceWetness,weather.snowCover,weather.fogHeightM,weather.overcast,weather.lightningActivity};
    if(!finite(quantities)||!std::isfinite(weather.utcHours)||weather.utcHours<0.||weather.utcHours>=24.||
       weather.cloudTopM<=weather.cloudBaseM||weather.visibilityM<=0.f||weather.fogHeightM<=0.f||
       weather.lightningActivity<0.f||weather.lightningActivity>1.f)
        throw std::invalid_argument("invalid native voxel weather");
    if(scene.ocean) {
        const auto& water=*scene.ocean;
        if(!finite(std::array{water.meanHeightM,water.bottomM,water.halfExtentM,water.inverseEastRadius,
                water.inverseNorthRadius,water.windSpeedMps,water.windAzimuthDegrees})||
           !finite(water.meanSlope)||!finite(water.absorption)||!finite(water.scattering)||
           water.halfExtentM<=0.f||water.bottomM>=water.meanHeightM||water.windSpeedMps<0.f||
           water.inverseEastRadius<0.f||water.inverseNorthRadius<0.f||
           water.waves.size()>NativeSceneOcean::maximumWaves||!finite(water.currentMps)||
           water.wakes.size()>NativeSceneOcean::maximumWakes||water.foam.size()>NativeSceneOcean::maximumFoam)
            throw std::invalid_argument("invalid native scene ocean");
        for(const auto& wave:water.waves)if(!finite(std::array{wave.amplitudeM,wave.waveNumber,wave.east,wave.south})||
            !std::isfinite(wave.angularFrequency)||!std::isfinite(wave.phase)||wave.amplitudeM<0.f||wave.waveNumber<=0.f)
            throw std::invalid_argument("invalid native scene ocean harmonic");
        for(const auto& wake:water.wakes)
            if(!finite(wake.position)||!std::isfinite(wake.birthSeconds)||
               !finite(std::array{wake.amplitudeM,wake.widthM,wake.radialSpeedMps,wake.lifetimeSeconds,wake.waveNumber})||
               wake.amplitudeM<0.f||wake.widthM<=0.f||wake.radialSpeedMps<=0.f||
               wake.lifetimeSeconds<=0.f||wake.waveNumber<=0.f)
                throw std::invalid_argument("invalid native scene wake packet");
        for(const auto& foam:water.foam)
            if(!finite(foam.position)||!finite(foam.direction)||!std::isfinite(foam.birthSeconds)||
               !finite(std::array{foam.lengthM,foam.widthM,foam.strength,foam.lifetimeSeconds})||
               std::abs(std::hypot(foam.direction[0],foam.direction[1])-1.f)>.001f||
               foam.lengthM<=0.f||foam.widthM<=0.f||foam.strength<0.f||foam.strength>1.f||foam.lifetimeSeconds<=0.f)
                throw std::invalid_argument("invalid native scene foam deposit");
    }
    for(const auto& page:scene.geometry) {
        if(!page)throw std::invalid_argument("missing native voxel geometry page");
        if(validatePagePayloads)validateNativeGeometryPage(*page);
    }
    for(const auto& texture:scene.textures) {
        if(!texture)throw std::invalid_argument("missing native voxel texture page");
        if(validatePagePayloads)validateNativeTexturePage(*texture);
    }
    const auto hasTexture=[&](uint32_t index) {return index==UINT32_MAX||index<scene.textures.size();};
    for(const auto& draw:scene.draws) {
        if(draw.object.empty()||draw.object.size()>4096||draw.geometry>=scene.geometry.size()||
           !hasTexture(draw.texture)||!hasTexture(draw.normalTexture)||!hasTexture(draw.surfaceTexture)||
           !hasTexture(draw.emissiveTexture)||!finite(draw.pose)||!finite(draw.tint)||!finite(draw.surface)||
           !finite(draw.glassAttenuationColor)||!std::isfinite(draw.glassThicknessM)||!std::isfinite(draw.glassAttenuationDistanceM)||
           draw.glassThicknessM<0.f||draw.glassAttenuationDistanceM<0.f||
           std::any_of(draw.surface.begin(),draw.surface.end(),[](float x){return x<0.f||x>1.f;}))
            throw std::invalid_argument("invalid native voxel draw");
        float previous=0.f;
        for(const auto& lod:draw.lod) {
            if(lod.geometry==UINT32_MAX)continue;
            if(lod.geometry>=scene.geometry.size()||!std::isfinite(lod.geometricErrorM)||lod.geometricErrorM<=previous)
                throw std::invalid_argument("invalid native voxel geometry LOD");
            previous=lod.geometricErrorM;
        }
    }
    for(const auto& solid:scene.solids) {
        const size_t texels=solid.surfaceTexels?solid.surfaceTexels->size():0;
        const auto tiles=texels/NativeSolidInstance::texelsPerTile;
        if(texels%NativeSolidInstance::texelsPerTile||tiles>NativeSolidInstance::maximumSurfaceTiles)
            throw std::invalid_argument("invalid native surface color texel count");
        uint64_t pages=1;
        for(auto dimension:solid.dimensions) {
            if(!dimension||dimension>16384)throw std::invalid_argument("invalid native solid dimension");
            pages*=(dimension+NativeSolidPage::edge-1)/NativeSolidPage::edge;
        }
        if(solid.object.empty()||solid.object.size()>4096||!finite(solid.origin)||!finite(solid.pose)||
           !std::isfinite(solid.cellSize)||solid.cellSize<=0||pages>maxRecords||pages!=solid.pages.size())
            throw std::invalid_argument("invalid native solid instance");
        if(validatePagePayloads)for(const auto& page:solid.pages)if(page) {
            const auto validColor=[tiles](const NativeSolidCell& cell) {
                if(!(cell.surface&(NativeSolidCell::ColorPatch<<24u)))return true;
                if(!usesFineSurfaceColor(cell))return cell.emission<=tiles;
                return cell.emission&&(cell.emission-1u)%4u==0u&&uint64_t(cell.emission)+3u<=tiles;
            };
            for(const auto& cell:page->cells)if(!validSolidCell(cell)||!validColor(cell))
                throw std::invalid_argument("invalid native solid cell");
            validateSolidDisplay(*page);
            for(size_t index=solidPageCells;index<page->displayCells.size();index+=2)
                if(!validColor(page->displayCells[index]))throw std::invalid_argument("invalid native surface color tile");
        }
    }
}

void writeNativeVoxelScene(const std::filesystem::path& path,const NativeVoxelScene& scene) {
    validateNativeVoxelScene(scene);
    std::random_device entropy;
    auto temporary=path;
    temporary+=std::string(".part-")+std::to_string((uint64_t(entropy())<<32)|entropy());
    struct PartialFile {
        std::filesystem::path path;
        ~PartialFile(){std::error_code error;std::filesystem::remove(path,error);}
    } partial{temporary};
    Writer writer(temporary);
    const bool disturbances=scene.ocean&&(!scene.ocean->wakes.empty()||!scene.ocean->foam.empty());
    const bool storm=scene.weather.lightningActivity>0.f;
    const bool solids=storm||!scene.solids.empty();
    const bool modernSurface=std::any_of(scene.solids.begin(),scene.solids.end(),[](const auto& solid) {
        return std::any_of(solid.pages.begin(),solid.pages.end(),[](const auto& page) {
            return page&&(solidPageUsesFineSurfaceColor(*page)||pageHasContinuation(*page));
        });
    });
    const bool solidSurface=modernSurface||std::any_of(scene.solids.begin(),scene.solids.end(),[](const auto& solid) {
        return solid.surfaceTexels&&!solid.surfaceTexels->empty();
    });
    const bool solidDisplay=solidSurface||std::any_of(scene.solids.begin(),scene.solids.end(),[](const auto& solid) {
        return std::any_of(solid.pages.begin(),solid.pages.end(),[](const auto& page){return page&&!page->displayCells.empty();});
    });
    const bool solidMaterials=solidDisplay||std::any_of(scene.solids.begin(),scene.solids.end(),[](const auto& solid) {
        return std::any_of(solid.pages.begin(),solid.pages.end(),[](const auto& page){return page&&solidPageEmits(*page);});
    });
    writer.value(modernSurface?solidFineSurfaceMagic:solidSurface?solidSurfaceMagic:
        solidDisplay?solidDisplayMagic:solidMaterials?solidMaterialMagic:
        storm?stormMagic:solids?solidMagic:disturbances?magic:magicV4);
    writer.value(scene.revision);writer.value(scene.contentRevision);
    writer.value(scene.tick);writer.value(scene.timeSeconds);writer.value(scene.anchor);
    const auto& weather=scene.weather;
    writer.value(weather.utcDate);writer.value(weather.utcHours);
    writer.value(std::array{weather.cloudCover,weather.rainMmHour,weather.snowMmHour,weather.humidity,
        weather.windSpeedMps,weather.windAzimuthDegrees,weather.visibilityM,weather.cloudBaseM,weather.cloudTopM,
        weather.surfaceWetness,weather.snowCover,weather.fogHeightM,weather.overcast});
    if(storm||solidMaterials)writer.value(weather.lightningActivity);
    writer.value(uint32_t(scene.ocean.has_value()));
    if(scene.ocean) {
        const auto& water=*scene.ocean;
        writer.value(std::array{water.meanHeightM,water.bottomM,water.halfExtentM,water.inverseEastRadius,
            water.inverseNorthRadius,water.windSpeedMps,water.windAzimuthDegrees});
        writer.value(water.meanSlope);writer.value(water.absorption);writer.value(water.scattering);
        writer.value(uint32_t(water.waves.size()));
        for(const auto& wave:water.waves) {
            writer.value(std::array{wave.amplitudeM,wave.waveNumber,wave.east,wave.south});
            writer.value(wave.angularFrequency);writer.value(wave.phase);
        }
    }
    writer.value(uint32_t(scene.geometry.size()));
    for(const auto& page:scene.geometry){writer.vector(page->vertices);writer.vector(page->indices);}
    writer.value(uint32_t(scene.textures.size()));
    for(const auto& page:scene.textures) {
        writer.value(page->width);writer.value(page->height);writer.value(uint32_t(page->encoding));
        writer.value(page->maximumMipLevels);writer.vector(page->rgba);
    }
    writer.value(uint32_t(scene.draws.size()));
    for(const auto& draw:scene.draws) {
        writer.vector(draw.object);writer.value(draw.geometry);writer.value(draw.texture);
        writer.value(draw.pose);writer.value(draw.tint);
        writer.value(draw.normalTexture);writer.value(draw.surfaceTexture);writer.value(draw.emissiveTexture);
        writer.value(draw.surface);
        for(const auto& lod:draw.lod){writer.value(lod.geometry);writer.value(lod.geometricErrorM);}
        writer.value(uint32_t(draw.transparent));writer.value(draw.glassThicknessM);
        writer.value(draw.glassAttenuationDistanceM);writer.value(draw.glassAttenuationColor);
        writer.value(uint32_t(draw.terrain));
    }
    if(solids)writer.value(uint32_t(disturbances));
    if(disturbances) {
        const auto& water=*scene.ocean;
        const uint64_t before=writer.remaining;
        writer.value(water.currentMps);
        writer.value(uint32_t(water.wakes.size()));
        for(const auto& wake:water.wakes) {
            writer.value(std::array{wake.position[0],wake.position[1],wake.amplitudeM,wake.widthM,
                wake.radialSpeedMps,wake.lifetimeSeconds,wake.waveNumber});
            writer.value(wake.birthSeconds);
        }
        writer.value(uint32_t(water.foam.size()));
        for(const auto& foam:water.foam) {
            writer.value(std::array{foam.position[0],foam.position[1],foam.direction[0],foam.direction[1],
                foam.lengthM,foam.widthM,foam.strength,foam.lifetimeSeconds});
            writer.value(foam.birthSeconds);writer.value(foam.seed);
        }
        writer.value(before-writer.remaining);
    }
    if(solids) {
        writer.value(uint32_t(scene.solids.size()));
        for(const auto& solid:scene.solids) {
            writer.vector(solid.object);writer.value(solid.origin);writer.value(solid.dimensions);
            writer.value(solid.cellSize);writer.value(solid.pose);
            writer.value(uint32_t(solid.terrain)|(uint32_t(solid.glass)<<1));
            writer.value(uint32_t(solid.pages.size()));
            for(const auto& page:solid.pages) {
                writer.value(uint8_t(bool(page)));
                if(page)writeSolidPage(writer,*page,solidMaterials,solidDisplay);
            }
            if(solidSurface) {
                if(solid.surfaceTexels)writer.vector(*solid.surfaceTexels);
                else writer.value(uint32_t{0});
            }
        }
    }
    writer.out.close();
    if(!writer.out)throw std::runtime_error("native voxel snapshot flush failed");
    std::filesystem::rename(temporary,path);
}

NativeVoxelScene readNativeVoxelScene(const std::filesystem::path& path) {
    Reader reader(path);
    const auto signature=reader.value<ArchiveSignature>();
    const bool legacy=signature==magicV1;
    const bool modernSurface=signature==solidFineSurfaceMagic;
    const bool solidSurface=signature==solidSurfaceMagic||modernSurface;
    const bool solidDisplay=solidSurface||signature==solidDisplayMagic;
    const bool solidMaterials=solidDisplay||signature==solidMaterialMagic;
    const bool storm=signature==stormMagic||solidMaterials;
    const bool solids=storm||signature==solidMagic;
    const bool hasTerrainFlag=solids||signature==magic||signature==magicV4;
    if(!hasTerrainFlag&&signature!=magicV3&&signature!=magicV2&&!legacy)
        throw std::runtime_error("unsupported native voxel snapshot");
    const bool hasMedia=hasTerrainFlag||signature==magicV3;
    NativeVoxelScene scene;
    scene.revision=reader.value<uint64_t>();scene.contentRevision=reader.value<uint64_t>();
    scene.tick=reader.value<uint64_t>();scene.timeSeconds=reader.value<double>();
    scene.anchor=reader.value<decltype(scene.anchor)>();
    if(!legacy) {
        auto& weather=scene.weather;
        weather.utcDate=reader.value<decltype(weather.utcDate)>();weather.utcHours=reader.value<double>();
        const auto data=reader.value<std::array<float,13>>();
        weather.cloudCover=data[0];weather.rainMmHour=data[1];weather.snowMmHour=data[2];weather.humidity=data[3];
        weather.windSpeedMps=data[4];weather.windAzimuthDegrees=data[5];weather.visibilityM=data[6];
        weather.cloudBaseM=data[7];weather.cloudTopM=data[8];weather.surfaceWetness=data[9];weather.snowCover=data[10];
        weather.fogHeightM=data[11];weather.overcast=data[12];
        if(storm)weather.lightningActivity=reader.value<float>();
    }
    if(hasMedia) {
        const auto hasOcean=reader.value<uint32_t>();
        if(hasOcean>1u)throw std::runtime_error("invalid native scene ocean flag");
        if(hasOcean) {
            auto& water=scene.ocean.emplace();
            const auto data=reader.value<std::array<float,7>>();
            water.meanHeightM=data[0];water.bottomM=data[1];water.halfExtentM=data[2];water.inverseEastRadius=data[3];
            water.inverseNorthRadius=data[4];water.windSpeedMps=data[5];water.windAzimuthDegrees=data[6];
            water.meanSlope=reader.value<decltype(water.meanSlope)>();
            water.absorption=reader.value<NativeVec3>();water.scattering=reader.value<NativeVec3>();
            const auto count=reader.count(NativeSceneOcean::maximumWaves,32);
            water.waves.reserve(count);
            for(uint32_t i=0;i<count;++i) {
                const auto w=reader.value<std::array<float,4>>();
                water.waves.push_back({w[0],w[1],w[2],w[3],reader.value<double>(),reader.value<double>()});
            }
        }
    }
    const auto geometryCount=reader.count(maxRecords,8);
    scene.geometry.reserve(geometryCount);
    for(uint32_t i=0;i<geometryCount;++i) {
        NativeGeometryPage page{reader.vector<NativeSurfaceVertex>(),reader.vector<uint32_t>()};
        page.sphere=nativePageSphere(page);
        scene.geometry.push_back(std::make_shared<const NativeGeometryPage>(std::move(page)));
    }
    const auto textureCount=reader.count(maxRecords,12);
    scene.textures.reserve(textureCount);
    for(uint32_t i=0;i<textureCount;++i) {
        const auto width=reader.value<uint32_t>(),height=reader.value<uint32_t>();
        if(!width||!height||width>16384||height>16384)throw std::runtime_error("invalid native voxel texture extent");
        const auto encoding=legacy?NativeTextureEncoding::Srgb:NativeTextureEncoding(reader.value<uint32_t>());
        const uint32_t levels=hasMedia?reader.value<uint32_t>():0u;
        scene.textures.push_back(std::make_shared<const NativeTexturePage>(NativeTexturePage{
            width,height,reader.vector<uint8_t>(uint64_t(width)*height*4),encoding,levels}));
    }
    const auto drawCount=reader.count(maxRecords,legacy?92:160);
    scene.draws.reserve(drawCount);
    for(uint32_t i=0;i<drawCount;++i) {
        const auto name=reader.vector<char>(4096);
        NativeSurfaceDraw draw;
        draw.object.assign(name.begin(),name.end());draw.geometry=reader.value<uint32_t>();
        draw.texture=reader.value<uint32_t>();draw.pose=reader.value<NativeMatrix>();
        draw.tint=reader.value<decltype(draw.tint)>();
        if(!legacy) {
            draw.normalTexture=reader.value<uint32_t>();draw.surfaceTexture=reader.value<uint32_t>();
            draw.emissiveTexture=reader.value<uint32_t>();draw.surface=reader.value<decltype(draw.surface)>();
            for(auto& lod:draw.lod){lod.geometry=reader.value<uint32_t>();lod.geometricErrorM=reader.value<float>();}
            const auto transparent=reader.value<uint32_t>();
            if(transparent>1)throw std::runtime_error("invalid native voxel transparency mode");
            draw.transparent=transparent!=0;draw.glassThicknessM=reader.value<float>();
            draw.glassAttenuationDistanceM=reader.value<float>();draw.glassAttenuationColor=reader.value<NativeVec3>();
        }
        if(hasTerrainFlag) {
            const auto terrain=reader.value<uint32_t>();
            if(terrain>1)throw std::runtime_error("invalid native terrain flag");
            draw.terrain=terrain!=0;
        } else draw.terrain=draw.object.starts_with("earth/");
        scene.draws.push_back(std::move(draw));
    }
    const auto disturbances=solids?reader.value<uint32_t>():uint32_t(signature==magic);
    if(disturbances>1)throw std::runtime_error("invalid native ocean disturbance flag");
    if(disturbances) {
        if(!scene.ocean)throw std::runtime_error("native ocean disturbances require a water body");
        const auto payloadSize=reader.remaining;
        auto& water=*scene.ocean;
        water.currentMps=reader.value<std::array<float,2>>();
        const auto wakes=reader.count(NativeSceneOcean::maximumWakes,wakeBytes);
        water.wakes.reserve(wakes);
        for(uint32_t i=0;i<wakes;++i) {
            const auto data=reader.value<std::array<float,7>>();
            water.wakes.push_back({{data[0],data[1]},reader.value<double>(),data[2],data[3],data[4],data[5],data[6]});
        }
        const auto deposits=reader.count(NativeSceneOcean::maximumFoam,foamBytes);
        water.foam.reserve(deposits);
        for(uint32_t i=0;i<deposits;++i) {
            const auto data=reader.value<std::array<float,8>>();
            const double birth=reader.value<double>();
            const uint32_t seed=reader.value<uint32_t>();
            water.foam.push_back({{data[0],data[1]},{data[2],data[3]},birth,data[4],data[5],data[6],data[7],seed});
        }
        const auto consumed=payloadSize-reader.remaining;
        if(consumed!=reader.value<uint64_t>())
            throw std::runtime_error("invalid native ocean disturbance trailer size");
    }
    if(solids) {
        const auto count=reader.count(maxRecords,100);
        scene.solids.reserve(count);
        for(uint32_t i=0;i<count;++i) {
            NativeSolidInstance solid;
            const auto name=reader.vector<char>(4096);
            solid.object.assign(name.begin(),name.end());
            solid.origin=reader.value<NativeVec3>();solid.dimensions=reader.value<decltype(solid.dimensions)>();
            solid.cellSize=reader.value<float>();solid.pose=reader.value<NativeMatrix>();
            const auto flags=reader.value<uint32_t>();
            if(flags>3)throw std::runtime_error("invalid native solid status");
            solid.terrain=bool(flags&1u);solid.glass=bool(flags&2u);
            const auto pages=reader.count(maxRecords,1);
            solid.pages.resize(pages);
            for(auto& page:solid.pages) {
                const auto present=reader.value<uint8_t>();
                if(present>1)throw std::runtime_error("invalid native solid page flag");
                if(present)page=readSolidPage(reader,solidMaterials,solidDisplay,modernSurface);
            }
            if(solidSurface) {
                auto data=reader.vector<uint32_t>(NativeSolidInstance::maximumSurfaceTiles*NativeSolidInstance::texelsPerTile);
                if(!data.empty())solid.surfaceTexels=std::make_shared<const std::vector<uint32_t>>(std::move(data));
            }
            scene.solids.push_back(std::move(solid));
        }
    }
    reader.in.verify();
    if(reader.remaining)throw std::runtime_error("unexpected trailing native voxel snapshot bytes");
    validateNativeVoxelScene(scene);
    return scene;
}

}
