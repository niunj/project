#include <vsgraysim/render/SharedViewport.h>
#include <vsgraysim/engine/VideoInterop.h>
#include "GpuPageExchange.h"
#include <poll.h>
#include <stdexcept>

namespace vsgraysim::render {
namespace {
using namespace engine::stream;
struct Message {
    uint32_t magic=0x56535031,width=0,height=0;
    uint64_t serial=0,tick=0;
    GpuPageExchange::Offer info{};
};
void require(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}
bool readPacket(int socket,SurfacePacket& p) {
    if(p.receive(socket))return true;
    pollfd fd{socket,POLLIN,0};
    if(::poll(&fd,1,0)>0&&(fd.revents&(POLLHUP|POLLERR|POLLNVAL)))
        throw std::runtime_error("shared viewport disconnected");
    return false;
}
}
bool SharedViewportSender::writable(){
    if(!pending_)return true;
    SurfacePacket ack;
    if(!readPacket(socket_,ack))return false;
    require(ack.handles[0]<0&&ack.metadata==std::to_string(serial_),"stale viewport acknowledgement");
    pending_=false;
    return true;
}
void SharedViewportSender::publish(const std::shared_ptr<ExternalDisplayBuffer>& buffer,VkExtent2D extent,uint64_t tick){
    require(!pending_&&buffer&&buffer->reused_&&(!surface_||surface_==buffer),"invalid viewport publication");
    require(extent.width&&extent.height&&extent.width<=16384&&extent.height<=16384&&
            buffer->bytes()==uint64_t(extent.width)*extent.height*4,"invalid viewport dimensions");
    Message msg{};
    msg.width=extent.width;msg.height=extent.height;msg.serial=serial_+1;msg.tick=tick;
    const auto& ctx=*buffer->context_;
    msg.info={ctx.deviceId().uuid,ctx.driverId(),buffer->allocation(),buffer->typeIndex_,extent.width*4,extent.height};
    require(sendSurface(socket_,std::string(reinterpret_cast<const char*>(&msg),sizeof(msg)),
                        surface_?nullptr:&buffer->descriptors()),"cannot send viewport");
    surface_=buffer;serial_=msg.serial;pending_=true;
}

struct SharedViewportReceiver::Impl {
    int socket;
    std::shared_ptr<VoxelDeviceContext> ctx;
    std::unique_ptr<GpuPageExchange> transfer;
    NativeVoxelHdrSource result{};
    VoxelGpuAllocator::Slice storage;
    uint64_t serial=0,tick=0;
    bool copying=false;
    ~Impl(){
        if(result.image){
            ctx->waitGraphics();
            vkDestroyImageView(ctx->vk(),result.view,nullptr);
            vkDestroyImage(ctx->vk(),result.image,nullptr);
        }
    }
    void create(const Message& msg,const Handles& handles){
        transfer=std::make_unique<GpuPageExchange>(ctx,msg.info,handles);
        result.extent={msg.width,msg.height};
        result.layout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        result.stages=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        result.access=VK_ACCESS_SHADER_READ_BIT;
        result.displayLinear=true;
        VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        info.imageType=VK_IMAGE_TYPE_2D;info.format=VK_FORMAT_R8G8B8A8_SRGB;
        info.extent={msg.width,msg.height,1};info.mipLevels=info.arrayLayers=1;
        info.samples=VK_SAMPLE_COUNT_1_BIT;
        info.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
        require(vkCreateImage(ctx->vk(),&info,nullptr,&result.image)==VK_SUCCESS,"viewport image");
        VkMemoryRequirements req{};
        vkGetImageMemoryRequirements(ctx->vk(),result.image,&req);
        VkPhysicalDeviceMemoryProperties memory{};
        vkGetPhysicalDeviceMemoryProperties(ctx->physical(),&memory);
        uint32_t type=0;
        while(type<memory.memoryTypeCount&&(!(req.memoryTypeBits&(1u<<type))||
            !(memory.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)))++type;
        require(type<memory.memoryTypeCount,"no device-local viewport memory");
        storage=VoxelGpuAllocator::bindImage(ctx->vk(),result.image,type);
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image=result.image;view.format=info.format;view.viewType=VK_IMAGE_VIEW_TYPE_2D;
        view.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        require(vkCreateImageView(ctx->vk(),&view,nullptr,&result.view)==VK_SUCCESS,"viewport image view");
    }
    void copy(VkCommandBuffer cmd,VkBuffer buffer){
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=result.image;barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        barrier.oldLayout=VK_IMAGE_LAYOUT_UNDEFINED; // discard, but wait for prior display reads
        barrier.newLayout=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                             0,0,nullptr,0,nullptr,1,&barrier);
        VkBufferImageCopy region{};
        region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        region.imageExtent={result.extent.width,result.extent.height,1};
        vkCmdCopyBufferToImage(cmd,buffer,result.image,barrier.newLayout,1,&region);
        barrier.oldLayout=barrier.newLayout;barrier.newLayout=result.layout;
        barrier.srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;barrier.dstAccessMask=result.access;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,result.stages,0,0,nullptr,0,nullptr,1,&barrier);
    }
    bool poll(){
        if(!copying){
            SurfacePacket p;
            if(!readPacket(socket,p))return false;
            Message msg{};
            require(p.metadata.size()==sizeof(msg),"invalid viewport packet");
            std::memcpy(&msg,p.metadata.data(),sizeof(msg));
            require(msg.magic==Message{}.magic&&msg.serial==serial+1&&msg.width&&msg.width<=16384&&
                    msg.height&&msg.height<=16384&&msg.info.pageBytes==msg.width*4&&msg.info.pages==msg.height,
                    "invalid viewport generation");
            if(!transfer)create(msg,p.handles);
            else require(p.handles[0]<0&&msg.width==result.extent.width&&msg.height==result.extent.height,
                         "viewport replacement requires a new link");
            transfer->consume(msg.serial,[this](auto cmd,auto buffer,auto){copy(cmd,buffer);});
            copying=true;serial=msg.serial;tick=msg.tick;
        }
        const auto status=transfer->wait(0);
        if(status==VK_TIMEOUT)return false;
        require(status==VK_SUCCESS,"viewport copy failed");
        require(sendSurface(socket,std::to_string(serial),nullptr),"viewport acknowledgement failed");
        copying=false;
        return true;
    }
};

SharedViewportReceiver::SharedViewportReceiver(int fd,std::shared_ptr<VoxelDeviceContext> ctx)
    :impl_(std::make_unique<Impl>()){
    require(ctx&&fd>=0,"invalid viewport receiver");
    impl_->socket=fd;impl_->ctx=std::move(ctx);
}
SharedViewportReceiver::~SharedViewportReceiver()=default;
bool SharedViewportReceiver::poll(){return impl_->poll();}
const NativeVoxelHdrSource& SharedViewportReceiver::source()const{return impl_->result;}
uint64_t SharedViewportReceiver::tick()const{return impl_->tick;}
}
