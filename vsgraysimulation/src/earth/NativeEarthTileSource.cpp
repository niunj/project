#include "EarthTileData.h"
#include <vsgraysim/earth/NativeEarthTileSource.h>
#include <vsgraysim/render/NativeEarthCharts.h>
#include <vsgraysim/task_runtime/TaskExecutor.h>

namespace vsgraysim::earth {
namespace {
using namespace tiles;
const json nativeRasterLayer(const json& map,std::string_view type) {
    const auto& layers=map.at("layers");
    for(const auto& layer:layers) {
        if(layer.value("type",std::string())==type) {
            if(layer.value("profile",std::string())!="global-geodetic")
                throw std::invalid_argument("native Earth requires a global-geodetic TMS profile");
            return {{"uri",layer.at("uri")},{"max_level",layer.at("maxLevel")}};
        }
    }
    throw std::invalid_argument("native Earth TMS layer missing: "+std::string(type));
}

class GeodeticNativeTileSource final : public render::NativeEarthTileSource {
    using Address=render::NativeEarthAddress;
    using Tile=render::NativeEarthTile;
    using TilePtr=std::shared_ptr<const Tile>;
    using Clock=std::chrono::steady_clock;
    struct Resident {TilePtr tile;std::list<Address>::iterator lru;};
public:
    ~GeodeticNativeTileSource() override {
        // Pool futures do not join on destruction. Reads borrow this catalog.
        {
            std::lock_guard lock(workerMutex_);
            queued_.clear();
        }
        for(auto& job:workers_)if(job.valid())job.wait();
    }
    explicit GeodeticNativeTileSource(const fs::path& path) {
        if(fs::file_size(path)>32*1024*1024)throw std::invalid_argument("native Earth catalog exceeds size limit");
        json map;
        std::ifstream(path)>>map;
        const auto kind=map.value("format",std::string());
        const auto settings=map.value("earth",json::object());
        const auto datum=settings.value("vertical_datum",std::string());
        if(datum!="ellipsoidal"&&datum!="EPSG:4979"&&datum!="WGS84_ELLIPSOID"&&
           !(datum=="unknown"&&settings.value("provenance_assumed",false)))
            throw std::invalid_argument("native Earth requires declared ellipsoidal heights or an explicit assumption");
        cells_=integer(map.value("cells_per_tile",json(32)),2,32,"native cells");
        texels_=integer(map.value("texels_per_tile",json(128)),2,128,"native texels");
        quantum_=map.value("vertical_step_m",1.);
        if(!std::isfinite(quantum_)||quantum_<=0.||quantum_>10000.)throw std::invalid_argument("invalid native Earth height quantum");
        if(kind=="voxel-geodetic-volume-v1") {
            volume_.emplace(map.at("tiles"),path.string());
            catalog_=map.value("orbital_catalog",json::object());
            if(!catalog_.is_object())throw std::invalid_argument("invalid native Earth volume catalog");
            maxLevel_=volume_->level;
        } else {
#if VSGRAYSIM_EARTH_RASTER
            texels_=integer(settings.value("native_imagery_texels",json(texels_)),2,512,"native raster imagery texels");
            const bool geodetic=kind=="voxel-geodetic-v1";
            if(geodetic&&map.value("profile",std::string())!="global-geodetic")
                throw std::invalid_argument("invalid voxel-geodetic Earth datum profile");
            dem_.emplace(geodetic?map.at("dem"):nativeRasterLayer(map,"TMSElevation"),path.string());
            imagery_.emplace(geodetic?map.at("imagery"):nativeRasterLayer(map,"TMSImage"),path.string());
            if(const auto context=settings.find("native_imagery_overlay");context!=settings.end()) {
                survey_.emplace(*context,path.string());
                surveyMin_=integer(context->at("min_level"),0,survey_->level,"survey minimum LOD");
                surveyTexels_=integer(context->at("texels_per_tile"),2,512,"survey texels");
                surveyFallbackOnly_=context->value("fallback_only",false);
            }
            detail::registerEarthRasterDrivers();
            maxLevel_=std::max(dem_->level,imagery_->level);
#else
            throw std::invalid_argument("raster catalogs require the GDAL import adapter");
#endif
        }
        const int requested=settings.value("max_lod",int(maxLevel_));
        if(requested<0||requested>22)throw std::invalid_argument("invalid native Earth maximum LOD");
        maxLevel_=std::min(maxLevel_,uint32_t(requested));
        maximumResident_=size_t(integer(settings.value("native_resident_tiles",256),64,2048,"native resident tiles"));
        if(const auto envelope=settings.find("native_height_bounds_m");envelope!=settings.end()) {
            const auto range=envelope->get<std::array<double,2>>();
            if(!std::isfinite(range[0])||!std::isfinite(range[1])||range[0]>=range[1]||
               range[0]<-100000.||range[1]>100000.)
                throw std::invalid_argument("invalid native Earth elevation envelope");
            heightEnvelope_=range;
        }
        if(const auto highDetail=settings.find("native_high_detail");highDetail!=settings.end()) {
            fallbackMaxLevel_=uint32_t(integer(highDetail->at("fallback_max_level"),0,22,"native fallback level"));
            const auto bounds=highDetail->at("bounds").get<std::array<double,4>>();
            if(!(bounds[0]>=-180&&bounds[2]<=180&&bounds[0]<bounds[2]&&bounds[1]>=-90&&bounds[3]<=90&&bounds[1]<bounds[3]))
                throw std::invalid_argument("invalid native Earth high detail bounds");
            detailedRegion_=render::NativeEarthRegion{bounds[3],bounds[1],bounds[0],bounds[2]};
            flattenedSeaToleranceM_=highDetail->value("flattened_sea_tolerance_m",0.f);
            if(!std::isfinite(flattenedSeaToleranceM_)||flattenedSeaToleranceM_<0.f||flattenedSeaToleranceM_>1.f)
                throw std::invalid_argument("invalid flattened survey sea tolerance");
            imageryEdgeM_=highDetail->value("imagery_edge_blend_m",0.);
            if(!std::isfinite(imageryEdgeM_)||imageryEdgeM_<0.||imageryEdgeM_>100000.)
                throw std::invalid_argument("invalid imagery edge blend width");
            if(imageryEdgeM_>0.)
                imageryContextLevel_=integer(highDetail->at("imagery_context_level"),0,22,"imagery context level");
        }
        generation_=digest(path.string()+map.dump());
        for(uint32_t x=0;x<2;++x) {
            const Address root{0,x,0};
            auto tile=read(root);
            generation_^=tile->revision+0x9e3779b97f4a7c15ULL+(generation_<<6)+(generation_>>2);
            residents_.emplace(root,Resident{std::move(tile),lru_.end()});
        }
    }

    uint32_t maxLevel() const override {return maxLevel_;}
    uint64_t generation() const override {return generation_;}
    bool immutableGeneration() const override {return true;}
    void enableColumnPreparation() override {chartPreparation_.store(true,std::memory_order_relaxed);}
    bool usesDefaultLodError() const override {return true;}
    void retainWorkingSet(const std::vector<Address>& pages) override {
        std::lock_guard lock(mutex_);
        // Soft protection only. Recently drawn tiles still win against
        // speculation, and eviction always obeys the hard catalog limit.
        hot_.clear();
        for(auto key:pages)if(key.level&&hot_.size()<maximumResident_*3/4)hot_.insert(key);
    }
    void prefetchPage(Address address,double priority) override {
        request(address,-1./(1.+std::max(0.,priority)));
    }
    std::optional<std::array<double,2>> heightBounds(Address) const override {return heightEnvelope_;}
    bool mayRefine(Address address) const override {
        if(address.level>=maxLevel_)return false;
        if(!detailedRegion_||address.level<fallbackMaxLevel_)return true;
        const auto tile=render::nativeEarthRegion(address);
        const auto& detail=*detailedRegion_;
        // One same-level neighbour on each side supports the graded border
        // of the hierarchical cover without expanding the detailed source.
        const auto margin=tile.north-tile.south;
        return tile.south<detail.north+margin&&tile.north>detail.south-margin&&
            tile.west<detail.east+margin&&tile.east>detail.west-margin;
    }

    StreamWindow streamingWindow() const override {
        std::lock_guard lock(mutex_);
        StreamWindow out;
        out.detail=detailedRegion_;
        out.fallbackMaxLevel=fallbackMaxLevel_;
        out.residentCapacity=uint32_t(maximumResident_);
        out.includesSeaLevel=!heightEnvelope_||((*heightEnvelope_)[0]<=0&&(*heightEnvelope_)[1]>=0);
        if(heightEnvelope_)out.maximumAbsHeightM=float(std::max(std::abs((*heightEnvelope_)[0]),std::abs((*heightEnvelope_)[1])));
        out.unavailable.reserve(residents_.size()+pending_.size());
        for(const auto& [key,tile]:residents_)out.unavailable.push_back(key);
        for(const auto& key:pending_)out.unavailable.push_back(key);
        for(const auto& [key,until]:retry_)if(Clock::now()<until)out.unavailable.push_back(key);
        return out;
    }

    Siblings residentGroup(const std::array<Address,4>& keys,uint32_t mask) const override {
        Siblings result;
        std::lock_guard lock(mutex_);
        for(unsigned i=0;i<4;++i)if(mask&(1u<<i))result[i]=lookupLocked(keys[i]);
        return result;
    }
    TilePtr resident(Address address) const override {
        std::lock_guard lock(mutex_);
        return lookupLocked(address);
    }
    TilePtr lookupLocked(Address address) const {
        const auto found=residents_.find(address);
        if(found==residents_.end())return {};
        if(address.level)lru_.splice(lru_.begin(),lru_,found->second.lru);
        return found->second.tile;
    }

    void beginSelection() override {
        std::lock_guard lock(mutex_);
        collect();
    }

    void touchRetained(std::span<const Address> keys) override {
        std::lock_guard lock(mutex_);
        for(auto key:keys)if(key.level) {
            if(auto it=residents_.find(key);it!=residents_.end())
                lru_.splice(lru_.begin(),lru_,it->second.lru);
        }
    }

    void endSelection() override {
        std::lock_guard lock(mutex_);
        std::lock_guard workerLock(workerMutex_);
        // Fresh foreground demand wins after a cut. Keep older work queued
        // below it but above speculation, including other views' requests.
        if(std::any_of(requests_.begin(),requests_.end(),[](const auto& item){return item.second>=0.;}))
            for(auto& [key,score]:queued_)if(score>0.)score=0.;
        for(auto [key,score]:requests_) {
            if(residents_.contains(key))continue;
            if(auto it=queued_.find(key);it!=queued_.end())
                it->second=std::max(score,it->second);
            else if(pending_.insert(key).second)queued_.emplace(key,score);
        }
        while(queued_.size()>maximumRequests) {
            auto victim=lowestRequest(queued_);
            pending_.erase(victim->first);
            queued_.erase(victim);
        }
        if(!requests_.empty()) {
            // Rebuild only on reprioritisation. Workers pop in constant
            // time, including the deterministic address tie break.
            order_.clear();
            for(const auto& item:queued_)order_.push_back(item);
            std::sort(order_.begin(),order_.end(),[](const auto& a,const auto& b) {
                return a.second==b.second?b.first<a.first:a.second<b.second;
            });
        }
        requests_.clear();
        dispatch();
    }

    bool pumpRequests(std::chrono::steady_clock::time_point deadline) override {
        // Offline callers may wait for complete coverage. Never hold the
        // residency lock across that wait: a second viewport can still read.
        bool hadWork=false;
        for(;;) {
            {
                std::lock_guard lock(mutex_);
                if(pending_.empty())return hadWork;
                hadWork=true;
                collect();
                if(pending_.empty()||Clock::now()>=deadline)return true;
            }
            std::unique_lock lock(workerMutex_);
            if(!completed_.empty()||(!active_&&queued_.empty()))continue;
            dispatch(true);
            if(!active_)return false;
            progress_.wait_until(lock,deadline);
        }
    }

    void request(Address address,double priority) override {
        if(address.level>maxLevel_||address.y>=(1u<<address.level)||address.x>=(2u<<address.level))return;
        std::lock_guard lock(mutex_);
        requestLocked(address,priority);
    }

    uint32_t prefetchBatch(std::span<const PageHint> hints,uint32_t limit) override {
        std::lock_guard lock(mutex_);
        uint32_t count=0;
        for(const auto& [key,priority]:hints) {
            if(count>=limit)break;
            if(key.level>maxLevel_||key.y>=(1u<<key.level)||key.x>=(2u<<key.level))continue;
            if(residents_.contains(key)||pending_.contains(key)||requests_.contains(key))continue;
            requestLocked(key,-1./(1.+std::max(0.,priority)));
            count+=requests_.contains(key);
        }
        return count;
    }
private:
    void requestLocked(Address address,double priority) {
        // A queued page can be promoted after a cut. endSelection filters
        // pages already decoding without making individual requests lock I/O.
        if(residents_.contains(address))return;
        const auto failed=retry_.find(address);
        if(failed!=retry_.end()&&Clock::now()<failed->second)return;
        const double score=std::isfinite(priority)?priority:0.;
        auto [it,inserted]=requests_.try_emplace(address,score);
        if(!inserted)it->second=std::max(score,it->second);
        while(requests_.size()>maximumRequests)requests_.erase(lowestRequest(requests_));
    }

private:
#if VSGRAYSIM_EARTH_RASTER
    void blendImageryBoundary(Tile& tile,Address address,const Block& decoded,json& identity,size_t& reused) const {
        if(imageryEdgeM_<=0.||!detailedRegion_||
           int(address.level)-std::countr_zero(unsigned(decoded.image.divisor))<=imageryContextLevel_)return;
        const auto region=render::nativeEarthRegion(address);
        const auto& survey=*detailedRegion_;
        constexpr double latitudeM=111320.;
        const double longitudeM=latitudeM*std::cos(.5*(survey.north+survey.south)*std::numbers::pi/180.);
        if(std::min(region.west-survey.west,survey.east-region.east)*longitudeM>=imageryEdgeM_&&
           std::min(region.south-survey.south,survey.north-region.north)*latitudeM>=imageryEdgeM_)return;
        auto context=*imagery_;
        context.level=imageryContextLevel_;
        const int size=decoded.texels;
        auto elevation=*dem_;
        elevation.level=int(address.level)-std::countr_zero(unsigned(decoded.dem.divisor));
        auto parent=block(elevation,context,{int(address.level),int(address.x),int(address.y)},
                          decoded.cells,size,reused,RasterSampling::ElevationVertices);
        for(int y=0;y<size;++y) {
            const double lat=std::lerp(region.north,region.south,(y+.5)/size);
            const double northSouth=latitudeM*std::min(lat-survey.south,survey.north-lat);
            for(int x=0;x<size;++x) {
                const double lon=std::lerp(region.west,region.east,(x+.5)/size);
                const double inside=std::min(northSouth,longitudeM*std::min(lon-survey.west,survey.east-lon));
                const auto t=std::clamp(inside/imageryEdgeM_,0.,1.);
                if(t==1.)continue;
                const auto offset=4*(y*size+x);
                const auto weight=t*t*(3.-2.*t);
                for(int c=0;c<3;++c)tile.imagery.rgba[offset+c]=uint8_t(std::lround(std::lerp(
                    double(parent->rgba[offset+c]),double(tile.imagery.rgba[offset+c]),weight)));
            }
        }
        identity.push_back({parent->image.path,parent->image.versions[0].key(),imageryEdgeM_,
                            survey.west,survey.east,survey.south,survey.north});
    }

    std::shared_ptr<const Block> readNativeRaster(Key address,int cells,int texels,size_t& reused) const {
        auto elevation=*dem_;
        auto rgb=*imagery_;
        // A file can exist but lack samples in the requested window. Keep
        // the same child footprint and fall back to a valid ancestor in
        // that case, so one unusable tile cannot block its ready siblings.
        for(int level=address[0];;--level) {
            elevation.level=std::min(level,dem_->level);
            rgb.level=std::min(level,imagery_->level);
            std::shared_ptr<const Block> base;
            try {
                base=block(elevation,rgb,address,cells,texels,reused,RasterSampling::ElevationVertices);
            } catch(const std::runtime_error&) {
                if(level==0)throw;
                continue;
            }
            // Choose the ordinary valid elevation first, including any NoData
            // fallback; an optional colour survey may only replace its RGB.
            if(survey_&&address[0]>=surveyMin_) {
                const int z=std::min(survey_->level,address[0]),shift=address[0]-z;
                if((!surveyFallbackOnly_||base->image.divisor>(1<<shift))&&
                   fs::is_regular_file(survey_->tilePath({z,address[1]>>shift,address[2]>>shift}))) {
                    try {
                        return block(elevation,*survey_,address,cells,surveyTexels_,reused,RasterSampling::ElevationVertices);
                    } catch(const std::runtime_error&) {
                        return base;
                    }
                }
            }
            return base;
        }
    }
#endif

    TilePtr read(Address address) const {
        const Key key{int(address.level),int(address.x),int(address.y)};
        auto tile=std::make_shared<Tile>();
        json identity=json::array();
        size_t reused=0;
        if(volume_) {
            tile->layout=render::NativeEarthHeightLayout::CellCenters;
            RasterTile file(*volume_,key,catalog_.empty()?nullptr:&catalog_);
            auto decoded=volumeTile(file,key,quantum_,reused);
            const auto n=address.level==0?std::max(8,decoded->side):cells_;
            const auto t=address.level==0?std::max({128,n,decoded->texture_side}):texels_;
            tile->width=tile->height=uint32_t(n);
            tile->imagery.width=tile->imagery.height=uint32_t(t);
            tile->heights.resize(size_t(n)*n);
            tile->imagery.rgba.resize(size_t(t)*t*4,255);
            tile->occupiedStepM=quantum_;
            tile->columnOffsets.reserve(size_t(n)*n+1);
            for(int y=0;y<n;++y)for(int x=0;x<n;++x) {
                const auto& runs=decoded->sample(file,x,y,n).runs;
                tile->columnOffsets.push_back(uint32_t(tile->occupiedRuns.size()));
                for(const auto& run:runs)tile->occupiedRuns.push_back({float(run[0]*quantum_),float(run[1]*quantum_)});
                tile->heights[size_t(y)*n+x]=runs.empty()?std::numeric_limits<float>::quiet_NaN():float(runs.back()[1]*quantum_);
            }
            tile->columnOffsets.push_back(uint32_t(tile->occupiedRuns.size()));
            for(int y=0;y<t;++y)for(int x=0;x<t;++x)
                std::copy_n(decoded->color(file,x,y,t),3,tile->imagery.rgba.data()+4*(size_t(y)*t+x));
            identity={file.path,file.versions[0].key(),file.divisor,key};
        } else {
#if VSGRAYSIM_EARTH_RASTER
            // This render-only page samples the DEM at shared geodetic grid
            // vertices. Voxel occupancy and collision still use cell centres.
            const int n=(address.level==0?64:cells_)+1,t=address.level==0?std::max(256,texels_):texels_;
            auto decoded=readNativeRaster(key,n,t,reused);
            tile->width=tile->height=uint32_t(n);
            tile->elevationSourceLevel=address.level-std::countr_zero(unsigned(decoded->dem.divisor));
            const auto bounds=render::nativeEarthRegion(address);
            if(detailedRegion_&&tile->elevationSourceLevel>fallbackMaxLevel_&&
               bounds.west>=detailedRegion_->west&&bounds.east<=detailedRegion_->east&&
               bounds.north<=detailedRegion_->north&&bounds.south>=detailedRegion_->south)
                tile->flattenedSeaToleranceM=flattenedSeaToleranceM_;
            tile->heights=decoded->heights;
            for(const float h:tile->heights) {
                if(!std::isfinite(h)||std::abs(h)>100000.f)
                    throw std::runtime_error("native Earth elevation is outside the supported ellipsoidal height range");
            }
            tile->imagery={uint32_t(decoded->texels),uint32_t(decoded->texels),decoded->rgba};
            identity={decoded->dem.path,decoded->image.path,decoded->dem.versions[0].key(),
                      decoded->image.versions[0].key(),decoded->dem.divisor,decoded->image.divisor,key,n,decoded->texels,"vertex-dem"};
            blendImageryBoundary(*tile,address,*decoded,identity,reused);
#endif
        }
        if(heightEnvelope_&&std::any_of(tile->heights.begin(),tile->heights.end(),[&](float height) {
            return std::isfinite(height)&&(height<(*heightEnvelope_)[0]||height>(*heightEnvelope_)[1]);
        }))throw std::runtime_error("native Earth elevation exceeds the declared catalog envelope");
        tile->revision=digest(identity.dump());
        if(address.level>=12&&chartPreparation_.load(std::memory_order_relaxed))
            tile->preparedCharts=render::detail::prepareEarthCharts(tile);
        return tile;
    }

    static std::map<Address,double>::iterator lowestRequest(std::map<Address,double>& requests) {
        return std::min_element(requests.begin(),requests.end(),[](const auto& a,const auto& b){return a.second<b.second;});
    }
    void dispatch(bool waiting=false) {
        if(queued_.empty())return;
        // Decoding cannot compete with frame-critical parallelFor joins.
        // The process-wide pool is shared across all open Earth catalogs.
        static const unsigned threads=std::clamp(std::thread::hardware_concurrency()/2,2u,8u);
        static tasks::TaskExecutor<1> decoders({threads,{threads},{0},256});
        std::erase_if(workers_,[](auto& job){return job.wait_for(std::chrono::seconds(0))==std::future_status::ready;});
        workers_.reserve(workers_.size()+maximumJobs);
        // During camera cuts leave host bandwidth for the frame's terrain
        // preparation, staging and readback. Offline captures can use the pool.
        const size_t limit=waiting?maximumJobs:std::clamp(std::thread::hardware_concurrency()/4,1u,4u);
        for(size_t n=0;n<queued_.size()&&active_<limit;++n) {
            auto future=decoders.trySubmit(0,[this] {
                std::unique_lock lock(workerMutex_);
                while(!queued_.empty()) {
                    const auto address=order_.back().first;
                    order_.pop_back();
                    queued_.erase(address);
                    lock.unlock();
                    TilePtr tile;
                    try {tile=read(address);} catch(...) { /* Retry cooldown at publication. */ }
                    lock.lock();
                    completed_.emplace_back(address,std::move(tile));
                    progress_.notify_all();
                }
                --active_;
                progress_.notify_all();
            });
            if(!future.valid())break;
            ++active_;
            workers_.push_back(std::move(future));
        }
    }
    void collect() {
        // Freeze the ready list at the selection boundary. Decoders
        // continue publishing while we update LRU and release old pages.
        {
            std::lock_guard lock(workerMutex_);
            ready_.swap(completed_);
        }
        for(auto& [key,tile]:ready_) {
            pending_.erase(key);
            if(tile) {
                lru_.push_front(key);
                try {
                    if(!residents_.try_emplace(key,Resident{std::move(tile),lru_.begin()}).second)
                        lru_.pop_front();
                } catch(...) {lru_.pop_front();throw;}
                retry_.erase(key);
            } else {
                if(retry_.size()>=maximumRequests)retry_.erase(retry_.begin());
                retry_[key]=Clock::now()+std::chrono::seconds(3);
            }
        }
        ready_.clear();
        while(residents_.size()>maximumResident_) {
            if(lru_.empty())break;
            auto victim=std::find_if(lru_.rbegin(),lru_.rend(),[&](auto key){return !hot_.contains(key);});
            if(victim==lru_.rend())victim=lru_.rbegin();
            residents_.erase(*victim);
            lru_.erase(std::prev(victim.base()));
        }
    }

    static constexpr size_t maximumJobs=8,maximumRequests=128;
    std::atomic_bool chartPreparation_{false};
    size_t maximumResident_=256;
    std::optional<Source> dem_,imagery_,volume_,survey_;
    int surveyMin_=0,surveyTexels_=128;
    bool surveyFallbackOnly_=false;
    int imageryContextLevel_=0;
    double imageryEdgeM_=0.;
    float flattenedSeaToleranceM_=0.f;
    json catalog_;
    int cells_=32,texels_=128;
    double quantum_=1.;
    uint32_t maxLevel_=0,fallbackMaxLevel_=0;
    std::optional<render::NativeEarthRegion> detailedRegion_;
    std::optional<std::array<double,2>> heightEnvelope_;
    uint64_t generation_=0;
    mutable std::mutex mutex_;
    mutable std::list<Address> lru_; // roots never enter the eviction list
    mutable std::map<Address,Resident> residents_;
    mutable std::map<Address,double> requests_;
    mutable std::map<Address,Clock::time_point> retry_;
    // pending_ includes queued, decoding and completed but unpublished
    // keys. It belongs to the resident side, never to a worker.
    std::set<Address> pending_,hot_;
    std::vector<std::pair<Address,TilePtr>> ready_;
    // When both are needed always acquire mutex_ before workerMutex_.
    std::mutex workerMutex_;
    std::vector<std::pair<Address,double>> order_;
    size_t active_=0;
    std::condition_variable progress_;
    std::map<Address,double> queued_;
    std::vector<std::pair<Address,TilePtr>> completed_;
    std::vector<std::future<void>> workers_;
};
}

std::unique_ptr<render::NativeEarthTileSource> openNativeEarthTileSource(const std::filesystem::path& path) {
    tiles::configureLocalSources(nlohmann::json::object());
    return std::make_unique<GeodeticNativeTileSource>(std::filesystem::absolute(path));
}
}
