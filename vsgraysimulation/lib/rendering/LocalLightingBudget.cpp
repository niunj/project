#include <vsgraysim/render/LocalLightingBudget.h>
#include <vsgraysim/render/DevicePageBudget.h>
#include <vsg/all.h>
#include <algorithm>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <cstdlib>
#include <cmath>
#include <unordered_map>
#include <limits>
#include <fstream>
#include <sstream>
#include <mutex>
#include <string>
#include <vector>
#ifdef __linux__
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace vsgraysim::render {
namespace {
using Clock=std::chrono::steady_clock;
uint64_t milliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();
}

uint64_t limitKiB(const char* name,uint64_t fallback) {
    const char* value=std::getenv(name);
    uint64_t kib=0;
    if(value) {
        const char* end=value+std::char_traits<char>::length(value);
        const auto result=std::from_chars(value,end,kib);
        if(result.ec==std::errc{}&&result.ptr==end&&kib<=std::numeric_limits<uint64_t>::max()/1024)
            return kib*1024;
    }
    return fallback*1024;
}

uint64_t budgetBytes() {return limitKiB("VSGRAYSIM_LOCAL_LIGHTING_RESULT_BUDGET_KIB",16*1024);}
uint64_t streamingLimit() {return limitKiB("VSGRAYSIM_DEVICE_STREAMING_BUDGET_KIB",256*1024);}

struct Participant {
    uint64_t process,processStart,id,budget,bytes,wantsSince,lastRequest,requestedBytes;
    uint32_t priority,visible,wanted,reclaiming;
};
struct Page {
    uint64_t owner,key,bytes,requested,sharedKey;
    uint32_t rank,kind,selected,pinned;
};
struct State {
    uint64_t nextId,nextRefresh,peak,lastSweep;
    uint64_t admitted,denied,released;
    std::array<Participant,256> views;
    uint64_t streamBudget,terrainBytes,geometryBytes,streamPeak,streamAllocations,streamReleases;
    uint64_t pinnedBytes,targetTextureBytes;
    std::array<Page,4096> pages;
};

uint64_t& pageBytes(State& state,uint32_t kind) {
    if(kind==uint32_t(DevicePageKind::TerrainTexture))return state.terrainBytes;
    if(kind==uint32_t(DevicePageKind::TargetTexture))return state.targetTextureBytes;
    return state.geometryBytes;
}

void dropPage(State& state,Page& page) {
    if(page.bytes) {
        pageBytes(state,page.kind)-=page.bytes;
        if(page.pinned)state.pinnedBytes-=page.bytes;
        ++state.streamReleases;
    }
    page={};
}

void resetEpoch(State& state) {
    const auto next=state.nextId;
    const auto sweep=state.lastSweep;
    state={};
    state.nextId=next;
    state.lastSweep=sweep;
    state.streamBudget=streamingLimit();
}

#ifdef __linux__
uint64_t processStart(uint64_t pid) {
    std::ifstream stat("/proc/"+std::to_string(pid)+"/stat");
    std::string line;
    std::getline(stat,line);
    const auto nameEnd=line.rfind(')');
    if(nameEnd==std::string::npos)return 0;
    std::istringstream fields(line.substr(nameEnd+2));
    char state=0;
    fields>>state;
    if(state=='Z'||state=='X')return 0;
    std::string ignored;
    for(int i=4;i<22;++i)fields>>ignored;
    uint64_t start=0;
    fields>>start;
    return start;
}
#endif

class DeviceBudget {
public:
    explicit DeviceBudget(vsg::Device& device) {
#ifdef __linux__
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&id};
        vkGetPhysicalDeviceProperties2(*device.getPhysicalDevice(),&props);
        constexpr char hex[]="0123456789abcdef";
        std::string name;
        for(uint8_t byte:id.deviceUUID) {name+=hex[byte>>4];name+=hex[byte&15];}
        // A private directory allows native Qt and offscreen workers for this user
        // to charge the same physical GPU while keeping their Vulkan devices independent.
        const auto dir="/tmp/vsgraysim-lighting-"+std::to_string(geteuid());
        if(mkdir(dir.c_str(),0700)!=0&&errno!=EEXIST)return;
        const auto directory=open(dir.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC|O_NOFOLLOW);
        if(directory<0)return;
        struct stat attrs{};
        if(fstat(directory,&attrs)==0&&attrs.st_uid==geteuid()&&(attrs.st_mode&0777)==0700)
            fd_=openat(directory,("v5-"+name).c_str(),O_RDWR|O_CREAT|O_CLOEXEC|O_NOFOLLOW,0600);
        close(directory);
        if(fd_<0||!lockFile())return;
        if(fstat(fd_,&attrs)==0&&S_ISREG(attrs.st_mode)&&attrs.st_uid==geteuid()&&(attrs.st_mode&0777)==0600&&
           (attrs.st_size==sizeof(State)||(attrs.st_size==0&&ftruncate(fd_,sizeof(State))==0))) {
            auto* mapping=mmap(nullptr,sizeof(State),PROT_READ|PROT_WRITE,MAP_SHARED,fd_,0);
            if(mapping!=MAP_FAILED)shared_=static_cast<State*>(mapping);
        }
        flock(fd_,LOCK_UN);
        processStart_=processStart(process());
#endif
    }

    ~DeviceBudget() {
#ifdef __linux__
        if(shared_)munmap(shared_,sizeof(State));
        if(fd_>=0)close(fd_);
#endif
    }

    template<class Fn>
    auto access(Fn&& fn) {
        const std::scoped_lock lock(mutex_);
#ifdef __linux__
        const bool acquired=shared_&&lockFile();
        struct Unlock {
            int fd;
            ~Unlock(){if(fd>=0)flock(fd,LOCK_UN);}
        } unlock{acquired?fd_:-1};
        // An interrupted lock is retried. Other coordinator failures fail closed.
        if(!acquired||!processStart_)return fn(nullptr);
        auto* state=shared_;
        const auto now=milliseconds();
        if(now-state->lastSweep>=1000) {
            state->lastSweep=now;
            for(auto& view:state->views) {
                if(view.id&&(view.process!=process()||view.processStart!=processStart_)&&
                   processStart(view.process)!=view.processStart) {
                    if(view.bytes){++state->released;++state->streamReleases;}
                    for(auto& page:state->pages)if(page.owner==view.id)dropPage(*state,page);
                    view={};
                }
            }
        }
        return fn(state);
#else
        return fn(&local_);
#endif
    }

    bool shared() const {
#ifdef __linux__
        return shared_!=nullptr;
#else
        return false;
#endif
    }

    uint64_t start() const {return processStart_;}

    static uint64_t process() {
#ifdef __linux__
        return getpid();
#else
        return 1;
#endif
    }

private:
    std::mutex mutex_;
    uint64_t processStart_=1;
#ifdef __linux__
    bool lockFile() const {
        int status;
        do {status=flock(fd_,LOCK_EX);} while(status!=0&&errno==EINTR);
        return status==0;
    }
    int fd_=-1;
    State* shared_=nullptr;
#else
    State local_{};
#endif
};

std::shared_ptr<DeviceBudget> coordinator(vsg::Device& device) {
    class Cache : public vsg::Inherit<vsg::Object,Cache> {
    public:
        std::shared_ptr<DeviceBudget> budget;
    };
    static std::mutex mutex;
    const std::scoped_lock lock(mutex);
    constexpr auto key="vsgraysim.localLightingResultBudget";
    auto cache=device.getRefObject(key).cast<Cache>();
    if(!cache) {
        cache=Cache::create();
        cache->budget=std::make_shared<DeviceBudget>(device);
        device.setObject(key,cache);
    }
    return cache->budget;
}

uint64_t liveBytes(const State& state) {
    uint64_t total=0;
    for(const auto& view:state.views)total+=view.bytes;
    return total;
}

uint64_t sceneBytes(const State& state) {return state.geometryBytes+state.terrainBytes+state.targetTextureBytes;}
void recordPeak(State& state) {
    state.streamPeak=std::max(state.streamPeak,sceneBytes(state)+liveBytes(state));
}

uint64_t effectiveLimit(const State& state) {
    uint64_t limit=std::numeric_limits<uint64_t>::max();
    for(const auto& view:state.views)if(view.id)limit=std::min(limit,view.budget);
    const auto remaining=state.streamBudget-std::min(state.streamBudget,state.pinnedBytes);
    return std::min(limit==std::numeric_limits<uint64_t>::max()?budgetBytes():limit,remaining);
}

std::vector<const Participant*> lightingCandidates(const State& state) {
    std::vector<const Participant*> ordered;
    for(const auto& row:state.views)
        if(row.id&&((row.visible&&row.wanted&&row.requestedBytes)||(row.bytes&&!row.reclaiming)))ordered.push_back(&row);
    const auto rank=[](const Participant& row) {return row.visible&&row.wanted?1u+row.priority:0u;};
    std::sort(ordered.begin(),ordered.end(),[&](auto* a,auto* b) {
        if(rank(*a)!=rank(*b))return rank(*a)>rank(*b);
        const bool residentA=a->bytes&&!a->reclaiming,residentB=b->bytes&&!b->reclaiming;
        if(residentA!=residentB)return residentA;
        return a->id<b->id;
    });
    return ordered;
}

bool selected(const State& state,const Participant& own,uint64_t remaining) {
    for(const auto* view:lightingCandidates(state)) {
        if(view->requestedBytes>remaining)continue;
        if(view->id==own.id)return true;
        remaining-=view->requestedBytes;
    }
    return false;
}

void choosePages(State& state) {
    // Active lighting has a small reserved share of the same hard budget.
    // Reserve for pending lighting too, so pages can yield before it allocates.
    auto lightLimit=effectiveLimit(state);
    uint64_t lighting=0;
    for(const auto* view:lightingCandidates(state)) {
        if(view->requestedBytes>lightLimit-lighting)continue;
        lighting+=view->requestedBytes;
    }
    const auto committed=std::max(lighting,liveBytes(state))+state.pinnedBytes;
    uint64_t remaining=state.streamBudget-std::min(state.streamBudget,committed);
    std::vector<Page*> candidates;
    for(auto& page:state.pages) {
        if(!page.owner)continue;
        page.selected=false;
        if(page.rank&&page.requested)candidates.push_back(&page);
    }
    std::sort(candidates.begin(),candidates.end(),[](const auto* a,const auto* b) {
        if(a->rank!=b->rank)return a->rank>b->rank;
        if(bool(a->bytes)!=bool(b->bytes))return bool(a->bytes);
        if(a->owner!=b->owner)return a->owner<b->owner;
        return a->key<b->key;
    });
    const auto group=[](const Page& page) {
        // Shared texture requests compete as one allocation at their best priority.
        return page.sharedKey;
    };
    std::unordered_map<uint64_t,Page*> sharedChoices;
    std::vector<Page*> shares;
    std::erase_if(candidates,[&](auto* page) {
        if(!group(*page))return false;
        if(sharedChoices.try_emplace(group(*page),page).second)return false;
        shares.push_back(page);
        return true;
    });
    // Keep both resource classes represented in the highest-priority band
    // when their best visible pages fit. Otherwise a full-screen terrain
    // can consume the entire buffer before any visible object gets detail.
    if(!candidates.empty()) {
        auto* first=candidates.front();
        const auto geometry=[](const Page& page){return page.kind==uint32_t(DevicePageKind::TargetGeometry);};
        const auto other=std::find_if(candidates.begin()+1,candidates.end(),[&](auto* page) {
            return page->rank/4096==first->rank/4096&&geometry(*page)!=geometry(*first);
        });
        if(other!=candidates.end()&&first->requested<=remaining&&(*other)->requested<=remaining-first->requested) {
            first->selected=(*other)->selected=true;
            remaining-=first->requested+(*other)->requested;
        }
    }
    for(auto* page:candidates)if(!page->selected&&page->requested<=remaining) {
        page->selected=true;
        remaining-=page->requested;
    }
    for(auto* page:shares)page->selected=sharedChoices.at(group(*page))->selected;
}

class ClearResults : public vsg::Inherit<vsg::Command,ClearResults> {
public:
    explicit ClearResults(vsg::ImageInfoList results):results_(std::move(results)){}
    void record(vsg::CommandBuffer& command) const override {
        if(initialized_)return;
        const auto id=command.deviceID;
        std::vector<VkImageMemoryBarrier> barriers(results_.size());
        for(size_t i=0;i<results_.size();++i) {
            const auto& view=*results_[i]->imageView;
            barriers[i]={VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,0,VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_QUEUE_FAMILY_IGNORED,VK_QUEUE_FAMILY_IGNORED,view.image->vk(id),view.subresourceRange};
        }
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,
                             0,nullptr,0,nullptr,results_.size(),barriers.data());
        const VkClearColorValue clear{};
        for(size_t i=0;i<results_.size();++i) {
            auto& barrier=barriers[i];
            vkCmdClearColorImage(command,barrier.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&clear,1,&barrier.subresourceRange);
            barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
            barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
            barrier.oldLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;
        }
        vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,
            0,nullptr,0,nullptr,results_.size(),barriers.data());
        initialized_=true;
    }
private:
    vsg::ImageInfoList results_;
    mutable bool initialized_=false;
};
}

struct LocalLightingBudget::Lease {
    explicit Lease(vsg::Device& device):budget(coordinator(device)) {
        budget->access([&](State* state) {
            if(!state)return;
            const auto free=std::find_if(state->views.begin(),state->views.end(),[](const auto& row){return !row.id;});
            if(free==state->views.end())return;
            const auto before=liveBytes(*state);
            // Keep the current limit during an active allocation epoch. A view
            // with a stricter configuration joins only when the device can honor it.
            const auto limit=budgetBytes();
            if(before>limit)return;
            if(std::none_of(state->views.begin(),state->views.end(),[](const auto& row){return row.id!=0;}))resetEpoch(*state);
            slot=free-state->views.begin();
            id=++state->nextId;
            *free={};
            free->process=DeviceBudget::process();
            free->processStart=budget->start();
            free->id=id;
            free->budget=limit;
        });
    }
    ~Lease() {
        budget->access([&](State* state){if(auto* row=find(state))*row={};});
    }
    Participant* find(State* state) const {
        if(!state||!id)return nullptr;
        auto& row=state->views[slot];
        return row.id==id?&row:nullptr;
    }
    bool reserve(uint64_t bytes) {
        return budget->access([&](State* state) {
            if(!state)return false;
            auto* own=find(state);
            const auto live=liveBytes(*state),limit=effectiveLimit(*state);
            if(!own||own->bytes||!own->visible||!own->wanted||live>limit||bytes>limit-live||
               bytes+live+sceneBytes(*state)>state->streamBudget||!selected(*state,*own,limit))return false;
            own->bytes=bytes;
            own->reclaiming=0;
            blocked=false;
            ++acquisitions;
            state->peak=std::max(state->peak,live+bytes);
            ++state->admitted;
            ++state->streamAllocations;
            recordPeak(*state);
            return true;
        });
    }
    std::shared_ptr<DeviceBudget> budget;
    size_t slot=0;
    uint64_t id=0,granted=0,deferred=0,evictions=0,acquisitions=0;
    bool blocked=false;
};

class LocalLightingBudget::Allocation : public vsg::Inherit<vsg::Object,Allocation> {
public:
    Allocation(std::shared_ptr<Lease> lease,uint64_t bytes):lease_(std::move(lease)),bytes_(bytes){}
    ~Allocation() override {
        if(!reserved_)return;
        lease_->budget->access([&](State* state) {
            if(auto* row=lease_->find(state)) {row->bytes-=bytes_;row->reclaiming=0;++state->released;++state->streamReleases;}
        });
    }
    bool reserve(){return reserved_=lease_->reserve(bytes_);}
private:
    std::shared_ptr<Lease> lease_;
    uint64_t bytes_;
    bool reserved_=false;
};

vsg::ref_ptr<vsg::ImageInfo> makeLocalLightingResult(uint32_t width,uint32_t height,uint32_t layers,
                                                   VkImageViewType type,VkSamplerAddressMode addressU) {
    auto image=vsg::Image::create();
    image->format=VK_FORMAT_R16G16B16A16_SFLOAT;
    image->extent={width,height,1};
    image->arrayLayers=layers;
    image->mipLevels=1;
    image->usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    auto view=vsg::ImageView::create(image,VK_IMAGE_ASPECT_COLOR_BIT);
    view->viewType=type;
    view->subresourceRange.layerCount=layers;
    auto sampler=vsg::Sampler::create();
    sampler->addressModeU=addressU;
    sampler->addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sampler->maxLod=0.f;
    return vsg::ImageInfo::create(sampler,view,VK_IMAGE_LAYOUT_GENERAL);
}

LocalLightingBudget::LocalLightingBudget(vsg::Device& device):lease_(std::make_shared<Lease>(device)){}
LocalLightingBudget::~LocalLightingBudget(){refresh(false,0,false);}

LightingResidencyAction LocalLightingBudget::poll(bool visible,uint32_t priority,bool wanted,uint64_t bytes,bool resident) {
    return lease_->budget->access([&](State* state) {
        using Action=LightingResidencyAction;
        auto* own=lease_->find(state);
        if(!own)return Action::Keep;
        own->visible=visible;
        own->priority=std::min(priority,2u);
        own->wanted=wanted;
        own->requestedBytes=bytes;
        if(!visible||!wanted)own->wantsSince=0;
        if(!bytes)return Action::Keep;
        const auto limit=effectiveLimit(*state);
        const bool preferred=selected(*state,*own,limit);
        if(resident&&!preferred) {
            own->reclaiming=1;
            ++lease_->evictions;
            return Action::Release;
        }
        if(resident||!visible||!wanted) {lease_->blocked=false;return Action::Keep;}
        const auto live=liveBytes(*state);
        if(preferred&&!own->bytes&&live<=limit&&bytes<=limit-live&&bytes+live+sceneBytes(*state)<=state->streamBudget)
            return Action::Acquire;
        if(!lease_->blocked) {
            lease_->blocked=true;
            ++state->denied;
        }
        return Action::Keep;
    });
}

uint64_t LocalLightingBudget::measure(vsg::Device& device,const vsg::ImageInfoList& images) {
    uint64_t bytes=0;
    for(const auto& info:images) {
        auto& image=*info->imageView->image;
        if(image.compile(&device)!=VK_SUCCESS)return 0;
        bytes+=image.getMemoryRequirements(device.deviceID).size;
    }
    return bytes;
}

vsg::ref_ptr<vsg::Command> LocalLightingBudget::allocate(vsg::Device& device,const vsg::ImageInfoList& results,
                                                          uint64_t bytes) {
    if(!bytes||results.empty())return {};
    auto allocation=Allocation::create(lease_,bytes);
    if(!allocation->reserve())return {};
    for(const auto& info:results) {
        auto& image=*info->imageView->image;
        VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
        dedicated.image=image.vk(device.deviceID);
        if(const auto result=image.allocateAndBindMemory(&device,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&dedicated);
            result!=VK_SUCCESS)throw vsg::Exception{"allocate lighting results",result};
        image.getDeviceMemory(device.deviceID)->setObject("vsgraysim.localLightingResultAllocation",allocation);
        info->imageView->compile(&device);
    }
    return ClearResults::create(results);
}

bool LocalLightingBudget::refresh(bool visible,uint32_t priority,bool needed) {
    return lease_->budget->access([&](State* state) {
        auto* own=lease_->find(state);
        if(!own)return false;
        own->visible=visible;
        own->priority=std::min(priority,2u);
        if(!visible||!needed||!own->bytes) {own->wantsSince=0;return false;}
        const auto now=milliseconds();
        own->lastRequest=now;
        if(!own->wantsSince)own->wantsSince=now;
        const auto rank=[&](const Participant& row){return now-row.wantsSince+row.priority*45;};
        if(now>=state->nextRefresh&&std::none_of(state->views.begin(),state->views.end(),[&](const auto& other) {
            return other.id!=own->id&&other.wantsSince&&now-other.lastRequest<=140&&
                (rank(other)>rank(*own)||(rank(other)==rank(*own)&&other.id<own->id));
        })) {
            own->wantsSince=0;
            state->nextRefresh=now+12;
            ++lease_->granted;
            return true;
        }
        ++lease_->deferred;
        return false;
    });
}

LightingResultUsage LocalLightingBudget::usage() const {
    LightingResultUsage usage;
    usage.deviceShared=lease_->budget->shared();
    lease_->budget->access([&](State* state) {
        if(!state)return;
        usage.budgetBytes=effectiveLimit(*state);
        usage.liveBytes=liveBytes(*state);
        usage.peakBytes=state->peak;
        usage.admittedBundles=state->admitted;
        usage.deniedBundles=state->denied;
        usage.releasedBundles=state->released;
        if(const auto* own=lease_->find(state)) {
            usage.viewBytes=own->bytes;
            usage.priority=own->priority;
            usage.visible=own->visible;
        }
        usage.grantedRefreshes=lease_->granted;
        usage.deferredRefreshes=lease_->deferred;
        usage.evictions=lease_->evictions;
        usage.acquisitions=lease_->acquisitions;
    });
    return usage;
}
struct DevicePageBudget::Impl {
    explicit Impl(vsg::Device& physical):device(coordinator(physical)) {
        device->access([&](State* state) {
            if(!state)return;
            auto it=std::find_if(state->views.begin(),state->views.end(),[](const auto& row){return !row.id;});
            if(it==state->views.end())return;
            if(std::none_of(state->views.begin(),state->views.end(),[](const auto& row){return row.id!=0;}))resetEpoch(*state);
            *it={};
            it->process=DeviceBudget::process();
            it->processStart=deviceStart();
            it->id=id=++state->nextId;
            it->budget=std::numeric_limits<uint64_t>::max();
        });
    }
    ~Impl() {
        device->access([&](State* state) {
            if(!state||!id)return;
            for(auto& row:state->views)if(row.id==id){row={};break;}
            for(auto& page:state->pages)if(page.owner==id)dropPage(*state,page);
        });
    }
    uint64_t deviceStart() const {return device->start();}
    Page* find(State& state,uint64_t key) const {
        for(auto& page:state.pages)if(page.owner==id&&page.key==key)return &page;
        return nullptr;
    }
    std::shared_ptr<DeviceBudget> device;
    uint64_t id=0,nextKey=0;
};

DevicePageBudget::DevicePageBudget(vsg::Device& device):impl_(std::make_shared<Impl>(device)) {}
DevicePageBudget::~DevicePageBudget() {select(false,0,{});}
uint64_t DevicePageBudget::newKey() {return ++impl_->nextKey;}
uint64_t DevicePageBudget::newSharedKey() {
    return impl_->device->access([](State* state){return state?++state->nextId:0;});
}

void DevicePageBudget::select(bool visible,uint32_t priority,std::span<DevicePageRequest> requests) {
    auto& owner=*impl_;
    owner.device->access([&](State* state) {
        if(!state||!owner.id)return;
        std::unordered_map<uint64_t,Page*> current;
        for(auto& page:state->pages)if(page.owner==owner.id&&!page.pinned) {
            page.rank=0;
            current.emplace(page.key,&page);
        }
        auto free=state->pages.begin();
        for(auto& request:requests) {
            request.selected=false;
            if(!visible||!request.key||!request.bytes||!std::isfinite(request.coverage)||request.coverage<=0.)continue;
            const auto found=current.find(request.key);
            Page* row=found==current.end()?nullptr:found->second;
            if(!row) {
                free=std::find_if(free,state->pages.end(),[](const auto& p){return !p.owner;});
                if(free==state->pages.end())continue;
                row=&*free++;
                row->owner=owner.id;
                row->key=request.key;
                row->kind=uint32_t(request.kind);
                current.emplace(row->key,row);
            }
            row->rank=1+std::min(priority,2u)*4096+uint32_t(std::clamp(request.coverage,0.,1.)*2048.);
            row->requested=request.bytes;
            row->sharedKey=request.sharedKey;
        }
        for(auto [key,row]:current)if(!row->rank&&!row->bytes)*row={};
        choosePages(*state);
        for(auto& request:requests) {
            const auto entry=current.find(request.key);
            if(entry!=current.end())request.selected=entry->second->selected;
        }
    });
}

struct DevicePageBudget::Allocation : vsg::Inherit<vsg::Object,Allocation> {
    Allocation(std::shared_ptr<Impl> owner,uint64_t key):owner(std::move(owner)),key(key) {}
    ~Allocation() override {
        if(charged)owner->device->access([&](State* state) {
            if(state)if(auto* page=owner->find(*state,key))dropPage(*state,*page);
        });
    }
    std::shared_ptr<Impl> owner;
    uint64_t key;
    bool charged=false;
};

vsg::ref_ptr<vsg::Object> DevicePageBudget::reserve(const DevicePageRequest& request) {
    auto group=reserveGroup(std::span(&request,1));
    return group.empty()?nullptr:std::move(group.front());
}

std::vector<vsg::ref_ptr<vsg::Object>> DevicePageBudget::reserveGroup(std::span<const DevicePageRequest> requests) {
    if(requests.empty())return {};
    std::vector<vsg::ref_ptr<vsg::Object>> tokens;
    std::vector<Page*> rows;
    tokens.reserve(requests.size());
    rows.reserve(requests.size());
    for(const auto& request:requests)tokens.push_back(Allocation::create(impl_,request.key));
    const bool admitted=impl_->device->access([&](State* state) {
        if(!state||!impl_->id)return false;
        const auto live=sceneBytes(*state)+liveBytes(*state);
        auto remaining=state->streamBudget-std::min(live,state->streamBudget);
        for(const auto& request:requests) {
            auto* row=impl_->find(*state,request.key);
            if(!row||row->bytes||!row->selected||!request.bytes||row->requested!=request.bytes||
               request.bytes>remaining||std::find(rows.begin(),rows.end(),row)!=rows.end())return false;
            rows.push_back(row);
            remaining-=request.bytes;
        }
        for(auto* row:rows) {
            row->bytes=row->requested;
            pageBytes(*state,row->kind)+=row->bytes;
            ++state->streamAllocations;
        }
        recordPeak(*state);
        return true;
    });
    if(!admitted)return {};
    for(auto& token:tokens)static_cast<Allocation&>(*token).charged=true;
    return tokens;
}

vsg::ref_ptr<vsg::Object> DevicePageBudget::reserveResident(DevicePageKind kind,uint64_t bytes) {
    const auto key=newKey();
    auto token=Allocation::create(impl_,key);
    token->charged=impl_->device->access([&](State* state) {
        if(!state||!impl_->id||!bytes)return false;
        auto row=std::find_if(state->pages.begin(),state->pages.end(),[](const auto& page){return !page.owner;});
        if(row==state->pages.end())return false;
        row->owner=impl_->id;
        row->key=key;
        row->kind=uint32_t(kind);
        row->bytes=bytes;
        row->pinned=true;
        pageBytes(*state,row->kind)+=bytes;
        state->pinnedBytes+=bytes;
        ++state->streamAllocations;
        recordPeak(*state);
        return true;
    });
    return token->charged?vsg::ref_ptr<vsg::Object>(token):nullptr;
}

DevicePageUsage DevicePageBudget::usage() const {
    return impl_->device->access([&](State* state) {
        DevicePageUsage result;
        if(!state)return result;
        result.budgetBytes=state->streamBudget;
        result.lightingBytes=liveBytes(*state);
        result.terrainBytes=state->terrainBytes;
        result.targetTextureBytes=state->targetTextureBytes;
        result.geometryBytes=state->geometryBytes;
        result.pinnedBytes=state->pinnedBytes;
        result.liveBytes=sceneBytes(*state)+result.lightingBytes;
        result.peakBytes=state->streamPeak;
        result.allocations=state->streamAllocations;
        result.releases=state->streamReleases;
        for(const auto& page:state->pages)if(page.owner==impl_->id) {
            auto& bytes=page.kind==uint32_t(DevicePageKind::TerrainTexture)?result.viewTerrainBytes:
                page.kind==uint32_t(DevicePageKind::TargetTexture)?result.viewTargetTextureBytes:result.viewGeometryBytes;
            bytes+=page.bytes;
        }
        return result;
    });
}

}
