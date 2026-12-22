#pragma once
#include "VoxelDeviceContext.h"
#include <string_view>
#include <vector>

namespace vsgraysim::render {

// Immutable after its first submission. Every later access acquires the
// physical allocation from EXTERNAL and releases it before signaling.
class GpuSharedPage final {
public:
    enum class Kind:uint32_t { Geometry, Texture, Terrain, Product, SolidBank, ChartAtlas, SpatialIndex, ProbeBlock };
    struct Layout {
        Kind kind{};
        uint32_t width=0,height=0,levels=1;
        VkFormat format=VK_FORMAT_UNDEFINED;
        VkDeviceSize bytes=0;
        bool operator==(const Layout&)const=default;
    };
    using Ptr=std::shared_ptr<GpuSharedPage>;
    static bool supported(const VoxelDeviceContext&) noexcept;
    static Ptr create(VoxelDeviceContext&,const Layout&);
    static Ptr receive(VoxelDeviceContext&,int socket,std::string_view key,const Layout&);
    bool send(int socket,std::string_view key)const noexcept;
    ~GpuSharedPage();
    GpuSharedPage(const GpuSharedPage&)=delete;
    VkBuffer buffer()const{return buffer_;}
    VkImage image()const{return image_;}
    VkImageView view()const{return view_;}
    VkImageView chartView()const{return chartView_;}
    VkDeviceSize allocation()const{return allocation_;}
    bool imported()const{return imported_;}
    bool replica()const{return replica_;}
    static Ptr localCopy(VoxelDeviceContext&,const Ptr&,std::shared_ptr<void>);
    void copyTo(VkCommandBuffer,const GpuSharedPage&)const;
    bool published()const{return published_.load(std::memory_order_acquire);}
    Kind kind()const{return layout_.kind;}
private:
    friend class GpuPageBatch;
    GpuSharedPage()=default;
    void initialize(VoxelDeviceContext&,const Layout&,bool import);
    VkDevice device_{};
    Layout layout_{};
    VkDeviceSize allocation_=0;
    uint32_t type_=0;
    VkImage image_{};
    VkImageView view_{},chartView_{};
    uint64_t lockId_=0;
    std::shared_ptr<void> replicaCredit_;
    VkBuffer buffer_{};
    VkDeviceMemory memory_{};
    VkSemaphore timeline_{};
    // Dedicated allocation, timeline, physical ledger credit, submission serial.
    std::array<int,4> fd_{-1,-1,-1,-1};
    uint64_t* serial_=nullptr;
    bool imported_=false,concurrent_=false,replica_=false;
    std::atomic_bool published_{false};
};

class GpuPageBatch {
public:
    void use(const GpuSharedPage::Ptr&);
    void barrier(VkCommandBuffer,uint32_t family,bool acquire);
    VkResult submit(VoxelDeviceContext&,GpuCacheLedger&,const VkSubmitInfo&,VkFence) noexcept;
    uint32_t size()const{return uint32_t(pages_.size());}
    uint32_t waits()const{return waits_;}
private:
    std::vector<GpuSharedPage::Ptr> pages_;
    uint32_t waits_=0;
};
}
