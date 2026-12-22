#pragma once
#include "VoxelDeviceContext.h"
#include "VoxelFrameContext.h"
#include <vsgraysim/asset_runtime/PageVersion.h>
#include <vsgraysim/render/ExternalDisplayBuffer.h>
#include <functional>
#include <span>
#include <vector>

namespace vsgraysim::render {
// A point-to-point page buffer for trusted local workers. Send Offer and
// three SCM_RIGHTS descriptors once, then send the generation after publish.
// Only acknowledge a generation after the consumer fence has completed.
// An abandoned peer must be discarded, never submit a wait for a dead peer.
class GpuPageExchange {
public:
    struct Offer {
        std::array<uint8_t,VK_UUID_SIZE> device{},driver{};
        VkDeviceSize allocation=0;
        uint32_t type=0,pageBytes=0,pages=0;
    };
    struct Page {asset::PageVersion version;std::span<const std::byte> data;};
    struct Submission {uint64_t generation; VkDeviceSize bytesUploaded;};
    GpuPageExchange(std::shared_ptr<VoxelDeviceContext>,uint32_t pageBytes,uint32_t pages);
    // Descriptors are borrowed. The caller closes received descriptors.
    GpuPageExchange(std::shared_ptr<VoxelDeviceContext>,const Offer&,const std::array<int,3>&);
    const Offer& offer()const {return offer_;}
    const auto& descriptors()const {return storage_->descriptors();}
    Submission publish(std::span<const Page>,uint64_t acknowledged);
    using ReadCommands=std::function<void(VkCommandBuffer,VkBuffer,VkDeviceSize)>;
    Submission publishGpu(const ReadCommands& write,uint64_t acknowledged);
    void consume(uint64_t generation,const ReadCommands&);
    VkResult wait(uint64_t timeout=UINT64_MAX){return frame_.wait(timeout);}
private:
    void submit(const ReadCommands&);
    Offer offer_;
    bool reader_=false;
    uint64_t generation_=0;
    std::vector<asset::PageVersion> versions_;
    std::shared_ptr<ExternalDisplayBuffer> storage_;
    VoxelFrameContext frame_;
};
}
