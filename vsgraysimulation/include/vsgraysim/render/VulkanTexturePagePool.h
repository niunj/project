#pragma once
#include <vsgraysim/render/SceneFrameExecutor.h>

#include <vsgraysim/render/DevicePageBudget.h>
#include <vsg/state/ImageInfo.h>
#include <memory>
#include <string>
#include <array>

namespace vsg {  }

namespace vsgraysim::render {

enum class TexturePageLevel : uint8_t { Whole, Fallback, Detail };
enum class TexturePageChannel : uint8_t { BaseColor, Normal, SurfaceProperties, Emission, Count };

struct TexturePageAddress {
    std::string dataset,object;
    uint32_t tile=0;
    DevicePageKind kind=DevicePageKind::TerrainTexture;
    TexturePageLevel level=TexturePageLevel::Whole;
    TexturePageChannel channel=TexturePageChannel::BaseColor;
    auto operator<=>(const TexturePageAddress&) const = default;
};

struct TexturePageUsage {
    uint64_t allocations=0,releases=0,liveBytes=0,uploadedBytes=0,reuses=0;
    std::array<uint64_t,size_t(TexturePageChannel::Count)> channelUploads{};
};

class VulkanTexturePagePool {
public:
    struct Page;
    using Ticket=std::shared_ptr<Page>;
    static std::shared_ptr<VulkanTexturePagePool> get(vsg::Device&);
    ~VulkanTexturePagePool();
    Ticket identify(TexturePageAddress,const vsg::ImageInfo&);
    DevicePageRequest demand(const Ticket&,uint64_t viewKey,double coverage) const;
    struct Request {
        Ticket page;
        const DevicePageRequest* selection=nullptr;
    };
    std::vector<vsg::ref_ptr<vsg::ImageInfo>> acquireGroup(std::span<const Request>,SceneFrameExecutor&,DevicePageBudget* viewport=nullptr);
    vsg::ref_ptr<vsg::ImageInfo> acquire(const Ticket&,SceneFrameExecutor&,
        DevicePageBudget* viewport=nullptr,const DevicePageRequest* selection=nullptr);
    TexturePageUsage usage() const;
private:
    explicit VulkanTexturePagePool(vsg::Device&);
    struct State;
    std::unique_ptr<State> state_;
};

bool useNativeTexturePages();

}
