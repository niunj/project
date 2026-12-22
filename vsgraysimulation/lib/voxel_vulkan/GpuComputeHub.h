#pragma once
#include "GpuProductChannel.h"
#include "GpuSharedPage.h"
#include <map>

namespace vsgraysim::render {
// One coordinator per logical device. Producers are elected per recipe, so
// different workers can supply sky, waves and cloud shadows in the same frame.
class GpuComputeHub {
    struct State;
    explicit GpuComputeHub(std::shared_ptr<VoxelDeviceContext>);
    std::unique_ptr<State> state_;
public:
    struct Claim;
    struct Frame {
        std::array<std::shared_ptr<Claim>,GpuProductChannel::Count> claims;
        std::array<std::shared_ptr<void>,GpuProductChannel::Count> incoming;
        std::vector<std::shared_ptr<Claim>> assets;
        std::map<std::string,std::shared_ptr<Claim>> prefetch;
        GpuPageBatch batch;
        // Owned through the final frame fence, including source leases.
        std::vector<std::pair<GpuSharedPage::Ptr,GpuSharedPage::Ptr>> copies;
        std::shared_ptr<void> copyPool;
        uint64_t replicaBudget=0,replicaBytes=0;
        uint32_t copyWaits=0;
        std::chrono::microseconds assetWait{};
        bool cold=false;
        std::chrono::microseconds waitSpent{};
        uint32_t localHits=0,geometryImports=0,terrainImports=0,textureImports=0;
        uint32_t fallbacks=0,requests=0,ready=0;
    };
    static std::shared_ptr<GpuComputeHub> acquire(const std::shared_ptr<VoxelDeviceContext>&) noexcept;
    ~GpuComputeHub();
    uint32_t clients()const noexcept;
    uint64_t cap()const noexcept;
    uint64_t served()const noexcept;
    void pressure(bool)noexcept;
    void begin(Frame&,GpuProductChannel::Kind,const compute::Key&,VkExtent2D) noexcept;
    std::shared_ptr<GpuProductImage> receiveImage(Frame&,GpuProductChannel::Kind) noexcept;
    bool request(Frame&,GpuProductChannel::Kind,const GpuComputedResourcePool::Lease&,
                 VkImage,VkExtent2D,GpuProductChannel::Transfer&) noexcept;
    bool sharedPages()const noexcept;
    GpuSharedPage::Ptr planRead(Frame&,GpuSharedPage::Ptr)noexcept;
    GpuSharedPage::Ptr product(Frame&,GpuProductChannel::Kind)noexcept;
    static constexpr uint64_t minimumAssetBytes=64u<<10;
    void prefetchAsset(Frame&,const std::string& content)noexcept;
    GpuSharedPage::Ptr assetPage(Frame&,std::string key,const GpuSharedPage::Layout&)noexcept;
    VkResult submit(Frame&,const VkSubmitInfo&,VkFence)noexcept;
    void submitted(Frame&)noexcept;
};
}
