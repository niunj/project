#include "GpuPageExchange.h"
#include "GpuPageTable.h"
#include "VoxelFrameContext.h"
#include <iostream>
#include <fstream>
#include <vsgraysim/asset_runtime/File.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {
using namespace vsgraysim;
using namespace vsgraysim::render;
void check(bool ok,const char* what) {if(!ok)throw std::runtime_error(what);}
template<class F> void rejects(F f) {
    try {f();}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("invalid operation accepted");
}
asset::PageVersion version(unsigned i,unsigned n) {
    return asset::PageVersion::fromKey({asset::Kind::Voxel,"tile",std::to_string(n),"cells",i});
}
void queueValues() {
    // Synthetic handles, no Vulkan device needed. Check both mixed batches
    // and the binary-only path used on devices without timeline support.
    VoxelFrameContext slot;
    slot.transferReady=VkSemaphore(1);
    slot.computeReady=VkSemaphore(2);
    slot.queueEpoch=19;
    VkSemaphore waits[]={VkSemaphore(3),slot.transferReady,slot.computeReady};
    VkSemaphore signals[]={slot.computeReady,VkSemaphore(4)};
    VkSubmitInfo batch{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    batch.waitSemaphoreCount=3;
    batch.pWaitSemaphores=waits;
    batch.signalSemaphoreCount=2;
    batch.pSignalSemaphores=signals;
    VoxelFrameContext::QueueValues values;
    check(!values.bind(batch,slot).pNext,"binary-only queue received timeline values");
    slot.timelineEnabled=true;
    auto info=values.bind(batch,slot);
    check(info.pNext==&values.info&&values.waits==std::vector<uint64_t>{0,19,19}&&
          values.signals==std::vector<uint64_t>{19,0},"mixed queue values");
    ++slot.queueEpoch;
    values.bind(batch,slot);
    check(values.info.pWaitSemaphoreValues[2]==20,"stale frame epoch");
}
void policy() {
    queueValues();
    rejects([]{VoxelDeviceContext::acquire({},{});});
    GpuPageTable live;
    live.prepare(5,4);
    for(unsigned i=0;i<4;++i)live.map(version(i,1),i,i+1);
    rejects([&]{live.map(version(0,2),1,5);});
    rejects([&]{live.map(version(1,1),4,5);});
    rejects([&]{live.map(version(4,1),5,5);});
    check(live.size()==4,"failed binding modified a live page");
    check(live.victims({false,true,false,false,false},2,false,1,6)==std::vector<uint32_t>{4,2},"LRU order");
    check(!live.contains(version(1,2))&&live.at(version(1,1)).index==1,"version alias");
    check(GpuPageTable::capacity(9000,9001,12000,10000,false)==9001,"unnecessary resize");
    const auto cold=VoxelGpuAllocator::planBudget(8ull<<30,0,6ull<<30,2);
    const auto hot=VoxelGpuAllocator::planBudget(8ull<<30,0,80ull<<20,2);
    check(cold.working==256ull<<20&&cold.retention>0&&!cold.pressure&&hot.pressure&&
          hot.working==40ull<<20&&!hot.retention,"live budget adjustment");
    const auto ample=VoxelGpuAllocator::planResidency(cold,1ull<<30,7ull<<30,2,2,6ull<<30);
    const auto scarce=VoxelGpuAllocator::planResidency(cold,6ull<<30,7ull<<30,2,2,6ull<<30);
    const auto excess=VoxelGpuAllocator::planResidency(cold,8ull<<30,7ull<<30,2,2,6ull<<30);
    const auto busy=VoxelGpuAllocator::planResidency(cold,1ull<<30,7ull<<30,2,2,1ull<<30);
    check(ample.working==512ull<<20&&!ample.pressure&&scarce.working==cold.working&&
          scarce.retention<ample.retention&&busy.working==cold.working&&excess.pressure&&
          !excess.retention&&excess.working==cold.working,"cross-view residency planning");
}
using Offer=GpuPageExchange::Offer;
using Fds=std::array<int,3>;
void transfer(int socket,Offer& offer,Fds& descriptors,bool writer) {
    alignas(cmsghdr) char control[CMSG_SPACE(sizeof(Fds))]{};
    iovec payload{&offer,sizeof(offer)};
    msghdr msg{};
    msg.msg_iov=&payload;msg.msg_iovlen=1;
    msg.msg_control=control;msg.msg_controllen=sizeof(control);
    if(writer) {
        auto* c=CMSG_FIRSTHDR(&msg);
        c->cmsg_level=SOL_SOCKET;c->cmsg_type=SCM_RIGHTS;c->cmsg_len=CMSG_LEN(sizeof(Fds));
        std::memcpy(CMSG_DATA(c),descriptors.data(),sizeof(Fds));
        check(sendmsg(socket,&msg,MSG_NOSIGNAL)==sizeof(offer),"offer");
    }else{
        check(recvmsg(socket,&msg,MSG_CMSG_CLOEXEC)==sizeof(offer),"receive");
        auto* c=CMSG_FIRSTHDR(&msg);
        check(c&&c->cmsg_level==SOL_SOCKET&&c->cmsg_type==SCM_RIGHTS&&c->cmsg_len==CMSG_LEN(sizeof(Fds)),"FDs");
        std::memcpy(descriptors.data(),CMSG_DATA(c),sizeof(Fds));
    }
}
void sendSerial(int s,uint64_t v){check(send(s,&v,sizeof(v),MSG_NOSIGNAL)==sizeof(v),"send serial");}
uint64_t receive(int s){
    uint64_t v=0;
    check(recv(s,&v,sizeof(v),0)==sizeof(v),"missing serial");
    return v;
}
std::shared_ptr<VoxelDeviceContext> context() {
    auto instance=VoxelDeviceContext::defaultInstance();
    auto a=selectVulkanAdapter(instance->vk());
    auto ctx=VoxelDeviceContext::acquire(instance,a);
    check(ctx==VoxelDeviceContext::acquire(instance,a),"duplicate logical device");
    check(ctx==VoxelDeviceContext::acquire(instance,a,VulkanWorkload::Display),"existing device can serve display");
    return ctx;
}
constexpr uint32_t stride=16384;
void reader(int socket,const char* source) {
    // The test oracle uses a separate read, independent of the producer's
    // chunk cache and Vulkan upload path.
    std::vector<uint8_t> reference(3*stride);
    if(source) {
        std::ifstream in(source,std::ios::binary);
        check(bool(in.read(reinterpret_cast<char*>(reference.data()),reference.size())),"read reference chunks");
    } else {
        for(unsigned i=0;i<3;++i)std::fill_n(reference.data()+i*stride,stride,i==0?31:11+i);
    }
    Offer o{};
    Fds fds;
    transfer(socket,o,fds,false);
    auto ctx=context();
    auto wrong=o;wrong.driver[3]^=1;
    rejects([&]{GpuPageExchange invalid(ctx,wrong,fds);});
    {
        GpuPageExchange input(ctx,o,fds);
        for(auto fd:fds)close(fd);
        check(ctx->allocator.stats().importedBytes==o.allocation,"imported memory accounting");
        VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        info.size=2*stride;info.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkBuffer dst{};
        check(vkCreateBuffer(ctx->vk(),&info,nullptr,&dst)==VK_SUCCESS,"readback buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(ctx->vk(),dst,&req);
        VkPhysicalDeviceMemoryProperties heap{};
        vkGetPhysicalDeviceMemoryProperties(ctx->physical(),&heap);
        unsigned type=0;
        while(type<heap.memoryTypeCount&&(!(req.memoryTypeBits&(1u<<type))||
            !(heap.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)))++type;
        auto slice=VoxelGpuAllocator::bindBuffer(ctx->vk(),dst,type,true);
        for(uint64_t i=1;i<=3;++i) {
            check(receive(socket)==i,"publication order");
            auto record=[&](VkCommandBuffer cmd,VkBuffer src,VkDeviceSize bytes) {
                VkBufferCopy region{0,0,bytes};
                vkCmdCopyBuffer(cmd,src,dst,1,&region);
                VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT};
                vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&barrier,0,nullptr,0,nullptr);
            };
            input.consume(i,record);
            check(input.wait(5000000000)==VK_SUCCESS,"reader fence");
            if(!slice.coherent) {
                auto range=slice.range();
                check(vkInvalidateMappedMemoryRanges(ctx->vk(),1,&range)==VK_SUCCESS,"invalidate");
            }
            auto p=static_cast<const uint8_t*>(slice.mapped);
            check(!std::memcmp(p,reference.data(),stride)&&
                  !std::memcmp(p+stride,reference.data()+(i==1?1:2)*stride,stride),"bad shared bytes");
            rejects([&]{input.consume(i,record);});
            sendSerial(socket,i);
        }
        vkDestroyBuffer(ctx->vk(),dst,nullptr);
    }
    check(!ctx->allocator.stats().importedBytes&&!ctx->allocator.stats().allocations,"reader leak");
}
int writer(int socket,const char* source) {
    auto ctx=context();
    if(!vkGetDeviceProcAddr(ctx->vk(),"vkGetSemaphoreFdKHR"))return 77;
    {
        GpuPageExchange output(ctx,stride,2);
        auto offer=output.offer();auto descriptors=output.descriptors();
        check(ctx->allocator.stats().exportedBytes==offer.allocation,"exported memory accounting");
        transfer(socket,offer,descriptors,true);
        std::vector<std::byte> a(stride,std::byte{31}),b(stride,std::byte{12});
        std::array<GpuPageExchange::Page,2> pages{{{version(0,1),a},{version(1,1),b}}};
        std::vector<std::byte> replacement(stride,std::byte{13});
        auto changed=version(1,2);
        if(source) {
            asset::File input(source);
            asset::ChunkReader chunks(asset::Cache::shared(),input,asset::Kind::Texture,input.bytes,stride);
            for(auto* data:{&a,&b,&replacement})chunks.read(data->data(),stride);
            chunks.verify();
            auto fromSource=[&](unsigned index) {
                return asset::PageVersion::fromKey(input.key(asset::Kind::Texture,"raw/"+std::to_string(stride),index));
            };
            pages[0].version=fromSource(0);
            pages[1].version=fromSource(1);
            changed=fromSource(2);
        }
        uint64_t ack=0;
        for(uint64_t i=1;i<=3;++i) {
            if(i==2)pages[1]={changed,replacement};
            auto s=output.publish(pages,ack);
            check(s.generation==i&&s.bytesUploaded==(3-i)*stride,"incremental upload bytes");
            rejects([&]{output.publish(pages,ack);});
            sendSerial(socket,i);
            check(output.wait(5000000000)==VK_SUCCESS,"writer fence");
            ack=receive(socket);
            check(ack==i,"wrong acknowledgement");
        }
    }
    check(ctx->allocator.stats().exportedBytes==0,"writer leak");
    std::cout<<"GPU IPC bytes: 32768, 16384, 0\n";
    return 0;
}
}
int main(int argc,char** argv) try {
    policy();
    if(argc==1)return 0;
    check(argc<=3&&std::string_view(argv[1])=="--ipc","usage: --ipc [asset]");
    const char* source=argc==3?argv[2]:nullptr;
    int sockets[2];
    check(socketpair(AF_UNIX,SOCK_SEQPACKET,0,sockets)==0,"socket pair");
    // Neither process owns a Vulkan handle before fork.
    auto child=fork();
    check(child>=0,"fork");
    if(!child){close(sockets[0]);reader(sockets[1],source);close(sockets[1]);return 0;}
    close(sockets[1]);
    int code=writer(sockets[0],source);
    close(sockets[0]);
    int status=0;
    check(waitpid(child,&status,0)==child,"wait reader");
    if(code==77)return code;
    check(WIFEXITED(status)&&WEXITSTATUS(status)==0,"reader failed");
    return code;
} catch(const std::exception& e){
    std::cerr<<e.what()<<'\n';
    const std::string_view message=e.what();
    if(argc>1&&(message.starts_with("no Vulkan 1.2 graphics/compute adapter")||
                message=="create voxel Vulkan instance (VkResult -9)"))return 77;
    return 1;
}
