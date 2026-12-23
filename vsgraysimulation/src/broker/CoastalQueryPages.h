#pragma once
#include <vsgraysim/earth/VoxelLiveArchive.h>
#include <filesystem>
#include <list>
#include <mutex>
#include <cstdlib>
#include <algorithm>
#include <cmath>

namespace vsgraysim::coastal {
// A private projection for the CPU ocean preview only. A page descriptor is
// never published to the renderer, dynamics or generic sensor backend.
class Pages {
    using Json=nlohmann::json;
    using Snapshot=earth::VoxelSceneSnapshotPtr;
    std::filesystem::path directory_;
    Json base_;
    earth::VoxelLiveArchiveReader reader_;
    std::mutex mutex_;
    std::list<std::pair<std::string,Snapshot>> recent_;
    std::set<uint64_t> pinned_;
    uint64_t bytes_=0;
public:
    explicit Pages(const std::filesystem::path& root) {
        auto name=(root/".queries-XXXXXX").string();
        if(!::mkdtemp(name.data()))throw std::runtime_error("cannot pin coastal query generation");
        directory_=name;
    }
    ~Pages(){std::error_code ec;std::filesystem::remove_all(directory_,ec);}
    void pinManifest(const std::filesystem::path& source){
        bytes_=std::filesystem::file_size(source);
        if(bytes_>256*1024*1024)throw std::invalid_argument("coastal manifest exceeds budget");
        std::filesystem::create_hard_link(source,directory_/"manifest.json");
    }
    void pin(const Json& ref){
        const auto key=ref.get<uint64_t>();
        if(!ref.is_number_unsigned()||!key)throw std::invalid_argument("invalid coastal component");
        if(!pinned_.insert(key).second)return;
        const auto name="component-"+std::to_string(key)+".json";
        const auto src=directory_.parent_path()/name;
        if(!std::filesystem::is_regular_file(std::filesystem::symlink_status(src)))
            throw std::runtime_error("missing coastal component");
        const auto size=std::filesystem::file_size(src);
        if(size>earth::VoxelLiveArchiveReader::revisionBytes-bytes_)throw std::invalid_argument("coastal components exceed publication budget");
        bytes_+=size;
        // Retained sensor samples can outlive the writer's history and the
        // agent's current manifest. Hard links pin the inode, never copy it.
        std::filesystem::create_hard_link(src,directory_/name);
    }
    void setBase(Json manifest){
        base_=std::move(manifest);
        auto& header=base_.at("checkpoint");
        header["objects"]=Json::array();
        header.erase("ocean");
        header["journal"]=Json::array();
        header["pending_events"]=Json::array();
        base_["earth_refs"]=Json::object();
    }
    Snapshot resolve(const Json& item,const Json& patch) {
        std::lock_guard lock(mutex_);
        const auto& id=item.at("id").get_ref<const std::string&>();
        for(auto it=recent_.begin();it!=recent_.end();++it)if(it->first==id) {
            recent_.splice(recent_.begin(),recent_,it);
            return recent_.front().second;
        }
        auto manifest=base_;
        manifest["checkpoint"]["objects"].push_back(item);
        if(!patch.is_null())manifest["earth_refs"][item.at("earth_patch_ref").get<std::string>()]=patch;
        auto page=reader_.read(manifest,(directory_/"manifest.json").string(),{});
        recent_.emplace_front(id,page);
        if(recent_.size()>16)recent_.pop_back();
        return page;
    }
};

// The source publishes the union of occupied grid and exact surface extents.
// Reject only definite misses; the existing triangle/DDA test resolves hits.
struct Page final : earth::EarthSurfaceSnapshot {
    std::shared_ptr<Pages> pages;
    nlohmann::json item,patch;
    glm::dvec3 low{},high{};
    bool overlaps(const glm::dvec3& origin,const glm::dvec3& direction,double range)const{
        double begin=0.,end=range;
        const double padding=1e-8*(1+range);
        for(int i=0;i<3;++i){
            const double a=low[i]-padding-origin[i],b=high[i]+padding-origin[i];
            if(direction[i]==0.){if(a>0||b<0)return false;continue;}
            begin=std::max(begin,std::min(a/direction[i],b/direction[i]));
            end=std::min(end,std::max(a/direction[i],b/direction[i]));
            if(begin>end)return false;
        }
        return true;
    }
};

inline earth::VoxelSceneSnapshotPtr project(earth::VoxelLiveArchiveReader& reader,
        const nlohmann::json& manifest,const std::string& path,earth::VoxelSceneSnapshotPtr previous){
    using Json=nlohmann::json;
    const auto& header=manifest.at("checkpoint");
    const auto& objects=header.at("objects");
    if(!header.contains("ocean")||!objects.is_array()||objects.size()>2048||
       !std::any_of(objects.begin(),objects.end(),[](const auto& item){return item.contains("query_extent");}))
        return reader.read(manifest,path,previous);
    auto pages=std::make_shared<Pages>(std::filesystem::path(path).parent_path());
    pages->pinManifest(path);
    auto active=manifest;
    auto& retained=active["checkpoint"]["objects"];
    retained=Json::array();
    active["earth_refs"]=Json::object();
    std::vector<earth::VoxelSceneObject> deferred;
    for(const auto& item:objects){
        Json patch;
        if(item.contains("earth_patch_ref"))patch=manifest.at("earth_refs").at(item.at("earth_patch_ref").get<std::string>());
        if(!item.contains("query_extent")){
            retained.push_back(item);
            if(!patch.is_null())active["earth_refs"][item.at("earth_patch_ref").get<std::string>()]=patch;
            continue;
        }
        auto page=std::make_shared<Page>();
        page->item=item;page->patch=patch;page->pages=pages;
        pages->pin(item.at("volume_ref"));
        if(!patch.is_null())pages->pin(patch);
        if(item.contains("appearance_ref"))pages->pin(item.at("appearance_ref"));
        auto box=item.at("query_extent").get<std::array<double,6>>();
        for(int i=0;i<3;++i){
            page->low[i]=box[i];page->high[i]=box[i+3];
            if(!std::isfinite(box[i])||!std::isfinite(box[i+3])||box[i]>box[i+3])
                throw std::invalid_argument("invalid query bounds");
        }
        auto& obj=deferred.emplace_back();
        obj.id=item.at("id").get<std::string>();
        obj.role=item.at("role").get<std::string>();
        obj.body.motion="static";
        const auto pose=item.at("base_pose").get<std::array<double,16>>();
        for(unsigned c=0;c<4;++c)for(unsigned r=0;r<4;++r){
            if(!std::isfinite(pose[c*4+r]))throw std::invalid_argument("invalid query transform");
            obj.basePose[c][r]=pose[c*4+r];
        }
        obj.motionOriginTick=item.at("motion_origin_tick").get<uint64_t>();
        obj.geometry=std::move(page);
    }
    pages->setBase(active);
    auto result=std::make_shared<earth::VoxelSceneSnapshot>(*reader.read(active,path,previous));
    for(auto& obj:deferred)if(!result->objects.emplace(obj.id,std::move(obj)).second)
        throw std::invalid_argument("duplicate coastal object");
    return result;
}

// Materialize a bounded set once for the whole pulse. Pose interpolation and
// tie-breaking order are unchanged. The unpaged path needs no temporary scene.
template<class Rays>
inline const earth::VoxelSceneSnapshot& candidates(const earth::VoxelSceneSnapshot& state,
        const glm::dvec3& eye,const Rays& rays,double range,earth::VoxelSceneSnapshot& selected){
    using namespace earth;
    if(std::none_of(state.objects.begin(),state.objects.end(),[](const auto& entry){return !entry.second.volume;}))return state;
    selected.tick=state.tick;selected.fixedStep=state.fixedStep;
    for(const auto& [id,obj]:state.objects){
        if(obj.volume){selected.objects.emplace(id,obj);continue;}
        const auto& page=dynamic_cast<const Page&>(*obj.geometry);
        auto inv=glm::inverse(obj.pose(state.tick,state.fixedStep));
        const auto eyeLocal=inv*eye;
        if(std::none_of(rays.begin(),rays.end(),[&](auto d){
            return page.overlaps(eyeLocal,glm::normalize(glm::dvec3(inv*glm::dvec4(d,0.))),range);
        }))continue;
        const auto resolved=page.pages->resolve(page.item,page.patch);
        auto& candidate=selected.objects.emplace(id,resolved->objects.at(id)).first->second;
        candidate.basePose=obj.basePose;candidate.motionOriginTick=obj.motionOriginTick;
        candidate.velocity=obj.velocity;candidate.angularVelocity=obj.angularVelocity;
    }
    return selected;
}
}
