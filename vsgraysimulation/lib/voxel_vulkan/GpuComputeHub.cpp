#include "GpuComputeHub.h"
#include <vsgraysim/asset_runtime/Digest.h>
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <map>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace vsgraysim::render {
namespace {
using Clock=std::chrono::steady_clock;
using Channel=GpuProductChannel;
// The rendezvous address is a hint. The receiver must still match the
// complete layout, queue families, identity and allocation requirements.
struct AssetAddress {
    sockaddr_un address{};
    socklen_t size{};
    AssetAddress(const std::string& prefix,const std::string& content){
        const auto key=prefix+"/asset/"+content;
        const auto name="voxel-p9-"+asset::sha256({key.begin(),key.end()});
        address.sun_family=AF_UNIX;
        if(name.size()+1>sizeof(address.sun_path))throw std::length_error("page address");
        std::memcpy(address.sun_path+1,name.data(),name.size());
        size=offsetof(sockaddr_un,sun_path)+1+name.size();
    }
    sockaddr* addr(){return reinterpret_cast<sockaddr*>(&address);}
};
struct Socket {
    int fd=-1;
    ~Socket(){if(fd>=0)close(fd);}
};
unsigned setting(const char* name,unsigned value,unsigned low,unsigned high){
    if(auto p=std::getenv(name)){
        auto end=p+std::strlen(p);
        unsigned v=0;
        auto parsed=std::from_chars(p,end,v);
        if(parsed.ec==std::errc{}&&parsed.ptr==end)return std::clamp(v,low,high);
    }
    return value;
}
bool trusted(int fd){
    ucred id{};
    socklen_t n=sizeof(id);
    return getsockopt(fd,SOL_SOCKET,SO_PEERCRED,&id,&n)==0&&n==sizeof(id)&&
           id.uid==geteuid()&&id.pid!=getpid();
}
std::string hexId(const std::array<uint8_t,VK_UUID_SIZE>& bytes){
    std::string s;
    constexpr char digits[]="0123456789abcdef";
    for(auto b:bytes){s+=digits[b>>4];s+=digits[b&15];}
    return s;
}
}
struct GpuComputeHub::Claim {
    Socket listener;
    bool remote=false;
    Channel::Kind kind{};
    compute::Key key;
    std::weak_ptr<void> identity;
    std::weak_ptr<GpuSharedPage> page;
    bool physical=false,asset=false;
    VkImage image{};
    VkExtent2D extent{};
};

struct GpuComputeHub::State {
    std::shared_ptr<VoxelDeviceContext> device;
    std::shared_ptr<GpuCacheLedger> ledger;
    std::string prefix;
    Socket wake;
    bool direct=false,pages=false;
    std::map<std::string,std::weak_ptr<GpuSharedPage>> local;
    std::mutex mutex;
    std::vector<std::shared_ptr<Claim>> offers;
    std::atomic_bool stressed{false};
    std::atomic_uint64_t exports{0};
    // Leases can outlive the hub (device cache or in-flight frame).
    std::shared_ptr<std::atomic_uint64_t> replicaUsage=std::make_shared<std::atomic_uint64_t>(0);
    const std::chrono::microseconds waitLimit{setting("VSGRAYSIM_COMPUTE_WAIT_US",2500,0,250000)};
    struct Sending {
        GpuComputedResourcePool::Lease source;
        std::shared_ptr<void> credit;
        std::shared_ptr<GpuProductImage> image;
        Channel::Transfer transfer; // fence retired before credit and lease
    };
    std::vector<std::unique_ptr<Sending>> sending;
    const std::chrono::microseconds initialWait{setting("VSGRAYSIM_COMPUTE_WAIT_US",12000,0,250000)};
    std::jthread worker;

    void notify()noexcept{
        uint64_t one=1;
        if(wake.fd>=0)while(write(wake.fd,&one,sizeof(one))<0&&errno==EINTR){}
    }
    ~State(){worker.request_stop();notify();}
    void serve(const Claim& offer)noexcept try {
        Socket peer{accept4(offer.listener.fd,nullptr,nullptr,SOCK_NONBLOCK|SOCK_CLOEXEC)};
        if(peer.fd<0||!trusted(peer.fd)||stressed||sending.size()>=6)return;
        if(offer.physical){
            if(auto page=offer.page.lock();page&&page->send(peer.fd,offer.key.value))++exports;
            return;
        }
        auto pin=device->computed.pin(offer.key,offer.identity);
        if(!pin)return;
        // Each consumer gets independent binary semaphores. Never fan out
        // the same one-shot signal or write into a published product.
        auto credit=ledger->reserve(uint64_t(offer.extent.width)*offer.extent.height*8);
        if(!credit)return;
        Channel channel(peer.fd,true);
        auto work=std::make_unique<Sending>();
        work->source=std::move(pin);
        work->credit=std::move(credit);
        if(channel.exchange(device,offer.kind,offer.key,offer.image,offer.extent,work->transfer,direct?&work->image:nullptr))++exports;
        if(work->transfer||work->image)sending.push_back(std::move(work));
    } catch(...) {}
    void run(std::stop_token stop)noexcept try {
        while(!stop.stop_requested()){
            std::vector<std::shared_ptr<Claim>> snapshot;
            {
                std::lock_guard guard(mutex);
                std::erase_if(offers,[](const auto& p){return p->physical?p->page.expired():p->identity.expired();});
                snapshot=offers;
            }
            std::vector<pollfd> fds{{wake.fd,POLLIN,0}};
            for(auto& item:snapshot)fds.push_back({item->listener.fd,POLLIN,0});
            std::erase_if(sending,[](auto& job){return (job->image?job->image->poll():job->transfer->wait(0))!=VK_TIMEOUT;});
            if(poll(fds.data(),fds.size(),sending.empty()?-1:2)<0){if(errno==EINTR)continue;break;}
            if(fds[0].revents){uint64_t n;while(read(wake.fd,&n,sizeof(n))<0&&errno==EINTR){}}
            for(size_t i=0;i<snapshot.size()&&!stop.stop_requested();++i)
                if(fds[1+i].revents&POLLIN)serve(*snapshot[i]);
        }
    }catch(...) {}
};

GpuComputeHub::GpuComputeHub(std::shared_ptr<VoxelDeviceContext> ctx):state_(std::make_unique<State>()){
    auto& s=*state_;
    s.device=std::move(ctx);
    const auto id=hexId(s.device->deviceId().uuid);
    s.ledger=std::make_shared<GpuCacheLedger>(id,uint64_t(setting("VSGRAYSIM_COMPUTE_MIB",32,1,4096))<<20);
    s.device->computed.attachLedger(s.ledger);
    if(std::getenv("VSGRAYSIM_NO_GPU_DISCOVERY")||
       !vkGetDeviceProcAddr(s.device->vk(),"vkGetMemoryFdKHR")||
       !vkGetDeviceProcAddr(s.device->vk(),"vkImportSemaphoreFdKHR"))return;
    s.direct=!std::getenv("VSGRAYSIM_BUFFER_PRODUCTS")&&GpuProductImage::supported(*s.device);
    s.pages=s.direct&&!std::getenv("VSGRAYSIM_NO_SHARED_PAGES")&&GpuSharedPage::supported(*s.device);
    s.prefix=std::string(s.pages?"voxel-pages-v10/":s.direct?"voxel-image-v2/":"voxel-products-v1/")+std::to_string(geteuid())+"/"+id+"/"+hexId(s.device->driverId())+"/";
    if(auto group=std::getenv("VSGRAYSIM_COMPUTE_GROUP"))s.prefix+=group;
    s.wake.fd=eventfd(0,EFD_CLOEXEC|EFD_NONBLOCK);
    if(s.wake.fd>=0)s.worker=std::jthread([&s](std::stop_token stop){s.run(stop);});
}
GpuComputeHub::~GpuComputeHub()=default;
std::shared_ptr<GpuComputeHub> GpuComputeHub::acquire(const std::shared_ptr<VoxelDeviceContext>& ctx)noexcept try {
    if(!ctx||!ctx->deviceId().valid()||std::getenv("VSGRAYSIM_NO_GPU_COMPUTE_CACHE"))return {};
    static std::mutex lock;
    static std::map<VkDevice,std::weak_ptr<GpuComputeHub>> hubs;
    std::lock_guard guard(lock);
    std::erase_if(hubs,[](const auto& item){return item.second.expired();});
    auto& weak=hubs[ctx->vk()];
    if(auto hub=weak.lock())return hub;
    auto hub=std::shared_ptr<GpuComputeHub>(new GpuComputeHub(ctx));
    weak=hub;
    return hub;
}catch(...) {return {};}
uint32_t GpuComputeHub::clients()const noexcept{return state_->ledger->clients();}
uint64_t GpuComputeHub::cap()const noexcept{return state_->ledger->limit();}
uint64_t GpuComputeHub::served()const noexcept{return state_->exports.load();}
void GpuComputeHub::pressure(bool high)noexcept{state_->stressed=high;}

void GpuComputeHub::begin(Frame& frame,Channel::Kind kind,const compute::Key& key,VkExtent2D extent)noexcept try {
    auto& s=*state_;
    if(s.wake.fd<0||s.stressed||kind>=Channel::Count||key.value.empty()||
       key.value.size()>16384||s.device->computed.contains(key))return;
    const auto path=s.prefix+"/"+std::to_string(kind)+"/"+key.value;
    const auto name="voxel-p6-"+asset::sha256({path.begin(),path.end()});
    sockaddr_un addr{};
    addr.sun_family=AF_UNIX;
    if(name.size()+1>sizeof(addr.sun_path))return;
    std::memcpy(addr.sun_path+1,name.data(),name.size());
    socklen_t size=offsetof(sockaddr_un,sun_path)+1+name.size();
    auto claim=std::make_shared<Claim>();
    int fd=claim->listener.fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(fd<0)return;
    claim->kind=kind;
    claim->key=key;
    claim->extent=extent;
    // Reserve all independent recipes before page preparation. No CPU waits
    // here, and abandoned recordings cannot advertise a partial image.
    if(bind(fd,reinterpret_cast<sockaddr*>(&addr),size)==0){
        if(listen(fd,8))return;
    }else{
        if(errno!=EADDRINUSE)return;
        ++frame.fallbacks;
        if(!(frame.cold?s.initialWait:s.waitLimit).count())return;
        if(!s.direct){
            frame.incoming[kind]=s.ledger->reserve(uint64_t(extent.width)*extent.height*8);
            if(!frame.incoming[kind])return;
        }
        if(connect(fd,reinterpret_cast<sockaddr*>(&addr),size)||!trusted(fd))return;
        claim->remote=true;
        ++frame.requests;
    }
    frame.claims[kind]=std::move(claim);
}catch(...) {}

namespace {
bool ready(GpuComputeHub::Frame& frame,int fd,std::chrono::microseconds limit){
    pollfd input{fd,POLLIN,0};
    if(poll(&input,1,0)>0){
        if(!(input.revents&POLLIN))return false;
        ++frame.ready;
        return true;
    }
    const auto remaining=limit-frame.waitSpent;
    if(remaining.count()<=0)return false;
    const auto begin=Clock::now();
    timespec timeout{0,remaining.count()*1000};
    int result=ppoll(&input,1,&timeout,nullptr);
    frame.waitSpent+=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-begin);
    return result>0&&(input.revents&POLLIN);
}
}
std::shared_ptr<GpuProductImage> GpuComputeHub::receiveImage(Frame& frame,Channel::Kind kind)noexcept try {
    auto& s=*state_;
    if(s.pages||!s.direct||kind>=Channel::Count||!frame.claims[kind]||!frame.claims[kind]->remote)return {};
    auto claim=std::move(frame.claims[kind]);
    if(!ready(frame,claim->listener.fd,frame.cold?s.initialWait:s.waitLimit))return {};
    Channel channel(claim->listener.fd,false);
    channel.poll();
    std::shared_ptr<GpuProductImage> result;
    Channel::Transfer unused;
    if(channel.exchange(s.device,kind,claim->key,VK_NULL_HANDLE,claim->extent,unused,&result))--frame.fallbacks;
    return result;
}catch(...) {return {};}

bool GpuComputeHub::request(Frame& frame,Channel::Kind kind,const GpuComputedResourcePool::Lease& lease,
                            VkImage image,VkExtent2D extent,Channel::Transfer& transfer)noexcept try {
    auto& s=*state_;
    if(s.pages||kind>=Channel::Count||!lease.needsCompute())return false;
    auto& claim=frame.claims[kind];
    if(!claim||claim->key.value!=lease.key().value||claim->extent.width!=extent.width||
       claim->extent.height!=extent.height)return false;
    if(!claim->remote){
        claim->image=image;
        claim->identity=lease.identity();
        return false;
    }
    auto peer=std::move(claim);
    if(s.direct||!ready(frame,peer->listener.fd,frame.cold?s.initialWait:s.waitLimit))return false;
    Channel channel(peer->listener.fd,false);
    channel.poll();
    if(!channel.exchange(s.device,kind,lease.key(),image,extent,transfer))return false;
    --frame.fallbacks;
    return true;
}catch(...) {return false;}

bool GpuComputeHub::sharedPages()const noexcept{return state_->pages&&state_->wake.fd>=0;}
GpuSharedPage::Ptr GpuComputeHub::product(Frame& frame,Channel::Kind kind)noexcept try {
    if(!sharedPages()||kind>=Channel::Count||!frame.claims[kind])return {};
    auto& s=*state_;
    auto& claim=frame.claims[kind];
    const auto size=claim->extent;
    const GpuSharedPage::Layout layout{GpuSharedPage::Kind::Product,size.width,size.height,1,
                                      VK_FORMAT_R16G16B16A16_SFLOAT,uint64_t(size.width)*size.height*8};
    if(claim->remote){
        auto peer=std::move(claim);
        if(!ready(frame,peer->listener.fd,frame.cold?s.initialWait:s.waitLimit))return {};
        auto page=GpuSharedPage::receive(*s.device,peer->listener.fd,peer->key.value,layout);
        if(page)--frame.fallbacks;
        return planRead(frame,std::move(page));
    }
    auto page=GpuSharedPage::create(*s.device,layout);
    claim->physical=true;
    claim->page=page;
    return page;
}catch(...){return {};}

void GpuComputeHub::prefetchAsset(Frame& frame,const std::string& content)noexcept try {
    auto& s=*state_;
    if(!sharedPages()||s.stressed||!(frame.cold?s.initialWait:s.waitLimit).count()||
       content.empty()||frame.prefetch.size()>=64||frame.prefetch.contains(content))return;
    AssetAddress address(s.prefix,content);
    auto claim=std::make_shared<Claim>();
    const int fd=claim->listener.fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(fd<0||connect(fd,address.addr(),address.size)||!trusted(fd))return;
    claim->remote=true;
    frame.prefetch.emplace(content,std::move(claim));
}catch(...) {}

GpuSharedPage::Ptr GpuComputeHub::assetPage(Frame& frame,std::string key,const GpuSharedPage::Layout& layout)noexcept try {
    auto& s=*state_;
    if(!sharedPages()||s.stressed||(layout.bytes<minimumAssetBytes&&layout.kind<=GpuSharedPage::Kind::Product)||key.empty()||frame.assets.size()>=192)return {};
    const auto content=key;
    // Include the physical layout as well as both source-content hashes.
    key=s.prefix+"/asset/"+std::to_string(s.device->uploadFamilies[0])+"/"+
        std::to_string(s.device->uploadFamilies[1])+"/"+std::to_string(uint32_t(layout.kind))+"/"+
        std::to_string(layout.width)+"/"+std::to_string(layout.height)+"/"+std::to_string(layout.levels)+
        "/"+std::to_string(layout.format)+"/"+std::to_string(layout.bytes)+"/"+key;
    if(key.size()>16384)return {};
    {
        std::lock_guard guard(s.mutex);
        if(auto i=s.local.find(key);i!=s.local.end())
            if(auto existing=i->second.lock()){++frame.localHits;return existing;}
        if(s.local.size()+frame.assets.size()>=256){
            std::erase_if(s.local,[](auto& item){return item.second.expired();});
            if(s.local.size()+frame.assets.size()>=256)return {};
        }
    }
    GpuSharedPage::Ptr page;
    std::shared_ptr<Claim> claim;
    if(auto pending=frame.prefetch.extract(content);pending){
        claim=std::move(pending.mapped());
    }else{
        AssetAddress address(s.prefix,content);
        claim=std::make_shared<Claim>();
        const int fd=claim->listener.fd=socket(AF_UNIX,SOCK_SEQPACKET|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
        if(fd<0)return {};
        if(bind(fd,address.addr(),address.size)==0){
            if(listen(fd,8))return {};
            page=GpuSharedPage::create(*s.device,layout);
        }else{
            if(errno!=EADDRINUSE||!(frame.cold?s.initialWait:s.waitLimit).count()||
               connect(fd,address.addr(),address.size)||!trusted(fd))return {};
            claim->remote=true;
        }
    }
    claim->asset=claim->physical=true;
    claim->key.value=key;
    if(claim->remote){
        const int fd=claim->listener.fd;
        pollfd input{fd,POLLIN,0};
        if(poll(&input,1,0)==0){
            // Never wait for the whole frame on one missing or busy peer.
            const auto remaining=(frame.cold?s.initialWait:s.waitLimit)-frame.assetWait;
            if(remaining.count()<=0)return {};
            const timespec timeout{0,std::min<int64_t>(remaining.count(),500)*1000};
            const auto begin=Clock::now();
            auto result=ppoll(&input,1,&timeout,nullptr);
            frame.assetWait+=std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-begin);
            if(result<=0)return {};
        }
        if(!(input.revents&POLLIN))return {};
        page=planRead(frame,GpuSharedPage::receive(*s.device,fd,key,layout));
        if(!page)return {};
        if(layout.kind==GpuSharedPage::Kind::Geometry)++frame.geometryImports;
        else if(layout.kind==GpuSharedPage::Kind::Terrain)++frame.terrainImports;
        else if(layout.kind==GpuSharedPage::Kind::Texture)++frame.textureImports;
    }
    claim->page=page;
    frame.assets.push_back(std::move(claim));
    return page;
}catch(...){return {};}

GpuSharedPage::Ptr GpuComputeHub::planRead(Frame& frame,GpuSharedPage::Ptr source)noexcept{
    if(!source||!source->imported()||state_->stressed||
       source->allocation()>frame.replicaBudget-frame.replicaBytes)return source;
    try{
        auto usage=state_->replicaUsage;
        const auto bytes=source->allocation();
        auto used=usage->load();
        do{
            if(used>frame.replicaBudget-bytes)return source;
        }while(!usage->compare_exchange_weak(used,used+bytes));
        std::shared_ptr<void> credit(nullptr,[usage,bytes](void*){usage->fetch_sub(bytes);});
        auto dst=GpuSharedPage::localCopy(*state_->device,source,std::move(credit));
        frame.copies.emplace_back(source,dst);
        frame.replicaBytes+=dst->allocation();
        return dst;
    }catch(...){return source;} // headroom lost, retain direct access
}

VkResult GpuComputeHub::submit(Frame& frame,const VkSubmitInfo& info,VkFence fence)noexcept try {
    auto& ctx=*state_->device;
    if(!frame.copies.empty()){
        const auto family=ctx.uploadFamilies[0];
        const auto dev=ctx.vk();
        VkCommandPool pool{};
        const VkCommandPoolCreateInfo create{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,nullptr,
            VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,family};
        auto result=vkCreateCommandPool(dev,&create,nullptr,&pool);
        if(result!=VK_SUCCESS)return result;
        frame.copyPool=std::shared_ptr<void>(nullptr,[dev,pool](void*){vkDestroyCommandPool(dev,pool,nullptr);});
        VkCommandBuffer cmd{};
        const VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,nullptr,pool,
            VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
        if((result=vkAllocateCommandBuffers(dev,&alloc,&cmd))!=VK_SUCCESS)return result;
        const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,nullptr,
            VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        if((result=vkBeginCommandBuffer(cmd,&begin))!=VK_SUCCESS)return result;
        GpuPageBatch sources;
        for(auto& [src,dst]:frame.copies)sources.use(src);
        sources.barrier(cmd,family,true);
        for(auto& [src,dst]:frame.copies)src->copyTo(cmd,*dst);
        const VkMemoryBarrier visible{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_MEMORY_READ_BIT};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            0,1,&visible,0,nullptr,0,nullptr);
        sources.barrier(cmd,family,false);
        if((result=vkEndCommandBuffer(cmd))!=VK_SUCCESS)return result;
        VkSubmitInfo copy{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        copy.commandBufferCount=1;copy.pCommandBuffers=&cmd;
        result=sources.submit(ctx,*state_->ledger,copy,VK_NULL_HANDLE);
        if(result!=VK_SUCCESS)return result;
        frame.copyWaits=sources.waits();
    }
    return frame.batch.submit(ctx,*state_->ledger,info,fence);
}catch(...){return VK_ERROR_OUT_OF_HOST_MEMORY;}

void GpuComputeHub::submitted(Frame& frame)noexcept try {
    auto& s=*state_;
    frame.prefetch.clear();
    if(frame.assets.empty()&&!std::any_of(frame.claims.begin(),frame.claims.end(),[](auto& p){return bool(p);}))return;
    {
        std::lock_guard guard(s.mutex);
        auto publish=[&](std::shared_ptr<Claim>& claim,bool asset){
            if(!claim)return;
            if(claim->physical){
                auto page=claim->page.lock();
                if(!page||!page->published())return;
                if(asset&&s.local.size()<256)s.local[claim->key.value]=page;
                if(claim->remote)return;
            }else if(!claim->image||claim->remote)return;
            s.offers.push_back(std::move(claim));
        };
        for(auto& claim:frame.claims)publish(claim,false);
        for(auto& claim:frame.assets)publish(claim,true);
        frame.assets.clear();
        std::erase_if(s.local,[](auto& item){return item.second.expired();});
        // Visibility leases take precedence over the directory. Withdrawing
        // an offer must never invalidate an in-flight descriptor.
        size_t assets=0,products=0;
        // Retain the newest offers in separate budgets. Animated sky
        // versions cannot displace long-lived terrain and model pages.
        for(auto i=s.offers.end();i!=s.offers.begin();){
            const auto& offer=*--i;
            if(offer->asset?++assets>256:++products>12)i=s.offers.erase(i);
        }
    }
    s.notify();
}catch(...) {}
}
