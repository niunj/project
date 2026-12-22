#include "GpuProductChannel.h"
#include <sys/socket.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstring>

namespace vsgraysim::render {
namespace {
constexpr uint32_t protocol=0x56585001;
constexpr uint32_t imageProtocol=0x56585002;
constexpr size_t maxKey=16384;
struct Wire {
    uint32_t magic,kind,width,height;
    GpuPageExchange::Offer offer;
};
void copyProduct(VkCommandBuffer cmd,VkBuffer buffer,VkImage image,VkExtent2D extent,bool publish) {
    constexpr auto all=VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    constexpr auto read=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const auto transfer=publish?VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex=b.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    b.image=image;b.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    b.oldLayout=publish?read:VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout=transfer;
    b.srcAccessMask=VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask=publish?VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd,all,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&b);
    VkBufferImageCopy region{};
    region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    region.imageExtent={extent.width,extent.height,1};
    if(publish)vkCmdCopyImageToBuffer(cmd,image,transfer,buffer,1,&region);
    else vkCmdCopyBufferToImage(cmd,buffer,image,transfer,1,&region);
    b.srcAccessMask=b.dstAccessMask;b.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
    b.oldLayout=transfer;b.newLayout=read;
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,all,0,0,nullptr,0,nullptr,1,&b);
}
}
struct GpuProductChannel::Packet {
    Wire header{};
    std::string key;
    std::array<int,3> descriptors{-1,-1,-1};
    ~Packet(){for(int fd:descriptors)if(fd>=0)close(fd);}
};
GpuProductChannel::GpuProductChannel(int socket,bool sender):sender_(sender) {
    sockaddr_storage peer{};
    socklen_t n=sizeof(peer);
    int type=0;
    socklen_t size=sizeof(type);
    if(getpeername(socket,reinterpret_cast<sockaddr*>(&peer),&n)||peer.ss_family!=AF_UNIX||
       getsockopt(socket,SOL_SOCKET,SO_TYPE,&type,&size)||type!=SOCK_SEQPACKET||
       (fd_=fcntl(socket,F_DUPFD_CLOEXEC,0))<0)
        throw std::invalid_argument("expected connected local GPU product socket");
}
GpuProductChannel::~GpuProductChannel(){close(fd_);}
void GpuProductChannel::poll() noexcept try {
    // Retire stale handles even if a view stopped drawing this product.
    // A stopped consumer cannot accumulate additional offers per kind.
    for(unsigned i=0;i<Count;++i)if(age_[i]<121&&++age_[i]==121){
        incoming_[i].reset();
        sent_[i].clear();
    }
    for(unsigned i=0;i<Count;++i){
        uint32_t kind=Count;
        if(sender_){
            if(recv(fd_,&kind,sizeof(kind),MSG_DONTWAIT)!=sizeof(kind))break;
            if(kind<Count)pending_[kind]=false;
            continue;
        }
        auto p=std::make_unique<Packet>();
        char key[maxKey];
        iovec parts[]={{&p->header,sizeof(Wire)},{key,maxKey}};
        alignas(cmsghdr) unsigned char control[CMSG_SPACE(3*sizeof(int))]{};
        msghdr msg{};
        msg.msg_iov=parts;msg.msg_iovlen=2;msg.msg_control=control;msg.msg_controllen=sizeof(control);
        const auto bytes=recvmsg(fd_,&msg,MSG_DONTWAIT|MSG_CMSG_CLOEXEC);
        if(bytes<0)break;
        unsigned count=0;
        for(auto* c=CMSG_FIRSTHDR(&msg);c;c=CMSG_NXTHDR(&msg,c)){
            if(c->cmsg_level!=SOL_SOCKET||c->cmsg_type!=SCM_RIGHTS)continue;
            auto* values=reinterpret_cast<int*>(CMSG_DATA(c));
            for(size_t k=0;k<(c->cmsg_len-CMSG_LEN(0))/sizeof(int);++k){
                if(count<3)p->descriptors[count]=values[k];else close(values[k]);
                ++count;
            }
        }
        if(!bytes)break;
        kind=p->header.kind;
        if(count!=3||bytes<=ssize_t(sizeof(Wire))||(msg.msg_flags&(MSG_CTRUNC|MSG_TRUNC))||
           (p->header.magic!=protocol&&p->header.magic!=imageProtocol)||kind>=Count)continue;
        p->key.assign(key,bytes-sizeof(Wire));
        incoming_[kind]=std::move(p);
        age_[kind]=0;
        send(fd_,&kind,sizeof(kind),MSG_DONTWAIT|MSG_NOSIGNAL);
    }
} catch(...) {} // A missed offer always falls back to the local graph.

bool GpuProductChannel::exchange(std::shared_ptr<VoxelDeviceContext> device,Kind kind,
        const compute::Key& key,VkImage image,VkExtent2D size,Transfer& keep,std::shared_ptr<GpuProductImage>* direct) noexcept try {
    const uint64_t bytes=uint64_t(size.width)*size.height*8; // all products are RGBA16F
    if(kind>=Count||!bytes||bytes>(8ull<<20)||key.value.empty()||key.value.size()>maxKey||keep)return false;
    auto record=[&](VkCommandBuffer cmd,VkBuffer b,VkDeviceSize){copyProduct(cmd,b,image,size,sender_);};
    if(!sender_){
        auto& packet=incoming_[kind];
        if(!packet||packet->key!=key.value)return false;
        auto p=std::move(packet);
        const auto& h=p->header;
        if(h.width!=size.width||h.height!=size.height||h.offer.pageBytes!=bytes||h.offer.pages!=1)return false;
        if(h.magic!=(direct?imageProtocol:protocol))return false;
        if(direct){
            *direct=GpuProductImage::receive(*device,size,h.offer,p->descriptors);
            return true;
        }
        keep=std::make_unique<GpuPageExchange>(device,h.offer,p->descriptors);
        keep->consume(1,record);
        return true;
    }
    if(pending_[kind]||sent_[kind]==key.value)return false;
    if(direct)*direct=GpuProductImage::publish(*device,image,size);
    else{
        keep=std::make_unique<GpuPageExchange>(device,uint32_t(bytes),1);
        keep->publishGpu(record,0);
    }
    Wire header{direct?imageProtocol:protocol,kind,size.width,size.height,direct?(*direct)->offer():keep->offer()};
    std::string version=key.value;
    iovec parts[]={{&header,sizeof(header)},{version.data(),version.size()}};
    alignas(cmsghdr) unsigned char control[CMSG_SPACE(3*sizeof(int))]{};
    msghdr msg{};
    msg.msg_iov=parts;msg.msg_iovlen=2;msg.msg_control=control;msg.msg_controllen=sizeof(control);
    auto* c=CMSG_FIRSTHDR(&msg);
    c->cmsg_level=SOL_SOCKET;c->cmsg_type=SCM_RIGHTS;c->cmsg_len=CMSG_LEN(3*sizeof(int));
    const auto fds=direct?(*direct)->descriptors():keep->descriptors();
    std::memcpy(CMSG_DATA(c),fds.data(),3*sizeof(int));
    if(sendmsg(fd_,&msg,MSG_DONTWAIT|MSG_NOSIGNAL)!=ssize_t(sizeof(header)+key.value.size()))return false;
    age_[kind]=0;
    pending_[kind]=true;
    sent_[kind]=std::move(version);
    return true;
} catch(...) {return false;}
}
