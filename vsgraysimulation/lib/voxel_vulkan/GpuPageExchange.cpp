#include "GpuPageExchange.h"
#include <fcntl.h>
#include <unistd.h>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
constexpr VkBufferUsageFlags usage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT;
constexpr auto memoryType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
constexpr auto semaphoreType=VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_OPAQUE_FD_BIT;
void check(VkResult r,const char* what) {
    if(r!=VK_SUCCESS)throw std::runtime_error(std::string(what)+" ("+std::to_string(r)+")");
}
int duplicate(int fd) {
    int copy=fcntl(fd,F_DUPFD_CLOEXEC,0);
    if(copy<0)throw std::runtime_error("invalid external descriptor");
    return copy;
}
VkDeviceSize sizeOf(const GpuPageExchange::Offer& info) {
    if(!info.pageBytes||info.pageBytes%4||!info.pages||info.pages>1048576||
       VkDeviceSize(info.pageBytes)*info.pages>(1ull<<30))
        throw std::invalid_argument("invalid shared GPU page extent");
    return VkDeviceSize(info.pageBytes)*info.pages;
}
}

GpuPageExchange::GpuPageExchange(std::shared_ptr<VoxelDeviceContext> ctx,uint32_t bytes,uint32_t count) {
    if(!ctx||!ctx->deviceId().valid())throw std::invalid_argument("missing GPU identity");
    offer_={ctx->deviceId().uuid,ctx->driverId(),0,0,bytes,count};
    const auto size=sizeOf(offer_);
    if(size>ctx->allocator.pageBudget(1))throw std::length_error("external pages exceed device allowance");
    storage_=ExternalDisplayBuffer::allocate(ctx,size,usage);
    offer_.type=storage_->typeIndex_;
    offer_.allocation=storage_->allocation();
    frame_.initialize(ctx->vk(),ctx->uploadFamilies[0]);
}
GpuPageExchange::GpuPageExchange(std::shared_ptr<VoxelDeviceContext> ctx,const Offer& info,const std::array<int,3>& fds)
    :offer_(info),reader_(true) {
    const auto size=sizeOf(info);
    if(!ctx||!ctx->deviceId().valid()||ctx->deviceId().uuid!=info.device||ctx->driverId()!=info.driver||
       info.type>=VK_MAX_MEMORY_TYPES)throw std::invalid_argument("GPU or driver mismatch");
    const auto dev=ctx->vk();
    auto import=reinterpret_cast<PFN_vkImportSemaphoreFdKHR>(vkGetDeviceProcAddr(dev,"vkImportSemaphoreFdKHR"));
    if(!import||!vkGetDeviceProcAddr(dev,"vkGetMemoryFdKHR"))throw std::runtime_error("Vulkan FD import unavailable");
    storage_=std::shared_ptr<ExternalDisplayBuffer>(new ExternalDisplayBuffer);
    auto& b=*storage_;
    b.context_=ctx;b.bytes_=size;b.allocation_=info.allocation;
    VkExternalMemoryBufferCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,nullptr,memoryType};
    VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,&ext};
    buffer.size=size;buffer.usage=usage;
    check(vkCreateBuffer(dev,&buffer,nullptr,&b.buffer_),"create imported page buffer");
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(dev,b.buffer_,&req);
    if(req.size!=info.allocation||!(req.memoryTypeBits&(1u<<info.type)))
        throw std::invalid_argument("shared page allocation mismatch");
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.buffer=b.buffer_;
    VkImportMemoryFdInfoKHR incoming{VK_STRUCTURE_TYPE_IMPORT_MEMORY_FD_INFO_KHR,&dedicated,memoryType,duplicate(fds[0])};
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,&incoming,req.size,info.type};
    auto result=vkAllocateMemory(dev,&allocation,nullptr,&b.memory_);
    if(result!=VK_SUCCESS)::close(incoming.fd);
    check(result,"import external GPU pages");
    b.accounting_=ctx->allocator.trackExternal(req.size,true);
    check(vkBindBufferMemory(dev,b.buffer_,b.memory_,0),"bind external GPU pages");
    auto semaphore=[&](VkSemaphore& s,int fd){
        VkSemaphoreCreateInfo create{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        check(vkCreateSemaphore(dev,&create,nullptr,&s),"create import semaphore");
        VkImportSemaphoreFdInfoKHR input{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,nullptr,s,0,semaphoreType,duplicate(fd)};
        const auto status=import(dev,&input);
        if(status!=VK_SUCCESS)::close(input.fd);
        check(status,"import semaphore");
    };
    semaphore(b.ready_,fds[1]);semaphore(b.returned_,fds[2]);
    frame_.initialize(dev,ctx->uploadFamilies[0]);
}

GpuPageExchange::Submission GpuPageExchange::publish(std::span<const Page> pages,uint64_t ack) {
    if(reader_||pages.size()!=offer_.pages||ack!=generation_||generation_==UINT64_MAX)
        throw std::invalid_argument("wrong page count or unacknowledged generation");
    VkDeviceSize uploaded=0;
    std::vector<asset::PageVersion> next;
    next.reserve(pages.size());
    for(const auto& page:pages) {
        if(page.data.size()!=offer_.pageBytes)throw std::invalid_argument("wrong page size");
        next.push_back(page.version);
    }
    submit([&](VkCommandBuffer cmd,VkBuffer buffer,VkDeviceSize){
        for(size_t i=0;i<pages.size();++i) {
            if(!versions_.empty()&&next[i]==versions_[i])continue;
            const auto bytes=pages[i].data;
            for(size_t j=0;j<bytes.size();j+=65536)
                vkCmdUpdateBuffer(cmd,buffer,i*bytes.size()+j,std::min<size_t>(65536,bytes.size()-j),bytes.data()+j);
            uploaded+=bytes.size();
        }
    });
    versions_.swap(next);
    return {++generation_,uploaded};
}
GpuPageExchange::Submission GpuPageExchange::publishGpu(const ReadCommands& write,uint64_t ack) {
    if(reader_||!write||ack!=generation_||generation_==UINT64_MAX)
        throw std::invalid_argument("unacknowledged GPU product generation");
    submit(write);
    versions_.clear();
    return {++generation_,0};
}
void GpuPageExchange::consume(uint64_t generation,const ReadCommands& read) {
    if(!reader_||!read||!generation||generation!=generation_+1)throw std::invalid_argument("stale GPU generation");
    submit(read);
    generation_=generation;
}
void GpuPageExchange::submit(const ReadCommands& record) {
    // The queue transfer and the command arena use independent lifetimes.
    // Never reset or free an in-flight command buffer.
    auto& b=*storage_;
    auto& ctx=*b.context_;
    check(frame_.wait(0),"previous GPU page submission still in flight");
    check(vkResetCommandPool(ctx.vk(),frame_.commands,0),"reset page commands");
    auto cmd=frame_.command;
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,nullptr,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    check(vkBeginCommandBuffer(cmd,&begin),"begin page batch");
    constexpr VkPipelineStageFlags all=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    auto barrier=[&](bool acquire) {
        const auto local=ctx.uploadFamilies[0];
        const VkAccessFlags access=reader_?VK_ACCESS_MEMORY_READ_BIT:VK_ACCESS_TRANSFER_WRITE_BIT;
        VkBufferMemoryBarrier edge{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,nullptr,
            acquire?0u:access,acquire?access:0u,acquire?VK_QUEUE_FAMILY_EXTERNAL:local,
            acquire?local:VK_QUEUE_FAMILY_EXTERNAL,b.buffer_,0,VK_WHOLE_SIZE};
        vkCmdPipelineBarrier(cmd,all,all,0,0,nullptr,1,&edge,0,nullptr);
    };
    const bool wait=reader_||generation_;
    if(wait)barrier(true);
    record(cmd,b.buffer_,b.bytes_);
    barrier(false);
    check(vkEndCommandBuffer(cmd),"end page batch");
    VkSubmitInfo go{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    go.commandBufferCount=1;go.pCommandBuffers=&cmd;
    go.waitSemaphoreCount=wait?1u:0u;go.pWaitSemaphores=reader_?&b.ready_:&b.returned_;go.pWaitDstStageMask=&all;
    go.signalSemaphoreCount=1;go.pSignalSemaphores=reader_?&b.returned_:&b.ready_;
    check(vkResetFences(ctx.vk(),1,&frame_.fence),"reset page fence");
    check(ctx.submit(go,frame_.fence),"submit page batch");
    frame_.submitted();
}
}
