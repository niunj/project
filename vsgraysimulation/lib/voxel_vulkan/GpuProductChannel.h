#pragma once
#include "GpuProductImage.h"

namespace vsgraysim::render {
// Dedicated local SOCK_SEQPACKET, trusted workers running the same build.
// Each packet is an immutable, single-generation GPU allocation. A credit
// limits backlog, it does NOT give permission to overwrite a reader's data.
class GpuProductChannel {
public:
    enum Kind : uint32_t { Sky, Waves, Shadow, Count };
    using Transfer=std::unique_ptr<GpuPageExchange>;
    GpuProductChannel(int socket,bool sender);
    ~GpuProductChannel();
    GpuProductChannel(const GpuProductChannel&)=delete;
    bool sender()const{return sender_;}
    void poll() noexcept;
    // The caller pins both the image and transfer until the copy fence.
    bool exchange(std::shared_ptr<VoxelDeviceContext>,Kind,const compute::Key&,
                  VkImage,VkExtent2D,Transfer&,std::shared_ptr<GpuProductImage>* direct=nullptr) noexcept;
private:
    struct Packet;
    int fd_;
    bool sender_;
    std::array<bool,Count> pending_{};
    std::array<unsigned,Count> age_{};
    std::array<std::string,Count> sent_;
    std::array<std::unique_ptr<Packet>,Count> incoming_;
};
}
