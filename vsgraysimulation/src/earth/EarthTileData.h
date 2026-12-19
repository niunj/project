#pragma once
// Shared decoder and per-process caches for physical terrain and view streaming.
// Named namespace + inline functions keep one LRU per source type across callers.
#include "EarthSourcePaths.h"
#include "EarthRasterDrivers.h"
#include <nlohmann/json.hpp>
#include <optional>
#include <tuple>
#include <cstdint>
#include <array>
#include <memory>
#include <vector>
#include <string_view>
#include <algorithm>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <set>
#include <cmath>
#include <filesystem>
#include <limits>
#include <list>
#include <map>
#include <mutex>
#include <numbers>
#include <fstream>
#include <future>
#include <atomic>
#include <stdexcept>
#if defined(__linux__)
#include <sys/stat.h>
#endif

namespace vsgraysim::earth::tiles {
using json=nlohmann::json;
namespace fs=std::filesystem;
using Key=std::array<int,3>;
constexpr double inf=std::numeric_limits<double>::infinity();
inline int integer(const json& j,int lo,int hi,const char* name) {
    if(!j.is_number_integer() || j.get<double>()<lo || j.get<double>()>hi)
        throw std::invalid_argument(std::string("invalid tiled terrain ")+name);
    return j.get<int>();
}
inline void replace(std::string& s,const std::string& token,int n) {
    auto p=s.find(token);
    if(p!=s.npos) s.replace(p,token.size(),std::to_string(n));
}
inline uint64_t digest(std::string_view bytes) {
    uint64_t value=14695981039346656037ULL;
    for(unsigned char byte:bytes) {value^=byte;value*=1099511628211ULL;}
    return value;
}
inline std::string tileName(const Key& k) {
    return std::to_string(k[0])+"/"+std::to_string(k[1])+"/"+std::to_string(k[2]);
}
struct Source {
    std::string uri;
    int level;
    explicit Source(const json& j,const std::string& path):
        uri(resolveUri(j.at("uri"),path)),level(integer(j.at("max_level"),0,22,"source LOD")) {
        if(uri.find("{z}")==uri.npos || uri.find("{x}")==uri.npos ||
           ((uri.find("{y}")==uri.npos)==(uri.find("{-y}")==uri.npos)))
            throw std::invalid_argument("global-geodetic source requires z, x and one y placeholder");
    }
    std::string tilePath(const Key& index) const {
        auto result=uri;
        replace(result,"{z}",index[0]); replace(result,"{x}",index[1]);
        replace(result,"{y}",index[2]); replace(result,"{-y}",(1<<index[0])-1-index[2]);
        return result;
    }
};
// mtime alone cannot distinguish replacement with a timestamp-preserving copy.
struct FileVersion {
    uintmax_t size=0,inode=0;
    int64_t time=0,ns=0;
    auto key() const {return std::make_tuple(size,inode,time,ns);}
    bool operator==(const FileVersion& other) const {return key()==other.key();}
    static FileVersion read(const std::string& path) {
#if defined(__linux__)
        struct stat st{};
        if(::stat(path.c_str(),&st)!=0) return {};
        return {uintmax_t(st.st_size),st.st_ino,st.st_ctim.tv_sec,st.st_ctim.tv_nsec};
#else
        if(!fs::is_regular_file(path)) return {};
        return {fs::file_size(path),0,fs::last_write_time(path).time_since_epoch().count(),0};
#endif
    }
};
struct RasterTile {
    std::string path;
    std::array<FileVersion,3> versions;
    std::array<FileVersion,3> fingerprint() const {
        return {FileVersion::read(path),FileVersion::read(path+".msk"),FileVersion::read(path+".aux.xml")};
    }
    std::optional<uint64_t> expected;
    int divisor,x,y;
    RasterTile(const Source& source,Key key,const json* catalog=nullptr) {
        for(int z=std::min(source.level,key[0]);z>=0;--z) {
            divisor=1<<(key[0]-z);
            x=key[1]%divisor; y=key[2]%divisor;
            if(catalog) {
                const auto it=catalog->find(tileName({z,key[1]/divisor,key[2]/divisor}));
                if(it==catalog->end()) continue;
                expected=it->get<uint64_t>();
            }
            path=source.tilePath({z,key[1]/divisor,key[2]/divisor});
            if(fs::is_regular_file(path)) {
                versions=fingerprint(); return;
            }
            if(expected) throw std::runtime_error("missing catalogued volume tile: "+path);
        }
        throw std::runtime_error("missing tiled terrain coverage: "+path);
    }
    bool stable() const {return versions==fingerprint();}
    auto identity() const {return std::tie(path,versions,divisor,x,y);}
};
// Only decode the source window containing the requested child, with an extra
// sample for bilinear elevation interpolation. Imagery is sampled at pixel centres.
#if VSGRAYSIM_EARTH_RASTER
enum class RasterSampling { ImageryCenters, ElevationCenters, ElevationVertices };

inline std::vector<float> readBand(GDALRasterBandH band,const RasterTile& tile,int n,RasterSampling sampling) {
    if(!band) throw std::runtime_error("raster band missing: "+tile.path);
    const int sx=GDALGetRasterBandXSize(band),sy=GDALGetRasterBandYSize(band);
    if(sx<2 || sy<2 || sx>4096 || sy>4096) throw std::runtime_error("unsupported TMS tile size");
    auto coordinate=[&](int i,int sub,int size) {
        const double point=sampling==RasterSampling::ElevationVertices?double(i)/(n-1):(i+.5)/n;
        const double u=(sub+point)/tile.divisor;
        return std::clamp(sampling==RasterSampling::ImageryCenters?u*size-.5:u*(size-1),0.,double(size-1));
    };
    int x0=int(coordinate(0,tile.x,sx)),y0=int(coordinate(0,tile.y,sy));
    int w=int(std::ceil(coordinate(n-1,tile.x,sx)))-x0+1,h=int(std::ceil(coordinate(n-1,tile.y,sy)))-y0+1;
    std::vector<float> pixels(size_t(w)*h),result(n*n);
    if(GDALRasterIO(band,GF_Read,x0,y0,w,h,pixels.data(),w,h,GDT_Float32,0,0)!=CE_None)
        throw std::runtime_error("failed to read raster window: "+tile.path);
    std::vector<uint8_t> mask;
    if(GDALGetMaskFlags(band)!=GMF_ALL_VALID) {
        mask.resize(pixels.size());
        if(GDALRasterIO(GDALGetMaskBand(band),GF_Read,x0,y0,w,h,mask.data(),w,h,GDT_Byte,0,0)!=CE_None)
            throw std::runtime_error("unreadable terrain validity mask");
    }
    int scaled=0,offsetted=0;
    const double scale=GDALGetRasterScale(band,&scaled),offset=GDALGetRasterOffset(band,&offsetted);
    for(int j=0;j<n;++j) for(int i=0;i<n;++i) {
        double x=coordinate(i,tile.x,sx)-x0,y=coordinate(j,tile.y,sy)-y0;
        int a=int(x),b=int(y);
        double v=0;
        for(int dy=0;dy<=1;++dy) for(int dx=0;dx<=1;++dx) {
            double weight=(dx?x-a:1-(x-a))*(dy?y-b:1-(y-b));
            if(weight==0) continue;
            int k=std::min(b+dy,h-1)*w+std::min(a+dx,w-1);
            if(!std::isfinite(pixels[k]) || (!mask.empty()&&!mask[k]))
                throw std::runtime_error("NoData in requested terrain tile: "+tile.path);
            v+=pixels[k]*weight;
        }
        result[j*n+i]=v*(scaled?scale:1)+(offsetted?offset:0);
    }
    return result;
}
// A partially inherited RGB tile often needs all three channels at exactly
// the same subwindow. Decode the interleaved bytes once. Retain the same
// double-precision bilinear weights and half-up rounding as readBand.
inline bool resampleByteRgb(GDALDatasetH rgb,const RasterTile& tile,int n,std::vector<uint8_t>& rgba) {
    const int sx=GDALGetRasterXSize(rgb),sy=GDALGetRasterYSize(rgb);
    if(sx<2||sy<2||sx>4096||sy>4096)return false;
    struct Tap {int left,right;double u;};
    const auto axis=[&](int size,int sub,int& first,int& count) {
        const auto coord=[&](int i) {
            return std::clamp((sub+(i+.5)/n)/tile.divisor*size-.5,0.,double(size-1));
        };
        first=int(coord(0));
        count=int(std::ceil(coord(n-1)))-first+1;
        std::vector<Tap> taps(n);
        for(int i=0;i<n;++i) {
            const double pos=coord(i)-first;
            taps[i]={int(pos),std::min(count-1,int(pos)+1),pos-int(pos)};
        }
        return taps;
    };
    int x,y,w,h;
    const auto xs=axis(sx,tile.x,x,w),ys=axis(sy,tile.y,y,h);
    if(size_t(w)*h>1024u*1024u)return false;
    std::vector<uint8_t> pixels(3u*w*h);
    int bands[]{1,2,3};
    if(GDALDatasetRasterIO(rgb,GF_Read,x,y,w,h,pixels.data(),w,h,GDT_Byte,3,bands,3,3*w,1)!=CE_None)
        throw std::runtime_error("cannot read geodetic RGB window: "+tile.path);
    auto* dst=rgba.data();
    for(const auto& row:ys) {
        const auto* top=pixels.data()+3*row.left*w;
        const auto* bottom=pixels.data()+3*row.right*w;
        for(const auto& col:xs) {
            const auto l=3*col.left,r=3*col.right;
            const double tl=(1-col.u)*(1-row.u),tr=col.u*(1-row.u),bl=(1-col.u)*row.u,br=col.u*row.u;
            for(int c=0;c<3;++c) {
                const double value=top[l+c]*tl+top[r+c]*tr+bottom[l+c]*bl+bottom[r+c]*br;
                dst[c]=uint8_t(value+.5);
            }
            dst+=4;
        }
    }
    return true;
}
struct Dataset {
    GDALDatasetH handle;
    explicit Dataset(const std::string& path):handle(GDALOpen(path.c_str(),GA_ReadOnly)) {
        if(!handle) throw std::runtime_error("cannot open "+path);
    }
    ~Dataset(){GDALClose(handle);}
};
struct Block {
    RasterTile dem,image;
    int cells,texels,dem_pixels,image_pixels;
    RasterSampling elevationSampling;
    std::vector<float> heights;
    std::vector<uint8_t> rgba;
    Block(RasterTile d,RasterTile im,int n,int t,RasterSampling sampling)
        :dem(std::move(d)),image(std::move(im)),cells(n),texels(t),elevationSampling(sampling) {
        Dataset elevation(dem.path),rgb(image.path);
        dem_pixels=std::min(GDALGetRasterXSize(elevation.handle),GDALGetRasterYSize(elevation.handle))-1;
        image_pixels=std::min(GDALGetRasterXSize(rgb.handle),GDALGetRasterYSize(rgb.handle));
        heights=readBand(GDALGetRasterBand(elevation.handle,1),dem,n,elevationSampling);
        rgba.assign(4*t*t,255);
        if(GDALGetRasterCount(rgb.handle)<3) throw std::runtime_error("terrain imagery requires RGB bands");
        bool plain=true;
        GDALRasterBandH checkedMask=nullptr;
        for(int c=0;c<3;++c) {
            auto band=GDALGetRasterBand(rgb.handle,c+1);
            if(GDALGetRasterDataType(band)!=GDT_Byte) throw std::runtime_error("terrain imagery requires 8-bit RGB");
            int scaled=0,offset=0;
            const double scale=GDALGetRasterScale(band,&scaled),bias=GDALGetRasterOffset(band,&offset);
            plain=plain&&(!scaled||scale==1.)&&(!offset||bias==0.);
            if(plain&&GDALGetMaskFlags(band)!=GMF_ALL_VALID) {
                // RGBA orthophotos often declare an alpha validity mask even
                // for fully covered tiles. Check shared masks just once. Holes
                // retain the window-aware NoData and ancestor fallback path.
                auto mask=GDALGetMaskBand(band);
                const int w=GDALGetRasterXSize(rgb.handle),h=GDALGetRasterYSize(rgb.handle);
                if(!mask||w<2||h<2||w>512||h>512)plain=false;
                else if(mask!=checkedMask) {
                    std::vector<uint8_t> valid(size_t(w)*h);
                    plain=GDALRasterIO(mask,GF_Read,0,0,w,h,valid.data(),w,h,GDT_Byte,0,0)==CE_None&&
                        std::find(valid.begin(),valid.end(),uint8_t(0))==valid.end();
                    checkedMask=mask;
                }
            }
        }
        if(plain&&image.divisor==1&&GDALGetRasterXSize(rgb.handle)==t&&GDALGetRasterYSize(rgb.handle)==t) {
            int bands[]{1,2,3};
            if(GDALDatasetRasterIO(rgb.handle,GF_Read,0,0,t,t,rgba.data(),t,t,GDT_Byte,3,bands,4,4*t,1)!=CE_None)
                throw std::runtime_error("cannot decode geodetic RGB tile: "+image.path);
            return;
        }
        if(plain&&resampleByteRgb(rgb.handle,image,t,rgba))return;
        for(int c=0;c<3;++c) {
            auto band=GDALGetRasterBand(rgb.handle,c+1);
            auto values=readBand(band,image,t,RasterSampling::ImageryCenters);
            for(size_t i=0;i<values.size();++i) rgba[4*i+c]=uint8_t(std::clamp(std::lround(values[i]),0L,255L));
        }
    }
};
inline std::shared_ptr<const Block> block(const Source& dem,const Source& image,Key key,int n,int tex,size_t& hits,
        RasterSampling sampling=RasterSampling::ElevationCenters) {
    RasterTile d(dem,key),im(image,key);
    static std::mutex mutex;
    static std::list<std::shared_ptr<const Block>> cache;
    auto findCached=[&]() -> std::shared_ptr<const Block> {
        for(auto it=cache.begin();it!=cache.end();++it) {
            const auto& value=**it;
            if(value.cells==n && value.texels==tex && value.elevationSampling==sampling &&
               value.dem.identity()==d.identity() && value.image.identity()==im.identity()) {
                auto result=*it;
                cache.splice(cache.begin(),cache,it);
                ++hits;
                return result;
            }
        }
        return {};
    };
    {
        std::lock_guard lock(mutex);
        if(auto result=findCached()) return result;
    }
    auto value=std::make_shared<Block>(d,im,n,tex,sampling);
    if(!d.stable()||!im.stable()) throw std::runtime_error("terrain raster changed during decoding");
    std::lock_guard lock(mutex);
    if(auto result=findCached()) return result;
    cache.push_front(value);
    if(cache.size()>64) cache.pop_back();
    return value;
}
#endif
// A palette entry owns the occupied half-open radial intervals and surface colour
// of a column. Tile payloads and the decoded cache are independent of the anchor.
struct VolumeTile {
    using Column=std::vector<std::array<int,2>>;
    struct Profile {
        Column runs;
        std::array<uint8_t,3> rgb;
    };
    int side,texture_side=0;
    double dem_spacing=0,image_spacing=0;
    std::vector<uint8_t> texture;
    std::vector<Profile> palette;
    std::vector<int> columns;

    VolumeTile(const RasterTile& file,const Key& key,double quantum) {
        if(file.versions[0].size>4*1024*1024) throw std::runtime_error("oversized volume tile: "+file.path);
        std::ifstream stream(file.path,std::ios::binary);
        std::string bytes((std::istreambuf_iterator<char>(stream)),{});
        if(file.expected && digest(bytes)!=*file.expected) throw std::runtime_error("volume tile differs from published catalog: "+file.path);
        json tile=json::parse(bytes);
        int sourceLevel=key[0];
        for(int scale=file.divisor;scale>1;scale/=2) --sourceLevel;
        if(tile.at("tile")!=Key{sourceLevel,key[1]/file.divisor,key[2]/file.divisor})
            throw std::runtime_error("misaddressed volume tile: "+file.path);
        side=integer(tile.at("side"),1,256,"volume tile side");
        dem_spacing=tile.value("dem_spacing_m",0.);
        image_spacing=tile.value("imagery_spacing_m",0.);
        if(!std::isfinite(dem_spacing) || dem_spacing<0 || !std::isfinite(image_spacing) || image_spacing<0)
            throw std::invalid_argument("invalid native tile sampling metadata");
        if(tile.contains("texture_rgb") || tile.contains("texture_side")) {
            texture_side=integer(tile.at("texture_side"),1,256,"texture side");
            const auto& bytes=tile.at("texture_rgb").get_ref<const std::string&>();
            if(bytes.size()!=size_t(texture_side*texture_side*6)) throw std::invalid_argument("incorrect native RGB payload length");
            auto digit=[](char c) {
                if(c>='0' && c<='9') return c-'0';
                if(c>='a' && c<='f') return c-'a'+10;
                throw std::invalid_argument("invalid hex RGB payload");
            };
            for(size_t i=0;i<bytes.size();i+=2) texture.push_back(uint8_t(16*digit(bytes[i])+digit(bytes[i+1])));
        }
        const auto& profiles=tile.at("profiles");
        if(!profiles.is_array() || profiles.empty() || profiles.size()>65536) throw std::invalid_argument("invalid voxel profiles");
        for(const auto& entry:profiles) {
            Profile profile;
            const auto& rgb=entry.at("rgb");
            if(!rgb.is_array() || rgb.size()!=3) throw std::invalid_argument("invalid voxel RGB");
            for(int c=0;c<3;++c) profile.rgb[c]=uint8_t(integer(rgb[c],0,255,"colour"));
            const auto& runs=entry.at("runs");
            if(!runs.is_array() || runs.size()>32) throw std::invalid_argument("invalid voxel runs");
            for(const auto& run:runs) {
                if(!run.is_array() || run.size()!=2) throw std::invalid_argument("expected voxel [bottom,top) interval");
                const int lo=integer(run[0],-100000000,100000000,"bottom"),hi=integer(run[1],-100000000,100000000,"top");
                if(lo>=hi || (!profile.runs.empty() && lo<=profile.runs.back()[1]) ||
                   std::abs(lo*quantum)>100000 || std::abs(hi*quantum)>100000)
                    throw std::invalid_argument("noncanonical or out of range voxel runs");
                profile.runs.push_back({lo,hi});
            }
            palette.push_back(std::move(profile));
        }
        const auto& indices=tile.at("columns");
        if(!indices.is_array() || indices.size()!=size_t(side*side)) throw std::invalid_argument("wrong voxel column count");
        for(const auto& id:indices) columns.push_back(integer(id,0,int(palette.size())-1,"profile index"));
        if(!file.stable()) throw std::runtime_error("volume tile changed during loading: "+file.path);
    }
    static size_t offset(const RasterTile& file,int x,int y,int n,int side) {
        const auto coord=[&](int sub,int i) {
            return int(((int64_t(sub)*2*n+2*i+1)*side)/(int64_t(file.divisor)*2*n));
        };
        return coord(file.y,y)*side+coord(file.x,x);
    }
    const Profile& sample(const RasterTile& file,int x,int y,int n) const {
        return palette[columns[offset(file,x,y,n,side)]];
    }
    const uint8_t* color(const RasterTile& file,int x,int y,int n) const {
        if(texture.empty()) return sample(file,x,y,n).rgb.data();
        return texture.data()+3*offset(file,x,y,n,texture_side);
    }

};
inline std::shared_ptr<const VolumeTile> volumeTile(const RasterTile& file,const Key& key,double quantum,size_t& hits) {
    using CacheKey=std::tuple<std::string,FileVersion,Key,double,std::optional<uint64_t>>;
    const Key parent{key[0]-int(std::log2(file.divisor)),key[1]/file.divisor,key[2]/file.divisor};
    const CacheKey identity{file.path,file.versions[0],parent,quantum,file.expected};
    static std::mutex mutex;
    static std::list<std::pair<CacheKey,std::shared_ptr<const VolumeTile>>> cache;
    auto find=[&]() -> std::shared_ptr<const VolumeTile> {
        for(auto it=cache.begin();it!=cache.end();++it) if(it->first==identity) {
            auto value=it->second;cache.splice(cache.begin(),cache,it);++hits;return value;
        }
        return {};
    };
    { std::lock_guard lock(mutex); if(auto cached=find()) return cached; }
    auto tile=std::make_shared<VolumeTile>(file,key,quantum);
    std::lock_guard lock(mutex);
    if(auto cached=find()) return cached;
    cache.emplace_front(identity,tile);
    if(cache.size()>64) cache.pop_back();
    return tile;
}

}
