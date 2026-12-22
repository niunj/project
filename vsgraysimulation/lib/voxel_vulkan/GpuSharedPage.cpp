#include "GpuSharedPage.h"
#include <algorithm>
#include <cstring>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

namespace vsgraysim::render {
namespace {
constexpr auto memoryType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr auto semaphoreType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr auto both=VK_EXTERNAL_MEMORY_FEATURE_EXPORTABLE_BIT|VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT;
using Kind=GpuSharedPage::Kind;
struct Wire {
    uint32_t magic=0x5658500a;
    uint32_t type=0;
    uint64_t allocation=0;
    GpuSharedPage::Layout layout{};
};
void check(VkResult result){
    if(result!=VK_SUCCESS)throw std::runtime_error("shared GPU page "+std::to_string(result));
}
constexpr auto read=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
}
bool GpuSharedPage::supported(const VoxelDeviceContext& ctx)noexcept{
    if(!ctx.indexing.timelineSemaphore||!vkGetDeviceProcAddr(ctx.vk(),"vkGetSemaphoreFdKHR")||
       !vkGetDeviceProcAddr(ctx.vk(),"vkImportSemaphoreFdKHR")||!vkGetDeviceProcAddr(ctx.vk(),"vkGetMemoryFdKHR"))return false;
    VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,nullptr,VK_SEMAPHORE_TYPE_TIMELINE};
    VkPhysicalDeviceExternalSemaphoreInfo info{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO,&type,semaphoreType};
    VkExternalSemaphoreProperties props{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
    vkGetPhysicalDeviceExternalSemaphoreProperties(ctx.physical(),&info,&props);
    constexpr auto required=VK_EXTERNAL_SEMAPHORE_FEATURE_EXPORTABLE_BIT|VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT;
    return (props.externalSemaphoreFeatures&required)==required;
}
GpuSharedPage::~GpuSharedPage(){
    if(chartView_)vkDestroyImageView(device_,chartView_,nullptr);
    if(view_)vkDestroyImageView(device_,view_,nullptr);
    if(image_)vkDestroyImage(device_,image_,nullptr);
    if(buffer_)vkDestroyBuffer(device_,buffer_,nullptr);
    if(memory_)vkFreeMemory(device_,memory_,nullptr);
    if(timeline_)vkDestroySemaphore(device_,timeline_,nullptr);
    if(serial_)munmap(serial_,sizeof(uint64_t));
    for(int fd:fd_)if(fd>=0)close(fd);
}
GpuSharedPage::Ptr GpuSharedPage::create(VoxelDeviceContext& ctx,const Layout& layout){
    Ptr page(new GpuSharedPage);
    page->initialize(ctx,layout,false);
    return page;
}
void GpuSharedPage::initialize(VoxelDeviceContext& ctx,const Layout& layout,bool import){
    device_=ctx.vk();
    layout_=layout;
    imported_=import;
    VkMemoryRequirements req{};
    // Uploads may run on the dedicated transfer family. Only the graphics
    // submission publishes ownership to another logical device.
    auto sharing=[&](auto& info){
        if(ctx.transfer&&layout.kind!=Kind::Product){
            info.sharingMode=VK_SHARING_MODE_CONCURRENT;
            concurrent_=true;
            info.queueFamilyIndexCount=2;
            info.pQueueFamilyIndices=ctx.uploadFamilies.data();
        }
    };
    if(layout.kind==Kind::Geometry||layout.kind==Kind::SolidBank||layout.kind==Kind::SpatialIndex||layout.kind==Kind::ProbeBlock){
        const VkBufferUsageFlags usage=layout.kind==Kind::Geometry?
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT:
            VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        VkPhysicalDeviceExternalBufferInfo query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,nullptr,0,usage,memoryType};
        VkExternalBufferProperties props{VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES};
        vkGetPhysicalDeviceExternalBufferProperties(ctx.physical(),&query,&props);
        if((props.externalMemoryProperties.externalMemoryFeatures&both)!=both)throw std::runtime_error("external vertex format");
        VkExternalMemoryBufferCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,nullptr,memoryType};
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,&ext};
        info.size=layout.bytes;info.usage=usage;
        sharing(info);
        check(vkCreateBuffer(device_,&info,nullptr,&buffer_));
        vkGetBufferMemoryRequirements(device_,buffer_,&req);
    }else{
        VkImageUsageFlags usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
        const VkImageCreateFlags flags=layout.kind==Kind::ChartAtlas?VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT:0;
        if(layout.kind==Kind::Product||layout.kind==Kind::ChartAtlas)usage|=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        else usage|=VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        VkPhysicalDeviceExternalImageFormatInfo external{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO,nullptr,memoryType};
        VkPhysicalDeviceImageFormatInfo2 query{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2,&external,
            layout.format,VK_IMAGE_TYPE_2D,VK_IMAGE_TILING_OPTIMAL,usage,flags};
        VkExternalImageFormatProperties props{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 result{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2,&props};
        check(vkGetPhysicalDeviceImageFormatProperties2(ctx.physical(),&query,&result));
        if((props.externalMemoryProperties.externalMemoryFeatures&both)!=both||
           result.imageFormatProperties.maxMipLevels<layout.levels)throw std::runtime_error("external page format");
        VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO,nullptr,memoryType};
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,&ext};
        info.flags=flags;info.imageType=VK_IMAGE_TYPE_2D;info.format=layout.format;info.extent={layout.width,layout.height,1};
        info.mipLevels=layout.levels;info.arrayLayers=1;info.samples=VK_SAMPLE_COUNT_1_BIT;info.usage=usage;
        sharing(info);
        check(vkCreateImage(device_,&info,nullptr,&image_));
        vkGetImageMemoryRequirements(device_,image_,&req);
    }
    if(import){
        if(type_>=VK_MAX_MEMORY_TYPES||!(req.memoryTypeBits&(1u<<type_))||req.size!=allocation_)
            throw std::invalid_argument("incompatible shared allocation");
    }else{
        VkPhysicalDeviceMemoryProperties props{};
        vkGetPhysicalDeviceMemoryProperties(ctx.physical(),&props);
        while(type_<props.memoryTypeCount&&(!(req.memoryTypeBits&(1u<<type_))||
            !(props.memoryTypes[type_].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)))++type_;
        if(type_==props.memoryTypeCount)throw std::runtime_error("no local external type");
        allocation_=req.size;
        fd_[2]=ctx.allocator.sharedImageCreditFd(allocation_);
        if(fd_[2]<0)throw std::runtime_error("physical page budget");
        if(!replica_){
            fd_[3]=memfd_create("voxel-page-serial",MFD_CLOEXEC|MFD_ALLOW_SEALING);
            if(fd_[3]<0||ftruncate(fd_[3],sizeof(uint64_t))||
               fcntl(fd_[3],F_ADD_SEALS,F_SEAL_SHRINK|F_SEAL_GROW|F_SEAL_SEAL)<0)
                throw std::runtime_error("shared timeline storage");
        }
    }
    if(!replica_){
        struct stat st{};
        const int seals=fcntl(fd_[3],F_GET_SEALS);
        if(fstat(fd_[3],&st)||st.st_size!=sizeof(uint64_t)||seals<0||!(seals&F_SEAL_SHRINK))
            throw std::runtime_error("invalid shared serial");
        // SCM_RIGHTS duplicates the same serial memfd. Each participating
        // process sees the same inode, including after the supplier has exited.
        lockId_=st.st_ino;
        void* map=mmap(nullptr,sizeof(uint64_t),PROT_READ|PROT_WRITE,MAP_SHARED,fd_[3],0);
        if(map==MAP_FAILED)throw std::runtime_error("shared timeline mapping");
        serial_=static_cast<uint64_t*>(map);
    }
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,nullptr,image_,buffer_};
    VkExportMemoryAllocateInfo out{VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO,&dedicated,memoryType};
    VkImportMemoryFdInfoKHR in{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,&dedicated,memoryType,fd_[0]};
    VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        import?static_cast<void*>(&in):static_cast<void*>(&out),req.size,type_};
    check(vkAllocateMemory(device_,&alloc,nullptr,&memory_));
    if(import)fd_[0]=-1;
    if(image_){
        check(vkBindImageMemory(device_,image_,memory_,0));
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image=image_;info.viewType=VK_IMAGE_VIEW_TYPE_2D;info.format=layout.format;
        info.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,layout.levels,0,1};
        VkImageViewUsageCreateInfo sampled{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO,nullptr,VK_IMAGE_USAGE_SAMPLED_BIT};
        if(layout.kind==Kind::ChartAtlas){
            check(vkCreateImageView(device_,&info,nullptr,&chartView_));
            info.pNext=&sampled;
            info.format=VK_FORMAT_R8G8B8A8_SRGB;
        }
        check(vkCreateImageView(device_,&info,nullptr,&view_));
    }else check(vkBindBufferMemory(device_,buffer_,memory_,0));
    if(replica_)return; // no exported handles, serial, or timeline for a private reader
    VkExportSemaphoreCreateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,nullptr,semaphoreType};
    VkSemaphoreTypeCreateInfo timeline{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,import?nullptr:&exportInfo,VK_SEMAPHORE_TYPE_TIMELINE};
    VkSemaphoreCreateInfo sem{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,&timeline};
    check(vkCreateSemaphore(device_,&sem,nullptr,&timeline_));
    if(import){
        auto fn=reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(vkGetDeviceProcAddr(device_,"vkImportSemaphoreFdKHR"));
        VkImportSemaphoreFdInfoKHR input{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,nullptr,timeline_,0,semaphoreType,fd_[1]};
        check(fn(device_,&input));fd_[1]=-1;
        published_=true;
    }else{
        auto getMemory=reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(device_,"vkGetMemoryFdKHR"));
        auto getSemaphore=reinterpret_cast<PFN_vkGetSemaphoreFdKHR>(vkGetDeviceProcAddr(device_,"vkGetSemaphoreFdKHR"));
        VkMemoryGetFdInfoKHR m{VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR,nullptr,memory_,memoryType};
        VkSemaphoreGetFdInfoKHR s{VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,nullptr,timeline_,semaphoreType};
        check(getMemory(device_,&m,&fd_[0]));
        check(getSemaphore(device_,&s,&fd_[1]));
    }
}
bool GpuSharedPage::send(int socket,std::string_view key)const noexcept{
    if(!published()||imported_||key.empty()||key.size()>16384)return false;
    Wire wire{};wire.type=type_;wire.allocation=allocation_;wire.layout=layout_;
    iovec parts[]={{&wire,sizeof(wire)},{const_cast<char*>(key.data()),key.size()}};
    alignas(cmsghdr) char control[CMSG_SPACE(4*sizeof(int))]{};
    msghdr msg{};msg.msg_iov=parts;msg.msg_iovlen=2;
    msg.msg_control=control;msg.msg_controllen=sizeof(control);
    auto c=CMSG_FIRSTHDR(&msg);
    c->cmsg_level=SOL_SOCKET;c->cmsg_type=SCM_RIGHTS;c->cmsg_len=CMSG_LEN(4*sizeof(int));
    std::memcpy(CMSG_DATA(c),fd_.data(),4*sizeof(int));
    return sendmsg(socket,&msg,MSG_DONTWAIT|MSG_NOSIGNAL)==ssize_t(sizeof(wire)+key.size());
}
GpuSharedPage::Ptr GpuSharedPage::receive(VoxelDeviceContext& ctx,int socket,std::string_view key,const Layout& layout){
    Ptr page(new GpuSharedPage);
    Wire wire{};
    char data[16384];
    iovec parts[]={{&wire,sizeof(wire)},{data,sizeof(data)}};
    alignas(cmsghdr) char control[CMSG_SPACE(4*sizeof(int))]{};
    msghdr msg{};msg.msg_iov=parts;msg.msg_iovlen=2;
    msg.msg_control=control;msg.msg_controllen=sizeof(control);
    const auto n=recvmsg(socket,&msg,MSG_DONTWAIT|MSG_CMSG_CLOEXEC);
    if(n<=0)return {};
    unsigned count=0;
    for(auto c=CMSG_FIRSTHDR(&msg);c;c=CMSG_NXTHDR(&msg,c)){
        if(c->cmsg_level!=SOL_SOCKET||c->cmsg_type!=SCM_RIGHTS)continue;
        auto values=reinterpret_cast<int*>(CMSG_DATA(c));
        for(size_t i=0;i<(c->cmsg_len-CMSG_LEN(0))/sizeof(int);++i){
            if(count<4)page->fd_[count]=values[i];else close(values[i]);
            ++count;
        }
    }
    if(count!=4||msg.msg_flags&(MSG_TRUNC|MSG_CTRUNC)||n!=ssize_t(sizeof(wire)+key.size())||
       wire.magic!=Wire{}.magic||wire.layout!=layout||std::memcmp(data,key.data(),key.size()))return {};
    page->type_=wire.type;page->allocation_=wire.allocation;
    page->initialize(ctx,layout,true);
    return page;
}

// A private replica has a distinct physical ledger lease. It is never
// re-exported. The producer can resume as soon as the copy batch releases
// ownership, independently of the consumer's graphics submission.
GpuSharedPage::Ptr GpuSharedPage::localCopy(VoxelDeviceContext& ctx,const Ptr& source,std::shared_ptr<void> credit){
    Ptr p(new GpuSharedPage);
    p->replicaCredit_=std::move(credit);
    p->replica_=true;
    p->initialize(ctx,source->layout_,false);
    p->imported_=true;
    p->published_=true;
    return p;
}
void GpuSharedPage::copyTo(VkCommandBuffer cmd,const GpuSharedPage& dst)const{
    if(buffer_){
        const VkBufferCopy region{0,0,layout_.bytes};
        vkCmdCopyBuffer(cmd,buffer_,dst.buffer_,1,&region);
        return;
    }
    const VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT,0,layout_.levels,0,1};
    constexpr auto ignored=VK_QUEUE_FAMILY_IGNORED;
    constexpr auto srcLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,dstLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkImageMemoryBarrier b[2]={
        {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,VK_ACCESS_MEMORY_READ_BIT,VK_ACCESS_TRANSFER_READ_BIT,
         read,srcLayout,ignored,ignored,image_,all},
        {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,0,VK_ACCESS_TRANSFER_WRITE_BIT,
         VK_IMAGE_LAYOUT_UNDEFINED,dstLayout,ignored,ignored,dst.image_,all}};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,2,b);
    for(uint32_t level=0;level<layout_.levels;++level){
        const VkImageSubresourceLayers layer{VK_IMAGE_ASPECT_COLOR_BIT,level,0,1};
        const VkImageCopy region{layer,{},layer,{},
            {std::max(1u,layout_.width>>level),std::max(1u,layout_.height>>level),1}};
        vkCmdCopyImage(cmd,image_,srcLayout,dst.image_,dstLayout,1,&region);
    }
    for(auto& item:b){
        item.srcAccessMask=item.dstAccessMask;item.dstAccessMask=VK_ACCESS_MEMORY_READ_BIT;
        item.oldLayout=item.newLayout;item.newLayout=read;
    }
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,0,nullptr,0,nullptr,2,b);
}
void GpuPageBatch::use(const GpuSharedPage::Ptr& page){
    if(page&&!page->replica()&&std::find(pages_.begin(),pages_.end(),page)==pages_.end())pages_.push_back(page);
}
void GpuPageBatch::barrier(VkCommandBuffer cmd,uint32_t family,bool acquire){
    std::vector<VkImageMemoryBarrier> images;
    std::vector<VkBufferMemoryBarrier> buffers;
    const VkAccessFlags before=acquire?0:VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    const VkAccessFlags after=acquire?VK_ACCESS_MEMORY_READ_BIT:0;
    for(auto& page:pages_){
        const auto local=page->concurrent_?VK_QUEUE_FAMILY_IGNORED:family;
        const auto src=acquire?VK_QUEUE_FAMILY_EXTERNAL:local,dst=acquire?local:VK_QUEUE_FAMILY_EXTERNAL;
        if(acquire&&!page->published())continue;
        if(page->image_){
            images.push_back({VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,nullptr,before,after,read,read,
                src,dst,page->image_,{VK_IMAGE_ASPECT_COLOR_BIT,0,page->layout_.levels,0,1}});
        }else buffers.push_back({VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,nullptr,before,after,
                                 src,dst,page->buffer_,0,VK_WHOLE_SIZE});
    }
    if(!images.empty()||!buffers.empty())
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,0,
            0,nullptr,uint32_t(buffers.size()),buffers.data(),uint32_t(images.size()),images.data());
}
VkResult GpuPageBatch::submit(VoxelDeviceContext& ctx,GpuCacheLedger& ledger,const VkSubmitInfo& base,VkFence fence)noexcept try {
    if(pages_.empty())return ctx.submit(base,fence);
    std::vector<VkSemaphore> waits,signals;
    std::vector<VkPipelineStageFlags> stages;
    for(unsigned i=0;i<base.waitSemaphoreCount;++i){
        waits.push_back(base.pWaitSemaphores[i]);stages.push_back(base.pWaitDstStageMask[i]);
    }
    for(unsigned i=0;i<base.signalSemaphoreCount;++i)signals.push_back(base.pSignalSemaphores[i]);
    std::vector<uint64_t> before(waits.size()),after(signals.size());
    // Preserve the frame graph's transfer/compute timelines. Vulkan
    // requires a single value array, including all binary semaphores.
    auto chain=base.pNext;
    if(chain&&static_cast<const VkBaseInStructure*>(chain)->sType==VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO){
        const auto& old=*static_cast<const VkTimelineSemaphoreSubmitInfo*>(chain);
        if(old.waitSemaphoreValueCount!=before.size()||old.signalSemaphoreValueCount!=after.size())
            return VK_ERROR_INITIALIZATION_FAILED;
        if(!before.empty())std::copy_n(old.pWaitSemaphoreValues,before.size(),before.begin());
        if(!after.empty())std::copy_n(old.pSignalSemaphoreValues,after.size(),after.begin());
        chain=old.pNext;
    }
    for(auto& page:pages_){
        if(page->published()){
            waits.push_back(page->timeline_);
            stages.push_back(VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            before.push_back(0);
        }
        signals.push_back(page->timeline_);after.push_back(0);
    }
    waits_=uint32_t(waits.size())-base.waitSemaphoreCount;
    VkTimelineSemaphoreSubmitInfo values{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,chain,
        uint32_t(before.size()),before.data(),uint32_t(after.size()),after.data()};
    auto info=base;
    info.pNext=&values;info.waitSemaphoreCount=uint32_t(waits.size());
    info.pWaitSemaphores=waits.data();info.pWaitDstStageMask=stages.data();
    info.signalSemaphoreCount=uint32_t(signals.size());info.pSignalSemaphores=signals.data();

    // New pages are unreachable until submitted(). Only intersecting
    // read sets need interprocess arbitration. Acquire all stripes in the
    // same order, beyond the ledger's 1 TiB reservation range. OFD locks
    // are released by the kernel on process death.
    std::vector<off_t> locks;
    locks.reserve(waits_);
    for(auto& page:pages_)if(page->published())
        locks.push_back((off_t(1)<<42)+(page->lockId_&0xffffffffu));
    std::sort(locks.begin(),locks.end());
    locks.erase(std::unique(locks.begin(),locks.end()),locks.end());
    std::unique_lock guard(ledger.submissionMutex,std::defer_lock);
    if(!locks.empty())guard.lock();
    struct TicketLocks{
        int fd;
        const std::vector<off_t>& ids;
        size_t held=0;
        bool set(off_t id,short mode)const{
            struct flock f{};
            f.l_type=mode;f.l_whence=SEEK_SET;f.l_start=id;f.l_len=1;
            while(fcntl(fd,F_OFD_SETLKW,&f)<0)if(errno!=EINTR)return false;
            return true;
        }
        ~TicketLocks(){while(held)set(ids[--held],F_UNLCK);}
    } tickets{ledger.submissionGate(),locks};
    for(auto id:locks){
        if(!tickets.set(id,F_WRLCK))return VK_ERROR_INITIALIZATION_FAILED;
        ++tickets.held;
    }
    unsigned w=base.waitSemaphoreCount,s=base.signalSemaphoreCount;
    for(auto& page:pages_){
        auto n=*page->serial_;
        if(n>=UINT64_MAX-1||bool(n)!=page->published())return VK_ERROR_DEVICE_LOST;
        if(n)before[w++]=n;
        after[s++]=n+1;
    }
    // A crash inside vkQueueSubmit must not leave an apparently readable
    // version with ambiguous ownership or an unsignalled timeline wait.
    for(auto& page:pages_)*page->serial_=UINT64_MAX;
    const auto result=ctx.submit(info,fence);
    s=base.signalSemaphoreCount;
    for(auto& page:pages_){
        const auto value=after[s++];
        *page->serial_=result==VK_SUCCESS?value:value-1;
        if(result==VK_SUCCESS)page->published_.store(true,std::memory_order_release);
    }
    return result;
}catch(...){return VK_ERROR_OUT_OF_HOST_MEMORY;}
}
