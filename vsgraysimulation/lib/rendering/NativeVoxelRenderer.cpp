#include <tasks/GpuDevices.h>
#include "VoxelDeviceContext.h"
#include "GpuPassQuality.h"
#include "InteractionResolution.h"
#include "GpuProductChannel.h"
#include "GpuComputeHub.h"
#include <vsgraysim/render/ExternalDisplayBuffer.h>
#include "NativeEnvironmentHistory.h"
#include "VoxelFrameContext.h"
#include <vsgraysim/render/VoxelTaskScheduler.h>
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <vsgraysim/render/NativeEarth.h>
#include <vsgraysim/render/NativeEnvironment.h>
#include <vsgraysim/render/NativeCloud.h>
#include <vsgraysim/render/PublishedCloudVolume.h>
#include <vsgraysim/render/NativeVoxelLighting.h>
#include <vsgraysim/render/VulkanPlatform.h>
#include <vsgraysim/render/NativeFrameGraph.h>
#include "NativeDirectionalShadow.h"
#include <vsgraysim/scene_runtime/NativeContentKey.h>
#include "GpuPageTable.h"
#include "NativeShadowPages.h"
#include "NativeGpuClusters.h"
#include <vsgraysim/scene_runtime/NativeEarthDemand.h>
#include "NativeTerrainTexturePool.h"
#include "NativeTerrainBuild.h"
#include "NativeTerrainResidency.h"
#include "native_voxel_terrain_residency_comp.h"
#include "native_voxel_chart_allocate_comp.h"
#include "native_voxel_chart_publish_comp.h"
#include "native_voxel_surface_queue_comp.h"
#include "native_voxel_ocean_bounds_comp.h"
#include "native_voxel_terrain_raster_comp.h"
#include "native_voxel_terrain_raster_comp_nochart.h"
#include "native_voxel_terrain_build_comp.h"
#include "NativeBrickBounds.h"
#include "VoxelGpuStreaming.h"
#include "NativeTemporalResolve.h"
#include "NativeCloudShadow.h"
#include "native_voxel_published_light_comp.h"
#include "native_voxel_medium_comp.h"
#include <vsgraysim/nature/EnvironmentSystems.h>
#include "NativeCloudTemporal.h"
#include "NativeOceanSky.h"
#include "NativeOceanWakeField.h"
#include "NativeScreenLighting.h"
#include "NativeGgxDfgTable.h"
#include "NativeSolidCompact.h"
#include "NativeSolidInstanceHierarchy.h"
#include "NativeVoxelSpatialIndex.h"
#include "VoxelGpuScene.h"
#include <vsgraysim/render/VulkanFrameSubmission.h>
#include "VulkanGraphicsPipeline.h"
#include "VulkanPipelineCache.h"
#include "VulkanRenderScope.h"
#include "VulkanComputeDispatch.h"
#include "VoxelOpaqueCommands.h"
#include "native_voxel_vert.h"
#include "native_voxel_frag.h"
#include "native_voxel_frag_primitive.h"
#include "native_voxel_hybrid_frag.h"
#include "native_voxel_hybrid_frag_primitive.h"
#include "native_voxel_opaque_frag.h"
#include "native_voxel_opaque_frag_primitive.h"
#include "native_voxel_opaque_frag_tiles.h"
#include "native_voxel_opaque_frag_tiles_primitive.h"
#include "native_voxel_opaque_hybrid_frag_tiles.h"
#include "native_voxel_opaque_hybrid_frag_tiles_primitive.h"
#include "native_voxel_opaque_hybrid_frag.h"
#include "native_voxel_opaque_hybrid_frag_primitive.h"
#include "native_voxel_sky_frag.h"
#include "native_voxel_sky_frag_hybrid.h"
#include "native_voxel_shadow_vert.h"
#include "native_voxel_shadow_frag.h"
#include "native_voxel_transparent_frag.h"
#include "native_voxel_cloud_frag.h"
#include "native_voxel_cloud_frag_backdrop.h"
#include "native_voxel_cloud_backdrop_comp.h"
#include "native_voxel_exhaust_frag.h"
#include "native_voxel_cloud_trace_frag.h"
#include "native_voxel_cloud_guide_frag.h"
#include "native_voxel_cloud_guided_frag.h"
#include "native_voxel_precipitation_vert.h"
#include "native_voxel_precipitation_frag.h"
#include "native_voxel_display_comp.h"
#include "native_voxel_display_comp_dual.h"
#include "native_voxel_overlay_vert.h"
#include "native_voxel_overlay_frag.h"
#include "native_voxel_sea_comp.h"
#include "native_voxel_ocean_spectrum_comp.h"
#include "native_voxel_ocean_sky_comp.h"
#include "native_voxel_cloud_shadow_comp.h"
#include "native_voxel_sea_reflection_comp.h"
#include "native_voxel_sea_solid_reflection_comp.h"
#include "native_voxel_sea_solid_reflection_comp_banked.h"
#include "native_voxel_solid_comp_packet.h"
#include "native_voxel_solid_comp_packet_banked.h"
#include "native_voxel_sea_solid_comp.h"
#include "native_voxel_sea_solid_comp_banked.h"
#include "native_voxel_sea_publish_frag.h"
#include "native_voxel_sea_frag.h"
#include "native_voxel_sea_solid_frag.h"
#include "native_voxel_solid_comp.h"
#include "native_voxel_spatial_comp.h"
#include "native_voxel_shadow_ray_vert.h"
#include "native_voxel_visibility_frag.h"
#include "native_voxel_owner_frag.h"
#include "native_voxel_owner_frag_primitive.h"
#include "native_voxel_mask_frag.h"
#include "native_voxel_mask_frag_primitive.h"
#include "native_voxel_solid_shadow_frag.h"
#include "native_voxel_solid_shadow_frag_banked.h"
#include "native_voxel_solid_sun_comp.h"
#include "native_voxel_solid_pane_comp.h"
#include "native_voxel_solid_pane_comp_banked.h"
#include "native_voxel_solid_resolve_frag.h"
#include "native_voxel_solid_hybrid_frag.h"
#include "native_voxel_solid_deferred_comp.h"
#include "native_voxel_solid_deferred_comp_banked.h"
#include "native_voxel_solid_deferred_comp_hdr32.h"
#include "native_voxel_solid_deferred_comp_hdr32_banked.h"
#include "native_voxel_solid_glass_frag.h"
#include "native_voxel_solid_edge_frag.h"
#include "native_voxel_solid_edge_frag_opaque.h"
#include "native_voxel_solid_edge_comp.h"
#include "native_voxel_solid_edge_comp_banked.h"
#include "native_voxel_solid_edge_comp_hdr32.h"
#include "native_voxel_solid_edge_comp_hdr32_banked.h"
#include "native_voxel_probes_comp.h"
#include "native_voxel_sea_solid_frag_banked.h"
#include "native_voxel_solid_comp_banked.h"
#include "native_voxel_solid_sun_comp_banked.h"
#include "native_voxel_solid_resolve_frag_banked.h"
#include "native_voxel_solid_hybrid_frag_banked.h"
#include "native_voxel_solid_glass_frag_banked.h"
#include "native_voxel_solid_edge_frag_banked.h"
#include "native_voxel_solid_edge_frag_opaque_banked.h"
#include "native_voxel_probes_comp_banked.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <chrono>
#include <compare>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <map>
#include <unordered_map>
#include <unordered_set>
#include <numeric>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "NativeWaterSurface.h"
namespace vsgraysim::render {
using PassQ=GpuPassQuality;
namespace {

// Generated terrain shells have a 14-hex feature key and often include
// a derived ORM page. A trim, a surveyed normal map or a user PBR model
// must not be treated as a flat colour-only facade.
bool surveyFacade(const NativeSurfaceDraw& draw) {
    const std::string_view name=draw.object;
    if(draw.detail==NativeSurfaceDraw::Detail::FacadeRelief||draw.terrain||draw.transparent||draw.vegetationUv||draw.normalTexture!=UINT32_MAX||
       draw.texture==UINT32_MAX||!name.starts_with("building-"))return false;
    const auto key=name.substr(9);
    return (key.size()==14&&key.find_first_not_of("0123456789abcdef")==key.npos)||
           (draw.surfaceTexture==UINT32_MAX&&!key.ends_with("-trim"));
}

class CpuStageClock {
public:
    explicit CpuStageClock(bool enabled):enabled_(enabled) {
        if(enabled_)start_=Clock::now();
    }
    double lap() {
        if(!enabled_)return 0.;
        const auto end=Clock::now();
        const auto elapsed=std::chrono::duration<double,std::milli>(end-start_).count();
        start_=end;
        return elapsed;
    }
private:
    using Clock=std::chrono::steady_clock;
    bool enabled_;
    Clock::time_point start_{};
};

constexpr uint32_t shadowTileResolution=NativeShadowPages::grid*NativeShadowPages::pagePixels;
constexpr VkExtent2D shadowExtent{NativeShadowPages::atlasExtent,NativeShadowPages::atlasExtent};
constexpr VkFormat depthFormat=VK_FORMAT_D32_SFLOAT;
constexpr VkFormat lightingSurfaceFormat=VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat overlayFormat=VK_FORMAT_R8G8B8A8_UNORM;
constexpr size_t lightingSurfaceCount=5;
constexpr uint32_t noTexture=UINT32_MAX;
constexpr size_t cloudCapacity=64;

VkFormat chooseSceneHdrFormat(VkPhysicalDevice physical,float exposure) {
    constexpr auto required=VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BLEND_BIT|
        VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
    // At long exposures FP16 starts rounding shadow detail to black before
    // tone mapping. Keep the compact daylight path on ordinary viewports.
    std::array candidates{VK_FORMAT_R16G16B16A16_SFLOAT,VK_FORMAT_R32G32B32A32_SFLOAT};
    if(exposure>=512.f)std::swap(candidates[0],candidates[1]);
    for(const auto format:candidates) {
        VkFormatProperties features{};
        vkGetPhysicalDeviceFormatProperties(physical,format,&features);
        if((features.optimalTilingFeatures&required)==required)return format;
    }
    throw std::runtime_error("the selected Vulkan device has no blendable HDR scene color format");
}

float decodeHalf(uint16_t half) {
    const uint32_t sign=uint32_t(half&0x8000u)<<16;
    const uint32_t exponent=(half>>10)&31u,mantissa=half&1023u;
    if(!exponent)return (sign?-1.f:1.f)*std::ldexp(float(mantissa),-24);
    const uint32_t floatExponent=exponent==31u?255u:exponent+112u;
    return std::bit_cast<float>(sign|(floatExponent<<23)|(mantissa<<13));
}

void require(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)throw std::runtime_error(std::string(operation)+" (VkResult "+std::to_string(result)+")");
}

VkDeviceSize alignTo(VkDeviceSize size,VkDeviceSize alignment) {
    return (size+alignment-1)/alignment*alignment;
}

class DeviceMemory {
public:
    explicit DeviceMemory(VkPhysicalDevice adapter,VoxelDeviceContext& ctx,std::shared_ptr<GpuComputeHub> hub):context(ctx),hub(std::move(hub)) {
        vkGetPhysicalDeviceMemoryProperties(adapter,&properties);
        ++context.viewCount;
        beginFrame();
    }
    ~DeviceMemory(){--context.viewCount;}
    bool pressure=false;
    GpuQualityPlan quality;
    void beginFrame(uint8_t priority=1,uint64_t pixels=0,uint64_t bricks=0){
        clients=hub?hub->clients():1;
        auto plan=context.allocator.budget(context.viewCount.load());
        budget=plan.working;returnCache=plan.retention;pressure=plan.pressure;
        static const bool disableProducts=std::getenv("VSGRAYSIM_NO_GPU_COMPUTE_CACHE")!=nullptr;
        quality=GpuQualityPlan::select(budget,returnCache,hub?hub->cap():UINT64_MAX,clients,
            pressure,priority,pixels,bricks,sizeof(NativeSolidPage::Cells));
        if(hub)hub->pressure(pressure);
        context.computed.setBudget(disableProducts?0:quality.deviceBytes);
    }

    uint32_t find(uint32_t typeMask,VkMemoryPropertyFlags required,VkMemoryPropertyFlags preferred) const {
        uint32_t fallback=VK_MAX_MEMORY_TYPES;
        for(uint32_t i=0;i<properties.memoryTypeCount;++i) {
            const auto flags=properties.memoryTypes[i].propertyFlags;
            if((typeMask&(1u<<i))==0||(flags&required)!=required)continue;
            if((flags&preferred)==preferred)return i;
            fallback=i;
        }
        if(fallback==VK_MAX_MEMORY_TYPES)throw std::runtime_error("native voxel renderer could not select Vulkan memory");
        return fallback;
    }

    VkDeviceSize cacheBudget() const {return budget;}
    VoxelDeviceContext& context;
    std::shared_ptr<GpuComputeHub> hub;
    unsigned clients=1;
    VkDeviceSize budget=0,returnCache=0;
    VkPhysicalDeviceMemoryProperties properties{};
};

class Buffer {
public:
    Buffer(VkDevice dev,const DeviceMemory& memory,VkDeviceSize size,VkBufferUsageFlags usage,bool host,
           VkMemoryPropertyFlags hostPreference=VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,bool transferShared=false)
        :device(dev),size(size) {
        try {
            VkBufferCreateInfo descriptor{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            descriptor.size=size;
            descriptor.usage=usage;
            if(transferShared&&memory.context.transfer) {
                descriptor.sharingMode=VK_SHARING_MODE_CONCURRENT;
                descriptor.queueFamilyIndexCount=2;
                descriptor.pQueueFamilyIndices=memory.context.uploadFamilies.data();
            }
            require(vkCreateBuffer(device,&descriptor,nullptr,&buffer),"create native voxel buffer");
            VkMemoryRequirements requirements{};
            vkGetBufferMemoryRequirements(device,buffer,&requirements);
            bytes=requirements.size;
            const auto type=memory.find(requirements.memoryTypeBits,
                host ? VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT : 0,
                host ? hostPreference : VkMemoryPropertyFlags(VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT));
            allocation_=VoxelGpuAllocator::bindBuffer(device,buffer,type,host);
            coherent=allocation_.coherent;
            mapped=allocation_.mapped;
        } catch(...) {destroy();throw;}
    }
    Buffer(VkDevice dev,VkDeviceSize length,GpuSharedPage::Ptr page)
        :physical(page),device(dev),size(length),bytes(page->allocation()),buffer(page->buffer()){}
    GpuSharedPage::Ptr physical;
    ~Buffer() {destroy();}
    Buffer(const Buffer&)=delete;
    Buffer& operator=(const Buffer&)=delete;

    void flush() const {
        if(coherent)return;
        const auto range=mappedRange();
        require(vkFlushMappedMemoryRanges(device,1,&range),"flush native voxel buffer");
    }

    void invalidate() const {
        if(coherent)return;
        const auto range=mappedRange();
        require(vkInvalidateMappedMemoryRanges(device,1,&range),"invalidate native voxel readback");
    }

    VkDevice device;
    VkDeviceSize size,bytes=0;
    VkBuffer buffer=VK_NULL_HANDLE;
    void* mapped=nullptr;

private:
    VkMappedMemoryRange mappedRange() const {
        return allocation_.range();
    }

    void destroy() noexcept {
        if(physical){
            VoxelFrameContext::retire(device,[owner=std::move(physical)]{});
            return;
        }
        VoxelFrameContext::retire(device,[d=device,b=buffer,lease=std::move(allocation_.lease)]{
            vkDestroyBuffer(d,b,nullptr);
        });
    }

    bool coherent=false;
    VoxelGpuAllocator::Slice allocation_;
};

class Image {
public:
    Image(VkDevice dev,const DeviceMemory& memory,VkExtent2D size,VkFormat format,VkImageUsageFlags usage,
          VkImageAspectFlags aspects,uint32_t mips=1,uint32_t volumeDepth=0,bool uploaded=false,bool rawChart=false)
        :device(dev),extent(size),aspect(aspects),levels(mips) {
        try {
            VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            if(rawChart)info.flags|=VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
            info.imageType=volumeDepth?VK_IMAGE_TYPE_3D:VK_IMAGE_TYPE_2D;
            info.format=rawChart?VK_FORMAT_R8G8B8A8_UNORM:format;
            info.extent={size.width,size.height,std::max(1u,volumeDepth)};
            info.mipLevels=levels;
            info.arrayLayers=1;
            info.samples=VK_SAMPLE_COUNT_1_BIT;
            info.tiling=VK_IMAGE_TILING_OPTIMAL;
            info.usage=usage;
            if(uploaded&&memory.context.transfer) {
                info.sharingMode=VK_SHARING_MODE_CONCURRENT;
                info.queueFamilyIndexCount=2;
                info.pQueueFamilyIndices=memory.context.uploadFamilies.data();
            }
            require(vkCreateImage(device,&info,nullptr,&image),"create native voxel image");
            VkMemoryRequirements requirements{};
            vkGetImageMemoryRequirements(device,image,&requirements);
            const auto type=memory.find(requirements.memoryTypeBits,0,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            allocation_=VoxelGpuAllocator::bindImage(device,image,type);
            VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            viewInfo.image=image;
            viewInfo.viewType=volumeDepth?VK_IMAGE_VIEW_TYPE_3D:VK_IMAGE_VIEW_TYPE_2D;
            VkImageViewUsageCreateInfo chartUsage{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
            chartUsage.usage=VK_IMAGE_USAGE_SAMPLED_BIT;
            if(rawChart)viewInfo.pNext=&chartUsage;
            viewInfo.format=format;
            viewInfo.subresourceRange={aspect,0,levels,0,1};
            require(vkCreateImageView(device,&viewInfo,nullptr,&view),"create native voxel image view");
            if(rawChart) {
                viewInfo.pNext=nullptr;
                viewInfo.format=VK_FORMAT_R8G8B8A8_UNORM;
                require(vkCreateImageView(device,&viewInfo,nullptr,&chartView),"create raw terrain image view");
            }
            bytes=requirements.size;
        } catch(...) {destroy();throw;}
    }
    Image(VkDevice dev,VkExtent2D size,std::shared_ptr<GpuProductImage> imported)
        :device(dev),extent(size),aspect(VK_IMAGE_ASPECT_COLOR_BIT),levels(1),
         image(imported->image()),view(imported->view()),bytes(imported->offer().allocation),
         shared_(std::move(imported)){}
    Image(VkDevice dev,VkExtent2D size,uint32_t mips,GpuSharedPage::Ptr page)
        :physical(page),device(dev),extent(size),aspect(VK_IMAGE_ASPECT_COLOR_BIT),levels(mips),
         image(page->image()),view(page->view()),chartView(page->chartView()),bytes(page->allocation()){}
    GpuSharedPage::Ptr physical;
    bool available()const{return physical&&physical->published();}
    ~Image() {destroy();}
    Image(const Image&)=delete;
    Image& operator=(const Image&)=delete;

    VkDevice device;
    VkExtent2D extent;
    VkImageAspectFlags aspect;
    uint32_t levels;
    VkImage image=VK_NULL_HANDLE;
    VkImageView view=VK_NULL_HANDLE,chartView=VK_NULL_HANDLE;
    uint32_t publishedTiles=0; // dense prefix of a cold GPU chart generation
    VkDeviceSize bytes=0;

private:
    void destroy() noexcept {
        if(physical){
            VoxelFrameContext::retire(device,[owner=std::move(physical)]{});
            return;
        }
        if(shared_){
            VoxelFrameContext::retire(device,[owner=std::move(shared_)]{});
            return;
        }
        VoxelFrameContext::retire(device,[d=device,i=image,v=view,c=chartView,lease=std::move(allocation_.lease)]{
            if(c)vkDestroyImageView(d,c,nullptr);
            vkDestroyImageView(d,v,nullptr);
            vkDestroyImage(d,i,nullptr);
        });
    }

    VoxelGpuAllocator::Slice allocation_;
    std::shared_ptr<GpuProductImage> shared_;
};

using detail::ContentKey;
using detail::textureKey;

ContentKey geometryKey(const NativeGeometryPage& page) {
    ContentKey key;
    const std::array sizes{uint64_t(page.vertices.size()),uint64_t(page.indices.size())};
    key.add(std::as_bytes(std::span(sizes)));
    key.add(std::as_bytes(std::span(page.vertices)));
    key.add(std::as_bytes(std::span(page.indices)));
    return key;
}


using Bounds=detail::NativeSolidWorldBounds;

struct ShadowIndexRange {
    Bounds bounds;
    ContentKey positions;
    uint32_t first,count;
};

struct GeometryReference {
    ContentKey key;
    Bounds bounds;
    std::vector<ShadowIndexRange> shadowRanges;
    std::vector<ShadowIndexRange> modelRanges;
};

// Keep draws in their uploaded index buffer. Bounds and stamps describe only
// the triangles in each range, including any stitched edge or terrain skirt.
// Replacing normals, colours or a distant tile edge cannot dirty the depth of
// another range in an opaque shadow page.
std::vector<ShadowIndexRange> shadowIndexRanges(const NativeGeometryPage& page,
                                                     bool stamp=true) {
    const auto ordered=std::span(page.indices);
    const size_t indicesPerRange=stamp?3*160:3*192;
    std::vector<ShadowIndexRange> ranges;
    for(size_t first=0;first<ordered.size();first+=indicesPerRange) {
        const auto count=std::min(indicesPerRange,ordered.size()-first);
        const auto& initial=page.vertices[ordered[first]].position;
        auto& range=ranges.emplace_back(ShadowIndexRange{{initial,initial},{},uint32_t(first),uint32_t(count)});
        for(auto index:ordered.subspan(first,count)) {
            const auto& position=page.vertices[index].position;
            if(stamp)range.positions.add(std::as_bytes(std::span(position)));
            for(size_t axis=0;axis<3;++axis) {
                range.bounds.low[axis]=std::min(range.bounds.low[axis],position[axis]);
                range.bounds.high[axis]=std::max(range.bounds.high[axis],position[axis]);
            }
        }
    }
    return ranges;
}

Bounds geometryBounds(const NativeGeometryPage& page) {
    Bounds bounds{page.vertices.front().position,page.vertices.front().position};
    for(const auto& v:page.vertices)for(size_t i=0;i<3;++i) {
        bounds.low[i]=std::min(bounds.low[i],v.position[i]);
        bounds.high[i]=std::max(bounds.high[i],v.position[i]);
    }
    return bounds;
}

std::array<float,4> project(const NativeMatrix& m,const NativeVec3& point) {
    std::array<float,4> result;
    for(size_t i=0;i<4;++i)result[i]=m[i]*point[0]+m[4+i]*point[1]+m[8+i]*point[2]+m[12+i];
    return result;
}

Bounds instanceBounds(const NativeVec3& origin,const std::array<uint32_t,3>& size,float scale,
                      const NativeMatrix& pose) {
    const auto first=project(pose,origin);
    Bounds result{{first[0],first[1],first[2]},{first[0],first[1],first[2]}};
    for(unsigned corner=1;corner<8;++corner) {
        auto point=origin;
        for(size_t axis=0;axis<3;++axis)if(corner&(1u<<axis))point[axis]+=float(size[axis])*scale;
        const auto world=project(pose,point);
        for(size_t axis=0;axis<3;++axis) {
            result.low[axis]=std::min(result.low[axis],world[axis]);
            result.high[axis]=std::max(result.high[axis],world[axis]);
        }
    }
    return result;
}

std::optional<Bounds> solidHierarchyBounds(Bounds bounds,const NativeSolidInstance& solid,
                                           const NativeMatrix& inversePose) {
    // In the legacy query a finite 4x4 is accepted even when it is not an
    // affine pose. A world-space box is only usable for the affine subset.
    const auto affine=[](const NativeMatrix& m) {
        return m[3]==0.f&&m[7]==0.f&&m[11]==0.f&&m[15]==1.f;
    };
    if(!affine(solid.pose)||!affine(inversePose))return {};
    const auto norm=[](const NativeMatrix& m) {
        return std::max({std::abs(double(m[0]))+std::abs(m[4])+std::abs(m[8]),
            std::abs(double(m[1]))+std::abs(m[5])+std::abs(m[9]),
            std::abs(double(m[2]))+std::abs(m[6])+std::abs(m[10])});
    };
    const auto scale=norm(solid.pose);
    const auto conditioning=scale*norm(inversePose);
    if(!std::isfinite(conditioning)||conditioning>16.)return {};
    double magnitude=1.;
    for(size_t axis=0;axis<3;++axis) {
        magnitude=std::max({magnitude,std::abs(double(bounds.low[axis])),std::abs(double(bounds.high[axis])),
            std::abs(double(solid.pose[12+axis])),
            scale*(std::abs(double(solid.origin[axis]))+double(solid.dimensions[axis])*solid.cellSize)});
    }
    // The box can only reject. Leave room for projection round-off,
    // inverse-pose error and the contour traversal's boundary tolerance.
    const auto padding=float(16.*std::numeric_limits<float>::epsilon()*magnitude*(1.+conditioning)+
        1.e-4*solid.cellSize*scale);
    for(size_t axis=0;axis<3;++axis) {
        bounds.low[axis]=std::nextafter(bounds.low[axis]-padding,-std::numeric_limits<float>::infinity());
        bounds.high[axis]=std::nextafter(bounds.high[axis]+padding,std::numeric_limits<float>::infinity());
        if(!std::isfinite(bounds.low[axis])||!std::isfinite(bounds.high[axis]))return {};
    }
    return bounds;
}

bool visibleBounds(const Bounds& bounds,const NativeMatrix& clip) {
    // Test each clip half-space against the complete box. No reliance on
    // perspective division is needed when a near-plane crossing occurs.
    uint32_t excluded=63;
    for(unsigned int corner=0;corner<8&&excluded;++corner) {
        const auto p=project(clip,{(corner&1)?bounds.high[0]:bounds.low[0],
                                  (corner&2)?bounds.high[1]:bounds.low[1],
                                  (corner&4)?bounds.high[2]:bounds.low[2]});
        const float tolerance=1.e-5f*std::max(std::abs(p[3]),1.f);
        uint32_t outside=0;
        if(p[0]+p[3]<-tolerance)outside|=1;
        if(p[0]-p[3]>tolerance)outside|=2;
        if(p[1]+p[3]<-tolerance)outside|=4;
        if(p[1]-p[3]>tolerance)outside|=8;
        if(p[2]<-tolerance)outside|=16;
        if(p[2]-p[3]>tolerance)outside|=32;
        excluded&=outside;
    }
    return excluded==0;
}

std::optional<VkRect2D> solidScreenArea(const NativeVoxelScene& scene,const std::set<std::string_view>& traced,
                                      const NativeVoxelView& view,VkExtent2D extent,bool includeTerrain,
                                      std::array<uint32_t,18>* occupancy=nullptr) {
    // The same projected bounds that establish the scissor also reject
    // whole gaps between buildings. No new instance walk or GPU readback.
    auto full=[&]() {
        if(occupancy)occupancy->fill(UINT32_MAX);
        return VkRect2D{{0,0},extent};
    };
    std::array<float,2> low{1.f,1.f},high{-1.f,-1.f};
    bool projected=false;
    for(const auto& solid:scene.solids) {
        if((solid.terrain&&!includeTerrain)||!traced.contains(solid.object))continue;
        const auto& m=solid.pose;
        if(m[3]!=0||m[7]!=0||m[11]!=0||m[15]!=1)return full();
        auto end=solid.origin;
        for(size_t axis=0;axis<3;++axis)end[axis]+=float(solid.dimensions[axis])*solid.cellSize;
        const auto clip=multiplyNativeMatrices(view.viewProjection,solid.pose);
        if(!visibleBounds({solid.origin,end},clip))continue;
        std::array<float,2> a{1.f,1.f},b{-1.f,-1.f};
        for(unsigned corner=0;corner<8;++corner) {
            const auto p=project(clip,{corner&1?end[0]:solid.origin[0],
                corner&2?end[1]:solid.origin[1],corner&4?end[2]:solid.origin[2]});
            // Do not project through the eye plane. The viewport is a
            // conservative bound when that box crosses it.
            if(!(p[3]>1.e-5f)||!std::isfinite(p[0])||!std::isfinite(p[1]))return full();
            for(size_t axis=0;axis<2;++axis) {
                const float coordinate=std::clamp(p[axis]/p[3],-1.f,1.f);
                a[axis]=std::min(a[axis],coordinate);
                b[axis]=std::max(b[axis],coordinate);
            }
        }
        for(unsigned axis=0;axis<2;++axis) {
            low[axis]=std::min(low[axis],a[axis]);
            high[axis]=std::max(high[axis],b[axis]);
        }
        if(occupancy) {
            // Expand for jitter and for the integer pixel-to-bin mapping.
            const auto bin=[](float ndc,float margin,int bins) {
                return std::clamp(int(((ndc+1.f)*.5f+margin)*bins),0,bins-1);
            };
            const int x0=bin(a[0],-2.f/extent.width,32),x1=bin(b[0],2.f/extent.width,32);
            const int y0=bin(a[1],-2.f/extent.height,18),y1=bin(b[1],2.f/extent.height,18);
            const uint32_t bits=(UINT32_MAX<<x0)&(UINT32_MAX>>(31-x1));
            for(int row=y0;row<=y1;++row)(*occupancy)[row]|=bits;
        }
        projected=true;
    }
    if(!projected)return {};
    const std::array dimensions{int32_t(extent.width),int32_t(extent.height)};
    std::array<int32_t,2> begin,end;
    for(size_t axis=0;axis<2;++axis) {
        begin[axis]=std::max(0,int32_t(std::floor((.5f+.5f*low[axis])*dimensions[axis]))-1);
        end[axis]=std::min(dimensions[axis],int32_t(std::ceil((.5f+.5f*high[axis])*dimensions[axis]))+1);
    }
    return VkRect2D{{begin[0],begin[1]},{uint32_t(end[0]-begin[0]),uint32_t(end[1]-begin[1])}};
}

NativeVec3 unit(NativeVec3 value) {
    const float length=std::hypot(value[0],value[1],value[2]);
    if(!std::isfinite(length)||length<1.e-6f)throw std::invalid_argument("invalid native voxel light direction");
    for(auto& coordinate:value)coordinate/=length;
    return value;
}

NativeMatrix inverted(const NativeMatrix& m) {
    std::array<std::array<double,8>,4> rows{};
    for(size_t i=0;i<4;++i) {
        for(size_t j=0;j<4;++j)rows[i][j]=m[4*j+i];
        rows[i][i+4]=1.;
    }
    for(size_t i=0;i<4;++i) {
        size_t pivot=i;
        for(size_t r=i+1;r<4;++r)if(std::abs(rows[r][i])>std::abs(rows[pivot][i]))pivot=r;
        if(std::abs(rows[pivot][i])<1.e-14)throw std::invalid_argument("native voxel view matrix is singular");
        std::swap(rows[i],rows[pivot]);
        const auto v=rows[i][i];
        for(auto& coefficient:rows[i])coefficient/=v;
        for(size_t r=0;r<4;++r)if(r!=i) {
            const auto weight=rows[r][i];
            for(size_t j=0;j<8;++j)rows[r][j]-=weight*rows[i][j];
        }
    }
    NativeMatrix out;
    for(size_t i=0;i<4;++i)for(size_t j=0;j<4;++j)out[4*j+i]=float(rows[i][j+4]);
    return out;
}

struct alignas(16) GpuCloudObject {
    std::array<float,4> centerAndDensity, radiiAndReach, windAndAge, shape;
};

struct alignas(16) GpuOcean {
    std::array<float,4> region, curvature, wind, absorption, scattering;
    std::array<uint32_t,4> spectral;
    std::array<std::array<float,4>,NativeSceneOcean::maximumWaves> spectrum, phases;
    std::array<float,4> wakeNear{},wakeFar{};
    std::array<float,4> foamPattern{};
    std::array<std::array<float,4>,NativeSceneOcean::maximumWaves> foamPhaseRotation{};
};

struct alignas(16) GpuOceanDisturbance {
    std::array<uint32_t,4> counts{};
    std::array<std::array<float,4>,NativeSceneOcean::maximumWakes> packets{},waveShape{};
    std::array<std::array<float,4>,NativeSceneOcean::maximumFoam> foam{},foamShape{},foamContour{};
};

using GpuPointLights=std::array<std::array<std::array<float,4>,2>,NativeVoxelView::maxPointLights>;

struct alignas(16) GpuHeader {
    std::array<NativeMatrix,NativeDirectionalShadow::cascadeCount> shadow;
    NativeMatrix inverseClip, cameraClip;
    std::array<float,4> shadowEnds;
    std::array<float,4> sunDirection, sun, sky, eye, metrics;
    std::array<uint32_t,4> options{};
    std::array<float,4> horizon,zenith,fog,moonDirection,moonRadiance,atmosphere,planetCentre,planetAxis;
    std::array<float,4> cloudOrigin,cloudEast,cloudUp,cloudNorth;
    std::array<float,4> cloudShadowWindow, cloudSun;
    std::array<GpuCloudObject,cloudCapacity> clouds;
    GpuOcean ocean;
    GpuOceanDisturbance oceanDisturbance;
    std::array<float,4> stellarX{},stellarY{};
    std::array<uint32_t,NativeShadowPages::tableEntries> shadowPageTable{};
    NativeMatrix cloudHistoryClip{};
    std::array<std::array<float,4>,cloudCapacity> cloudHistoryShift{};
    std::array<uint32_t,4> cloudHistorySampling{};
    std::array<uint32_t,cloudCapacity> cloudLightBlockers{};
    std::array<float,4> precipitation{},precipitationWind{};
    std::array<float,4> precipitationOptics{},precipitationTravel{};
    std::array<float,4> lightningLower{},lightningUpper{};
    std::array<float,4> celestial{},planetaryCloud{},planetaryCloudAdvection{};
    std::array<uint32_t,4> pointLightInfo{};
    GpuPointLights pointLights{};
    std::array<float,4> waterAppearanceChart{};
    std::array<float,4> waterAppearanceOptics{};
    std::array<uint32_t,NativeWaterAppearance::gridSize*NativeWaterAppearance::gridSize> waterAppearance{};
    std::array<float,4> regionalDeck{},grassWind{},previousGrassWind{},grassBasis{},previousGrassBasis{};
    // The intersection of one column and row is a conservative 32 x 18
    // screen tile mask. Two 32-bit words cover the 64 published objects.
    std::array<std::array<uint32_t,2>,32> cloudScreenColumns{};
    std::array<std::array<uint32_t,2>,18> cloudScreenRows{};
    std::array<float,4> moonIncident{};
    std::array<float,4> lunarPrime{},lunarPole{};
    std::array<float,4> exhaustInfo{};
    std::array<std::array<float,16>,16> exhaustMedia{};
    std::array<std::array<float,4>,2> surfaceSky{};
    nature::SurfaceParameters nature;
    water::SurfaceField surfaceField{};
    std::array<uint32_t,4> waterCounts{};
    std::array<water::Vector,512> waterZones{};
    struct {
        nature::Spectrum cloud{},medium{};
        nature::EnvironmentLighting lighting{};
    } environment{};
};

struct alignas(16) GpuDraw {
    NativeMatrix previousClip{};
    std::array<float,4> tint, surface;
    std::array<uint32_t,4> flags{};
    std::array<float,4> glass, glassOptics;
    NativeDrawLighting lighting;
    std::array<float,4> vegetationUv{};
    NativeMatrix pose{};
};

static_assert(sizeof(GpuCloudObject)==64);
static_assert(sizeof(GpuOcean)==(9+3*NativeSceneOcean::maximumWaves)*16);
static_assert(sizeof(GpuOceanDisturbance)==(1+2*NativeSceneOcean::maximumWakes+3*NativeSceneOcean::maximumFoam)*16);
static_assert(offsetof(GpuHeader,clouds)==6*sizeof(NativeMatrix)+21*16);
static_assert(offsetof(GpuHeader,stellarX)==offsetof(GpuHeader,clouds)+cloudCapacity*sizeof(GpuCloudObject)+
    sizeof(GpuOcean)+sizeof(GpuOceanDisturbance));
static_assert(offsetof(GpuHeader,shadowPageTable)==offsetof(GpuHeader,stellarX)+2*16);
static_assert(offsetof(GpuHeader,cloudHistoryClip)==offsetof(GpuHeader,shadowPageTable)+
    NativeShadowPages::tableEntries*sizeof(uint32_t));
static_assert(offsetof(GpuHeader,precipitation)==offsetof(GpuHeader,cloudHistoryClip)+sizeof(NativeMatrix)+cloudCapacity*20+16);
static_assert(offsetof(GpuHeader,precipitationTravel)==offsetof(GpuHeader,precipitation)+3*16);
static_assert(offsetof(GpuHeader,celestial)==offsetof(GpuHeader,precipitationTravel)+3*16);
static_assert(offsetof(GpuHeader,pointLightInfo)==offsetof(GpuHeader,celestial)+48);
static_assert(offsetof(GpuHeader,waterAppearanceChart)==offsetof(GpuHeader,pointLightInfo)+16+sizeof(GpuPointLights));
static_assert(offsetof(GpuHeader,regionalDeck)==offsetof(GpuHeader,waterAppearance)+NativeWaterAppearance::gridSize*
    NativeWaterAppearance::gridSize*sizeof(uint32_t));
static_assert(offsetof(GpuHeader,grassWind)==offsetof(GpuHeader,regionalDeck)+16);
static_assert(offsetof(GpuHeader,moonIncident)==offsetof(GpuHeader,grassWind)+4*16+50*8);
static_assert(offsetof(GpuHeader,nature)==offsetof(GpuHeader,moonIncident)+3*16+67*16);
static_assert(sizeof(GpuHeader)==offsetof(GpuHeader,nature)+64+sizeof(water::SurfaceField)+513*16+4*16);
static_assert(sizeof(nature::EnvironmentFrame)==(4+768+384)*16);
static_assert(sizeof(GpuDraw)==512);
static_assert(offsetof(GpuDraw,lighting)==144);

bool publishedCloudVisible(const NativeVoxelView& view) {
    if(!view.publishedCloud||!view.clouds||view.layer!=NativeVoxelLayer::Combined)return false;
    const auto& field=*view.publishedCloud;
    const auto& chart=*view.clouds;
    Bounds bounds;
    const std::array axes{chart.east,chart.up,chart.north};
    for(size_t i=0;i<3;++i) {
        float low=chart.origin[i],high=low;
        for(size_t a=0;a<3;++a) {
            float first=axes[a][i]*field.origin[a];
            float last=axes[a][i]*(field.origin[a]+field.cellMetres*field.size[a]);
            low+=std::min(first,last); high+=std::max(first,last);
        }
        bounds.low[i]=low;bounds.high[i]=high;
    }
    return visibleBounds(bounds,view.viewProjection);
}

void publishClouds(GpuHeader& header,const NativeVoxelView& view,bool shadowMapSupported,bool reflections) {
    if(!view.clouds||(view.layer!=NativeVoxelLayer::Combined&&view.layer!=NativeVoxelLayer::Direct&&
                      view.layer!=NativeVoxelLayer::Specular))return;
    const auto& field=*view.clouds;
    const auto writeVector=[](const NativeVec3& a){return std::array<float,4>{a[0],a[1],a[2],0.f};};
    header.regionalDeck[2]=field.regionalCover;
    header.regionalDeck[3]=field.frontPhase;
    header.cloudOrigin=writeVector(field.origin);header.cloudEast=writeVector(field.east);
    header.cloudUp=writeVector(field.up);header.cloudNorth=writeVector(field.north);
    constexpr float span=48'000.f;
    constexpr float snap=span/NativeCloudShadow::resolution;
    const float ground=field.origin[1],sunHeight=header.sunDirection[1];
    // In a downward perspective view centre the chart on visible receivers.
    // The W row gives the forward axis; cap the offset near the horizon.
    const auto& clip=view.viewProjection;
    const float rayY=clip[7],height=view.eye[1]-ground;
    float dx=0.f,dz=0.f;
    if(rayY<-.05f&&height>0.f) {
        dx=-height*clip[3]/rayY;
        dz=-height*clip[11]/rayY;
        const float factor=std::min(1.f,.48f*span/std::max(1.f,std::hypot(dx,dz)));
        dx*=factor;dz*=factor;
    }
    const float minX=std::round((view.eye[0]+dx)/snap)*snap-span*.5f;
    const float minZ=std::round((view.eye[2]+dz)/snap)*snap-span*.5f;
    const bool buildShadow=shadowMapSupported&&sunHeight>.035f&&view.sunlightBeforeClouds&&
        std::max({(*view.sunlightBeforeClouds)[0],(*view.sunlightBeforeClouds)[1],(*view.sunlightBeforeClouds)[2]})>0.f;
    struct Candidate { const NativeCloudObject* object; float priority; bool visible,coarseLight; };
    std::vector<Candidate> candidates;
    candidates.reserve(field.objects.size());
    for(const auto& object:field.objects) {
        const auto& c=object.centerAndDensity;
        const auto& r=object.radiiAndReach;
        if(c[3]<=0.f||r[0]<=0.f||r[1]<=0.f||r[2]<=0.f)continue;
        NativeVec3 distance, centre;
        Bounds bounds;
        for(size_t i=0;i<3;++i) {
            centre[i]=field.origin[i]+c[0]*field.east[i]+c[1]*field.up[i]+c[2]*field.north[i];
            const auto radius=r[3]*(std::abs(field.east[i])+std::abs(field.north[i]))+
                1.95f*r[1]*std::abs(field.up[i]);
            bounds.low[i]=centre[i]-radius;bounds.high[i]=centre[i]+radius;
            distance[i]=centre[i]-view.eye[i];
        }
        const bool visible=view.layer==NativeVoxelLayer::Combined&&visibleBounds(bounds,view.viewProjection);
        bool casts=false;
        if(buildShadow&&bounds.high[1]>ground) {
            const float radiusY=bounds.high[1]-centre[1];
            const float dx=header.sunDirection[0]/sunHeight,dz=header.sunDirection[2]/sunHeight;
            const float x=centre[0]-(centre[1]-ground)*dx,z=centre[2]-(centre[1]-ground)*dz;
            const float radiusX=bounds.high[0]-centre[0]+std::abs(dx)*radiusY;
            const float radiusZ=bounds.high[2]-centre[2]+std::abs(dz)*radiusY;
            casts=x+radiusX>=minX&&x-radiusX<=minX+span&&z+radiusZ>=minZ&&z-radiusZ<=minZ+span;
        }
        const auto distanceM=std::hypot(distance[0],distance[1],distance[2]);
        const bool reflects=reflections&&distanceM<110'000.f+r[3]&&bounds.high[1]>header.ocean.region[0];
        // Retain the full optical lattice for nearby and angularly large
        // objects. Far banks keep all 40 vertical samples and the 40³
        // occupancy mask. No change to authored density or liquid fields.
        const bool coarse=distanceM>std::max(11500.f,4.2f*std::max(r[0],r[2]));
        if(visible||casts||reflects)candidates.push_back({&object,r[3]/std::max(1.f,distanceM),visible,coarse});
    }
    std::stable_sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){
        return a.visible!=b.visible?a.visible:a.priority>b.priority;
    });
    const auto count=std::min(candidates.size(),header.clouds.size());
    header.options[3]=uint32_t(count);
    const auto before=view.sunlightBeforeClouds.value_or(view.sunlight);
    header.cloudSun={before[0],before[1],before[2],std::numeric_limits<float>::infinity()};
    if(view.publishedCloud&&view.publishedCloud->liquidMax[1]>view.publishedCloud->liquidMin[1]) {
        header.cloudSun[3]=view.publishedCloud->liquidMin[1];
        header.cloudUp[3]=view.publishedCloud->liquidMax[1];
    }
    if(buildShadow&&(count||std::isfinite(header.cloudSun[3]))) {
        header.cloudShadowWindow={minX,minZ,span,ground};
    }
    for(size_t i=0;i<count;++i) {
        const auto& cloud=*candidates[i].object;
        header.cloudSun[3]=std::min(header.cloudSun[3],cloud.centerAndDensity[1]-.82f*cloud.radiiAndReach[1]);
        // Same vertical support as nativeCloudInterval. W participates in the shadow cache key.
        header.cloudUp[3]=std::max(header.cloudUp[3],cloud.centerAndDensity[1]+
            (cloud.stratiform>=1.f?1.14f:1.90f)*cloud.radiiAndReach[1]);
        if(candidates[i].visible)header.cloudOrigin[3]+=1.f;
        // Two low bytes are one-based blocker IDs. Bit 16 selects the
        // optical tier and is part of this receiver's transport key.
        header.cloudLightBlockers[i]=uint32_t(candidates[i].coarseLight)<<16u;
        header.clouds[i]={cloud.centerAndDensity,cloud.radiiAndReach,
            {field.wind[0],cloud.stratiform,field.wind[2],cloud.ageSeconds},cloud.shape};
        const float regional=1.f-header.planetaryCloud[3];
        // Optical thickness saturates earlier than alpha, especially in
        // deep towers. Release the saturated core before the thin skirts.
        header.clouds[i].centerAndDensity[3]*=regional*regional;
    }
}

void publishCloudScreenCoverage(GpuHeader& header,const NativeVoxelView& view) {
    const uint32_t count=uint32_t(header.cloudOrigin[3]);
    if(!count)return;
    const bool bypass=std::getenv("VSGRAYSIM_NATIVE_CLOUD_NO_TILE_CULL")||
                      std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE");
    const auto& chart=*view.clouds;
    for(uint32_t slot=0;slot<count;++slot) {
        const uint32_t word=slot/32,bit=1u<<(slot%32);
        if(bypass) {
            for(auto& mask:header.cloudScreenColumns)mask[word]|=bit;
            for(auto& mask:header.cloudScreenRows)mask[word]|=bit;
            continue;
        }
        const auto& cloud=header.clouds[slot];
        const auto& c=cloud.centerAndDensity;
        const auto& r=cloud.radiiAndReach;
        const auto& h=cloud.shape;
        const float length=std::hypot(h[0],h[1]);
        const float hx=length*length>.001f?h[0]/length:1.f;
        const float hz=length*length>.001f?h[1]/length:0.f;
        // Invert the same yaw and vertical shear used by nativeCloudInterval.
        // The box encloses all wind-driven density, including thin filaments.
        const bool sheet=cloud.windAndAge[1]>=1.f;
        const NativeVec3 lower=sheet?NativeVec3{-1.18f,-.82f,-1.18f}:NativeVec3{-1.58f,-.82f,-1.39f};
        const NativeVec3 upper=sheet?NativeVec3{1.18f,1.14f,1.18f}:NativeVec3{1.90f,1.90f,1.39f};
        std::array<std::array<float,4>,8> corners;
        for(size_t i=0;i<corners.size();++i) {
            const float y=(i&2)?upper[1]:lower[1];
            const float x=(((i&1)?upper[0]:lower[0])-.20f*y)*std::max(r[0],1.f);
            const float z=((i&4)?upper[2]:lower[2])*std::max(r[2],1.f);
            const NativeVec3 local{c[0]+hx*x-hz*z,c[1]+y*std::max(r[1],1.f),c[2]+hz*x+hx*z};
            NativeVec3 world;
            for(size_t k=0;k<3;++k)
                world[k]=chart.origin[k]+chart.east[k]*local[0]+chart.up[k]*local[1]+chart.north[k]*local[2];
            corners[i]=project(view.viewProjection,world);
        }
        // Test clip-space half-planes before the perspective divide, so
        // straddling the eye plane cannot turn a large nearby cloud inside out.
        const auto publishAxis=[&](auto& bins,size_t axis) {
            const float margin=2.e-5f*(1.f+std::abs(view.viewProjection[12+axis])+
                                       std::abs(view.viewProjection[15]));
            for(size_t i=0;i<bins.size();++i) {
                const float lo=2.f*float(i)/float(bins.size())-1.f;
                const float hi=2.f*float(i+1)/float(bins.size())-1.f;
                bool above=false,below=false;
                for(const auto& corner:corners) {
                    const float tolerance=margin+1.e-5f*std::abs(corner[3]);
                    above|=corner[axis]-lo*corner[3]>=-tolerance;
                    below|=hi*corner[3]-corner[axis]>=-tolerance;
                    if(above&&below)break;
                }
                if(above&&below)bins[i][word]|=bit;
            }
        };
        publishAxis(header.cloudScreenColumns,0);
        publishAxis(header.cloudScreenRows,1);
    }
}

// Keep blocker selection and the transport cache on the same solar/lunar
// branch as nativeCloudIlluminant and nativeCloudIlluminates in the shader.
std::array<float,4> cloudTransportLight(const GpuHeader& header) {
    const auto maximum=[](const std::array<float,4>& light) {
        return std::max({light[0],light[1],light[2]});
    };
    const bool useMoon=maximum(header.cloudSun)<1.e-6f;
    const float incident=useMoon?maximum(header.moonRadiance)*header.moonDirection[3]:maximum(header.cloudSun);
    const auto& direction=useMoon?header.moonDirection:header.sunDirection;
    return {direction[0],direction[1],direction[2],float(incident>1.e-10f)};
}

void publishCloudLightBlockers(GpuHeader& header) {
    const auto direction=cloudTransportLight(header);
    if(direction[3]==0.f)return;
    const NativeVec3 world{direction[0],direction[1],direction[2]};
    const auto dot3=[](const NativeVec3& point,const auto& axis) {
        return point[0]*axis[0]+point[1]*axis[1]+point[2]*axis[2];
    };
    auto light=NativeVec3{dot3(world,header.cloudEast),dot3(world,header.cloudUp),dot3(world,header.cloudNorth)};
    const float length=std::sqrt(dot3(light,light));
    if(length>1.e-5f)for(auto& component:light)component/=length;
    else light={0.f,1.f,0.f};
    const auto radius=[](const GpuCloudObject& cloud) {
        const auto& r=cloud.radiiAndReach;
        return std::hypot(std::max(r[3],2.4f*std::max(r[0],r[2])),1.9f*r[1]);
    };
    std::array<float,cloudCapacity> reach{};
    for(uint32_t i=0;i<header.options[3];++i)reach[i]=radius(header.clouds[i]);
    // Candidate selection depends only on each cloud and the light direction.
    // The march still integrates the chosen blockers at its own sample points.
    for(uint32_t visible=0;visible<uint32_t(header.cloudOrigin[3]);++visible) {
        const auto& centre=header.clouds[visible].centerAndDensity;
        std::array<float,2> score{1.e10f,1.e10f};
        std::array<uint32_t,2> blocker{};
        for(uint32_t i=0;i<header.options[3];++i) {
            if(i==visible)continue;
            const auto& position=header.clouds[i].centerAndDensity;
            const NativeVec3 delta{position[0]-centre[0],position[1]-centre[1],position[2]-centre[2]};
            const float along=dot3(delta,light);
            if(along < -reach[i]||along>28000.f)continue;
            const float distance=std::hypot(delta[0]-light[0]*along,delta[1]-light[1]*along,delta[2]-light[2]*along);
            const float span=reach[visible]+reach[i];
            if(distance>span)continue;
            const float candidate=distance/std::max(reach[i],1.f)+.12f*std::max(along,0.f)/std::max(span,1.f);
            if(candidate<score[0]) {
                score[1]=score[0];blocker[1]=blocker[0];
                score[0]=candidate;blocker[0]=i+1;
            } else if(candidate<score[1]) {
                score[1]=candidate;blocker[1]=i+1;
            }
        }
        header.cloudLightBlockers[visible]|=blocker[0]|(blocker[1]<<8u);
    }
}

struct CloudReprojectionFrame {
    struct Object {
        std::array<float,2> seed;
        NativeVec3 center;
        float age=0.f,density=0.f,halfHeight=0.f,stratiform=0.f;
    };
    NativeMatrix clip;
    std::vector<Object> objects;
};

CloudReprojectionFrame publishCloudReprojection(GpuHeader& header,const CloudReprojectionFrame* previous,
                                                float elapsed,bool& history) {
    CloudReprojectionFrame next{header.cameraClip,{}};
    const auto count=uint32_t(header.cloudOrigin[3]);
    next.objects.reserve(count);
    if(previous)header.cloudHistoryClip=previous->clip;
    for(uint32_t i=0;i<count;++i) {
        const auto& cloud=header.clouds[i];
        const auto& position=cloud.centerAndDensity;
        CloudReprojectionFrame::Object object{{cloud.shape[2],cloud.shape[3]}, {},
            cloud.windAndAge[3],position[3],cloud.radiiAndReach[1],cloud.windAndAge[1]};
        for(size_t axis=0;axis<3;++axis) {
            object.center[axis]=header.cloudOrigin[axis]+position[0]*header.cloudEast[axis]+
                position[1]*header.cloudUp[axis]+position[2]*header.cloudNorth[axis];
        }
        next.objects.push_back(object);
        if(!previous)continue;
        const auto old=std::find_if(previous->objects.begin(),previous->objects.end(),[&](const auto& candidate) {
            return candidate.seed==object.seed&&std::abs(candidate.age+elapsed-object.age)<.075f&&
                std::abs(candidate.density-object.density)<.35f*std::max(.02f,object.density)&&
                std::abs(candidate.halfHeight-object.halfHeight)<.22f*std::max(5.f,object.halfHeight)&&
                std::abs(candidate.stratiform-object.stratiform)<.10f;
        });
        if(old==previous->objects.end())continue;
        auto& displacement=header.cloudHistoryShift[i];
        for(size_t axis=0;axis<3;++axis)displacement[axis]=old->center[axis]-object.center[axis];
        // An object that wraps to a different weather cell is a new volume.
        // The usual displacement is its actual wind-driven centre travel.
        if(std::hypot(displacement[0],displacement[1],displacement[2])>8.f+100.f*elapsed)continue;
        displacement[3]=1.f+elapsed;
        history=true;
    }
    return next;
}

void publishOceanDisturbances(GpuHeader& header,const NativeSceneOcean& water,const NativeVoxelView& view,double seconds) {
    auto counts=header.surfaceField.counts;
    bool field=counts[0]||counts[1]||counts[2];
    if(!field&&water.wakes.empty()&&water.foam.empty())return;
    auto& data=header.oceanDisturbance;
    auto& ocean=header.ocean;
    const auto chart=[&](float halfSize,float snap) {
        return std::array{std::round(view.eye[0]/snap)*snap-halfSize,
            std::round(view.eye[2]/snap)*snap-halfSize,1.f/(2.f*halfSize),0.f};
    };
    ocean.wakeNear=chart(160.f,32.f);ocean.wakeFar=chart(704.f,128.f);
    if(counts[0]&2u) {
        // Keep the full-resolution wake atlas registered with the solver,
        // even when looking at the ship from outside the near-eye chart.
        ocean.wakeNear[0]=header.surfaceField.origin[0]-80.f;
        ocean.wakeNear[1]=header.surfaceField.origin[1]-80.f;
    }
    const auto inOuterChart=[&](float x,float z,float reach) {
        const auto& outer=ocean.wakeFar;
        const float span=1.f/outer[2];
        return x+reach>=outer[0]&&x-reach<=outer[0]+span&&z+reach>=outer[1]&&z-reach<=outer[1]+span;
    };
    const water::XZ current{header.nature.flow[0],header.nature.flow[1]};
    for(const auto& wake:water.wakes) {
        const auto ring=water::sample(wake,seconds,current);
        if(!ring)continue;
        const auto& [center,radius,amplitude]=*ring;
        const auto [x,z]=center;
        if(!inOuterChart(x,z,radius+3.f*wake.widthM))continue;
        const auto i=data.counts[0]++;
        data.packets[i]={x,z,radius,amplitude};data.waveShape[i]={wake.widthM,wake.waveNumber,0,0};
        ocean.wakeNear[3]+=amplitude;
    }
    const std::array drift{current[0]+.012f*ocean.wind[0]*water.windSpeedMps,
        current[1]+.012f*ocean.wind[1]*water.windSpeedMps};
    for(size_t index=0;index<water.foam.size();++index) {
        const auto& foam=water.foam[index];
        const double age=seconds-foam.birthSeconds;
        if(age<0.||age>=foam.lifetimeSeconds)continue;
        const auto partnerAt=[&](size_t candidate) {
            if(candidate>=water.foam.size()||foam.lengthM<4.f*foam.widthM)return false;
            const auto& partner=water.foam[candidate];
            if(partner.birthSeconds!=foam.birthSeconds||partner.direction!=foam.direction||
               partner.lengthM!=foam.lengthM||partner.widthM!=foam.widthM||
               partner.strength!=foam.strength||partner.lifetimeSeconds!=foam.lifetimeSeconds)return false;
            const float dx=foam.position[0]-partner.position[0],dz=foam.position[1]-partner.position[1];
            const float along=foam.direction[0]*dx+foam.direction[1]*dz;
            const float across=foam.direction[0]*dz-foam.direction[1]*dx;
            return std::abs(along)<.04f&&std::abs(across)>2.f*foam.widthM;
        };
        const size_t partner=partnerAt(index+1)?index+1:
            (index>0&&partnerAt(index-1)?index-1:water.foam.size());
        const bool side=partner<water.foam.size();
        const bool stern=!side&&(foam.lifetimeSeconds==30.f||foam.widthM>1.45f*foam.lengthM);
        constexpr double sideLifetime=2.4;
        if(side&&age>=sideLifetime)continue;
        const float along=std::sqrt(foam.lengthM*foam.lengthM+float(stern?.34*age+.022*age*age:.11*age));
        const float across=std::sqrt(foam.widthM*foam.widthM+float(stern?.15*age:.30*age));
        const float x=float(foam.position[0]+drift[0]*age),z=float(foam.position[1]+drift[1]*age);
        const double fade=std::exp(-age/(stern?12.:8.))*std::pow(1.-age/foam.lifetimeSeconds,.7);
        const double attachment=side?std::pow(1.-age/sideLifetime,1.6):1.;
        const double rise=side||stern?std::min(1.,age/.16):1.;
        const float coverage=foam.strength*float(fade*rise*rise*(3.-2.*rise))*
            std::sqrt(foam.lengthM*foam.widthM/(along*across))*float(attachment)*(side?1.78f:stern?1.f:.44f);
        if(coverage<=.001f)continue;
        const float length=along*(stern?1.80f:1.03f);
        const float width=across*(stern?1.70f:side?1.58f:1.42f);
        std::array<float,4> contour{};
        if(side) {
            // The two side deposits are authored together at the bounds'
            // maximum half-beam. Recover their shared centreline to taper
            // the optical waterline toward the bow and aft quarters.
            const auto& other=water.foam[partner];
            const float beam=.5f*(foam.direction[0]*(foam.position[1]-other.position[1])-
                foam.direction[1]*(foam.position[0]-other.position[0]));
            const size_t sternIndex=std::max(index,partner)+1;
            float forward=1.f;
            if(sternIndex<water.foam.size()&&water.foam[sternIndex].birthSeconds==foam.birthSeconds&&
               water.foam[sternIndex].lifetimeSeconds==30.f) {
                const auto& direction=water.foam[sternIndex].direction;
                forward=std::copysign(1.f,direction[0]*foam.direction[0]+direction[1]*foam.direction[1]);
            }
            contour={beam,forward,float(age),1.f};
        } else if(stern) {
            // Stern deposit length is approximately the distance travelled
            // in one source interval. Join neighbouring stamps with a soft
            // capsule and leave older, wider ends to the turbulent decay.
            const float core=std::min(.65f*length,.56f*foam.lengthM+.18f+.065f*float(age));
            contour={0.f,0.f,core,2.f};
        }
        if(!inOuterChart(x,z,length+width+std::abs(contour[0])))continue;
        const auto i=data.counts[1]++;
        data.foam[i]={x,z,length,width};
        data.foamShape[i]={foam.direction[0],foam.direction[1],coverage,float(foam.seed%65521u)*.013f};
        data.foamContour[i]=contour;
    }
    data.counts[2]=field||data.counts[0]!=0u||data.counts[1]!=0u;
    if(field)ocean.wakeNear[3]+=(counts[0]?1.f:0.f)+(counts[1]||counts[2]?1.25f:0.f);
}

void publishOcean(GpuHeader& header,const NativeVoxelScene& scene,const NativeVoxelView& view,const water::State& state,bool disturbanceSupported) {
    if(!scene.ocean||view.layer!=NativeVoxelLayer::Combined||scene.localOceanCoverage<=0.f)return;
    const auto& water=*scene.ocean;
    auto& payload=header.ocean;
    constexpr double radians=.017453292519943295, tau=6.2831853071795864769;
    const double heading=std::remainder(scene.anchor[3],360.)*radians;
    const double direction=std::remainder(double(water.windAzimuthDegrees)-scene.anchor[3],360.)*radians;
    payload.region={water.meanHeightM,water.halfExtentM,water.bottomM,std::clamp(water.halfExtentM*.005f,2.f,150.f)};
    payload.curvature={water.inverseEastRadius,water.inverseNorthRadius,float(std::sin(heading)),float(std::cos(heading))};
    payload.wind={float(std::sin(direction)),float(-std::cos(direction)),water.windSpeedMps,
        std::clamp(.058f+.0105f*water.windSpeedMps,.058f,.32f)};
    payload.absorption={water.absorption[0],water.absorption[1],water.absorption[2],1.333f};
    payload.scattering={water.scattering[0],water.scattering[1],water.scattering[2],1.f};
    if(const auto& appearance=view.waterAppearance;appearance&&appearance->anchor==scene.anchor) {
        const auto [west,north,east,south]=appearance->boundsXZ;
        if(east>west&&south>north) {
            header.waterAppearanceChart={west,north,1.f/(east-west),1.f/(south-north)};
            header.waterAppearanceOptics[0]=appearance->reflectanceRange;
            header.waterAppearance=appearance->texels;
            // A regional average, independent of the current frustum. The
            // chart's alpha distinguishes dry land from dark water.
            uint32_t waterWeight=0;
            for(auto texel:appearance->texels)waterWeight+=texel>>24;
            header.waterAppearanceOptics[1]=float(waterWeight)/(255.f*float(appearance->texels.size()));
        }
    }
    const bool hasOpaqueGeometry=std::any_of(scene.draws.begin(),scene.draws.end(),[](const auto& draw){return !draw.transparent;});
    payload.spectral={uint32_t(water.waves.size()),1,0,uint32_t(hasOpaqueGeometry)};
    // Keep advection tied to the authoritative sea. Gusts can change
    // the visual coverage without rephasing the accumulated foam pattern.
    const std::array windAxis{double(payload.wind[0]),double(payload.wind[1])};
    const double windDrift=.024*water.windSpeedMps;
    const std::array drift{state.flow[0]+windDrift*windAxis[0],state.flow[1]+windDrift*windAxis[1]};
    // Pattern coordinates repeat after 4096 cells. Rebase in double so
    // deterministic foam advection is stable during long runs.
    const double driftAlong=drift[0]*windAxis[0]+drift[1]*windAxis[1];
    const double driftAcross=-drift[0]*windAxis[1]+drift[1]*windAxis[0];
    float offshoreExtent=std::max(water.inverseEastRadius,water.inverseNorthRadius)>1.e-9f?
        std::max(0.f,view.minimumOceanRenderHalfExtentM):0.f;
    // A local wave chart can end well before the geometric horizon. Extend
    // only its optical intersection slab. The original chart still owns
    // depth bounds, wave phases, simulation, wake fields and collisions.
    const double curvature=std::min(water.inverseEastRadius,water.inverseNorthRadius);
    if(view.skyParametersValid && curvature>1.e-9) {
        const double x=view.eye[0],z=view.eye[2];
        const double east=payload.curvature[3]*x-payload.curvature[2]*z;
        const double north=payload.curvature[2]*x+payload.curvature[3]*z;
        const double datum=water.meanHeightM+x*water.meanSlope[0]+z*water.meanSlope[1]-
            .5*(water.inverseEastRadius*east*east+water.inverseNorthRadius*north*north);
        const double height=std::max(0.,view.eye[1]-datum);
        // Use the flatter principal direction and keep the fade zone
        // beyond tangency. Bound the local quadratic chart at orbital LOD.
        const double horizon=std::sqrt(height*(2./curvature+height));
        const double reach=std::max(std::abs(x),std::abs(z))+horizon;
        offshoreExtent=std::max(offshoreExtent,float(std::min(320000.,reach/(1.-.34))));
    }
    payload.foamPattern={float(std::remainder(.12*driftAlong*scene.timeSeconds,4096.)),
        float(std::remainder(.24*driftAcross*scene.timeSeconds,4096.)),
        std::max(0.f,view.estimatedShoreFloorCutoffM),offshoreExtent};
    for(size_t i=0;i<water.waves.size();++i) {
        const auto& harmonic=water.waves[i];
        payload.spectrum[i]={harmonic.amplitudeM*state.amplitudeScale(harmonic.waveNumber),harmonic.waveNumber,harmonic.east,harmonic.south};
        // An authored velocity replaces the native drift only in the presentation layer.
        const double omega=harmonic.angularFrequency+harmonic.waveNumber*
            (harmonic.east*(state.flow[0]-water.currentMps[0])+harmonic.south*(state.flow[1]-water.currentMps[1]));
        payload.phases[i][0]=float(std::remainder(harmonic.phase-omega*scene.timeSeconds,tau));
        // Sample the same gravity wave where a drifting foam patch was
        // created, twice over its short lifetime. Rotate current sin/cos
        // on the GPU instead of evaluating more harmonics there.
        const double lagRate=omega-harmonic.waveNumber*
            (harmonic.east*drift[0]+harmonic.south*drift[1]);
        payload.foamPhaseRotation[i]={float(std::cos(.72*lagRate)),float(std::sin(.72*lagRate)),
            float(std::cos(2.15*lagRate)),float(std::sin(2.15*lagRate))};
    }
    constexpr std::array wavelengths{15.8,8.7,5.8,3.4,1.65,.74,.26,.11,.038,.018,23.,46.};
    const auto angularFrequency=[](double k) {return std::sqrt(9.80665*k+7.3e-5*k*k*k);};
    for(size_t i=0;i<wavelengths.size();++i) {
        const auto k=tau/wavelengths[i];
        payload.phases[i][1]=float(std::remainder(1.7*double(i)-angularFrequency(k)*scene.timeSeconds,tau));
    }
    // Packet envelopes travel with the deep-water group velocity d(omega)/dk.
    // The triangular packet chart repeats every 1024 downwind cells.
    constexpr std::array packetMetres{18.0,4.2,.95,.22};
    constexpr std::array packetWave{2u,4u,6u,8u};
    for(size_t i=0;i<packetMetres.size();++i) {
        // The packet offset is common to every water pixel in this snapshot.
        // Preserve the float phase used by the shader after the double wrap.
        const float phase=payload.phases[packetWave[i]][1];
        payload.phases[12+i][2]=.11f*std::cos(phase);
        payload.phases[12+i][3]=.11f*std::sin(phase);
        const double k=tau/wavelengths[packetWave[i]];
        const double groupSpeed=(9.80665+3.*7.3e-5*k*k)/(2.*angularFrequency(k));
        payload.phases[i+1][2]=float(std::remainder(groupSpeed*scene.timeSeconds,1024.*packetMetres[i]));
    }
    // Longest contiguous fully resolved prefix at each grid pitch. The
    // remainder retains its analytic per-direction antialiasing and phases.
    for(int level=0;level<2;++level) {
        const float pitch=level==0?.3125f:1.25f;
        float maxK=0;
        unsigned count=0;
        for(const auto& wave:water.waves) {
            if(wave.waveNumber*pitch>.32f)break;
            maxK=std::max(maxK,float(wave.waveNumber));
            ++count;
        }
        payload.phases[5+level][2]=float(count);
        payload.phases[7+level][2]=maxK;
    }
    payload.phases[1][3]=scene.localOceanCoverage;
    payload.phases[0][2]=water.meanSlope[0];payload.phases[0][3]=water.meanSlope[1];
    if(disturbanceSupported)publishOceanDisturbances(header,water,view,scene.timeSeconds);
    // Phase lanes z/w are chart constants. Reduce the complete conservative
    // wave envelope once, in spectrum order, instead of in every ocean ray.
    float envelope=0;
    for(size_t i=0;i<water.waves.size();++i)envelope+=std::abs(payload.spectrum[i][0]);
    payload.phases[2][3]=envelope+payload.wakeNear[3];
    // Minimum wave number for each remaining group of four. Catalog
    // spectra need not be sorted. Do not reorder harmonics or their phase.
    // If the shortest projected pixel span filters the entire spectrum,
    // the residual mean-square slope is constant. Preserve summation order.
    float unresolved=0.f;
    for(size_t i=0;i<water.waves.size();++i) {
        const float slope=payload.spectrum[i][0]*payload.spectrum[i][1];
        unresolved+=.5f*slope*slope;
    }
    payload.phases[7][3]=unresolved;
    // Absolute amplitude of each remaining band. Include the wake even
    // for the last band, and round outward before the shader's FP guard.
    double tail=payload.wakeNear[3];
    float lower=std::numeric_limits<float>::max();
    for(size_t i=water.waves.size();i-->0;) {
        tail+=std::abs(payload.spectrum[i][0]);
        if(i%4==0)payload.phases[8+i/4][3]=std::nextafter(float(tail),std::numeric_limits<float>::infinity());
        lower=std::min(lower,payload.spectrum[i][1]);
        if(i%4==0)payload.phases[3+i/4][3]=lower;
    }
}

NativeCloudTemporal::TransportKeys cloudTransportFingerprint(const GpuHeader& header) {
    NativeCloudTemporal::TransportKeys out;
    out.count=header.cloudHistorySampling[3];
    if(!out.count)return out;
    ContentKey common;
    const auto add=[&](const auto& value){common.add(std::as_bytes(std::span(&value,1)));};
    add(header.environment.cloud);add(header.cloudEast);add(header.cloudNorth);
    add(header.regionalDeck[2]);add(header.regionalDeck[3]);
    if(header.regionalDeck[2]>0.f)add(header.precipitationTravel);
    // The top of the deep shadow chart is not a per-object light input.
    common.add(std::as_bytes(std::span(header.cloudUp).first(3)));
    // Optical depth depends on the active direction and the lit/unlit
    // branch. Absolute radiance and exposure enter later, at shading time.
    add(cloudTransportLight(header));
    static_assert(cloudCapacity==out.slots.size());
    add(std::array{header.precipitation[0],header.precipitation[1],header.precipitation[3]});
    for(uint32_t i=0;i<out.count;++i) {
        auto key=common;
        const auto addObject=[&](uint32_t slot){
            key.add(std::as_bytes(std::span(&header.clouds[slot],1)));
        };
        addObject(i);
        // Include both upstream objects, even when outside the camera
        // frustum. Moving a blocker must rebuild its receivers too.
        const auto blockers=header.cloudLightBlockers[i];
        key.add(std::as_bytes(std::span(&blockers,1)));
        for(uint32_t id:{blockers&255u,(blockers>>8u)&255u})if(id)addObject(id-1);
        out.slots[i]={key.digest,key.second};
    }
    return out;
}

// Solar transmission is independent of sky colour, ocean phase, camera
// orientation and exposure. The input set includes offscreen blockers.
struct ShadowSnapshot {
    ContentKey domain,field,lineage;
    float base=0,top=0;
    std::array<float,2> weatherTravel{};
    std::array<GpuCloudObject,cloudCapacity> objects;
    uint32_t phase=0;
    bool progressive=false;
    double seconds=0;
};

// Match the conservative solar projection in native_voxel_cloud_shadow.
// A remote cloud can move farther per frame than a local caster before
// consuming the same fraction of a texel. Include offscreen blockers.
bool overlapsFineShadow(const GpuHeader& h,const GpuCloudObject& cloud) {
    const auto& w=h.cloudShadowWindow;
    const float half=.5f*w[2]*NativeCloudShadow::localResolution/(5.f*NativeCloudShadow::resolution);
    const auto& c=cloud.centerAndDensity;
    const auto& r=cloud.radiiAndReach;
    const auto reach=r[3]>0.f?r[3]:2.4f*std::max(r[0],r[2]);
    for(int axis:{0,2}) {
        const float slope=h.sunDirection[axis]/std::max(.04f,h.sunDirection[1]);
        const auto projected=[&](const auto& v){return v[axis]-slope*v[1];};
        const float east=projected(h.cloudEast),up=projected(h.cloudUp),north=projected(h.cloudNorth);
        const float centre=h.cloudOrigin[axis]-(h.cloudOrigin[1]-w[3])*slope+
                           east*c[0]+up*c[1]+north*c[2];
        const float extent=reach*(std::abs(east)+std::abs(north))+1.9f*r[1]*std::abs(up);
        if(std::abs(centre-(w[axis/2]+.5f*w[2]))>extent+half+30.f)return false;
    }
    return true;
}

ShadowSnapshot shadowSnapshot(const GpuHeader& h,const PublishedCloudVolume* local,const ContentKey& density,double time,
                              const std::optional<ShadowSnapshot>& previous) {
    ShadowSnapshot s{};
    s.seconds=time;
    auto add=[&](const auto& v){s.domain.add(std::as_bytes(std::span(&v,1)));};
    add(h.cloudShadowWindow);add(h.cloudEast);add(h.cloudNorth);
    add(h.regionalDeck[2]);add(h.regionalDeck[3]);
    if(h.regionalDeck[2]>0.f)s.weatherTravel={h.precipitationTravel[0],h.precipitationTravel[1]};
    s.domain.add(std::as_bytes(std::span(h.cloudUp).first(3)));
    s.base=h.cloudSun[3];s.top=h.cloudUp[3];
    s.domain.add(std::as_bytes(std::span(h.cloudOrigin).first(3)));
    s.domain.add(std::as_bytes(std::span(h.sunDirection).first(3)));
    add(h.environment.cloud);
    add(std::array{h.precipitation[0],h.precipitation[1],h.precipitation[3]});
    add(h.options[3]);add(bool(local));
    if(local) {
        s.domain.add(std::as_bytes(std::span(local->sha256)));
        s.domain.add(std::as_bytes(std::span(local->generation)));
        add(local->origin);add(local->size);
        add(local->cellMetres);add(local->windTravel);add(local->revision);
        add(local->liquidMin);add(local->liquidMax);add(density.digest);add(density.second);
    }
    auto objects=std::span(s.objects).first(h.options[3]);
    std::copy_n(h.clouds.begin(),objects.size(),objects.begin());
    std::sort(objects.begin(),objects.end(),[](const auto& a,const auto& b){
        if(a.shape!=b.shape)return a.shape<b.shape;
        return a.centerAndDensity<b.centerAndDensity;
    });
    s.field=s.domain;
    s.field.add(std::as_bytes(std::span(s.weatherTravel)));
    s.field.add(std::as_bytes(std::span(&s.base,1)));
    s.field.add(std::as_bytes(std::span(&s.top,1)));
    s.field.add(std::as_bytes(objects));
    s.lineage=s.field;
    if(!previous||previous->domain!=s.domain)return s;
    if(previous->field==s.field) {
        s.phase=previous->phase;
        s.lineage=previous->lineage;
        return s;
    }
    // A moving layer also changes the altitude knots. Keep them in the
    // exact key, but a centimetre of uplift does not invalidate 48 km of
    // shadow. For evolving crowns, update half the tiles with one frame
    // of lag. Only near-rigid drift may span three frames.
    const auto dt=time-previous->seconds;
    if(local||dt<=0.||dt>.06||std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_SHADOW"))return s;
    const float knots=std::max(std::abs(s.base-previous->base),std::abs(s.top-previous->top));
    if(knots>.5f)return s;
    const float drift=std::hypot(s.weatherTravel[0]-previous->weatherTravel[0],
                                 s.weatherTravel[1]-previous->weatherTravel[1]);
    if(drift>10.f)return s;
    bool fast=knots>.05f||drift>1.f;
    for(size_t i=0;i<objects.size();++i) {
        const auto& a=previous->objects[i];
        const auto& b=objects[i];
        const auto age=b.windAndAge[3]-a.windAndAge[3];
        const float density=std::abs(a.centerAndDensity[3]-b.centerAndDensity[3]);
        if(a.shape!=b.shape||age<0.f||age>.065f||density>.00045f)return s;
        for(int j=0;j<3;++j)if(a.windAndAge[j]!=b.windAndAge[j])return s;
        const auto shift=[&](int j){return std::abs(a.centerAndDensity[j]-b.centerAndDensity[j]);};
        const auto growth=[&](int j){return std::abs(a.radiiAndReach[j]-b.radiiAndReach[j]);};
        // Project growth along the light, including the solar grazing angle.
        float movement=shift(0)+shift(2)+2.4f*std::max(growth(0),growth(2))+
            (shift(1)+1.9f*growth(1))/std::max(.04f,h.sunDirection[1]);
        if(movement>10.f&&(movement>50.f||overlapsFineShadow(h,a)||overlapsFineShadow(h,b)))return s;
        fast|=movement>1.f||density>.00002f;
    }
    // Avoid carrying a quadrant missed in the previous refresh cadence.
    if(previous->phase&&fast!=(previous->phase>4))return s;
    s.phase=fast?(previous->phase==5?6:5):previous->phase%4+1;
    s.progressive=true;
    const std::array history{previous->lineage.digest,previous->lineage.second,uint64_t(s.phase)};
    s.lineage.add(std::as_bytes(std::span(history)));
    return s;
}

// A shader update invalidates products even if two running SDK builds
// still have the same recipe version and scene inputs.
ContentKey productProgram(std::span<const uint32_t> words) {
    ContentKey key;
    key.add(std::as_bytes(words));
    return key;
}
compute::Key shadowProductKey(const ShadowSnapshot& s) {
    static const auto program=productProgram(native_voxel_cloud_shadow_comp);
    static const compute::Registry registry({
        {"cloud.density",1,compute::Scope::World,{}},
        {"cloud.deepShadow",1,compute::Scope::World,{"cloud.density"}}
    });
    auto plan=registry.plan({"cloud.deepShadow"},[&](const auto& id){
        const auto& version=id=="cloud.density"?s.field:s.lineage;
        return compute::Stamp{{s.domain.second,version.digest,version.second,program.digest,program.second},s.domain.digest};
    });
    return std::move(plan.jobs[plan.outputs.front()].key);
}

std::array<uint64_t,2> oceanSkyFingerprint(const GpuHeader& header,const PublishedCloudVolume* local,const ContentKey& density) {
    ContentKey key;
    const auto add=[&](const auto& value){key.add(std::as_bytes(std::span(&value,1)));};
    add(header.options[2]);add(header.options[3]);
    add(header.sunDirection);add(header.sun);add(header.sky);add(header.moonDirection);add(header.moonRadiance);
    add(header.moonIncident);add(header.surfaceSky);add(header.environment.lighting);
    add(header.regionalDeck);
    if(header.regionalDeck[2]>0.f) {add(header.precipitationWind);add(header.precipitationTravel);}
    add(header.horizon);add(header.zenith);add(header.fog);add(header.atmosphere);add(header.planetCentre);add(header.planetAxis);
    add(header.stellarX);add(header.stellarY);
    add(header.metrics[2]);add(header.metrics[3]); // wet ground and snow upwelling
    add(header.waterAppearanceOptics[1]);
    add(header.precipitationOptics);
    add(std::array{header.precipitationWind[2],header.precipitationWind[3]});
    add(std::array{header.precipitation[0],header.precipitation[1],header.precipitation[3]});
    add(header.celestial);add(header.planetaryCloud);add(header.planetaryCloudAdvection);
    add(header.environment.cloud);add(header.cloudEast);add(header.cloudUp);add(header.cloudNorth);add(header.cloudSun);
    key.add(std::as_bytes(std::span(header.cloudOrigin).first(3)));
    // Frustum-first upload order can change as the same camera rotates in
    // place. Refresh only when the set or the optical inputs change.
    std::array<ContentKey,cloudCapacity> clouds;
    auto published=std::span(clouds).first(header.options[3]);
    for(size_t i=0;i<published.size();++i)published[i].add(std::as_bytes(std::span(&header.clouds[i],1)));
    std::sort(published.begin(),published.end());
    key.add(std::as_bytes(published));
    if(local) {
        key.add(std::as_bytes(std::span(local->sha256)));
        if(local->sha256.empty())add(density);
        add(local->liquidMin);add(local->liquidMax);
        key.add(std::as_bytes(std::span(local->generation)));
        add(local->origin);add(local->size);add(local->cellMetres);add(local->windTravel);add(local->revision);
    }
    add(header.ocean.region);add(header.ocean.curvature);
    key.add(std::as_bytes(std::span(header.ocean.phases.front()).subspan(2)));
    return {key.digest,key.second};
}

// Pure fields use the local planet chart as world namespace. Two cameras
// can share the field even at different ticks if every sampled input agrees.
compute::Key waterProductKey(const GpuHeader& h,const PublishedCloudVolume* local,bool sky,const ContentKey& density={}) {
    using compute::Scope;
    static const compute::Registry registry({
        {"atmosphere.inputs",1,Scope::World,{}},
        {"water.hdrSky",1,Scope::World,{"atmosphere.inputs"}},
        {"water.harmonics",1,Scope::World,{}},
        {"water.spectrum",1,Scope::World,{"water.harmonics"}}
    });
    ContentKey chart;
    chart.add(std::as_bytes(std::span(h.planetCentre)));
    chart.add(std::as_bytes(std::span(h.planetAxis)));
    static const auto skyProgram=productProgram(native_voxel_ocean_sky_comp);
    static const auto waveProgram=productProgram(native_voxel_ocean_spectrum_comp);
    const auto& program=sky?skyProgram:waveProgram;
    auto plan=registry.plan({sky?"water.hdrSky":"water.spectrum"},[&](const auto& id){
        compute::Stamp stamp{{chart.second,program.digest,program.second},chart.digest};
        auto& values=stamp.parameters;
        if(id=="atmosphere.inputs"){
            auto digest=oceanSkyFingerprint(h,local,density);
            values.insert(values.end(),digest.begin(),digest.end());
        } else if(id=="water.harmonics"){
            const auto& ocean=h.ocean;
            const auto nearCount=uint32_t(ocean.phases[5][2]),farCount=uint32_t(ocean.phases[6][2]);
            values.reserve(3+9*std::max(nearCount,farCount));
            values.insert(values.end(),{nearCount,farCount});
            for(uint32_t i=0;i<std::max(nearCount,farCount);++i){
                for(float v:ocean.spectrum.at(i))values.push_back(std::bit_cast<uint32_t>(v));
                values.push_back(std::bit_cast<uint32_t>(ocean.phases[i][0]));
                for(float v:ocean.foamPhaseRotation[i])values.push_back(std::bit_cast<uint32_t>(v));
            }
        } else {
            // Match the snapped origins in ocean_sky_coords.glsl and ocean_spectrum.comp.
            auto appendOrigin=[&](float pitch,float offset){
                for(int axis:{0,2})values.push_back(std::bit_cast<uint32_t>(std::floor(h.eye[axis]/pitch+offset)));
            };
            if(sky)appendOrigin(128.f,.5f);
            else {appendOrigin(.3125f,0.f);appendOrigin(1.25f,0.f);}
        }
        return stamp;
    });
    return std::move(plan.jobs[plan.outputs.front()].key);
}


void appendOceanShadowReceivers(const GpuOcean& water,const NativeVoxelView& view,
                                std::vector<NativeShadowReceiver>& receivers) {
    if(water.spectral[1]==0u||water.spectral[3]==0u)return;
    const float halfSize=water.region[1],radius=std::clamp(1100.f+view.eye[1],1500.f,6500.f);
    const auto constrain=[halfSize](float coordinate){return std::clamp(coordinate,-halfSize,halfSize);};
    Bounds bounds{{constrain(view.eye[0]-radius),std::numeric_limits<float>::max(),constrain(view.eye[2]-radius)},
        {constrain(view.eye[0]+radius),std::numeric_limits<float>::lowest(),constrain(view.eye[2]+radius)}};
    if(bounds.low[0]>=bounds.high[0]||bounds.low[2]>=bounds.high[2])return;
    const float sine=water.curvature[2],cosine=water.curvature[3];
    for(float x:{bounds.low[0],bounds.high[0],.5f*(bounds.low[0]+bounds.high[0])})
        for(float z:{bounds.low[2],bounds.high[2],.5f*(bounds.low[2]+bounds.high[2])}) {
            const float east=cosine*x-sine*z,north=sine*x+cosine*z;
            const auto& slope=water.phases[0];
            const float mean=water.region[0]+slope[2]*x+slope[3]*z-
                .5f*(water.curvature[0]*east*east+water.curvature[1]*north*north);
            bounds.low[1]=std::min(bounds.low[1],mean);
            bounds.high[1]=std::max(bounds.high[1],mean);
        }
    float padding=2.f;
    for(size_t i=0;i<water.spectral[0];++i)padding+=std::abs(water.spectrum[i][0]);
    bounds.low[1]-=padding;
    bounds.high[1]+=padding;
    if(!visibleBounds(bounds,view.viewProjection))return;
    // Use conservative patches of the same water envelope. A single large
    // receiver overlaps nearly every shadow page even when water occupies
    // only one side of the camera.
    constexpr unsigned divisions=12;
    constexpr NativeMatrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
    for(unsigned z=0;z<divisions;++z)for(unsigned x=0;x<divisions;++x) {
        const auto split=[&](unsigned axis,unsigned i) {
            return std::lerp(bounds.low[axis],bounds.high[axis],float(i)/divisions);
        };
        Bounds patch{{split(0,x),bounds.low[1],split(2,z)},
            {split(0,x+1),bounds.high[1],split(2,z+1)}};
        if(visibleBounds(patch,view.viewProjection))receivers.push_back({patch.low,patch.high,identity});
    }
}

// Immutable geometry allocations use contiguous runs in a device-only slab.
// A live entry pins its slab. A retired slice stays unavailable until the last
// frame using it completes. Empty slabs disappear without a global idle wait.
struct GeometrySlab {
    static constexpr VkDeviceSize unit=16384,capacity=64*unit;
    Buffer storage;
    uint64_t occupied=0,lastDraw=0;
    GeometrySlab(VkDevice device,VkDeviceSize size,GpuSharedPage::Ptr page)
        :storage(device,size,std::move(page)){}
    GeometrySlab(VkDevice device,const DeviceMemory& memory,VkDeviceSize size)
        :storage(device,memory,size,VK_BUFFER_USAGE_TRANSFER_DST_BIT|
            VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT,false,0,true) {}
};
struct GeometrySlice {
    std::shared_ptr<GeometrySlab> slab;
    VkDeviceSize offset,size;
    uint64_t mask;
    GeometrySlice(std::shared_ptr<GeometrySlab> owner,VkDeviceSize first,VkDeviceSize bytes,uint64_t bits)
        :slab(std::move(owner)),offset(first),size(bytes),mask(bits){slab->occupied|=bits;}
    GeometrySlice(const GeometrySlice&)=delete;
    ~GeometrySlice() {
        // The last owner retires the whole Buffer via its normal fence lease.
        if(slab.use_count()>1) VoxelFrameContext::retire(slab->storage.device,
            [weak=std::weak_ptr(slab),bits=mask]{if(auto owner=weak.lock())owner->occupied&=~bits;});
    }
};
struct GeometryPool {
    std::vector<std::weak_ptr<GeometrySlab>> slabs;
    std::unique_ptr<GeometrySlice> allocate(VkDevice device,const DeviceMemory& memory,VkDeviceSize bytes,uint64_t inFlight) {
        using Slab=GeometrySlab;
        if(bytes>Slab::capacity/2)
            return std::make_unique<GeometrySlice>(std::make_shared<Slab>(device,memory,bytes),0,bytes,UINT64_MAX);
        const auto units=uint32_t((bytes+Slab::unit-1)/Slab::unit);
        const auto mask=(uint64_t(1)<<units)-1;
        std::erase_if(slabs,[](const auto& ref){return ref.expired();});
        for(const auto& weak:slabs)if(auto slab=weak.lock()) {
            // Indexed vertex fetch is not bounded by the page size in
            // vkCmdBindVertexBuffers. Do not DMA even into a spare tail of
            // a slab still bound by the graphics queue.
            if(inFlight&&slab->lastDraw>=inFlight)continue;
            auto available=~slab->occupied;
            for(uint32_t i=1;i<units&&available;++i)available&=~slab->occupied>>i;
            if(!available)continue;
            const auto first=std::countr_zero(available);
            return std::make_unique<GeometrySlice>(slab,first*Slab::unit,bytes,mask<<first);
        }
        auto slab=std::make_shared<Slab>(device,memory,Slab::capacity);
        slabs.emplace_back(slab);
        return std::make_unique<GeometrySlice>(slab,0,bytes,mask);
    }
};
struct GeometryEntry {
    std::unique_ptr<GeometrySlice> memory;
    Bounds bounds;
    VkDeviceSize indexOffset=0;
    uint32_t indexCount=0;
    uint64_t lastUsed=0;
};

struct TextureEntry {
    std::unique_ptr<Image> image;
    bool filtered=false;
    uint64_t incarnation=0,lastUsed=0;
    bool terrain=false;
    uint64_t projected=0;
};

struct Upload {
    std::span<const std::byte> bytes;
    VkDeviceSize offset=0;
    VkBuffer buffer=VK_NULL_HANDLE;
    VkDeviceSize bufferOffset=0;
    const Image* image=nullptr;
    bool onTransfer=false;
    VkDeviceSize packedBytes=0;
    uint32_t firstRow=0,rowCount=0;
    VkDeviceSize length() const {return packedBytes?packedBytes:bytes.size();}
};

using MaterialKey=std::pair<std::array<ContentKey,4>,uint8_t>;
using HistoryKey=std::pair<std::string,ContentKey>;
struct HistoryHash {
    size_t operator()(const HistoryKey& key) const noexcept {
        return std::hash<std::string>{}(key.first)^size_t(key.second.digest);
    }
};

struct SolidKeyHash {
    size_t operator()(const ContentKey& key) const noexcept { return size_t(key.digest); }
};
struct SolidPageInput {
    ContentKey key;
    std::span<const NativeSolidCell> page;
    bool heightGrid=false;
    const NativeEarthDemand::Grid* raster=nullptr;
    uint32_t ordinal=0,imagePage=0;
};
using SolidPageInputs=std::vector<SolidPageInput>;

struct SolidCompactResource {
    detail::NativeSolidCompactPages pages;
    std::vector<ContentKey> keys;
};

struct SolidDemandPlan {
    std::set<std::string_view> objects;
    std::map<const NativeSolidInstance*,ContentKey> shapes;
    std::map<const NativeSolidInstance*,std::shared_ptr<const SolidCompactResource>> compact;
    size_t workingSlots=0,softSlots=0,hardSlots=0;
};

// When all eligible bricks fit, view priority cannot change admission. Keep
// weak identities for the source pages and the chosen representation per instance.
struct SolidInstanceDirectory {
    struct PageRef {const NativeSolidPage* address;std::weak_ptr<const NativeSolidPage> owner;};
    std::vector<PageRef> pages;
    NativeVec3 origin;
    std::array<uint32_t,3> dimensions;
    float cellSize;
    ContentKey shape;
    std::string object;
    std::shared_ptr<const SolidCompactResource> compact;

    SolidInstanceDirectory(const NativeSolidInstance& solid,ContentKey key,
                           std::shared_ptr<const SolidCompactResource> packed={})
        :origin(solid.origin),dimensions(solid.dimensions),cellSize(solid.cellSize),shape(key),
         object(solid.object),compact(std::move(packed)) {
        pages.reserve(solid.pages.size());
        for(const auto& page:solid.pages)pages.push_back({page.get(),page});
    }
    bool matches(const NativeSolidInstance& solid) const {
        return object==solid.object&&origin==solid.origin&&dimensions==solid.dimensions&&cellSize==solid.cellSize&&
            pages.size()==solid.pages.size()&&std::equal(pages.begin(),pages.end(),solid.pages.begin(),
                [](const PageRef& old,const auto& page){return old.address==page.get()&&(!page||!old.owner.expired());});
    }
};

// Immutable addresses of cell pages and compact brick headers in the completed GPU pool. Instance
// transforms, visibility, charts, lighting and the hierarchy are frame-local.
struct PublishedSolidDirectory {
    using Instance=std::pair<ContentKey,bool>; // source page identity and compact/dense representation
    std::vector<Instance> shapesInSceneOrder;
    std::vector<uint32_t> words;
    size_t displayTable=0,brickBounds=0;
    uint32_t heightBricks=0;
    size_t activeSlots=0;
    bool layered=false;
    std::shared_ptr<const detail::TerrainResidency> terrain;
    // Off-screen charts have no active directory references. Their physical
    // partition stays available for a return cut only while no owner writes it.
    std::shared_ptr<const detail::TerrainResidency> dormant;
    const auto& lastTerrain() const {return terrain?terrain:dormant;}
};

struct SolidDirectoryReference {
    const std::vector<ContentKey>* dense=nullptr;
    const detail::NativeSolidCompactBrick* compact=nullptr;
    const ContentKey* compactKey=nullptr;
    const NativeSolidPage* page=nullptr;
};

// These match the std430 declarations and lattice in native_voxel_probe_data.glsl.
constexpr std::array solidProbeDimensions{8,4,8};
constexpr float solidProbeSpacing=4.f,solidProbeRange=18.f+8.f+5.f,solidProbeSunReach=1024.f;
constexpr size_t solidProbeLevelSize=solidProbeDimensions[0]*solidProbeDimensions[1]*solidProbeDimensions[2];
constexpr size_t solidProbeCount=2*solidProbeLevelSize;
constexpr float interiorProbeSpacing=.5f;
constexpr VkDeviceSize solidProbeDataBytes=solidProbeCount*(16+6*(3*16+8)); // NativeVoxelProbe, std430
constexpr size_t solidProbeRefreshBudget=48;
using SolidProbeJob=std::array<int32_t,4>;
using SolidProbeLight=std::array<float,4>;

uint32_t solidProbeSlot(const SolidProbeJob& key) {
    const auto x=key[0]&(solidProbeDimensions[0]-1);
    const auto y=key[1]&(solidProbeDimensions[1]-1);
    const auto z=key[2]&(solidProbeDimensions[2]-1);
    return uint32_t((z*solidProbeDimensions[1]+y)*solidProbeDimensions[0]+x)+
        (key[3]==2?uint32_t(solidProbeLevelSize):0u);
}

struct ProbeHistory {SolidProbeLight light{};uint64_t serial=0;};

struct SolidProbeCaster {
    Bounds bounds;
    NativeMatrix pose;
    std::array<float,4> absorption;
    float thickness;
    bool operator==(const SolidProbeCaster&)const=default;
};

struct OverlayInstance {
    std::array<float,4> startWidth,endSpace,color;
};

// Virtual shadow page stamps are shared by mesh and volume casters.
// Decode the tag before any array access. It never reaches a geometry bind.
constexpr uint32_t voxelCasterTag=NativeShadowPages::voxelTag;
using TerrainPool=detail::NativeTerrainTexturePool;
struct PreparedFrame {
    // Survive recording and submission until the slot fence retires.
    GpuComputedResourcePool::Lease skyProduct,waveProduct,airColumns,scattering,shadowProduct,previousShadow;
    GpuComputeHub::Frame computeFrame;
    std::array<compute::Key,GpuProductChannel::Count> productKeys;
    std::array<GpuProductChannel::Transfer,GpuProductChannel::Count> transfers;
    TerrainPool::Plan terrainPlan;
    std::shared_ptr<Image> terrainPool;
    std::vector<VkBufferImageCopy> terrainCopies;
    std::shared_ptr<Buffer> privateBricks;
    bool layered=false;
    bool adoptSolid=false,adoptChart=false,detachChart=false,carryTerrain=false;
    GpuComputedResourcePool::Lease spatialProduct,spatialSource;
    std::vector<VkBufferCopy> spatialCopies,spatialWrites;
    std::vector<detail::NativeSolidHierarchyNode> spatialNext;
    bool hasVoxelShadowDraws=false;
    std::shared_ptr<NativeEarthDemand> earthDemand;
    uint64_t demandRevision=0;
    NativeMatrix demandClip{},guardClip{};
    std::array<NativeMatrix,NativeDirectionalShadow::cascadeCount> demandShadows{};
    float demandError=0.f;
    VkExtent2D demandExtent{};
    uint64_t spatialEpoch=0;
    VkDescriptorBufferInfo visibility{};
    std::map<ContentKey,GeometryEntry> newGeometry;
    std::map<ContentKey,TextureEntry> newTextures;
    std::map<ContentKey,uint32_t> nextRows;
    std::unordered_map<uint32_t,const NativeTexturePage*> covers;
    const NativeTexturePage* texture(const NativeVoxelScene& scene,uint32_t index) const {
        if(!covers.empty())if(auto it=covers.find(index);it!=covers.end())return it->second;
        return scene.textures[index].get();
    }
    // Entries live in node-based maps and survive the publication merge.
    // Used only between preparation and commit on the device owner.
    std::vector<GeometryEntry*> touchedGeometry;
    std::set<ContentKey> touchedTextures,terrainBindings;
    std::vector<std::pair<uint32_t,ContentKey>> projectedCharts;
    std::map<MaterialKey,VkDescriptorSet> materials;
    std::vector<Upload> uploads;
    std::vector<VoxelOpaqueCommand> opaque,transparent;
    std::array<std::vector<VoxelOpaqueCommand>,NativeDirectionalShadow::cascadeCount> shadow;
    std::optional<NativeShadowPlan> shadowPages;
    GpuComputedResourcePool::Lease shadowBatch;
    std::vector<VkBufferImageCopy> shadowCopies;
    std::vector<NativeGpuCluster> clusters;
    std::vector<std::pair<size_t,VkDeviceSize>> indirectBindings;
    std::unordered_map<HistoryKey,NativeMatrix,HistoryHash> previousDraws;
    std::map<HistoryKey,NativeMatrix> solidClips;
    std::map<HistoryKey,SolidProbeCaster> solidProbeCasters;
    GpuPageTable solidSlots;
    std::vector<std::shared_ptr<const SolidCompactResource>> compactSolids;
    std::shared_ptr<const PublishedSolidDirectory> publishedDirectory;
    std::unique_ptr<Buffer> replacementSolidPool;
    std::vector<VkBufferCopy> solidPoolCopies;
    uint32_t terrainBuildCount=0;
    std::shared_ptr<detail::TerrainResidency> residency;
    std::shared_ptr<const detail::TerrainResidency> dormant;
    std::vector<detail::TerrainResidency::Item> requests;
    VkDeviceSize terrainPacketBytes=0,chartPacketBytes=0;
    bool transferSolidPages=false;
    uint64_t solidLowWaterStart=0;
    std::vector<ContentKey> spareSolidPages;
    std::array<SolidProbeJob,solidProbeCount> solidProbeKeys{};
    std::vector<SolidProbeJob> solidProbeJobs;
    bool interiorProbes=false;
    GpuComputedResourcePool::Lease densityProduct,brickProduct,priorBricks;
    struct ProbeBlock {
        GpuComputedResourcePool::Lease product;
        std::vector<VkBufferCopy> copies;
    };
    std::vector<ProbeBlock> probeBlocks;
    std::optional<ContentKey> probeInputs;
    SolidProbeLight solidProbeLight{};
    std::array<ProbeHistory,solidProbeCount> probeHistory{};
    GpuPointLights solidProbePointLights{};
    VkDeviceSize stagingBytes=0;
    VkDeviceSize drawDataBytes=0;
    VkDescriptorSet frameSet=VK_NULL_HANDLE,skySet=VK_NULL_HANDLE,transmissionSet=VK_NULL_HANDLE;
    VkDescriptorSet cloudGuidedSet=VK_NULL_HANDLE,cloudBackdropSet=VK_NULL_HANDLE,precipitationSet=VK_NULL_HANDLE;
    VkDescriptorSet overlayDepthSet=VK_NULL_HANDLE;
    uint32_t overlayCount=0;
    bool computeWater=false,reuseWater=false,reuseFog=false;
    VkDescriptorSet oceanSet=VK_NULL_HANDLE;
    VkDescriptorSet solidSet=VK_NULL_HANDLE,solidColorSet=VK_NULL_HANDLE;
    VkDeviceSize solidInstanceBytes=0,solidDirectoryBytes=0,solidHitBytes=0;
    VkDeviceSize solidSunBytes=0;
    std::shared_ptr<Buffer> hitBacking,lightingBacking,previousProbeBacking; // Pin the published generation until the slot retires.
    std::array<float,2> solarRange{}; // ray reach and four-tap disk range, metres
    // Projection is only an address hint. The shader validates the
    // original world receiver, cell, face, lamp mask and disk policy.
    struct ReceiverControl {
        std::array<float,2> range;
        uint32_t stride=0,valid=0;
        NativeMatrix previousClip{};
    } receiver{};
    std::shared_ptr<Buffer> receiverRead,receiverWrite;
    std::optional<ContentKey> receiverKey;
    NativeMatrix receiverClip{};
    bool cachedModel=false;
    bool fullSolar=false,reuseSolar=false,reusePrimary=false;
    struct PrimaryRegion {
        std::array<uint32_t,2> origin{};
        uint32_t summaries=0,flags=0; // bit 0 water, bit 1 chart feedback
        std::array<float,4> ceiling{};
        std::array<uint32_t,18> occupancy{};
    } primaryRegion;
    static_assert(sizeof(PrimaryRegion)==104);
    uint32_t tileCapacity=0;
    VkBuffer waterWork=VK_NULL_HANDLE;
    bool tiledSea=false;
    std::optional<ContentKey> tileKey;
    std::optional<ContentKey> primaryKey;
    std::optional<ContentKey> solarKey;
    bool solidGlass=false;
    std::optional<VkRect2D> solidEdgeArea,solidArea;
    uint32_t singleTarget=0,edgeCacheMode=0;
};

struct alignas(16) SolidFrameInput {
    NativeMatrix inverseClip, clip;
    std::array<float,4> eye;
    std::array<uint32_t,4> frame;
    std::array<float,4> sectionPlane;
    std::array<uint32_t,4> sectionState;
    std::array<float,4> solarVisibility;
    GpuPointLights lights{};
};

struct alignas(16) SolidInstanceInput {
    NativeMatrix inversePose, pose, previousClip;
    std::array<float,4> originCell;
    std::array<uint32_t,4> dimensions, flags;
    std::array<float,4> glassAbsorption,glassOptics;
};

static_assert(sizeof(SolidFrameInput)==208+NativeVoxelView::maxPointLights*32);
static_assert(sizeof(SolidInstanceInput)==272);
constexpr VkDeviceSize solidHitSize=40;
constexpr std::array solidComputeBindings={
    VkDescriptorSetLayoutBinding{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    VkDescriptorSetLayoutBinding{1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    VkDescriptorSetLayoutBinding{2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    VkDescriptorSetLayoutBinding{3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    VkDescriptorSetLayoutBinding{5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
constexpr std::array solidProbeBindings={solidComputeBindings[0],solidComputeBindings[1],solidComputeBindings[2],
    solidComputeBindings[3],VkDescriptorSetLayoutBinding{4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    solidComputeBindings[4]};

constexpr std::array solidSunBindings={solidProbeBindings[0],solidProbeBindings[1],solidProbeBindings[2],
    solidProbeBindings[3],solidProbeBindings[4],
    VkDescriptorSetLayoutBinding{6,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    VkDescriptorSetLayoutBinding{7,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
    solidProbeBindings[5]};
static_assert(sizeof(PreparedFrame::ReceiverControl)==80);

struct DrawDemand {
    NativeMatrix cameraClip;
    uint32_t shadowMask=0;
    uint32_t streamIndex=UINT32_MAX;
    float cameraScale=0.f,projectedRadius=0.f;
    bool cameraCandidate=false,gpuResidentLod=false;
};

// Geometry keys identify physical bytes. Consolidate shared model and
// terrain pages before reserving staging and resident capacity.
struct ScenePageBudget {
    struct Binding {GeometryEntry* page;bool recorded=false;};
    std::vector<Binding> bindings;
    std::vector<uint32_t> geometryToPage;
    std::vector<NativeClusterPageCost> costs;
    std::vector<NativeClusterPageDemand> requests;
};

std::array<uint32_t,3> geometryTiers(const NativeSurfaceDraw& draw) {
    return {draw.geometry,draw.lod[0].geometry,draw.lod[1].geometry};
}

size_t admittedTier(uint8_t admitted,const std::array<float,3>& errors,float target) {
    size_t finest=std::countr_zero(unsigned(admitted));
    size_t selected=finest;
    if(target>0.f)for(size_t tier=finest+1;tier<errors.size();++tier)
        if((admitted&(1u<<tier))&&errors[tier]<=target)selected=tier;
    return selected;
}

void imageBarrier(VkCommandBuffer command,const Image& image,uint32_t base,uint32_t count,
    VkImageLayout from,VkImageLayout to,VkAccessFlags source,VkAccessFlags target,
    VkPipelineStageFlags sourceStage,VkPipelineStageFlags targetStage) {
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.srcAccessMask=source;
    barrier.dstAccessMask=target;
    barrier.oldLayout=from;
    barrier.newLayout=to;
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.image=image.image;
    barrier.subresourceRange={image.aspect,base,count,0,1};
    vkCmdPipelineBarrier(command,sourceStage,targetStage,0,0,nullptr,0,nullptr,1,&barrier);
}

void copyTextureBase(VkCommandBuffer command,VkBuffer staging,const Upload& upload) {
    const auto& image=*upload.image;
    imageBarrier(command,image,0,image.levels,VK_IMAGE_LAYOUT_UNDEFINED,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
        0,VK_ACCESS_TRANSFER_WRITE_BIT,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
    VkBufferImageCopy copy{};
    copy.bufferOffset=upload.offset;
    copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    copy.imageExtent={image.extent.width,image.extent.height,1};
    vkCmdCopyBufferToImage(command,staging,image.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);

}

void finishTexture(VkCommandBuffer command,const Image& image) {
    int32_t width=int32_t(image.extent.width),height=int32_t(image.extent.height);
    for(uint32_t level=1;level<image.levels;++level) {
        imageBarrier(command,image,level-1,1,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT);
        const auto nextWidth=std::max(width/2,1),nextHeight=std::max(height/2,1);
        VkImageBlit blit{};
        blit.srcSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level-1,0,1};
        blit.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level,0,1};
        blit.srcOffsets[1]={width,height,1};
        blit.dstOffsets[1]={nextWidth,nextHeight,1};
        vkCmdBlitImage(command,image.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            image.image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&blit,VK_FILTER_LINEAR);
        width=nextWidth;
        height=nextHeight;
    }
    if(image.levels>1)imageBarrier(command,image,0,image.levels-1,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_ACCESS_TRANSFER_READ_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
    imageBarrier(command,image,image.levels-1,1,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
        VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_SHADER_READ_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
}

VkRenderPass makeRenderPass(VkDevice device,bool shadow,const std::array<VkFormat,4>& formats,bool hybrid=false, VkFormat ownerFormat=VK_FORMAT_R32_UINT,bool exportOwners=false) {
    std::array<VkAttachmentDescription,5+lightingSurfaceCount> attachments{};
    const uint32_t count=shadow?1:hybrid?uint32_t(attachments.size()-1):4,depth=shadow?0:3;
    for(uint32_t i=0;i<count;++i) {
        auto& attachment=attachments[i];
        attachment.format=shadow?depthFormat:i<formats.size()?formats[i]:i<6?lightingSurfaceFormat:i==8?VK_FORMAT_R32G32B32A32_UINT:formats[0];
        attachment.samples=VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp=shadow?VK_ATTACHMENT_LOAD_OP_LOAD:VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout=shadow?VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL:VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout=shadow?VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL:
            i<formats.size()?VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    VkAttachmentReference depthReference{depth,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkAttachmentReference colors[]{{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {1,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},{2,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {4,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},{5,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {6,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},{7,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL},
        {8,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL}};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount=shadow?0:hybrid?uint32_t(std::size(colors)):3;
    subpass.pColorAttachments=shadow?nullptr:colors;
    subpass.pDepthStencilAttachment=&depthReference;
    const VkPipelineStageFlags attachmentStages=VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|
        VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT|(shadow?0:VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    const VkAccessFlags attachmentWrites=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT|
        (shadow?0:VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
    const VkPipelineStageFlags resolveStages=shadow?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:VK_PIPELINE_STAGE_TRANSFER_BIT|
        (hybrid?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:0);
    const VkAccessFlags resolveReads=shadow?VK_ACCESS_SHADER_READ_BIT:VK_ACCESS_TRANSFER_READ_BIT|(hybrid?VK_ACCESS_SHADER_READ_BIT:0);
    const VkSubpassDependency dependencies[]{
        {VK_SUBPASS_EXTERNAL,0,shadow?attachmentStages:VkPipelineStageFlags(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT),attachmentStages,
            shadow?VkAccessFlags(VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT):0,
            attachmentWrites|(shadow?VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT:0),0},
        {0,VK_SUBPASS_EXTERNAL,attachmentStages,resolveStages,attachmentWrites,resolveReads,0}};
    // Private draw/primitive ownership per sample. Zero is sky, high bit selects
    // the packed voxel hit plane, otherwise the value is a 1-based draw.
    // Only the deferred compute path requires persistent ownership.
    auto& token=attachments[count];
    token=attachments[1];
    token.format=ownerFormat;
    token.storeOp=exportOwners?VK_ATTACHMENT_STORE_OP_STORE:VK_ATTACHMENT_STORE_OP_DONT_CARE;
    token.finalLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    const VkAttachmentReference writer{count,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference reader{count,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkSubpassDescription visibility{};
    visibility.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
    visibility.colorAttachmentCount=1;
    visibility.pColorAttachments=&writer;
    visibility.pDepthStencilAttachment=&depthReference;
    if(!shadow) {
        subpass.inputAttachmentCount=1;
        subpass.pInputAttachments=&reader;
    }
    const VkSubpassDescription stages[]{visibility,subpass};
    constexpr auto tests=VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    const VkSubpassDependency visibleDeps[]{
        {VK_SUBPASS_EXTERNAL,0,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|tests|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            attachmentStages,VK_ACCESS_INPUT_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|attachmentWrites,
            attachmentWrites|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,VK_DEPENDENCY_BY_REGION_BIT},
        {0,1,attachmentStages,attachmentStages|VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,attachmentWrites,
            VK_ACCESS_INPUT_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|attachmentWrites,VK_DEPENDENCY_BY_REGION_BIT},
        {0,VK_SUBPASS_EXTERNAL,attachmentStages,resolveStages,attachmentWrites,resolveReads,0},
        {1,VK_SUBPASS_EXTERNAL,attachmentStages,resolveStages,attachmentWrites,resolveReads,0}};
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount=shadow?count:count+1;
    info.pAttachments=attachments.data();
    info.subpassCount=shadow?1:2;
    info.pSubpasses=shadow?&subpass:stages;
    info.dependencyCount=shadow?2:uint32_t(std::size(visibleDeps));
    info.pDependencies=shadow?dependencies:visibleDeps;
    VkRenderPass pass=VK_NULL_HANDLE;
    require(vkCreateRenderPass(device,&info,nullptr,&pass),"create native voxel render pass");
    return pass;
}

VkRenderPass makeCompositePass(VkDevice device,bool writeDepth,VkFormat colorFormat,bool clear=false) {
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format=colorFormat;
    colorAttachment.samples=VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp=clear?VK_ATTACHMENT_LOAD_OP_CLEAR:VK_ATTACHMENT_LOAD_OP_LOAD;
    colorAttachment.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp=VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout=colorAttachment.finalLayout=VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    auto depthAttachment=colorAttachment;
    depthAttachment.format=depthFormat;
    depthAttachment.initialLayout=depthAttachment.finalLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    const VkAttachmentDescription attachments[]{colorAttachment,depthAttachment};
    const VkAttachmentReference color{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    const VkAttachmentReference depth{1,VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount=1;
    subpass.pColorAttachments=&color;
    subpass.pDepthStencilAttachment=writeDepth?&depth:nullptr;
    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount=writeDepth?2:1;
    info.pAttachments=attachments;
    info.subpassCount=1;
    info.pSubpasses=&subpass;
    VkRenderPass pass=VK_NULL_HANDLE;
    require(vkCreateRenderPass(device,&info,nullptr,&pass),"create native voxel composite render pass");
    return pass;
}

VkFramebuffer makeFramebuffer(VkDevice device,VkRenderPass pass,std::span<const VkImageView> views,VkExtent2D extent) {
    VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    info.renderPass=pass;
    info.attachmentCount=uint32_t(views.size());
    info.pAttachments=views.data();
    info.width=extent.width;
    info.height=extent.height;
    info.layers=1;
    VkFramebuffer framebuffer=VK_NULL_HANDLE;
    require(vkCreateFramebuffer(device,&info,nullptr,&framebuffer),"create native voxel framebuffer");
    return framebuffer;
}

class Shader {
public:
    Shader(VkDevice dev,std::span<const uint32_t> words):device(dev) {
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize=words.size_bytes();
        info.pCode=words.data();
        require(vkCreateShaderModule(device,&info,nullptr,&module),"create native voxel shader");
    }
    ~Shader(){vkDestroyShaderModule(device,module,nullptr);}
    Shader(const Shader&)=delete;
    Shader& operator=(const Shader&)=delete;
    VkDevice device;
    VkShaderModule module=VK_NULL_HANDLE;
};

// Four draws, water and three material dispatches, then the glass draw.
// Screen vertices are tightly packed float triples, one plane per material.
constexpr VkDeviceSize dispatchOffset=4*sizeof(VkDrawIndirectCommand);
constexpr VkDeviceSize tileHeader=dispatchOffset+5*16;
constexpr VkDeviceSize tileBytes(uint32_t capacity) {return tileHeader+VkDeviceSize(capacity)*(14*12+12*4);}
constexpr VkDeviceSize tilePlane(uint32_t capacity,uint32_t bucket) {
    return tileHeader+VkDeviceSize(capacity)*bucket*4*12;
}

struct FogReprojection {
    NativeMatrix clip{};
    std::array<float,4> eyeRange{},windWeight{};
};

struct OceanReprojection {
    NativeMatrix clip;
    std::array<float,4> eyeValid;
    std::array<uint32_t,4> work{};
};

// Reuse scene, depth and sparse solid descriptors. The compute-only push
// range has its own layout so it cannot alias graphics push constants.
struct OceanKernel {
    VkDevice device;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    std::array<VkPipeline,2> kernels{};
    OceanKernel(VkDevice dev,std::span<const VkDescriptorSetLayout> sets,std::span<const uint32_t> code):device(dev) {
        Shader shader(device,code);
        const VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(OceanReprojection)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.pSetLayouts=sets.data();info.setLayoutCount=uint32_t(sets.size());
        info.pPushConstantRanges=&pc;info.pushConstantRangeCount=1;
        require(vkCreatePipelineLayout(device,&info,nullptr,&layout),"create ocean compute layout");
        VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
        pipeline.layout=layout;
        pipeline.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        pipeline.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;
        pipeline.stage.module=shader.module;
        pipeline.stage.pName="main";
        // Compile both addressing modes up front. A sea-level camera cut
        // must not trigger a cold pipeline build or carry sparse addressing.
        const VkSpecializationMapEntry entry{7,0,sizeof(VkBool32)};
        const VkBool32 sparse=VK_TRUE;
        const VkSpecializationInfo specialization{1,&entry,sizeof(sparse),&sparse};
        std::array pipelines{pipeline,pipeline};
        pipelines[1].stage.pSpecializationInfo=&specialization;
        const auto result=vkCreateComputePipelines(device,detail::pipelineCache(device),
            sets.size()==4?2u:1u,pipelines.data(),nullptr,kernels.data());
        if(result!=VK_SUCCESS) {
            release();
            require(result,"create ocean compute kernels");
        }
    }
    void release() noexcept {
        for(auto pipeline:kernels)vkDestroyPipeline(device,pipeline,nullptr);
        vkDestroyPipelineLayout(device,layout,nullptr);
    }
    ~OceanKernel() {release();}
    OceanKernel(const OceanKernel&)=delete;
    OceanKernel& operator=(const OceanKernel&)=delete;
    void record(VkCommandBuffer cmd,const PreparedFrame& frame,VkExtent2D size,const OceanReprojection& pc,bool grid=false) const {
        constexpr auto bind=VK_PIPELINE_BIND_POINT_COMPUTE;
        vkCmdBindPipeline(cmd,bind,kernels[!grid&&frame.waterWork?1:0]);
        vkCmdBindDescriptorSets(cmd,bind,layout,0,1,&frame.frameSet,0,nullptr);
        const VkDescriptorSet sets[]={frame.oceanSet,frame.solidSet};
        vkCmdBindDescriptorSets(cmd,bind,layout,2,!grid&&frame.solidSet?2:1,sets,0,nullptr);
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(pc),&pc);
        if(frame.waterWork&&!grid)vkCmdDispatchIndirect(cmd,frame.waterWork,dispatchOffset);
        else vkCmdDispatch(cmd,(size.width+7)/8,(size.height+7)/8,1);
    }
};

enum class DrawMode : uint32_t {
    Surface=0, Sky=1, Shadow=2, Transparent=3, Ocean=4, Cloud=5, CloudTrace=6, Solid=7, SolidGlass=8,
    Precipitation=9, Overlay=10, GrassBlades=11, SolidShadow=12, OceanPublish=13
};

std::unique_ptr<VulkanGraphicsPipeline> makePipeline(VkDevice device,VkRenderPass pass,VkPipelineLayout layout,
    VkShaderModule vertex,VkShaderModule fragment,DrawMode mode,bool hybrid=false,uint32_t materialClass=0,bool ownerPass=false,bool alphaOwner=false) {
    const bool rayShadow=mode==DrawMode::SolidShadow;
    const bool sky=mode==DrawMode::Sky,shadow=mode==DrawMode::Shadow||rayShadow;
    const bool precipitation=mode==DrawMode::Precipitation;
    const bool overlay=mode==DrawMode::Overlay;
    const bool grass=mode==DrawMode::GrassBlades;
    const bool transparent=mode==DrawMode::Transparent||mode==DrawMode::Cloud||mode==DrawMode::SolidGlass||precipitation||overlay;
    const bool ocean=mode==DrawMode::Ocean||mode==DrawMode::OceanPublish;
    const bool cloudTrace=mode==DrawMode::CloudTrace;
    const VkSpecializationMapEntry entry{0,0,sizeof(uint32_t)};
    const auto value=uint32_t(mode);
    const VkSpecializationInfo specialization{1,&entry,sizeof(value),&value};
    // Ownership needs only current positions and IDs. Only masked surfaces
    // need interpolants for cutout coverage. Keep the position path identical.
    const VkSpecializationMapEntry vertexEntries[]{entry,{2,sizeof(uint32_t),sizeof(uint32_t)}};
    const uint32_t vertexValues[]{value,alphaOwner?2u:1u};
    const VkSpecializationInfo ownerInfo{2,vertexEntries,sizeof(vertexValues),vertexValues};
    const VkSpecializationMapEntry classEntry{1,0,sizeof(uint32_t)};
    const VkSpecializationInfo classInfo{1,&classEntry,sizeof(materialClass),&materialClass};
    const VkPipelineShaderStageCreateInfo stages[]{
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_VERTEX_BIT,vertex,"main",
            precipitation||overlay||rayShadow||!fragment?nullptr:ownerPass?&ownerInfo:&specialization},
        {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,nullptr,0,VK_SHADER_STAGE_FRAGMENT_BIT,fragment,"main",
            grass?&specialization:materialClass?&classInfo:nullptr}};
    const VkVertexInputBindingDescription binding{0,sizeof(NativeSurfaceVertex),VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attributes[]{
        {0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(NativeSurfaceVertex,position)},
        {1,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(NativeSurfaceVertex,normal)},
        {2,0,VK_FORMAT_R32G32_SFLOAT,offsetof(NativeSurfaceVertex,uv)}};
    const VkVertexInputBindingDescription overlayBinding{0,sizeof(OverlayInstance),VK_VERTEX_INPUT_RATE_INSTANCE};
    const VkVertexInputAttributeDescription overlayAttributes[]{
        {0,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(OverlayInstance,startWidth)},
        {1,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(OverlayInstance,endSpace)},
        {2,0,VK_FORMAT_R32G32B32A32_SFLOAT,offsetof(OverlayInstance,color)}};
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    input.vertexBindingDescriptionCount=precipitation||rayShadow?0:1;
    input.pVertexBindingDescriptions=overlay?&overlayBinding:&binding;
    input.vertexAttributeDescriptionCount=precipitation||rayShadow?0:uint32_t(std::size(attributes));
    input.pVertexAttributeDescriptions=overlay?overlayAttributes:attributes;
    // All three inputs alias the origin/size triple. Only position is used
    // by the solid specialization. Zero size means the legacy full triangle.
    const VkVertexInputBindingDescription tileBinding{0,12,VK_VERTEX_INPUT_RATE_INSTANCE};
    const VkVertexInputAttributeDescription tileAttributes[]{
        {0,0,VK_FORMAT_R32G32B32_SFLOAT,0},{1,0,VK_FORMAT_R32G32B32_SFLOAT,0},{2,0,VK_FORMAT_R32G32_SFLOAT,0}};
    if(mode==DrawMode::Solid||mode==DrawMode::SolidGlass||mode==DrawMode::OceanPublish) {
        input.pVertexBindingDescriptions=&tileBinding;
        input.pVertexAttributeDescriptions=tileAttributes;
    }
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology=precipitation?VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP:VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    viewport.viewportCount=viewport.scissorCount=1;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.polygonMode=VK_POLYGON_MODE_FILL;
    raster.cullMode=VK_CULL_MODE_NONE;
    raster.lineWidth=1.f;
    VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    multisample.rasterizationSamples=VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    // The sky triangle is at device depth zero, the reverse-Z clear value.
    depth.depthCompareOp=sky?VK_COMPARE_OP_EQUAL:VK_COMPARE_OP_GREATER_OR_EQUAL;
    depth.depthTestEnable=!transparent&&!cloudTrace;
    depth.depthWriteEnable=!sky&&!transparent&&!cloudTrace;
    const VkPipelineColorBlendAttachmentState replace{VK_FALSE,VK_BLEND_FACTOR_ONE,
        VK_BLEND_FACTOR_ZERO,VK_BLEND_OP_ADD,VK_BLEND_FACTOR_ONE,VK_BLEND_FACTOR_ZERO,VK_BLEND_OP_ADD,
        VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT};
    const VkPipelineColorBlendAttachmentState premultiplied{VK_TRUE,VK_BLEND_FACTOR_ONE,
        VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,VK_BLEND_OP_ADD,VK_BLEND_FACTOR_ONE,VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA,
        VK_BLEND_OP_ADD,replace.colorWriteMask};
    std::array colors{transparent?premultiplied:replace,replace,replace,replace,replace,replace,replace,replace};
    const bool deferred=!ownerPass&&(mode==DrawMode::Surface||mode==DrawMode::Solid||grass||sky);
    if(deferred) {
        // No ray-depth export in the resolve. The winning hit was tested
        // exactly once and the fragment reads its token before any cell.
        depth.depthWriteEnable=VK_FALSE;
        depth.depthTestEnable=mode!=DrawMode::Solid;
        depth.depthCompareOp=VK_COMPARE_OP_EQUAL;
    }
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount=shadow?0:(transparent||ocean||ownerPass)?1:cloudTrace?2:hybrid?uint32_t(colors.size()):3;
    blend.pAttachments=shadow?nullptr:colors.data();
    constexpr VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynamic.dynamicStateCount=2;
    dynamic.pDynamicStates=dynamicStates;
    VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    info.stageCount=fragment?2u:1u;
    info.pStages=stages;
    info.pVertexInputState=&input;
    info.pInputAssemblyState=&assembly;
    info.pViewportState=&viewport;
    info.pRasterizationState=&raster;
    info.pMultisampleState=&multisample;
    info.pDepthStencilState=&depth;
    info.pColorBlendState=&blend;
    info.pDynamicState=&dynamic;
    info.layout=layout;
    info.renderPass=pass;
    info.subpass=deferred?1:0;
    return std::make_unique<VulkanGraphicsPipeline>(device,info);
}

VkSampler makeSampler(VkDevice device,bool linear,bool shadow,bool clampTexture=false,float anisotropy=1.f) {
    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter=info.minFilter=linear?VK_FILTER_LINEAR:VK_FILTER_NEAREST;
    info.mipmapMode=linear?VK_SAMPLER_MIPMAP_MODE_LINEAR:VK_SAMPLER_MIPMAP_MODE_NEAREST;
    info.addressModeU=info.addressModeV=info.addressModeW=(shadow||clampTexture)?VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE:
        VK_SAMPLER_ADDRESS_MODE_REPEAT;
    info.maxLod=shadow?0.f:VK_LOD_CLAMP_NONE;
    info.anisotropyEnable=anisotropy>1.f;
    info.maxAnisotropy=anisotropy;
    info.compareEnable=shadow;
    info.compareOp=VK_COMPARE_OP_GREATER_OR_EQUAL;
    VkSampler sampler=VK_NULL_HANDLE;
    require(vkCreateSampler(device,&info,nullptr,&sampler),"create native voxel sampler");
    return sampler;
}

VkFormat textureFormat(NativeTextureEncoding encoding) {
    if(encoding==NativeTextureEncoding::Srgb)return VK_FORMAT_R8G8B8A8_SRGB;
    if(encoding==NativeTextureEncoding::Rgb9e5)return VK_FORMAT_E5B9G9R9_UFLOAT_PACK32;
    return VK_FORMAT_R8G8B8A8_UNORM;
}

void setViewport(VkCommandBuffer command,VkExtent2D extent) {
    const VkViewport viewport{0,0,float(extent.width),float(extent.height),0,1};
    const VkRect2D scissor{{0,0},extent};
    vkCmdSetViewport(command,0,1,&viewport);
    vkCmdSetScissor(command,0,1,&scissor);
}

const NativeTexturePage& fallbackTexture(unsigned channel) {
    static const NativeTexturePage white{1,1,{255,255,255,255},NativeTextureEncoding::Linear};
    static const NativeTexturePage normal{1,1,{128,128,255,255},NativeTextureEncoding::Linear};
    static const NativeTexturePage black{1,1,{0,0,0,255},NativeTextureEncoding::Linear};
    if(channel==1)return normal;
    if(channel==3)return black;
    return white;
}

VulkanAdapter chooseRendererAdapter(const std::shared_ptr<VulkanInstance>& instance,
    const std::shared_ptr<VulkanSurface>& surface) {
    if(!instance||(surface&&surface->instance()!=instance->vk()))
        throw std::invalid_argument("native voxel surface must belong to the renderer Vulkan instance");
    auto adapter=gpu_tasks::choose(instance->vk(),gpu_tasks::Role::View,surface?surface->vk():VK_NULL_HANDLE).adapter;
    if(std::getenv("VSGRAYSIM_NATIVE_SINGLE_QUEUE"))adapter.transfer=adapter.compute=VK_QUEUE_FAMILY_IGNORED;
    // The bounded feedback job takes <0.1 ms on the reference laptop.
    // Concurrent queues can partition shader resources for the entire frame.
    // Reserve a second queue only for deployments that opt into overlap.
    if(!std::getenv("VSGRAYSIM_NATIVE_ASYNC_EARTH")||std::getenv("VSGRAYSIM_NATIVE_NO_ASYNC_EARTH"))
        adapter.compute=VK_QUEUE_FAMILY_IGNORED;
    return adapter;
}

struct PendingNativeFrame {
    uint64_t ownerView=0;
    GpuAdaptiveQuality::Decision qualityTicket;
    PassQ::Plan passTicket;
    std::shared_future<NativeDisplayCompletion> delivery;
    std::future<void> notification;
    std::future<std::vector<uint8_t>> packedReadback;
    PreparedFrame pages;
    std::shared_ptr<ExternalDisplayBuffer> mirror;
    NativeVoxelFrame stats;
    CloudReprojectionFrame cloudFrame;
    std::array<double,4> anchor;
    NativeVec3 eye,forward,sun,sky;
    GpuPointLights pointLights{};
    std::array<float,4> grassWind{};
    double timeSeconds=0;
    float lightningRadiance=0.f;
    float exposure=1.f;
    std::optional<NativeVoxelReadback> readback;
    bool timestamped=false;
};

}

// Only data that depends on the last camera belongs here. Allocator, texture
// and geometry pages, static solid directories, frame slots and pipelines stay
// on the device owner. History is committed at submit. Inactive histories pin GPU references until collection.
// Give divergent views independent toroidal probe windows. A compatible
// solar result may move between them together with its backing allocation.
struct ProbeBank {
    std::shared_ptr<Buffer> solidProbeData;
    std::map<HistoryKey,SolidProbeCaster> previousSolidProbeCasters;
    std::array<SolidProbeJob,solidProbeCount> previousSolidProbeKeys{};
    std::array<ProbeHistory,solidProbeCount> previousProbeHistory{};
    GpuPointLights previousSolidProbePointLights{};
    std::array<double,4> solidProbeAnchor{};
    uint64_t solidProbeRevision=0,solidProbeTick=0;
    std::optional<ContentKey> lastSolarKey;
    bool solidProbesInitialized=false;

};
struct NativeViewHistory : ProbeBank {
    std::shared_ptr<Buffer> receiverHistory,receiverSpare;
    std::optional<ContentKey> lastReceiverKey;
    NativeMatrix lastReceiverClip{};
    GpuAdaptiveQuality adaptive;
    PassQ passQuality;
    uint32_t promotionStalls=0;
    double filteredGpuMs=0.;
    std::array<std::unique_ptr<Image>,2> mediumSource;
    FogReprojection previousFog{};
    unsigned mediumIndex=0;
    bool mediumReady=false,mediumContinuous=false;
    std::vector<uint32_t> coverageFeedback;
    NativeMatrix feedbackGuard{};
    std::array<NativeMatrix,NativeDirectionalShadow::cascadeCount> feedbackShadows{};
    uint64_t feedbackEpoch=0;
    uint64_t feedbackRevision=0;
    NativeMatrix feedbackClip{};
    float feedbackError=-1.f;
    VkExtent2D feedbackExtent{};

    std::array<std::unique_ptr<Image>,2> oceanSpreads;
    bool haveWaterHistory=false,haveWaterImages=false;
    unsigned waterIndex=0;
    NativeMatrix previousWaterClip{};
    NativeVec3 previousWaterSun{};
    nature::Water previousWaterProfile{};
    std::map<HistoryKey,NativeMatrix> previousSolidClips;
    std::optional<NativeVoxelSection> previousSection;
    std::unique_ptr<NativeTemporalResolve> temporal;
    std::unique_ptr<NativeCloudTemporal> cloudTemporal;

    uint64_t historyTick=0,historyRevision=0;
    uint64_t historyContent=0;
    double historySeconds=0.;
    uint32_t reconstructionPhase=0;
    std::array<float,2> lastJitter{};
    float historyLightningRadiance=0.f;
    std::array<double,4> historyAnchor{};
    NativeVec3 previousEye{},previousForward{},previousSun{},previousSky{};
    std::array<float,4> previousGrassWind{};
    GpuPointLights previousPointLights{};
    std::optional<NativeEnvironmentHistory> previousEnvironment;
    CloudReprojectionFrame previousCloudFrame;
    std::vector<std::string> previousObjects;
    std::unordered_map<HistoryKey,NativeMatrix,HistoryHash> previousDraws;
};

struct NativeDisplaySelection {
    VkExtent2D extent;
    NativeMatrix clip;
    uint64_t revision,contentRevision,tick;
    size_t draws;
    std::vector<uint8_t> tiers;
    uint64_t stagedBytes;
    uint32_t pending;
};

struct NativeVoxelRenderer::Impl : NativeViewHistory {
    NativeWaterSurface waterSurface;
    uint64_t textureIncarnation=0;
    static constexpr uint32_t imagesPerBatch=16;
    using BindingIds=std::array<std::pair<uint64_t,VkSampler>,imagesPerBatch*4>;
    struct ImageTable {
        VkDescriptorSet set=VK_NULL_HANDLE;
        BindingIds bindings{};
    };
    struct FrameSlot : VoxelFrameContext {
        mutable NativeFramePlanCache graphicsPlans,earthPlans;
        // Only rewritten after the slot's fence. Cache identities, never page
        // owners: eviction can recycle VkImageView handles between submissions.
        VkDescriptorPool tablePool=VK_NULL_HANDLE;
        static constexpr uint32_t tableLimit=64;
        std::vector<ImageTable> tables;
        std::shared_ptr<Buffer> readback;
        std::unique_ptr<Buffer> staging,drawBuffer,overlayVertices,clusterInput,cloudRayCounters;
        std::unique_ptr<Buffer> terrainJobs,terrainPacket,terrainCommands,chartPacket,chartCommands;
        std::unique_ptr<Buffer> solidInstances,solidDirectory,solidProbeJobs,spatialNodes,spatialCoverage,earthRequests,earthResidency,earthShortlist,earthQueue;
        uint32_t residentEarthLevels=0;
        detail::VoxelGpuScene gpuScene;
        GpuComputedResourcePool::Lease lastSpatial;
        std::vector<detail::NativeSolidHierarchyNode> spatialSnapshot;
        uint64_t snapshotEpoch=0;
        std::weak_ptr<const PublishedSolidDirectory> patchedDirectory;
        struct VisibilityKey {
            uint64_t epoch;
            NativeMatrix clip,guard;
            std::array<NativeMatrix,NativeDirectionalShadow::cascadeCount> shadows;
            float error;
            uint32_t width,height,count;
            bool operator==(const VisibilityKey&)const=default;
        };
        std::optional<VisibilityKey> projected;
        // Cache only indices. All Vk handles must come from the current publication.
        std::vector<uint32_t> opaqueOrder;
        std::vector<uint8_t> depthBands;
        std::vector<uint32_t> materialOrder,materialBuckets,materialOffsets;
        std::unordered_map<VkDescriptorSet,uint32_t> materialGroups;
        // Comparison keys only. Never bind a descriptor from an old pool.
        std::vector<VkDescriptorSet> materialKeys;
        std::vector<VoxelOpaqueCommand> ordered;
        std::unique_ptr<Buffer> clusterIndirect,surfaceQueue,surfaceCounts;
        std::unique_ptr<Image> oceanBounds;
        std::optional<ContentKey> surfaceKey;
        std::array<VkDeviceSize,4> offset{};
        VkDeviceSize overlayOffset=0;
        std::unique_ptr<PendingNativeFrame> pending;
    };
    FrameSlot& slot(){return frames[selectedSlot];}
    const FrameSlot& slot() const{return frames[selectedSlot];}
    void selectSlot(uint32_t i){selectedSlot=i;command=slot().command;}
    uint32_t nextSlot() const{return (head+queued)%VoxelFrameContext::count;}

    Impl(VkExtent2D requested,std::shared_ptr<VulkanInstance> context,std::shared_ptr<VulkanSurface> surface,float exposure,
         VulkanWorkload workload=VulkanWorkload::SceneAndSensors,VkExtent2D upscale={})
        :instance(std::move(context)),adapter(chooseRendererAdapter(instance,surface)),
         contextOwner(VoxelDeviceContext::acquire(instance,adapter,workload)),device(contextOwner->vk()),
         memory(adapter.physical,*contextOwner,GpuComputeHub::acquire(contextOwner)) {
        vkGetPhysicalDeviceProperties(adapter.physical,&properties);
        if(upscale.width||upscale.height) {
            if(upscale.width<requested.width||upscale.height<requested.height||
               upscale.width>2ull*requested.width||upscale.height>2ull*requested.height||
               upscale.width>properties.limits.maxImageDimension2D||upscale.height>properties.limits.maxImageDimension2D||
               uint64_t(upscale.width)*upscale.height*4>properties.limits.maxStorageBufferRange)
                throw std::invalid_argument("invalid temporal output extent");
            if(upscale.width!=requested.width||upscale.height!=requested.height){upscaleExtent=upscale;fixedUpscale=true;}
        }
        name=properties.deviceName;
        if(properties.limits.maxPerStageDescriptorStorageBuffers>=7&&properties.limits.maxDescriptorSetStorageBuffers>=7) {
            const auto alignment=std::lcm<VkDeviceSize>(sizeof(NativeSolidPage::Cells),
                properties.limits.minStorageBufferOffsetAlignment);
            solidBankBytes=properties.limits.maxStorageBufferRange/alignment*alignment;
        }
        try {
            initialize(requested,exposure);
            if(surface)presentation=std::make_unique<NativeVoxelPresentation>(device,adapter,std::move(surface));
        }
        catch(...) {release();throw;}
    }

    ~Impl() {
        presentation.reset();
        for(auto& f:frames) {
            f.wait();
            if(f.pending&&f.pending->delivery.valid())f.pending->delivery.wait();
            if(f.pending&&f.pending->packedReadback.valid())f.pending->packedReadback.wait();
        }
        completionWorker.reset();
        release();
    }

    void initialize(VkExtent2D requested,float exposure) {
        for(auto& f:frames) {
            f.initialize(device,adapter.graphics,adapter.transfer,contextOwner->indexing.timelineSemaphore);
            if(contextOwner->compute)f.initializeCompute(adapter.compute);
        }
        selectSlot(0);
        uint32_t queueCount=0;
        vkGetPhysicalDeviceQueueFamilyProperties(adapter.physical,&queueCount,nullptr);
        std::vector<VkQueueFamilyProperties> queues(queueCount);
        vkGetPhysicalDeviceQueueFamilyProperties(adapter.physical,&queueCount,queues.data());
        timestampBits=queues.at(adapter.graphics).timestampValidBits;
        VkPhysicalDeviceSubgroupProperties subgroup{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_PROPERTIES};
        VkPhysicalDeviceProperties2 groupInfo{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&subgroup};
        vkGetPhysicalDeviceProperties2(adapter.physical,&groupInfo);
        // A vote-capable device need not benefit from a shared frontier.
        // Keep the faster independent GPU traversal until the packet path
        // wins the paired camera-cut test on the deployment device.
        const auto* packetMode=std::getenv("VSGRAYSIM_PACKET_VOXEL_TRACE");
        packetTrace=packetMode&&std::string_view(packetMode)=="1"&&
            (subgroup.supportedStages&VK_SHADER_STAGE_COMPUTE_BIT)&&
            (subgroup.supportedOperations&VK_SUBGROUP_FEATURE_VOTE_BIT)&&
            !std::getenv("VSGRAYSIM_SCALAR_VOXEL_TRACE");
        solidComputeAvailable=bool(queues.at(adapter.graphics).queueFlags&VK_QUEUE_COMPUTE_BIT);

        VkFormatProperties opticsCaps{};
        vkGetPhysicalDeviceFormatProperties(adapter.physical,VK_FORMAT_R16G16B16A16_SFLOAT,&opticsCaps);
        constexpr auto opticsFeatures=VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|
            VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        if(solidComputeAvailable&&(opticsCaps.optimalTilingFeatures&opticsFeatures)==opticsFeatures) {
            constexpr VkDescriptorSetLayoutBinding opticsBindings[]{
                {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {6,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {8,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
            localLightDispatch=std::make_unique<VulkanComputeDispatch>(device,native_voxel_published_light_comp,opticsBindings,1,48);
        }
        shadowImage=std::make_unique<Image>(device,memory,shadowExtent,depthFormat,
            VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|
            VK_IMAGE_USAGE_TRANSFER_SRC_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_IMAGE_ASPECT_DEPTH_BIT);

        formats[0]=chooseSceneHdrFormat(adapter.physical,exposure);
        pixelBytes[0]=formats[0]==VK_FORMAT_R16G16B16A16_SFLOAT?8u:16u;
        if((queues.at(adapter.graphics).queueFlags&VK_QUEUE_COMPUTE_BIT)!=0&&NativeTemporalResolve::supports(adapter.physical,formats[0]))
            temporal=std::make_unique<NativeTemporalResolve>(adapter.physical,device,formats[0]);
        if((queues.at(adapter.graphics).queueFlags&VK_QUEUE_COMPUTE_BIT)!=0&&NativeCloudShadow::supports(adapter.physical))
            cloudShadow=std::make_unique<NativeCloudShadow>(adapter.physical,device);
        if((queues.at(adapter.graphics).queueFlags&VK_QUEUE_COMPUTE_BIT)!=0&&NativeCloudTemporal::supports(adapter.physical,formats[0]))
            cloudTemporal=std::make_unique<NativeCloudTemporal>(adapter.physical,device,formats[0]);
        if((queues.at(adapter.graphics).queueFlags&VK_QUEUE_COMPUTE_BIT)!=0&&NativeOceanSky::supports(adapter.physical))
            oceanSky=std::make_unique<NativeOceanSky>(adapter.physical,device);
        if((queues.at(adapter.graphics).queueFlags&VK_QUEUE_COMPUTE_BIT)!=0&&NativeOceanWakeField::supports(adapter.physical))
            oceanWakeField=std::make_unique<NativeOceanWakeField>(adapter.physical,device);
        if((queues.at(adapter.graphics).queueFlags&VK_QUEUE_COMPUTE_BIT)!=0&&NativeGpuClusters::supports(adapter.physical)) {
            gpuClusters=std::make_unique<NativeGpuClusters>(device,adapter.physical);
            clusterLimit=std::min<uint64_t>({properties.limits.maxStorageBufferRange/sizeof(NativeGpuCluster),
                properties.limits.maxStorageBufferRange/(sizeof(VkDrawIndexedIndirectCommand)*NativeGpuCluster::tierCount),
                uint64_t(properties.limits.maxComputeWorkGroupCount[0])*64});
        }
        if((queues.at(adapter.graphics).queueFlags&VK_QUEUE_COMPUTE_BIT)!=0&&
            properties.limits.maxColorAttachments>=3+lightingSurfaceCount&&
            properties.limits.maxFragmentOutputAttachments>=3+lightingSurfaceCount&&
            NativeScreenLighting::supports(adapter.physical,formats[0])) {
            VkFormatProperties auxiliary{};
            vkGetPhysicalDeviceFormatProperties(adapter.physical,lightingSurfaceFormat,&auxiliary);
            constexpr auto required=VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            if((auxiliary.optimalTilingFeatures&required)==required)
                screenLighting=std::make_unique<NativeScreenLighting>(adapter.physical,device,formats[0]);
        }
        VkFormatProperties visibilityCaps{};
        vkGetPhysicalDeviceFormatProperties(adapter.physical,VK_FORMAT_R32G32_UINT,&visibilityCaps);
        if(contextOwner->features.features.geometryShader&&
           (visibilityCaps.optimalTilingFeatures&VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)&&
           !std::getenv("VSGRAYSIM_DRAW_ONLY_VISIBILITY"))ownerFormat=VK_FORMAT_R32G32_UINT;
        const auto supportsImage=[&](VkFormat format,VkFormatFeatureFlags flags) {
            VkFormatProperties caps{};
            vkGetPhysicalDeviceFormatProperties(adapter.physical,format,&caps);
            return (caps.optimalTilingFeatures&flags)==flags;
        };
        deferredMaterials=screenLighting&&solidComputeAvailable&&
            properties.limits.maxPerStageDescriptorStorageImages>=7&&properties.limits.maxDescriptorSetStorageImages>=7&&
            properties.limits.maxPerStageDescriptorStorageBuffers>=9&&properties.limits.maxDescriptorSetStorageBuffers>=9&&
            properties.limits.maxPerStageDescriptorSamplers>=13&&properties.limits.maxPerStageDescriptorSampledImages>=13&&
            supportsImage(ownerFormat,VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)&&
            supportsImage(lightingSurfaceFormat,VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)&&
            std::all_of(formats.begin(),formats.begin()+3,[&](VkFormat f){return supportsImage(f,VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT);})&&
            !std::getenv("VSGRAYSIM_FRAGMENT_VOXEL_MATERIALS");
        opaquePass=makeRenderPass(device,false,formats,bool(screenLighting),ownerFormat,deferredMaterials);
        shadowPass=makeRenderPass(device,true,formats);
        transparentPass=makeCompositePass(device,false,formats[0]);
        oceanPass=makeCompositePass(device,true,formats[0]);
        shadowTarget=makeFramebuffer(device,shadowPass,std::span(&shadowImage->view,1),shadowExtent);
        resizeTargets(requested);

        skyVertices=std::make_unique<Buffer>(device,memory,3*sizeof(NativeSurfaceVertex),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,true);
        std::memset(skyVertices->mapped,0,skyVertices->size);
        skyVertices->flush();

        linearSampler=makeSampler(device,true,false);
        nearestSampler=makeSampler(device,false,false);
        terrainSampler=makeSampler(device,true,false,true);
        if(contextOwner->features.features.samplerAnisotropy)
            terrainDetailSampler=makeSampler(device,true,false,true,std::min(8.f,properties.limits.maxSamplerAnisotropy));
        terrainNearestSampler=makeSampler(device,false,false,true);
        shadowSampler=makeSampler(device,false,true);
        VkFormatProperties waterCaps{};
        vkGetPhysicalDeviceFormatProperties(adapter.physical,VK_FORMAT_R32G32B32A32_SFLOAT,&waterCaps);
        computeOcean=solidComputeAvailable&&properties.limits.maxPerStageDescriptorStorageBuffers>=9&&
            properties.limits.maxDescriptorSetStorageBuffers>=9&&(waterCaps.optimalTilingFeatures&VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT)&&
            (opticsCaps.optimalTilingFeatures&opticsFeatures)==opticsFeatures&&
            properties.limits.maxPerStageDescriptorStorageImages>=5&&properties.limits.maxDescriptorSetStorageImages>=5&&
            !std::getenv("VSGRAYSIM_REFERENCE_OCEAN");
        makeLayouts();
        const auto surfaceCode=screenLighting?visibilityShader(native_voxel_hybrid_frag,native_voxel_hybrid_frag_primitive):
            visibilityShader(native_voxel_frag,native_voxel_frag_primitive);
        const auto earlyOpaqueCode=screenLighting?visibilityShader(native_voxel_opaque_hybrid_frag,native_voxel_opaque_hybrid_frag_primitive):
            visibilityShader(native_voxel_opaque_frag,native_voxel_opaque_frag_primitive);
        const auto skyCode=screenLighting?std::span<const uint32_t>(native_voxel_sky_frag_hybrid):
            std::span<const uint32_t>(native_voxel_sky_frag);
        const Shader vertex(device,native_voxel_vert),shadowVertex(device,native_voxel_shadow_vert);
        const Shader precipitationVertex(device,native_voxel_precipitation_vert);
        std::vector<detail::PipelineBuild> builds;
        const auto enqueue=[&](std::string_view name,std::unique_ptr<VulkanGraphicsPipeline>& out,
                               VkRenderPass pass,std::span<const uint32_t> code,DrawMode mode,
                               bool hybrid=false,VkShaderModule vs=VK_NULL_HANDLE) {
            if(!vs)vs=vertex.module;
            builds.push_back({name,[this,&out,pass,code,mode,hybrid,vs] {
                const Shader fragment(device,code);
                out=makePipeline(device,pass,layout,vs,fragment.module,mode,hybrid);
            }});
        };
        // Submit the largest shader variants first to avoid a serial tail.
        // The common modules and all spans outlive the joined batch.
        if(cloudTemporal) {
            const auto pass=cloudTemporal->tracePass();
            if(cloudTemporal->transportCapacity(memory.cacheBudget()/8)&&
                !std::getenv("VSGRAYSIM_NATIVE_CLOUD_RASTER")&&!std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE"))
                builds.push_back({"cloud-ray-queue",[this]{cloudTemporal->buildQueuePipelines();}});
            enqueue("cloud-guided",cloudGuidedPipeline,pass,native_voxel_cloud_guided_frag,DrawMode::CloudTrace);
            enqueue("cloud-guide",cloudGuidePipeline,pass,native_voxel_cloud_guide_frag,DrawMode::CloudTrace);
            enqueue("cloud-trace",cloudTracePipeline,pass,native_voxel_cloud_trace_frag,DrawMode::CloudTrace);
        }
        enqueue("cloud-forward",cloudPipeline,transparentPass,native_voxel_cloud_frag,DrawMode::Cloud);
        if(computeOcean)enqueue("publish ocean",oceanPublishPipeline,oceanPass,native_voxel_sea_publish_frag,DrawMode::OceanPublish);
        enqueue("ocean",oceanPipeline,oceanPass,native_voxel_sea_frag,DrawMode::Ocean);
        builds.push_back({"surface-owners",[this,vs=vertex.module] {
            const Shader solid(device,visibilityShader(native_voxel_owner_frag,native_voxel_owner_frag_primitive));
            const Shader mask(device,visibilityShader(native_voxel_mask_frag,native_voxel_mask_frag_primitive));
            const auto make=[&](VkPipelineLayout l,VkShaderModule fs,DrawMode mode=DrawMode::Surface) {
                return makePipeline(device,opaquePass,l,vs,fs,mode,false,0,true,fs==mask.module);
            };
            opaqueOwner=make(layout,solid.module);
            maskedOwner=make(layout,mask.module);
            grassOwner=make(layout,solid.module,DrawMode::GrassBlades);
            if(tileLayout)tileOwner=make(tileLayout,solid.module);
        }});
        enqueue("surface",surfacePipeline,opaquePass,surfaceCode,DrawMode::Surface,bool(screenLighting));
        if(tileLayout)builds.push_back({"Earth imagery batch",[this,vs=vertex.module] {
            const Shader fragment(device,screenLighting?visibilityShader(native_voxel_opaque_hybrid_frag_tiles,native_voxel_opaque_hybrid_frag_tiles_primitive):
                visibilityShader(native_voxel_opaque_frag_tiles,native_voxel_opaque_frag_tiles_primitive));
            tilePipeline=makePipeline(device,opaquePass,tileLayout,vs,fragment.module,DrawMode::Surface,bool(screenLighting));
        }});
        enqueue("opaque",earlyOpaquePipeline,opaquePass,earlyOpaqueCode,DrawMode::Surface,bool(screenLighting));
        enqueue("grass",grassBladePipeline,opaquePass,earlyOpaqueCode,DrawMode::GrassBlades,bool(screenLighting));
        enqueue("sky",skyPipeline,opaquePass,skyCode,DrawMode::Sky,bool(screenLighting));
        enqueue("transparency",transparentPipeline,transparentPass,native_voxel_transparent_frag,DrawMode::Transparent);
        enqueue("exhaust",exhaustPipeline,transparentPass,native_voxel_exhaust_frag,DrawMode::Cloud);
        enqueue("precipitation",precipitationPipeline,transparentPass,native_voxel_precipitation_frag,
                DrawMode::Precipitation,false,precipitationVertex.module);
        enqueue("masked-shadow",shadowPipeline,shadowPass,native_voxel_shadow_frag,DrawMode::Shadow);
        builds.push_back({"opaque-shadow",[&] {
            opaqueShadowPipeline=makePipeline(device,shadowPass,layout,shadowVertex.module,VK_NULL_HANDLE,DrawMode::Shadow);
        }});
        detail::buildPipelines(builds);
        detail::checkpointPipelineCache(device);
    }

    void resizeTargets(VkExtent2D requested) {
        if(requested.width==extent.width&&requested.height==extent.height&&opaqueTarget)return;
        if(!requested.width||!requested.height||requested.width>properties.limits.maxFramebufferWidth||
            requested.height>properties.limits.maxFramebufferHeight||
            requested.width>properties.limits.maxImageDimension2D||requested.height>properties.limits.maxImageDimension2D)
            throw std::invalid_argument("invalid extent for native voxel renderer");

        std::array<std::unique_ptr<Image>,4> images;
        std::array<std::unique_ptr<Image>,lightingSurfaceCount> lightingImages;
        std::array<VkImageView,5+lightingSurfaceCount> views;
        for(size_t i=0;i<images.size();++i) {
            const bool depth=i==3;
            VkImageUsageFlags usage=depth?(VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT):
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            if(i==0)usage|=VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT;
            if((i==0&&cloudTemporal)||(!depth&&deferredMaterials))usage|=VK_IMAGE_USAGE_STORAGE_BIT;
            if((temporal||screenLighting)&&(i==1||i==2))usage|=VK_IMAGE_USAGE_SAMPLED_BIT;
            images[i]=std::make_unique<Image>(device,memory,requested,formats[i],usage|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                depth?VK_IMAGE_ASPECT_DEPTH_BIT:VK_IMAGE_ASPECT_COLOR_BIT);
            views[i]=images[i]->view;
        }
        if(screenLighting)for(size_t i=0;i<lightingImages.size();++i) {
            lightingImages[i]=std::make_unique<Image>(device,memory,requested,i<2?lightingSurfaceFormat:i==4?VK_FORMAT_R32G32B32A32_UINT:formats[0],
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|(deferredMaterials?VK_IMAGE_USAGE_STORAGE_BIT:0),VK_IMAGE_ASPECT_COLOR_BIT);
            views[images.size()+i]=lightingImages[i]->view;
        }
        auto owners=std::make_unique<Image>(device,memory,requested,ownerFormat,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_INPUT_ATTACHMENT_BIT|(deferredMaterials?VK_IMAGE_USAGE_SAMPLED_BIT:VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT),
            VK_IMAGE_ASPECT_COLOR_BIT);
        const size_t ownerIndex=images.size()+(screenLighting?lightingImages.size():0);
        views[ownerIndex]=owners->view;
        std::array<VkFramebuffer,3> targets{};
        try {
            const VkImageView oceanViews[]{views[0],views[3]};
            targets[0]=makeFramebuffer(device,opaquePass,std::span(views.data(),ownerIndex+1),requested);
            targets[1]=makeFramebuffer(device,transparentPass,std::span(views.data(),1),requested);
            targets[2]=makeFramebuffer(device,oceanPass,oceanViews,requested);
            if(upscaling()&&(!temporal||!solidComputeAvailable))throw std::runtime_error("temporal upscaling unavailable");
            if(temporal)temporal->resize(upscaling()?upscaleExtent:requested);
            if(screenLighting)screenLighting->resize(requested,views[3]);
        } catch(...) {
            for(auto target:targets)if(target)vkDestroyFramebuffer(device,target,nullptr);
            if(opaqueTarget)poisoned=true;
            throw;
        }

        vkDestroyFramebuffer(device,opaqueTarget,nullptr);
        vkDestroyFramebuffer(device,transparentTarget,nullptr);
        vkDestroyFramebuffer(device,oceanTarget,nullptr);
        vkDestroyFramebuffer(device,overlayTarget,nullptr);
        overlayTarget=VK_NULL_HANDLE;
        displayOverlay.reset();
        opaqueTarget=targets[0];
        transparentTarget=targets[1];
        oceanTarget=targets[2];
        outputs=std::move(images);
        visibilityOwners=std::move(owners);
        surfaceLighting=std::move(lightingImages);
        extent=requested;
        for(auto& f:frames)f.readback.reset();
        retiredReadbacks={};
        displayPixels.reset();
        opaqueSnapshot.reset();
        depthSnapshot.reset();
        sceneLobe.reset();oceanPixels.reset();oceanSpreads={};haveWaterImages=false;haveWaterHistory=false;
        for(auto& f:frames)f.oceanBounds.reset();
        haveOutput=false;
        scratchLayout=VK_IMAGE_LAYOUT_UNDEFINED;
        haveDepthSnapshot=false;
        filteredGpuMs=0.;
        adaptive.reset();
        passQuality.reset();
        promotionStalls=0;
        previousDraws.clear();
        previousSolidClips.clear();
        previousObjects.clear();
        if(cloudTemporal)cloudTemporal->resize({});
        cloudRayQueue.reset();
        previousCloudFrame={};
        previousEnvironment.reset();
    }

    void prepareOverlayTarget() {
        if(!overlayPass) {
            const auto pass=makeCompositePass(device,false,overlayFormat,true);
            try {
                const Shader vertex(device,native_voxel_overlay_vert),fragment(device,native_voxel_overlay_frag);
                overlayPipeline=makePipeline(device,pass,layout,vertex.module,fragment.module,DrawMode::Overlay);
            } catch(...) {
                vkDestroyRenderPass(device,pass,nullptr);
                throw;
            }
            overlayPass=pass;
        }
        if(overlayTarget)return;
        auto image=std::make_unique<Image>(device,memory,extent,overlayFormat,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        overlayTarget=makeFramebuffer(device,overlayPass,std::span(&image->view,1),extent);
        displayOverlay=std::move(image);
    }

    // The lease owns the device until the last consumer releases the buffer.
    // Keep the owner before the buffer so destruction happens in reverse order.
    struct DisplayLease {
        std::shared_ptr<VoxelDeviceContext> context;
        std::shared_ptr<Buffer> pixels;
    };
    std::vector<std::weak_ptr<const uint8_t>> displayLeases;
    void prepareReadback(NativeVoxelReadback mode,bool overlays,NativeVoxelFrame& stats,const std::shared_ptr<ExternalDisplayBuffer>& mirror) {
        const auto pixelCount=uint64_t(displayExtent().width)*displayExtent().height;
        stats.gpuDisplayConversion=isDisplayReadback(mode)&&solidComputeAvailable&&
            std::endian::native==std::endian::little&&pixelCount*4u<=properties.limits.maxStorageBufferRange;
        VkDeviceSize bytes=0;
        const auto count=mode==NativeVoxelReadback::AllAttachments?slot().offset.size():1;
        for(size_t i=0;i<count;++i) {
            slot().offset[i]=alignTo(bytes,std::max<VkDeviceSize>(16,properties.limits.optimalBufferCopyOffsetAlignment));
            bytes=slot().offset[i]+pixelCount*(stats.gpuDisplayConversion?4u:pixelBytes[i]);
        }
        if(overlays&&!stats.gpuDisplayConversion) {
            slot().overlayOffset=alignTo(bytes,std::max<VkDeviceSize>(16,properties.limits.optimalBufferCopyOffsetAlignment));
            bytes=slot().overlayOffset+4u*pixelCount;
        }
        auto& current=slot().readback;
        const auto& external=stats.externalDisplay;
        if(external&&(!stats.gpuDisplayConversion||external->device()!=device||external->bytes()!=bytes))
            throw std::invalid_argument("incompatible external display");
        if(!external&&(!current||current.use_count()>1||current->size<bytes)) {
            std::shared_ptr<Buffer> next;
            if(mode==NativeVoxelReadback::MappedDisplay&&bytes<=64ull*1024*1024) {
                for(auto& spare:retiredReadbacks) {
                    if(spare.use_count()==1&&spare->size!=bytes)spare.reset();
                    if(!next&&spare.use_count()==1)next=std::move(spare);
                }
                if(current&&current.use_count()>1&&current->size==bytes)
                    for(auto& spare:retiredReadbacks)if(!spare){spare=std::move(current);break;}
            }
            // Frame slots may alternate attachments, display-copy and mapped
            // display. A reused lease must support both copy and compute.
            if(!next)next=std::make_shared<Buffer>(device,memory,bytes,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,true,
                VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
            current=std::move(next);
        }
        stats.hostReadbackBytes=external?0:bytes;
        if(!stats.gpuDisplayConversion)return;
        auto& outputPipeline=displayCompute[bool(mirror)];
        if(!outputPipeline) {
            constexpr auto stage=VK_SHADER_STAGE_COMPUTE_BIT;
            const std::array bindings{
                VkDescriptorSetLayoutBinding{0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,stage,nullptr},
                VkDescriptorSetLayoutBinding{1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,stage,nullptr},
                VkDescriptorSetLayoutBinding{2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,stage,nullptr},
                VkDescriptorSetLayoutBinding{3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,stage,nullptr}};
            const auto code=mirror?std::span<const uint32_t>(native_voxel_display_comp_dual):
                                   std::span<const uint32_t>(native_voxel_display_comp);
            outputPipeline=std::make_unique<VulkanComputeDispatch>(device,code,
                std::span(bindings).first(mirror?4:3),1,2*sizeof(float));
        }
        const bool direct=mode==NativeVoxelReadback::MappedDisplay;
        if(!direct&&(!displayPixels||displayPixels->size<bytes))displayPixels=std::make_unique<Buffer>(device,memory,bytes,
            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT,false);
        const std::array source{
            VkDescriptorImageInfo{nearestSampler,upscaling()?temporal->nextColorView():outputs[0]->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            VkDescriptorImageInfo{nearestSampler,overlays?displayOverlay->view:outputs[0]->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        if(mirror&&(!external||mirror==external||mirror->device()!=device||mirror->bytes()!=bytes))
            throw std::invalid_argument("incompatible second external display");
        const auto output=external?external->buffer():(direct?current->buffer:displayPixels->buffer);
        // A single encoding of HDR + overlays feeds both storage buffers.
        // Ordinary views use a single-output kernel and no alias descriptor.
        const std::array destination{VkDescriptorBufferInfo{output,0,bytes},
                                     VkDescriptorBufferInfo{mirror?mirror->buffer():VK_NULL_HANDLE,0,bytes}};
        outputPipeline->update(0,source,std::span(destination).first(mirror?2:1));
    }

    VkDescriptorSetLayout tileSetLayout=VK_NULL_HANDLE;
    VkPipelineLayout tileLayout=VK_NULL_HANDLE;
    std::unique_ptr<VulkanGraphicsPipeline> tilePipeline;

    void makeLayouts() {
        constexpr VkShaderStageFlags graphicsStages=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;
        VkDescriptorSetLayoutBinding globals[]{
            {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,graphicsStages,nullptr},
            {1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {4,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {6,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {7,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {8,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {9,VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            {13,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,graphicsStages,nullptr},
            {14,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,graphicsStages,nullptr}};
        VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        if(computeOcean||deferredMaterials)for(auto& b:globals)if(b.descriptorType!=VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT)b.stageFlags|=VK_SHADER_STAGE_COMPUTE_BIT;
        setInfo.bindingCount=uint32_t(std::size(globals));
        setInfo.pBindings=globals;
        require(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&frameLayout),"create native voxel scene layout");
        std::array<VkDescriptorSetLayoutBinding,4> material;
        for(uint32_t i=0;i<material.size();++i)
            material[i]={i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr};
        auto surfaceMaterial=material;
        if(deferredMaterials) {
            for(auto& b:surfaceMaterial)b.stageFlags|=VK_SHADER_STAGE_COMPUTE_BIT;
            std::array<VkDescriptorSetLayoutBinding,9> writes{};
            for(uint32_t i=0;i<8;++i)
                writes[i]={i,i?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
            writes[8]={8,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
            setInfo.bindingCount=uint32_t(writes.size());
            setInfo.pBindings=writes.data();
            require(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&resolveTargetsLayout),"create deferred voxel outputs");
        }
        surfaceMaterial[1].stageFlags|=VK_SHADER_STAGE_VERTEX_BIT;
        surfaceMaterial[2].stageFlags|=VK_SHADER_STAGE_VERTEX_BIT;
        setInfo.bindingCount=uint32_t(surfaceMaterial.size());
        setInfo.pBindings=surfaceMaterial.data();
        require(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&materialLayout),"create native voxel material layout");
        std::array transmission{material[0],material[1],material[2],material[3],
            VkDescriptorSetLayoutBinding{4,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            VkDescriptorSetLayoutBinding{5,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            VkDescriptorSetLayoutBinding{6,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            VkDescriptorSetLayoutBinding{7,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            VkDescriptorSetLayoutBinding{8,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            VkDescriptorSetLayoutBinding{9,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            VkDescriptorSetLayoutBinding{10,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
            VkDescriptorSetLayoutBinding{11,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
        transmission[3].stageFlags|=VK_SHADER_STAGE_VERTEX_BIT;
        if(computeOcean)for(auto& b:transmission)b.stageFlags|=VK_SHADER_STAGE_COMPUTE_BIT;
        setInfo.bindingCount=computeOcean?uint32_t(transmission.size()):5;
        setInfo.pBindings=transmission.data();
        require(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&transmissionLayout),"create native voxel glass sampling layout");

        const std::array sets{frameLayout,materialLayout,transmissionLayout};
        const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT,0,2*sizeof(NativeMatrix)};
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount=uint32_t(sets.size());
        info.pSetLayouts=sets.data();
        info.pushConstantRangeCount=1;
        info.pPushConstantRanges=&push;
        require(vkCreatePipelineLayout(device,&info,nullptr,&layout),"create native voxel pipeline layout");
        // Fixed descriptor count, no update-after-bind or partial binding.
        const auto& limits=properties.limits;
        constexpr uint32_t sampled=7+imagesPerBatch*4;
        if(contextOwner->indexing.shaderSampledImageArrayNonUniformIndexing&&
           limits.maxPerStageDescriptorSamplers>=sampled&&limits.maxPerStageDescriptorSampledImages>=sampled&&
           limits.maxDescriptorSetSamplers>=sampled&&limits.maxDescriptorSetSampledImages>=sampled&&
           limits.maxPerStageResources>=sampled+2&&!std::getenv("VSGRAYSIM_SINGLE_EARTH_MATERIAL")) {
            for(auto& binding:surfaceMaterial)binding.descriptorCount=imagesPerBatch;
            setInfo.bindingCount=uint32_t(surfaceMaterial.size());
            setInfo.pBindings=surfaceMaterial.data();
            require(vkCreateDescriptorSetLayout(device,&setInfo,nullptr,&tileSetLayout),"create Earth image batch");
            const std::array tileSets{frameLayout,tileSetLayout};
            info.pSetLayouts=tileSets.data();
            info.setLayoutCount=uint32_t(tileSets.size());
            // Both batched surface and visibility variants use native_voxel.vert.
            // Its projection block is part of the layout even if the draw mode
            // specialization does not execute the shadow branch.
            require(vkCreatePipelineLayout(device,&info,nullptr,&tileLayout),"create Earth batch layout");
        }
    }

    void releaseSolidPipelines() noexcept {
        solidOceanKernel.reset();solidReflectionKernel.reset();
        for(auto& kernel:deferredPipelines)vkDestroyPipeline(device,std::exchange(kernel,VK_NULL_HANDLE),nullptr);
        vkDestroyPipelineLayout(device,std::exchange(deferredLayout,VK_NULL_HANDLE),nullptr);
        classifiedSurfaces={};
        visibilityPipeline.reset();solidShadowPipeline.reset();solidPipeline.reset();solidGlassPipeline.reset();solidOceanPipeline.reset();
        solidEdgePipeline.reset();solidOpaqueEdgePipeline.reset();
        solidEdgeCompute.reset();
        solidCompute.reset();solidProbeCompute.reset();
        solidSunCompute.reset();
        paneLightCompute.reset();
        vkDestroyPipelineLayout(device,std::exchange(solidLayout,VK_NULL_HANDLE),nullptr);
        vkDestroyDescriptorSetLayout(device,std::exchange(solidReadLayout,VK_NULL_HANDLE),nullptr);
    }

    void prepareSolidPipelines(bool banked) {
        if(solidCompute&&solidPipelinesBanked==banked)return;
        if(!solidComputeAvailable)throw std::runtime_error("native solid trace needs a Vulkan compute queue");
        if(properties.limits.maxPerStageDescriptorStorageBuffers<6||properties.limits.maxDescriptorSetStorageBuffers<6)
            throw std::runtime_error("native solid lighting needs six Vulkan storage-buffer descriptors per fragment stage");
        // Switching descriptor layouts is rare. Finish old layout users only
        // on a bank change, never while reusing the same pipeline.
        if(solidCompute)for(auto& f:frames)require(f.wait(),"wait for solid layout users");
        releaseSolidPipelines();
        solidPipelinesBanked=banked;
        const auto active=[banked](const auto& bindings) {
            return std::span(bindings).first(bindings.size()-size_t(!banked));
        };
        const auto code=[banked](std::span<const uint32_t> single,std::span<const uint32_t> dual) {
            return banked?dual:single;
        };
        std::array hits{
            VkDescriptorSetLayoutBinding{0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            VkDescriptorSetLayoutBinding{1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            VkDescriptorSetLayoutBinding{2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            VkDescriptorSetLayoutBinding{3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            VkDescriptorSetLayoutBinding{4,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
            VkDescriptorSetLayoutBinding{5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
        if(computeOcean||deferredMaterials)for(auto& b:hits)b.stageFlags|=VK_SHADER_STAGE_COMPUTE_BIT;
        VkDescriptorSetLayoutCreateInfo hitInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        hitInfo.bindingCount=uint32_t(active(hits).size());hitInfo.pBindings=hits.data();
        require(vkCreateDescriptorSetLayout(device,&hitInfo,nullptr,&solidReadLayout),"create solid hit descriptor layout");
        try {
            const std::array sets{frameLayout,materialLayout,transmissionLayout,solidReadLayout};
            const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT,0,2*sizeof(NativeMatrix)};
            VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
            info.setLayoutCount=uint32_t(sets.size());info.pSetLayouts=sets.data();
            info.pushConstantRangeCount=1;info.pPushConstantRanges=&push;
            require(vkCreatePipelineLayout(device,&info,nullptr,&solidLayout),"create solid resolve layout");
            const Shader vertex(device,native_voxel_vert);
            const auto materialShader=deferredMaterials?
                (formats[0]==VK_FORMAT_R16G16B16A16_SFLOAT?
                    code(native_voxel_solid_deferred_comp,native_voxel_solid_deferred_comp_banked):
                    code(native_voxel_solid_deferred_comp_hdr32,native_voxel_solid_deferred_comp_hdr32_banked)):
                (screenLighting?code(native_voxel_solid_hybrid_frag,native_voxel_solid_hybrid_frag_banked):
                    code(native_voxel_solid_resolve_frag,native_voxel_solid_resolve_frag_banked));
            const Shader surface(device,materialShader);
            if(deferredMaterials) {
                const std::array deferredSets{frameLayout,materialLayout,resolveTargetsLayout,solidReadLayout};
                const VkPushConstantRange pc{VK_SHADER_STAGE_COMPUTE_BIT,0,8};
                VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
                ci.pPushConstantRanges=&pc;
                ci.pushConstantRangeCount=1;
                ci.setLayoutCount=uint32_t(deferredSets.size());
                ci.pSetLayouts=deferredSets.data();
                require(vkCreatePipelineLayout(device,&ci,nullptr,&deferredLayout),"create deferred voxel layout");
            }
            // One shared shader module. Use the existing bounded compiler pool
            // for independent material variants, never compile on a camera cut.
            const auto buildMaterial=[&](uint32_t mode) {
                if(mode&&std::getenv("VSGRAYSIM_GENERIC_SOLID_MATERIAL"))return;
                if(mode==3&&std::getenv("VSGRAYSIM_DISABLE_CACHED_MODELS"))return;
                if(!deferredMaterials) {
                    auto& target=mode?classifiedSurfaces[mode-1]:solidPipeline;
                    target=makePipeline(device,opaquePass,solidLayout,vertex.module,surface.module,
                                        DrawMode::Solid,bool(screenLighting),mode);
                    return;
                }
                const VkSpecializationMapEntry entry{1,0,sizeof(mode)};
                const VkSpecializationInfo spec{1,&entry,sizeof(mode),&mode};
                VkComputePipelineCreateInfo kernel{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
                kernel.layout=deferredLayout;
                kernel.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
                kernel.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;
                kernel.stage.module=surface.module;
                kernel.stage.pName="main";
                kernel.stage.pSpecializationInfo=&spec;
                require(vkCreateComputePipelines(device,detail::pipelineCache(device),1,&kernel,nullptr,&deferredPipelines[mode]),
                        "create deferred voxel materials");
            };
            const detail::PipelineBuild builds[]{
                {"solid-shadow",[&] {
                    const Shader ray(device,native_voxel_shadow_ray_vert),
                        depth(device,code(native_voxel_solid_shadow_frag,native_voxel_solid_shadow_frag_banked));
                    solidShadowPipeline=makePipeline(device,shadowPass,solidLayout,ray.module,depth.module,DrawMode::SolidShadow);
                }},
                {"opaque-visibility",[&] {
                    const Shader visibility(device,native_voxel_visibility_frag);
                    visibilityPipeline=makePipeline(device,opaquePass,solidLayout,vertex.module,visibility.module,
                        DrawMode::Solid,bool(screenLighting),0,true);
                }},
                {"solid-surface",[&]{buildMaterial(0);}},
                {"terrain-only",[&]{buildMaterial(1);}},
                {"model-only",[&]{buildMaterial(2);}},
                {"cached-model",[&]{buildMaterial(3);}},
                {"solid-trace",[&] {
                    solidCompute=std::make_unique<VulkanComputeDispatch>(device,
                        packetTrace?code(native_voxel_solid_comp_packet,native_voxel_solid_comp_packet_banked):
                            code(native_voxel_solid_comp,native_voxel_solid_comp_banked),
                        active(solidProbeBindings),1,sizeof(PreparedFrame::PrimaryRegion));
                }},
                {"solid-solar-visibility",[&] {
                    solidSunCompute=std::make_unique<VulkanComputeDispatch>(device,
                        code(native_voxel_solid_sun_comp,native_voxel_solid_sun_comp_banked),
                        active(solidSunBindings),1,sizeof(PreparedFrame::ReceiverControl));
                }},
                {"solid-probes",[&] {
                    solidProbeCompute=std::make_unique<VulkanComputeDispatch>(device,code(native_voxel_probes_comp,native_voxel_probes_comp_banked),
                        active(solidProbeBindings),1,sizeof(SolidProbeLight));
                }}
            };
            detail::buildPipelines(builds);
            detail::checkpointPipelineCache(device);
        } catch(...) {
            releaseSolidPipelines();
            throw;
        }
    }

    // Layout-dependent variants are discarded together on bank changes.
    // A terrain-only view never needs glass, nor the raster water fallback
    // when the compute water path owns the frame.
    void prepareSolidMedia(const PreparedFrame& frame) {
        const bool glass=frame.solidGlass&&!solidGlassPipeline;
        const bool water=frame.oceanSet&&frame.solidSet&&!frame.computeWater&&!solidOceanPipeline;
        if(!glass&&!water)return;
        const Shader vertex(device,native_voxel_vert);
        const auto code=[this](std::span<const uint32_t> single,std::span<const uint32_t> dual) {
            return solidPipelinesBanked?dual:single;
        };
        if(glass) {
            const Shader fragment(device,code(native_voxel_solid_glass_frag,native_voxel_solid_glass_frag_banked));
            solidGlassPipeline=makePipeline(device,transparentPass,solidLayout,vertex.module,fragment.module,DrawMode::SolidGlass);
        }
        if(water) {
            const Shader fragment(device,code(native_voxel_sea_solid_frag,native_voxel_sea_solid_frag_banked));
            solidOceanPipeline=makePipeline(device,oceanPass,solidLayout,vertex.module,fragment.module,DrawMode::Ocean);
        }
        detail::checkpointPipelineCache(device);
    }

    bool tiledSolidEdges(const PreparedFrame& frame) const {
        // The HDR image has storage usage when the cloud-composite backend
        // is available. Glass retains the existing dual-interface resolver.
        return cloudTemporal&&!frame.solidGlass&&!referenceSolidEdges&&
            (formats[0]==VK_FORMAT_R16G16B16A16_SFLOAT||formats[0]==VK_FORMAT_R32G32B32A32_SFLOAT);
    }

    void prepareSolidEdgeCompute(PreparedFrame& frame) {
        const auto area=frame.solidEdgeArea->extent;
        const auto tiles=VkDeviceSize((area.width+15)/16)*((area.height+15)/16);
        const auto bytes=tiles*16*8*3*sizeof(uint32_t);
        if(!edgeIntersections) {
            // A renderer may have outstanding readers of its previous
            // cache. Allocate a fixed budget once, independent of scissor.
            const auto limit=std::min<uint64_t>(16ull<<20,memory.cacheBudget()/32);
            edgeIntersections=std::make_unique<Buffer>(device,memory,
                std::max<uint64_t>(16,std::min<uint64_t>(limit,VkDeviceSize((extent.width+15)/16)*
                    ((extent.height+15)/16)*16*8*3*sizeof(uint32_t))),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,false);
            lastEdgeCached=false;
        }
        if(frame.singleTarget&&frame.reusePrimary&&bytes<=edgeIntersections->size) {
            const auto& old=lastEdgeArea;
            const auto& now=*frame.solidEdgeArea;
            const bool same=old.offset.x==now.offset.x&&old.offset.y==now.offset.y&&
                old.extent.width==area.width&&old.extent.height==area.height;
            frame.edgeCacheMode=lastEdgeCached&&same?2u:1u;
        }
        if(!solidEdgeCompute) {
            constexpr auto storage=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            constexpr auto sampled=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            constexpr auto shader=VK_SHADER_STAGE_COMPUTE_BIT;
            constexpr std::array bindings{
                VkDescriptorSetLayoutBinding{0,storage,1,shader,nullptr},
                VkDescriptorSetLayoutBinding{1,storage,1,shader,nullptr},
                VkDescriptorSetLayoutBinding{2,storage,1,shader,nullptr},
                VkDescriptorSetLayoutBinding{3,storage,1,shader,nullptr},
                VkDescriptorSetLayoutBinding{4,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,shader,nullptr},
                VkDescriptorSetLayoutBinding{6,sampled,1,shader,nullptr},
                VkDescriptorSetLayoutBinding{7,sampled,1,shader,nullptr},
                VkDescriptorSetLayoutBinding{8,storage,1,shader,nullptr},
                VkDescriptorSetLayoutBinding{5,storage,1,shader,nullptr}};
            const std::span<const uint32_t> code=formats[0]==VK_FORMAT_R32G32B32A32_SFLOAT?
                (solidPipelinesBanked?std::span<const uint32_t>(native_voxel_solid_edge_comp_hdr32_banked):
                    std::span<const uint32_t>(native_voxel_solid_edge_comp_hdr32)):
                (solidPipelinesBanked?std::span<const uint32_t>(native_voxel_solid_edge_comp_banked):
                    std::span<const uint32_t>(native_voxel_solid_edge_comp));
            solidEdgeCompute=std::make_unique<VulkanComputeDispatch>(device,code,
                std::span(bindings).first(bindings.size()-size_t(!solidPipelinesBanked)),1,7*sizeof(uint32_t));
        }
        const auto& pool=solidPool(frame);
        const VkDeviceSize firstBank=solidPipelinesBanked&&!frame.privateBricks?solidBankBytes:pool.size;
        const std::array buffers{
            VkDescriptorBufferInfo{slot().solidInstances->buffer,0,frame.solidInstanceBytes},
            VkDescriptorBufferInfo{slot().solidDirectory->buffer,0,frame.solidDirectoryBytes},
            VkDescriptorBufferInfo{pool.buffer,0,firstBank},
            VkDescriptorBufferInfo{solidHits->buffer,0,frame.solidHitBytes},
            VkDescriptorBufferInfo{edgeIntersections->buffer,0,edgeIntersections->size},
            frame.privateBricks?VkDescriptorBufferInfo{frame.privateBricks->buffer,0,frame.privateBricks->size}:
                VkDescriptorBufferInfo{pool.buffer,firstBank,pool.size-firstBank}};
        const std::array images{
            VkDescriptorImageInfo{VK_NULL_HANDLE,outputs[0]->view,VK_IMAGE_LAYOUT_GENERAL},
            VkDescriptorImageInfo{nearestSampler,opaqueSnapshot->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            VkDescriptorImageInfo{nearestSampler,outputs[3]->view,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL}};
        solidEdgeCompute->update(0,images,std::span(buffers).first(buffers.size()-size_t(!solidPipelinesBanked)));
    }

    void resetDescriptors(uint32_t neededMaterials) {
        if(slot().descriptorPool&&neededMaterials<=slot().materialCapacity) {
            require(vkResetDescriptorPool(device,slot().descriptorPool,0),"reset completed voxel material descriptors");
            return;
        }
        const uint32_t capacity=std::max(16u,std::bit_ceil(neededMaterials));
        const VkDescriptorPoolSize sizes[]{{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,solidBankBytes?14u:13u},
            {VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,1},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,2},
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,capacity*4+30+4*imagesPerBatch},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,32}};
        VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        info.maxSets=capacity+6;
        info.poolSizeCount=uint32_t(std::size(sizes));
        info.pPoolSizes=sizes;
        VkDescriptorPool next=VK_NULL_HANDLE;
        require(vkCreateDescriptorPool(device,&info,nullptr,&next),"allocate native voxel descriptor arena");
        vkDestroyDescriptorPool(device,slot().descriptorPool,nullptr);
        slot().descriptorPool=next;
        slot().materialCapacity=capacity;
    }

    ImageTable& imageTable(uint32_t index) {
        auto& f=slot();
        if(!f.tablePool) {
            VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                FrameSlot::tableLimit*(imagesPerBatch*4)};
            VkDescriptorPoolCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
            info.maxSets=FrameSlot::tableLimit;
            info.poolSizeCount=1;
            info.pPoolSizes=&size;
            require(vkCreateDescriptorPool(device,&info,nullptr,&f.tablePool),"allocate resident material tables");
        }
        if(index>=f.tables.size())f.tables.resize(index+1);
        auto& table=f.tables[index];
        if(!table.set)table.set=allocateSet(tileSetLayout,f.tablePool);
        return table;
    }

    VkDescriptorSet allocateSet(VkDescriptorSetLayout setLayout,VkDescriptorPool pool=VK_NULL_HANDLE) const {
        VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        info.descriptorPool=pool?pool:slot().descriptorPool;
        info.descriptorSetCount=1;
        info.pSetLayouts=&setLayout;
        VkDescriptorSet set=VK_NULL_HANDLE;
        require(vkAllocateDescriptorSets(device,&info,&set),"allocate native voxel descriptor set");
        return set;
    }

    void ensureBuffer(std::unique_ptr<Buffer>& buffer,VkDeviceSize size,VkBufferUsageFlags usage) {
        if(!buffer||buffer->size<size)buffer=std::make_unique<Buffer>(device,memory,size,usage,true);
    }

    void preparePublishedCloud(std::shared_ptr<const PublishedCloudVolume> field) {
        if(localCloudBuffer&&residentCloud==field)return;
        const auto count=field?field->liquidKgM3.size():0;
        if(field) {
            const auto dims=field->size;
            if(!dims[0]||!dims[1]||!dims[2]||uint64_t(dims[0])*dims[1]>count/dims[2]||
               size_t(dims[0])*dims[1]*dims[2]!=count||!std::isfinite(field->cellMetres)||field->cellMetres<=0.f)
                throw std::invalid_argument("inconsistent published cloud dimensions or spacing");
        } else cloudBackdrop.reset();
        if(!localCloudShape[0]) {
            VkFormatProperties caps{};
            vkGetPhysicalDeviceFormatProperties(adapter.physical,VK_FORMAT_R32_SFLOAT,&caps);
            constexpr auto features=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT
                |VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
            localCloudFilter=(caps.optimalTilingFeatures&features)==features;
        }
        const bool filtered=field && localCloudFilter &&
            *std::max_element(field->size.begin(),field->size.end())<=properties.limits.maxImageDimension3D;
        const auto shape=filtered?field->size:std::array<uint32_t,3>{1,1,1};
        localCloudShape=shape;
        std::array<uint32_t,3> brickShape{};
        if(field&&localLightDispatch)for(size_t axis=0;axis<3;++axis)brickShape[axis]=(field->size[axis]+1)/2;
        // Compare immutable revisions once, never per display frame. Whole unchanged
        // rows are common for a local impulse. Only its downstream light paths are dirty.
        const bool localDensityChangedAtEntry=localDensityChanged;
        localDensityChanged=true;
        localPartial=false;
        if(field&&residentCloud&&brickHistory&&!localDensityChangedAtEntry&&field->size==residentCloud->size&&
           field->liquidMin==residentCloud->liquidMin&&field->liquidMax==residentCloud->liquidMax&&
           field->origin==residentCloud->origin&&field->cellMetres==residentCloud->cellMetres) {
            const auto dims=field->size;
            auto lo=dims;
            std::array<uint32_t,3> hi{};
            for(uint32_t z=0;z<dims[2];++z)for(uint32_t y=0;y<dims[1];++y) {
                const size_t row=(size_t(z)*dims[1]+y)*dims[0];
                const auto* src=field->liquidKgM3.data()+row;
                const auto* old=residentCloud->liquidKgM3.data()+row;
                if(!std::memcmp(src,old,sizeof(float)*dims[0]))continue;
                uint32_t first=0,last=dims[0]-1;
                while(first<last&&src[first]==old[first])++first;
                while(last>first&&src[last]==old[last])--last;
                lo={std::min(lo[0],first),std::min(lo[1],y),std::min(lo[2],z)};
                hi={std::max(hi[0],last),std::max(hi[1],y),std::max(hi[2],z)};
            }
            localDensityChanged=lo[0]<dims[0];
            localPartial=localDensityChanged;
            for(size_t i=0;i<3;++i) {
                localDirtyLo[i]=float(lo[i])-.5f;
                localDirtyHi[i]=float(hi[i])+1.5f;
            }
        }
        localLightShape=brickShape;
        const auto bytes=64+std::max<size_t>(1,count)*sizeof(float);
        if(bytes>properties.limits.maxStorageBufferRange)throw std::runtime_error("published cloud exceeds storage range");
        // Do not overwrite the previous revision's host-visible storage.
        if(queued)localCloudBuffer.reset();
        ensureBuffer(localCloudBuffer,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        auto* dest=static_cast<std::byte*>(localCloudBuffer->mapped);
        std::memset(dest,0,68);
        if(field) {
            std::memcpy(dest,field->origin.data(),12);
            std::memcpy(dest+12,&field->cellMetres,4);
            std::memcpy(dest+16,field->size.data(),12);
            const uint32_t useTexture=filtered;
            std::memcpy(dest+28,&useTexture,4);
            std::memcpy(dest+32,field->liquidMin.data(),12);
            std::memcpy(dest+48,field->liquidMax.data(),12);
            const float windPhase=float(std::remainder((12.566370614*field->windTravel[0]+7.*field->windTravel[1])/
                field->cellMetres,6.283185307));
            const float haveCache=brickShape[0]?1.f:0.f;
            std::memcpy(dest+44,&windPhase,4);
            std::memcpy(dest+60,&haveCache,4);
            std::memcpy(dest+64,field->liquidKgM3.data(),count*sizeof(float));
        }
        localCloudBuffer->flush();
        residentDensity={};
        if(field&&field->sha256.empty())
            residentDensity.add(std::as_bytes(std::span(field->liquidKgM3)));
        residentCloud=std::move(field);
    }

    // A density upload has no camera or illumination dependency. Optical
    // depth additionally depends on metric support and light direction.
    // Keep the fallback 1x1x1 sampler valid on the SSBO-only path.
    void prepareCloudProducts(PreparedFrame& frame,NativeVoxelFrame& stats,const GpuHeader& header) {
        using compute::Scope;
        static const compute::Registry recipes({
            {"cloud.liquidR32",1,Scope::World,{}},
            {"cloud.brickOptics",1,Scope::World,{"cloud.liquidR32"}}
        });
        if(localLightShape[0]) {
            const auto& direction=std::max({header.cloudSun[0],header.cloudSun[1],header.cloudSun[2]})<1.e-6f?
                header.moonDirection:header.sunDirection;
            NativeVec3 chartDirection{};
            const std::array axes{header.cloudEast,header.cloudUp,header.cloudNorth};
            for(size_t i=0;i<3;++i)
                chartDirection[i]=direction[0]*axes[i][0]+direction[1]*axes[i][1]+direction[2]*axes[i][2];
            const auto light=std::hypot(chartDirection[0],chartDirection[1],chartDirection[2])>1.e-6f?unit(chartDirection):NativeVec3{0,1,0};
            localLightDirection={light[0],light[1],light[2],0.f};
        }
        const bool steady=!localDensityChanged&&densityHistory;
        if(steady)frame.densityProduct=densityHistory.retain();
        if(steady&&localLightShape[0]&&brickHistory&&completedLightDirection==localLightDirection)
            frame.brickProduct=brickHistory.retain();
        if(!steady||(localLightShape[0]&&!frame.brickProduct)) {
            auto plan=recipes.plan({localLightShape[0]?"cloud.brickOptics":"cloud.liquidR32"},[&](const auto& id){
                ContentKey key;
                auto add=[&](const auto& v){key.add(std::as_bytes(std::span(&v,1)));};
                if(id=="cloud.liquidR32") {
                    add(localCloudShape);add(localCloudFilter);add(bool(residentCloud));
                    if(residentCloud) {
                        key.add(std::as_bytes(std::span(residentCloud->sha256)));
                        add(residentDensity);
                    }
                } else {
                    add(residentCloud->origin);add(residentCloud->cellMetres);add(residentCloud->size);
                    add(residentCloud->liquidMin);add(residentCloud->liquidMax);add(localLightDirection);
                }
                return compute::Stamp{{key.second},key.digest};
            });
            auto acquire=[&](compute::Job& job,const auto& dims,VkFormat format,VkImageUsageFlags usage) {
                auto layout=job.recipe+"."+std::to_string(format);
                for(auto n:dims)layout+="."+std::to_string(n);
                return contextOwner->computed.acquire<Image>(std::move(job.key),std::move(layout),[&]{
                    return std::make_unique<Image>(device,memory,VkExtent2D{dims[0],dims[1]},format,
                        VK_IMAGE_USAGE_SAMPLED_BIT|usage,VK_IMAGE_ASPECT_COLOR_BIT,1,dims[2]);
                },memory.quality.weatherVersions,true,GpuQualityPlan::Layer::Weather,memory.quality.priority);
            };
            if(!frame.densityProduct)frame.densityProduct=acquire(plan.jobs.front(),localCloudShape,
                localCloudFilter?VK_FORMAT_R32_SFLOAT:VK_FORMAT_R8G8B8A8_UNORM,VK_IMAGE_USAGE_TRANSFER_DST_BIT);
            if(localLightShape[0])frame.brickProduct=acquire(plan.jobs.back(),localLightShape,
                VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT);
        }
        localCloudUpload=frame.densityProduct.needsCompute();
        localLightDirty=frame.brickProduct.needsCompute();
        if(localLightDirty&&localPartial&&brickHistory&&completedLightDirection==localLightDirection)
            frame.priorBricks=brickHistory.retain();
        stats.cloudDensityUsed=residentCloud&&localCloudShape==residentCloud->size&&localCloudFilter;
        stats.cloudDensityReused=stats.cloudDensityUsed&&!localCloudUpload;
        stats.cloudOpticsUsed=bool(frame.brickProduct);
        stats.cloudOpticsReused=stats.cloudOpticsUsed&&!localLightDirty;
    }

    std::array<VkDescriptorBufferInfo,2> prepareOpticalTables(PreparedFrame& frame,NativeVoxelFrame& stats) {
        struct Response {
            decltype(nature::AtmosphereRuntime::diffuse) diffuse;
            std::array<uint32_t,256> dfg;
        };
        static_assert(sizeof(Response)==7168&&offsetof(Response,dfg)==6144);
        const auto& air=nature::AtmosphereRuntime::earth();
        static const Response response{air.diffuse,nativeGgxDfgTable};
        static const auto keys=[]{
            using compute::Scope;
            compute::Registry registry({{"air.columns",1,Scope::Persistent,{}},
                {"air.multiscatter",1,Scope::Persistent,{"air.columns"}},
                {"material.ggxDfg",1,Scope::Persistent,{}},
                {"optics.response",1,Scope::Persistent,{"air.multiscatter","material.ggxDfg"}}});
            return registry.plan({"air.columns","optics.response"},[](auto&){return compute::Stamp{};});
        }();
        auto bind=[&](unsigned index,auto& lease,const auto& values){
            const auto& job=keys.jobs[keys.outputs[index]];
            lease=contextOwner->computed.acquire<Buffer>(job.key,job.recipe,[&]{
                return std::make_unique<Buffer>(device,memory,sizeof(values),VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,true);
            },1,true,GpuQualityPlan::Layer::Atmosphere,memory.quality.priority);
            auto& buffer=lease.template get<Buffer>();
            if(lease.needsCompute()){
                std::memcpy(buffer.mapped,&values,sizeof(values));
                buffer.flush();
                stats.opticalTableUploadBytes+=sizeof(values);
            }
            return VkDescriptorBufferInfo{buffer.buffer,0,sizeof(values)};
        };
        return {bind(0,frame.airColumns,air.columns),bind(1,frame.scattering,response)};
    }

    static VkExtent2D productSize(GpuProductChannel::Kind kind){
        if(kind==GpuProductChannel::Sky)return {512,192};
        if(kind==GpuProductChannel::Waves)return {512,768};
        return {NativeCloudShadow::resolution,NativeCloudShadow::resolution+NativeCloudShadow::localResolution};
    }
    void beginProducts(PreparedFrame& frame,const GpuHeader& header,double seconds){
        using Channel=GpuProductChannel;
        const bool discover=!productsLink&&memory.hub&&!memory.pressure&&contextOwner->computed.stats().budget;
        auto plan=[&](Channel::Kind kind,compute::Key key){
            if(discover)memory.hub->begin(frame.computeFrame,kind,key,productSize(kind));
            frame.productKeys[kind]=std::move(key);
        };
        pendingShadow.reset();
        if(header.cloudShadowWindow[2]>0.f){
            pendingShadow=shadowSnapshot(header,residentCloud.get(),residentDensity,seconds,submittedShadow);
            if(!submittedShadow||pendingShadow->field!=submittedShadow->field)
                plan(Channel::Shadow,shadowProductKey(*pendingShadow));
        }
        if(header.ocean.spectral[2])plan(Channel::Sky,waterProductKey(header,residentCloud.get(),true,residentDensity));
        if(computeOcean&&header.ocean.spectral[1])plan(Channel::Waves,waterProductKey(header,nullptr,false));
    }

    GpuComputedResourcePool::Lease acquireProduct(PreparedFrame& frame,NativeVoxelFrame& stats,
                                                 GpuProductChannel::Kind kind,const char* layout){
        const auto extent=productSize(kind);
        auto page=memory.hub?memory.hub->product(frame.computeFrame,kind):nullptr;
        auto imported=memory.hub?memory.hub->receiveImage(frame.computeFrame,kind):nullptr;
        const bool direct=bool(imported)||(page&&page->imported());
        // Manual senders retain the original P5 transfer protocol. Never
        // copy from an image released to the external queue family.
        if(productsLink)frame.productKeys[kind].value+="/manual";
        auto lease=contextOwner->computed.acquire<Image>(std::move(frame.productKeys[kind]),layout,[&]{
            if(page)return std::make_unique<Image>(device,extent,1,page);
            if(imported)return std::make_unique<Image>(device,extent,std::move(imported));
            return std::make_unique<Image>(device,memory,extent,VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT|
                VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        },memory.quality.weatherVersions,!direct&&!page,GpuQualityPlan::Layer::Weather,memory.quality.priority);
        if(direct&&lease.needsCompute()){
            // The P7 copy queue or the P8 frame's ownership acquire orders
            // the first sample. Both paths avoid a private destination image.
            if(page&&page->replica())lease.prepared();
            else lease.submitted();
            ++stats.importedImages;
            if(!page||!page->replica())++stats.directImages;
            stats.importedImageBytes+=extent.width*extent.height*8;
            if(!page||!page->replica())stats.avoidedCopyBytes+=extent.width*extent.height*8;
            if(page)stats.publisherCopyBytesSaved+=extent.width*extent.height*8;
        }else if(!page)exchangeProduct(frame,stats,kind,lease,false);
        return lease;
    }
    void exchangeProduct(PreparedFrame& frame,NativeVoxelFrame& stats,GpuProductChannel::Kind kind,
                         GpuComputedResourcePool::Lease& lease,bool publish) noexcept {
        if(!lease||(!publish&&!lease.needsCompute())||
           memory.pressure||!contextOwner->computed.stats().budget)return;
        auto& image=lease.get<Image>();
        if(productsLink){
            if(publish!=productsLink->sender()||
               !productsLink->exchange(contextOwner,kind,lease.key(),image.image,image.extent,frame.transfers[kind]))return;
        }else if(publish||!memory.hub||
            !memory.hub->request(frame.computeFrame,kind,lease,image.image,image.extent,frame.transfers[kind]))return;
        if(publish)++stats.exportedImages;
        else {
            lease.submitted(); // transfer is ordered before readers on this device queue
            ++stats.importedImages;
            stats.importedImageBytes+=image.extent.width*image.extent.height*8;
        }
    }

    VkDescriptorSet publishFrameData(const GpuHeader& header,std::span<const GpuDraw> drawData,
        PreparedFrame& frame,NativeVoxelFrame& stats,const VkDescriptorImageInfo& stars,
        const VkDescriptorImageInfo& moon) {
        const VkDeviceSize bytes=sizeof(header)+drawData.size_bytes();
        if(bytes>properties.limits.maxStorageBufferRange)
            throw std::runtime_error("native voxel draw data exceeds the Vulkan storage range");
        ensureBuffer(slot().drawBuffer,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        std::memcpy(slot().drawBuffer->mapped,&header,sizeof(header));
        if(!drawData.empty())
            std::memcpy(static_cast<std::byte*>(slot().drawBuffer->mapped)+sizeof(header),drawData.data(),drawData.size_bytes());
        slot().drawBuffer->flush();
        const auto set=allocateSet(frameLayout);
        const VkDescriptorImageInfo owners{VK_NULL_HANDLE,visibilityOwners->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkDescriptorBufferInfo buffer{slot().drawBuffer->buffer,0,bytes};
        const VkDescriptorImageInfo image{shadowSampler,shadowImage->view,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        auto cloudImage=VkDescriptorImageInfo{nearestSampler,shadowImage->view,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        prepareCloudProducts(frame,stats,header);
        const VkDescriptorImageInfo cloudVolume{localCloudFilter?linearSampler:nearestSampler,frame.densityProduct.get<Image>().view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkDescriptorBufferInfo localVolume{localCloudBuffer->buffer,0,localCloudBuffer->size};
        const VkDescriptorImageInfo optics=frame.brickProduct?
            VkDescriptorImageInfo{linearSampler,frame.brickProduct.get<Image>().view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}:cloudVolume;
        // Host writes are flushed before queue submission. The immutable
        // buffers never participate in an in-flight GPU write.
        const auto tables=prepareOpticalTables(frame,stats);
        const PublishedCloudBindings local{localVolume,cloudVolume,optics,tables[0],tables[1]};
        if(localLightDirty) {
            const VkDescriptorImageInfo output{VK_NULL_HANDLE,frame.brickProduct.get<Image>().view,VK_IMAGE_LAYOUT_GENERAL};
            const auto prior=frame.priorBricks?VkDescriptorImageInfo{linearSampler,frame.priorBricks.get<Image>().view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}:cloudVolume;
            localLightDispatch->update(0,std::array{output,cloudVolume,prior},std::span(&localVolume,1));
        }
        const bool shadowEnabled=header.cloudShadowWindow[2]>0.f;
        if(shadowEnabled) {
            if(submittedShadow&&pendingShadow->field==submittedShadow->field) {
                frame.shadowProduct=shadowHistory.retain();
            } else {
                frame.shadowProduct=acquireProduct(frame,stats,GpuProductChannel::Shadow,"cloud.deepShadow.rgba16f.320x576");
            }
            stats.cloudShadowReused=!frame.shadowProduct.needsCompute();
            const auto output=frame.shadowProduct.get<Image>().view;
            if(!stats.cloudShadowReused) {
                if(pendingShadow->progressive)frame.previousShadow=shadowHistory.retain();
                const auto prior=frame.previousShadow?cloudShadow->sampled(frame.previousShadow.get<Image>().view):moon;
                cloudShadow->prepare(buffer,local,output,prior);
            }
            cloudImage=cloudShadow->sampled(output);
        }
        if(header.environment.medium[0]>0.f) {
            if(!mediumDispatch) {
                constexpr VkDescriptorSetLayoutBinding bindings[]{
                    {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                    {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                    {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                    {3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                    {4,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                    {5,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
                auto volume=[&](VkImageUsageFlags extra) {
                    return std::make_unique<Image>(device,memory,VkExtent2D{160,90},
                        VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|extra,
                        VK_IMAGE_ASPECT_COLOR_BIT,1,48);
                };
                mediumGrid=volume(0);

                mediumDispatch=std::make_unique<VulkanComputeDispatch>(device,native_voxel_medium_comp,bindings,1,sizeof(FogReprojection));
            }
            for(auto& h:mediumSource)if(!h)h=std::make_unique<Image>(device,memory,VkExtent2D{160,90},
                VK_FORMAT_R16G16B16A16_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|
                VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_IMAGE_ASPECT_COLOR_BIT,1,48);
            const VkDescriptorImageInfo volumeOut{VK_NULL_HANDLE,mediumGrid->view,VK_IMAGE_LAYOUT_GENERAL};
            const VkDescriptorImageInfo previous{terrainSampler,mediumSource[mediumIndex]->view,VK_IMAGE_LAYOUT_GENERAL};
            const VkDescriptorImageInfo next{VK_NULL_HANDLE,mediumSource[1-mediumIndex]->view,VK_IMAGE_LAYOUT_GENERAL};
            mediumDispatch->update(0,std::array{volumeOut,cloudImage,previous,next,image},std::array{buffer});
        }
        prepareCloudBackdrop(header,buffer,local,frame);
        if(cloudTemporal) {
            cloudTemporal->prepareTransport(buffer,cloudTransportFingerprint(header));
            VkDescriptorBufferInfo queue{};
            if(header.cloudHistorySampling[3]&&!std::getenv("VSGRAYSIM_NATIVE_CLOUD_RASTER")) {
                const auto width=header.cloudHistorySampling[0]?(extent.width+1)/2:extent.width;
                const VkDeviceSize bytes=NativeCloudTemporal::queueHeaderBytes+4ull*width*extent.height;
                if(bytes<=properties.limits.maxStorageBufferRange&&bytes<=memory.cacheBudget()/8) {
                    if(!cloudRayQueue||cloudRayQueue->size<bytes)
                        cloudRayQueue=std::make_unique<Buffer>(device,memory,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
                            VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT,false);
                    queue={cloudRayQueue->buffer,0,bytes};
                    stats.cloudRayQueueBytes=cloudRayQueue->size;
                    if(profileGpuPasses&&!slot().cloudRayCounters)
                        slot().cloudRayCounters=std::make_unique<Buffer>(device,memory,NativeCloudTemporal::queueHeaderBytes,
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT,true);
                }
            }
            cloudTemporal->prepareQueue(buffer,local,queue);
        }
        // A valid 2-D descriptor is required even in the analytic fallback.
        if(header.ocean.spectral[2]!=0u){
            frame.skyProduct=acquireProduct(frame,stats,GpuProductChannel::Sky,"hdrSky.512x192.rgba16f");
            oceanSky->prepare(buffer,local,frame.skyProduct.get<Image>().view,frame.skyProduct.needsCompute());
        }
        const auto environment=header.ocean.spectral[2]?oceanSky->sampled():moon;
        if(header.oceanDisturbance.counts[2]!=0u) {
            ContentKey fieldKey;
            fieldKey.add(std::as_bytes(std::span(&header.oceanDisturbance,1)));
            fieldKey.add(std::as_bytes(std::span(&header.surfaceField,1)));
            fieldKey.add(std::as_bytes(std::span(header.sunDirection)));
            fieldKey.add(std::as_bytes(std::span(header.ocean.wakeNear)));
            fieldKey.add(std::as_bytes(std::span(header.ocean.wakeFar)));
            fieldKey.add(std::as_bytes(std::span(&header.ocean,1)));
            fieldKey.add(std::as_bytes(std::span(&header.nature,1)));
            oceanWakeField->prepare(buffer,{fieldKey.digest,fieldKey.second},waterSurface.timing());
        }
        const VkWriteDescriptorSet writes[]{
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,0,0,1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&buffer,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,1,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&image,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,2,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&cloudImage,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,3,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&stars,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,4,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&moon,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,5,0,1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&localVolume,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,6,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&cloudVolume,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,7,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&optics,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,8,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&environment,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,9,0,1,VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT,&owners,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,13,0,1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,nullptr,&tables[0],nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,14,0,1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,nullptr,&tables[1],nullptr}};
        vkUpdateDescriptorSets(device,uint32_t(std::size(writes)),writes,0,nullptr);
        return set;
    }

    void prepareCloudBackdrop(const GpuHeader& header,const VkDescriptorBufferInfo& globals,
                              const PublishedCloudBindings& local,PreparedFrame& frame) {
        if(!localInView||header.cloudOrigin[3]<=0.f||!localLightDispatch||
           extent.width<256||extent.height<256||std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE"))return;
        // Include the last display pixel when a dimension is not divisible by the stride.
        constexpr uint32_t regionalStride=6;
        const auto nodesFor=[](uint32_t pixels){return (pixels-2)/regionalStride+2;};
        const VkExtent2D nodes{nodesFor(extent.width),nodesFor(extent.height)};
        const VkExtent2D atlas{nodes.width,3*nodes.height};
        if(atlas.height>properties.limits.maxImageDimension2D)return;
        if(!cloudBackdropDispatch) {
            constexpr VkDescriptorSetLayoutBinding backdropBindings[]{
                {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {5,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {6,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {7,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {13,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                {14,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
            cloudBackdropDispatch=std::make_unique<VulkanComputeDispatch>(device,native_voxel_cloud_backdrop_comp,backdropBindings,1);
            const Shader vertex(device,native_voxel_vert),cached(device,native_voxel_cloud_frag_backdrop);
            cloudBackdropPipeline=makePipeline(device,transparentPass,layout,vertex.module,cached.module,DrawMode::Cloud);
        }
        if(!cloudBackdrop||cloudBackdrop->extent.width!=atlas.width||cloudBackdrop->extent.height!=atlas.height)
            cloudBackdrop=std::make_unique<Image>(device,memory,atlas,VK_FORMAT_R16G16B16A16_SFLOAT,
                VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        const VkDescriptorImageInfo output{VK_NULL_HANDLE,cloudBackdrop->view,VK_IMAGE_LAYOUT_GENERAL};
        const VkDescriptorImageInfo depth{nearestSampler,outputs[3]->view,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        const VkDescriptorImageInfo density{localCloudFilter?linearSampler:nearestSampler,frame.densityProduct.get<Image>().view,
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkDescriptorImageInfo optics=frame.brickProduct?
            VkDescriptorImageInfo{linearSampler,frame.brickProduct.get<Image>().view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}:density;
        cloudBackdropDispatch->update(0,std::array{output,depth,density,optics},std::array{globals,local.field,local.columns,local.scattering});
        frame.cloudBackdropSet=allocateSet(transmissionLayout);
        const VkDescriptorImageInfo backdrop{nearestSampler,cloudBackdrop->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet bindings[]{
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,frame.cloudBackdropSet,0,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&backdrop,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,frame.cloudBackdropSet,1,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&depth,nullptr,nullptr}};
        vkUpdateDescriptorSets(device,2,bindings,0,nullptr);
    }

    void ensureHdrScratch() {
        if(!opaqueSnapshot)opaqueSnapshot=std::make_unique<Image>(device,memory,extent,formats[0],
            VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT|
            (screenLighting?(VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT):0),VK_IMAGE_ASPECT_COLOR_BIT);
    }

    void prepareOceanBounds(VkDescriptorSet set,const VkDescriptorImageInfo& depth,bool active) {
        VkDescriptorImageInfo sample=depth;
        if(active) {
            if(!oceanBoundsDispatch) {
                constexpr VkDescriptorSetLayoutBinding bindings[]{
                    {0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                    {1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
                oceanBoundsDispatch=std::make_unique<VulkanComputeDispatch>(device,native_voxel_ocean_bounds_comp,bindings,1);
            }
            auto& bounds=slot().oceanBounds;
            if(!bounds)bounds=std::make_unique<Image>(device,memory,VkExtent2D{(extent.width+31)/32,(extent.height+31)/32},
                VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
            VkDescriptorImageInfo output{VK_NULL_HANDLE,bounds->view,VK_IMAGE_LAYOUT_GENERAL};
            auto clamped=depth;
            clamped.sampler=terrainNearestSampler;
            oceanBoundsDispatch->update(0,std::array{clamped,output},{});
            sample.sampler=terrainNearestSampler;
            sample.imageView=bounds->view;
        }
        const VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,4,0,1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&sample,nullptr,nullptr};
        vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    }

    void prepareOceanCompute(PreparedFrame& frame,const GpuHeader& header,NativeVoxelFrame& stats) {
        auto& kernel=frame.solidSet?solidOceanKernel:oceanKernel;
        if(!kernel) {
            const std::array layouts{frameLayout,materialLayout,transmissionLayout,solidReadLayout};
            std::span<const uint32_t> code=native_voxel_sea_comp;
            if(frame.solidSet) {
                if(solidPipelinesBanked)code=native_voxel_sea_solid_comp_banked;
                else code=native_voxel_sea_solid_comp;
            }
            kernel=std::make_unique<OceanKernel>(device,std::span(layouts).first(frame.solidSet?4:3),code);
        }
        auto& reflection=frame.solidSet?solidReflectionKernel:reflectionKernel;
        if(!reflection||!spectrumKernel) {
            const std::array layouts{frameLayout,materialLayout,transmissionLayout,solidReadLayout};
            if(!spectrumKernel)spectrumKernel=std::make_unique<OceanKernel>(device,std::span(layouts).first(3),native_voxel_ocean_spectrum_comp);
            std::span<const uint32_t> code=native_voxel_sea_reflection_comp;
            if(frame.solidSet) {
                if(solidPipelinesBanked)code=native_voxel_sea_solid_reflection_comp_banked;
                else code=native_voxel_sea_solid_reflection_comp;
            }
            reflection=std::make_unique<OceanKernel>(device,std::span(layouts).first(frame.solidSet?4:3),code);
        }
        frame.waveProduct=acquireProduct(frame,stats,GpuProductChannel::Waves,"spectrum.512x768.rgba16f");
        const auto* waveGrid=&frame.waveProduct.get<Image>();
        if(!oceanPixels)oceanPixels=std::make_unique<Image>(device,memory,extent,VK_FORMAT_R32G32B32A32_SFLOAT,
            VK_IMAGE_USAGE_STORAGE_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        const VkExtent2D lobeSize{(extent.width+1)/2,(extent.height+1)/2};
        if(!sceneLobe)sceneLobe=std::make_unique<Image>(device,memory,lobeSize,VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        const VkDescriptorImageInfo cache[]={
            {VK_NULL_HANDLE,waveGrid->view,VK_IMAGE_LAYOUT_GENERAL},
            {linearSampler,waveGrid->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {VK_NULL_HANDLE,sceneLobe->view,VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet cacheWrites[3]{};
        for(uint32_t i=0;i<3;++i)cacheWrites[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,frame.oceanSet,9+i,0,1,
            i==1?VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,cache+i,nullptr,nullptr};
        vkUpdateDescriptorSets(device,3,cacheWrites,0,nullptr);
        for(auto& spread:oceanSpreads)if(!spread)spread=std::make_unique<Image>(device,memory,lobeSize,VK_FORMAT_R16G16B16A16_SFLOAT,
            VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        const VkDescriptorImageInfo images[]={
            {VK_NULL_HANDLE,oceanPixels->view,VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE,oceanSpreads[waterIndex]->view,VK_IMAGE_LAYOUT_GENERAL},
            {VK_NULL_HANDLE,oceanSpreads[1-waterIndex]->view,VK_IMAGE_LAYOUT_GENERAL}};
        VkWriteDescriptorSet writes[3]{};
        for(uint32_t i=0;i<3;++i)writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,frame.oceanSet,5+i,0,1,
            VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,images+i,nullptr,nullptr};
        vkUpdateDescriptorSets(device,3,writes,0,nullptr);
        // Direct dispatch still needs a legal descriptor for the inactive branch.
        const VkDescriptorBufferInfo list{frame.waterWork?frame.waterWork:slot().drawBuffer->buffer,0,
            frame.waterWork?tileBytes(frame.tileCapacity):sizeof(uint32_t)};
        const VkWriteDescriptorSet bind{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,frame.oceanSet,8,0,1,
            VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&list,nullptr};
        vkUpdateDescriptorSets(device,1,&bind,0,nullptr);
        frame.computeWater=true;
    }

    VkDescriptorSet prepareTransmission(bool ocean=false,bool hasDisturbances=false,bool cloudGuide=false,bool transport=false,bool bounds=false) {
        ensureHdrScratch();
        if(ocean&&!depthSnapshot)depthSnapshot=std::make_unique<Image>(device,memory,extent,depthFormat,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,VK_IMAGE_ASPECT_DEPTH_BIT);
        const auto set=allocateSet(transmissionLayout);
        const VkDescriptorImageInfo color{nearestSampler,opaqueSnapshot->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const auto guides=cloudGuide?cloudTemporal->guideTextures():std::array{color,color};
        const VkDescriptorImageInfo sources[]{
            transport?cloudTemporal->transportTexture():color,
            {nearestSampler,ocean?depthSnapshot->view:outputs[3]->view,
                ocean?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
            ocean&&oceanSky?oceanSky->sampled():guides[0],
            hasDisturbances?oceanWakeField->sampled():guides[1]};
        const VkWriteDescriptorSet writes[]{
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,0,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,sources,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,1,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,sources+1,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,2,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,sources+2,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,3,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,sources+3,nullptr,nullptr}};
        vkUpdateDescriptorSets(device,uint32_t(std::size(writes)),writes,0,nullptr);
        if(ocean)prepareOceanBounds(set,sources[1],bounds);
        return set;
    }

    VkDescriptorSet prepareSceneDepth(const PreparedFrame& frame,bool shallow=false,bool mist=false) {
        const auto set=allocateSet(transmissionLayout);
        const VkDescriptorImageInfo depth{nearestSampler,outputs[3]->view,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        const auto field=shallow?oceanWakeField->breakers():depth;
        const auto volume=shallow?oceanWakeField->rollerVolume():depth;
        const VkDescriptorImageInfo air=mist?VkDescriptorImageInfo{terrainSampler,mediumGrid->view,VK_IMAGE_LAYOUT_GENERAL}:
            VkDescriptorImageInfo{nearestSampler,frame.densityProduct.get<Image>().view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet writes[]{
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,1,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&depth,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,2,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&volume,nullptr,nullptr},
            {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,3,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&field,nullptr,nullptr}};
        const VkWriteDescriptorSet sky{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,0,0,1,
            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&air,nullptr,nullptr};
        vkUpdateDescriptorSets(device,3,writes,0,nullptr);
        vkUpdateDescriptorSets(device,1,&sky,0,nullptr);
        return set;
    }

    void prepareOverlays(std::span<const NativeVoxelOverlayLine> lines,PreparedFrame& frame) {
        ensureBuffer(slot().overlayVertices,lines.size()*sizeof(OverlayInstance),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
        auto* vertices=static_cast<OverlayInstance*>(slot().overlayVertices->mapped);
        for(const auto& line:lines) {
            *vertices++={{line.from[0],line.from[1],line.from[2],line.widthPixels},
                {line.to[0],line.to[1],line.to[2],line.space==NativeVoxelOverlaySpace::Pixels?1.f:0.f},line.color};
        }
        slot().overlayVertices->flush();
        frame.overlayDepthSet=prepareSceneDepth(frame);
        frame.overlayCount=uint32_t(lines.size());
    }

    void appendUpload(PreparedFrame& frame,std::span<const std::byte> bytes,VkBuffer destination,
                      VkDeviceSize destinationOffset,const Image* image=nullptr,bool independent=false,VkDeviceSize packedBytes=0) const {
        const auto alignment=image?std::max<VkDeviceSize>(4,properties.limits.optimalBufferCopyOffsetAlignment):4;
        const auto sourceOffset=alignTo(frame.stagingBytes,alignment);
        frame.stagingBytes=sourceOffset+(packedBytes?packedBytes:bytes.size());
        frame.uploads.push_back({bytes,sourceOffset,destination,destinationOffset,image,
            bool(contextOwner->transfer)&&(independent||image),packedBytes});
    }

    void prepareSolidProbes(const NativeVoxelScene& scene,const GpuHeader& header,PreparedFrame& frame,
                           NativeVoxelFrame& stats,const std::array<VkDescriptorBufferInfo,5>& query) {
        const bool continuous=solidProbesInitialized&&solidProbeAnchor==scene.anchor&&
            solidProbeRevision<=scene.revision&&solidProbeTick<=scene.tick;
        const bool lunar=header.sunDirection[3]>0.f;
        const auto& direction=lunar?header.moonDirection:header.sunDirection;
        frame.solidProbeLight=direction;
        // Compare each slot with the light used to integrate it. A single
        // global invalidation every tick would starve the outer probes.
        const auto delta=[](const auto& a,const auto& b) {
            return std::hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]);
        };
        frame.probeHistory=previousProbeHistory;

        std::vector<Bounds> dirty;
        const auto addDirty=[&](Bounds volume) {
            for(size_t axis=0;axis<3;++axis) {
                const float shadow=-direction[axis]*solidProbeSunReach;
                volume.low[axis]+=std::min(0.f,shadow)-solidProbeRange;
                volume.high[axis]+=std::max(0.f,shadow)+solidProbeRange;
            }
            dirty.push_back(volume);
        };
        if(continuous) {
            // Both maps use HistoryKey order. Merge once rather than doing
            // two tree searches per caster on every camera-only update.
            auto old=previousSolidProbeCasters.cbegin();
            auto now=frame.solidProbeCasters.cbegin();
            const auto oldEnd=previousSolidProbeCasters.cend(),nowEnd=frame.solidProbeCasters.cend();
            while(old!=oldEnd||now!=nowEnd) {
                if(now==nowEnd||(old!=oldEnd&&old->first<now->first)) {
                    addDirty(old->second.bounds);
                    ++old;
                } else if(old==oldEnd||now->first<old->first) {
                    addDirty(now->second.bounds);
                    ++now;
                } else {
                    if(old->second!=now->second) {
                        addDirty(old->second.bounds);
                        addDirty(now->second.bounds);
                    }
                    ++old;
                    ++now;
                }
            }
            for(size_t i=0;i<frame.solidProbePointLights.size();++i) {
                if(previousSolidProbePointLights[i]==frame.solidProbePointLights[i])continue;
                for(const auto* light:{&previousSolidProbePointLights[i],&frame.solidProbePointLights[i]}) {
                    if((*light)[1][3]<=0.f)continue;
                    Bounds volume;
                    for(size_t axis=0;axis<3;++axis) {
                        const float reach=(*light)[1][3]+solidProbeRange;
                        volume.low[axis]=(*light)[0][axis]-reach;
                        volume.high[axis]=(*light)[0][axis]+reach;
                    }
                    dirty.push_back(volume);
                }
            }
        }

        std::array<int32_t,3> first;
        for(size_t axis=0;axis<first.size();++axis)
            first[axis]=int32_t(std::floor(std::clamp(header.eye[axis]/solidProbeSpacing,-1.e8f,1.e8f)))-solidProbeDimensions[axis]/2;
        struct Job {uint64_t last;float distance;uint32_t slot;bool clear;};
        std::vector<Job> candidates;
        for(int z=0;z<solidProbeDimensions[2];++z)for(int y=0;y<solidProbeDimensions[1];++y)
            for(int x=0;x<solidProbeDimensions[0];++x) {
                SolidProbeJob key{first[0]+x,first[1]+y,first[2]+z,0};
                uint32_t slot=solidProbeSlot(key);
                const auto& previous=previousSolidProbeKeys[slot];
                const bool same=continuous&&std::equal(key.begin(),key.begin()+3,previous.begin());
                const NativeVec3 point{(float(key[0])+.5f)*solidProbeSpacing,(float(key[1])+.5f)*solidProbeSpacing,
                    (float(key[2])+.5f)*solidProbeSpacing};
                const bool changedVolume=std::any_of(dirty.begin(),dirty.end(),[&](const Bounds& volume) {
                    for(size_t axis=0;axis<point.size();++axis)
                        if(point[axis]<volume.low[axis]||point[axis]>volume.high[axis])return false;
                    return true;
                });
                const auto& history=previousProbeHistory[slot];
                const bool reusable=same&&previous[3]&&!changedVolume;
                const float turn=delta(history.light,direction);
                // Only the directional visibility changes the transport. Flux is applied per receiver.
                if(reusable&&turn<=.01f) {
                    frame.solidProbeKeys[slot]=previous;
                    continue;
                }
                // Small lighting changes may use the preceding result until
                // refreshed. Never carry a probe across edits or a day/night cut.
                const bool retain=reusable&&turn<.20f;
                frame.solidProbeKeys[slot]=retain?previous:key;
                candidates.push_back({retain?history.serial:0,
                    std::hypot(point[0]-header.eye[0],point[1]-header.eye[1],point[2]-header.eye[2]),
                    slot,!retain&&(!same||previous[3]!=0)});
            }
        // Only the refresh prefix needs an order. Invalidation of the
        // remaining disjoint slots is unconditional and order independent.
        const size_t count=std::min(candidates.size(),solidProbeRefreshBudget);
        std::partial_sort(candidates.begin(),candidates.begin()+count,candidates.end(),[](const Job& a,const Job& b) {
            return std::tie(a.last,a.distance,a.slot)<std::tie(b.last,b.distance,b.slot);
        });
        stats.solidProbeRefreshed=uint32_t(count);
        stats.solidProbePending=uint32_t(candidates.size()-count);
        stats.refreshedLightingProbes+=stats.solidProbeRefreshed;
        stats.pendingLightingProbes+=stats.solidProbePending;
        for(size_t i=0;i<candidates.size();++i) {
            auto& key=frame.solidProbeKeys[candidates[i].slot];
            if(i<count) {
                key[3]=1;
                frame.probeHistory[candidates[i].slot]={frame.solidProbeLight,stats.serial};
            }
            if(i<count||candidates[i].clear)frame.solidProbeJobs.push_back(key);
        }
        // The fine window follows the eye. Refresh all changed fine
        // slots together so a lamp change cannot reveal a half-lit cabin.
        // An idle bank needs clearing only once, including on initial use.
        if(frame.interiorProbes) {
            for(int axis=0;axis<3;++axis)
                first[axis]=int32_t(std::floor(std::clamp(header.eye[axis]/interiorProbeSpacing,-1.e8f,1.e8f)))-solidProbeDimensions[axis]/2;
        }
        if(frame.interiorProbes||!continuous||previousSolidProbeKeys[solidProbeLevelSize][3]!=0) {
            for(int z=0;z<solidProbeDimensions[2];++z)for(int y=0;y<solidProbeDimensions[1];++y)
                for(int x=0;x<solidProbeDimensions[0];++x) {
                    SolidProbeJob key{first[0]+x,first[1]+y,first[2]+z,2};
                    const auto slot=solidProbeSlot(key);
                    if(!frame.interiorProbes) {
                        if(!continuous||previousSolidProbeKeys[slot][3]) {
                            key[3]=-2;
                            frame.solidProbeJobs.push_back(key);
                        }
                        continue;
                    }
                    frame.solidProbeKeys[slot]=key;
                    if(continuous&&key==previousSolidProbeKeys[slot]&&
                       delta(previousProbeHistory[slot].light,direction)<=.0025f&&
                       std::none_of(dirty.begin(),dirty.end(),[&](const Bounds& b) {
                           for(int axis=0;axis<3;++axis) {
                               const float p=(float(key[axis])+.5f)*interiorProbeSpacing;
                               if(p<b.low[axis]||p>b.high[axis])return false;
                           }
                           return true;
                       }))continue;
                    frame.probeHistory[slot]={frame.solidProbeLight,stats.serial};
                    frame.solidProbeJobs.push_back(key);
                    ++stats.solidProbeRefreshed;
                    ++stats.refreshedLightingProbes;
                }
        }
        if(frame.solidProbeJobs.empty())return;
        // World-space 4x4x4 blocks (16 m exterior, 2 m interior). The bank is toroidal, so a
        // physical slot alone never identifies a reusable lighting result.
        if(frame.probeInputs&&stats.solidProbeRefreshed&&!memory.pressure&&contextOwner->computed.stats().budget) {
            static const compute::Registry recipes({
                {"lighting.solidInputs",2,compute::Scope::World,{}},
                {"lighting.probeBlock",5,compute::Scope::World,{"lighting.solidInputs"}}
            });
            auto content=*frame.probeInputs;
            content.add(std::as_bytes(std::span(scene.anchor)));
            content.add(std::as_bytes(std::span(frame.solidProbePointLights)));
            content.add(std::as_bytes(std::span(frame.solidProbeLight)));
            std::map<std::array<int32_t,4>,std::vector<SolidProbeJob>> blocks;
            std::vector<SolidProbeJob> dispatch;
            for(const auto& job:frame.solidProbeJobs){
                if(job[3]<=0)dispatch.push_back(job);
                else blocks[{job[0]>>2,job[1]>>2,job[2]>>2,job[3]}].push_back(job);
            }
            constexpr auto stride=solidProbeDataBytes/solidProbeCount;
            static_assert(stride==352);
            for(auto& [tile,active]:blocks){
                std::sort(active.begin(),active.end());
                ContentKey cells;
                cells.add(std::as_bytes(std::span(active)));
                auto plan=recipes.plan({"lighting.probeBlock"},[&](const auto& id){
                    const auto& data=id=="lighting.solidInputs"?content:cells;
                    return compute::Stamp{{data.digest,data.second},content.digest};
                });
                auto& block=frame.probeBlocks.emplace_back();
                auto key=std::move(plan.jobs.back().key);
                GpuSharedPage::Ptr page;
                if(dynamicSharing()&&!contextOwner->computed.contains(key))
                    page=memory.hub->assetPage(frame.computeFrame,"probe-v3/"+key.value,
                        {GpuSharedPage::Kind::ProbeBlock,0,0,1,VK_FORMAT_UNDEFINED,64*stride});
                block.product=contextOwner->computed.acquire<Buffer>(std::move(key),
                    "lighting.4x4x4.std430.352",[&]{
                        if(page)return std::make_unique<Buffer>(device,64*stride,page);
                        return std::make_unique<Buffer>(device,memory,64*stride,
                            VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT,false);
                    },memory.quality.probeVersions,!page,GpuQualityPlan::Layer::Lighting,memory.quality.priority);
                if(page&&page->published()&&block.product.needsCompute()){
                    if(page->replica())block.product.prepared();else block.product.submitted();
                    ++stats.adoptedProbeBlocks;
                }
                frame.computeFrame.batch.use(block.product.get<Buffer>().physical);
                const bool write=block.product.needsCompute();
                for(const auto& job:active){
                    const auto slot=solidProbeSlot(job)*stride;
                    const auto packed=block.copies.size()*stride;
                    block.copies.push_back(write?VkBufferCopy{slot,packed,stride}:VkBufferCopy{packed,slot,stride});
                    if(write)dispatch.push_back(job);
                    else ++stats.sharedSolidProbes;
                }
            }
            stats.sharedLightingProbes+=stats.sharedSolidProbes;
            stats.refreshedLightingProbes-=stats.sharedSolidProbes;
            stats.solidProbeRefreshed-=stats.sharedSolidProbes;
            frame.solidProbeJobs=std::move(dispatch);
            if(frame.solidProbeJobs.empty())return;
        }
        const VkDeviceSize bytes=frame.solidProbeJobs.size()*sizeof(SolidProbeJob);
        ensureBuffer(slot().solidProbeJobs,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        std::memcpy(slot().solidProbeJobs->mapped,frame.solidProbeJobs.data(),bytes);
        slot().solidProbeJobs->flush();
        const std::array buffers{query[0],query[1],query[2],VkDescriptorBufferInfo{slot().solidProbeJobs->buffer,0,bytes},
            VkDescriptorBufferInfo{solidProbeData->buffer,
                0,solidProbeDataBytes},query[4]};
        solidProbeCompute->update(0,{},std::span(buffers).first(buffers.size()-size_t(!solidPipelinesBanked)));
    }

    static std::span<const NativeSolidCell> solidChunk(const NativeSolidPage& page,size_t index) {
        if(index==0)return page.cells;
        const size_t begin=(index-1)*NativeSolidPage::cellCount;
        return std::span(page.displayCells).subspan(begin,
            std::min<size_t>(NativeSolidPage::cellCount,page.displayCells.size()-begin));
    }

    struct PageIdentity {
        std::weak_ptr<const NativeSolidPage> source;
        std::vector<ContentKey> keys;
        uint32_t bounds=0;
    };
    const std::vector<ContentKey>& solidPageKeys(const std::shared_ptr<const NativeSolidPage>& page) {
        return solidReferences.at(page.get()).keys;
    }

    SolidDemandPlan planSolidDemand(const NativeVoxelScene& scene,const NativeVoxelView& view,NativeVoxelFrame& stats) {
        SolidDemandPlan plan;
        if(!view.traceSolidVoxels||scene.solids.empty()) {
            compactSolidCache.clear();
            allFitDirectories.clear();
            modelDirectories.clear();modelChunks.clear();
            solidReferences.clear();
            return plan;
        }
        constexpr auto pageBytes=sizeof(NativeSolidPage::Cells);
        const VkDeviceSize storageBytes=solidBankBytes?2*solidBankBytes:properties.limits.maxStorageBufferRange;
        plan.hardSlots=storageBytes/pageBytes;
        const auto configured=view.solidPageBudgetBytes?view.solidPageBudgetBytes:memory.cacheBudget()/2;
        // Explicit detail views may borrow from the unused part of the
        // working budget, never from mandatory GPU headroom. The default
        // split, pressure response and hard descriptor limits still apply.
        const auto limit=memory.pressure?memory.cacheBudget()/2:memory.cacheBudget()*3/4;
        plan.softSlots=std::min<size_t>(plan.hardSlots,std::min(configured,limit)/pageBytes);
        stats.solidPageBudgetBytes=plan.softSlots*pageBytes;
        struct Candidate {
            std::string_view object;
            std::set<ContentKey> pages;
            std::vector<const NativeSolidInstance*> instances;
            bool mandatory=false,visible=false,terrain=false;
            float coverage=0,cellPixels=0;
        };
        std::map<std::string_view,uint32_t> fallback;
        for(const auto& surface:scene.draws)fallback[surface.object]|=surface.transparent?2u:1u;
        const auto* section=view.section?nativeSectionTarget(scene,*view.section):nullptr;
        std::map<std::string_view,Candidate> candidates;
        for(const auto& solid:scene.solids) {
            auto& candidate=candidates[solid.object];
            candidate.object=solid.object;
            candidate.instances.push_back(&solid);
            candidate.terrain=candidate.terrain||solid.terrain;
            const auto surface=fallback.find(solid.object);
            candidate.mandatory=candidate.mandatory||(&solid==section)||surface==fallback.end()||
                !(surface->second&(solid.glass?2u:1u));
            // Only trim coverage work. Off-screen mandatory instances still
            // participate in secondary rays, section queries and probe updates.
            if(!(spatial.mask(scene.draws.size()+size_t(&solid-scene.solids.data()))&1u))continue;
            NativeVec3 end=solid.origin,centre=solid.origin;
            for(size_t axis=0;axis<3;++axis) {
                end[axis]+=solid.cellSize*solid.dimensions[axis];
                centre[axis]+=.5f*solid.cellSize*solid.dimensions[axis];
            }
            const auto clip=multiplyNativeMatrices(view.viewProjection,solid.pose);
            if(visibleBounds({solid.origin,end},clip)) {
                const float radius=std::hypot(end[0]-centre[0],end[1]-centre[1],end[2]-centre[2]);
                const float scale=nativeClusterPixelsPerMetre(clip,{centre[0],centre[1],centre[2],radius},extent);
                candidate.visible=true;
                candidate.coverage=std::max(candidate.coverage,radius*scale);
                candidate.cellPixels=std::max(candidate.cellPixels,solid.cellSize*scale);
            }
        }
        // The fallback has the same object identity and compatible opacity.
        // Keep section and solid-only objects in the query even off screen.
        if(view.minimumSolidCellPixels>0&&!view.section) {
            std::set<std::string_view> previous;
            if(historyAnchor==scene.anchor&&scene.tick>=historyTick&&scene.revision>=historyRevision)
                for(const auto& [key,clip]:previousSolidClips)previous.insert(key.first);
            std::erase_if(candidates,[&](const auto& entry) {
                const auto& candidate=entry.second;
                const float threshold=view.minimumSolidCellPixels*(previous.contains(candidate.object)?.82f:1.f);
                return !candidate.mandatory&&!candidate.terrain&&(!candidate.visible||candidate.cellPixels<threshold);
            });
        }
        size_t directoryIndex=0;
        bool reuse=allFitSlots<=plan.softSlots&&!allFitDirectories.empty()&&
            (!packedBudget||*packedBudget==plan.softSlots);
        for(const auto& [object,candidate]:candidates) {
            if(!reuse)break;
            for(const auto* instance:candidate.instances) {
                if(directoryIndex==allFitDirectories.size()||!allFitDirectories[directoryIndex].matches(*instance)) {
                    reuse=false;
                    break;
                }
                ++directoryIndex;
            }
        }
        // A cache miss may introduce new pages at old addresses. Reclaim dead
        // keys before hashing them. Amortize garbage collection on steady frames.
        if(!reuse||directoryIndex!=allFitDirectories.size()||stats.serial%64==0)
            std::erase_if(solidReferences,[](const auto& item){return item.second.source.expired();});
        if(reuse&&directoryIndex==allFitDirectories.size()) {
            directoryIndex=0;
            for(const auto& [object,candidate]:candidates) {
                plan.objects.insert(object);
                for(const auto* instance:candidate.instances) {
                    const auto& prior=allFitDirectories[directoryIndex++];
                    plan.shapes.emplace(instance,prior.shape);
                    if(prior.compact)plan.compact.emplace(instance,prior.compact);
                }
            }
            plan.workingSlots=allFitSlots;
            stats.solidWorkingSetBytes=plan.workingSlots*pageBytes;
            return plan;
        }
        allFitDirectories.clear();
        packedBudget.reset();
        size_t modelIndex=0;
        bool modelsMatch=!modelDirectories.empty();
        for(const auto& [object,candidate]:candidates)for(const auto* instance:candidate.instances) {
            if(instance->terrain)continue;
            modelsMatch=modelsMatch&&modelIndex<modelDirectories.size()&&modelDirectories[modelIndex].matches(*instance);
            ++modelIndex;
        }
        modelsMatch=modelsMatch&&modelIndex==modelDirectories.size();
        if(!modelsMatch) {modelDirectories.clear();modelChunks.clear();}
        std::vector<std::pair<const NativeSolidPage*,PageIdentity*>> cold;
        for(const auto& [object,candidate]:candidates)for(const auto* instance:candidate.instances)
            if(instance->terrain||!modelsMatch)for(const auto& page:instance->pages)if(page) {
                auto [entry,inserted]=solidReferences.try_emplace(page.get());
                if(inserted) {
                    entry->second.source=page;
                    cold.emplace_back(page.get(),&entry->second);
                }
            }
        try {
            VoxelTaskScheduler::shared().parallelFor(VoxelTaskScheduler::Kind::Voxel,cold.size(),[&](size_t lo,size_t hi){
                for(auto i=lo;i<hi;++i) {
                    const auto [page,identity]=cold[i];
                    identity->bounds=detail::brickBoundsWord(*page);
                    auto* keys=&identity->keys;
                    keys->resize(1+(page->displayCells.size()+NativeSolidPage::cellCount-1)/NativeSolidPage::cellCount);
                    for(size_t j=0;j<keys->size();++j)(*keys)[j].add(std::as_bytes(solidChunk(*page,j)));
                }
            });
        } catch(...) {
            for(const auto& [page,keys]:cold)solidReferences.erase(page);
            throw;
        }
        // The common case fits without packing. Deduplicate content once
        // across the view and defer per-object sets until budget pressure.
        std::unordered_set<ContentKey,SolidKeyHash> denseWorkingSet;
        denseWorkingSet.reserve(std::min(plan.softSlots,solidReferences.size()));
        modelIndex=0;
        // Hash models first so terrain aliases count only once, independent
        // of source ordering. A changed directory invalidates its entire set.
        for(bool terrain:{false,true})for(auto& [object,candidate]:candidates)for(const auto* instance:candidate.instances) {
            const auto& solid=*instance;
            if(solid.terrain!=terrain)continue;
            if(!terrain&&modelsMatch) {
                plan.shapes.emplace(instance,modelDirectories[modelIndex++].shape);
                continue;
            }
            auto& shape=plan.shapes[&solid];
            const std::array originCell{solid.origin[0],solid.origin[1],solid.origin[2],solid.cellSize};
            shape.add(std::as_bytes(std::span(originCell)));
            shape.add(std::as_bytes(std::span(solid.dimensions)));
            for(const auto& page:solid.pages) {
                if(!page) {
                    const uint32_t empty=UINT32_MAX;
                    shape.add(std::as_bytes(std::span(&empty,1)));
                    continue;
                }
                const auto& keys=solidPageKeys(page);
                if(!terrain) {
                    if(modelChunks.size()<=plan.softSlots)modelChunks.insert(keys.begin(),keys.end());
                } else if(modelChunks.size()+denseWorkingSet.size()<=plan.softSlots) {
                    for(const auto& key:keys)if(!modelChunks.contains(key))denseWorkingSet.insert(key);
                }
                const auto count=uint32_t(keys.size());
                shape.add(std::as_bytes(std::span(&count,1)));
                shape.add(std::as_bytes(std::span(keys)));
            }
            if(!terrain)modelDirectories.emplace_back(solid,shape);
        }
        const auto totalDense=modelChunks.size()+denseWorkingSet.size();
        if(totalDense>plan.softSlots) {modelDirectories.clear();modelChunks.clear();}

        // Pack sparse surface bricks only when the dense demand exceeds the
        // view budget. Dense bricks and existing archives keep their layout.
        if(totalDense<=plan.softSlots) {
            compactSolidCache.clear();
            for(const auto& [object,candidate]:candidates) {
                plan.objects.insert(object);
                for(const auto* instance:candidate.instances)
                    allFitDirectories.emplace_back(*instance,plan.shapes.at(instance));
            }
            allFitSlots=plan.workingSlots=totalDense;
            stats.solidWorkingSetBytes=plan.workingSlots*pageBytes;
            return plan;
        }
        decltype(compactSolidCache) nextCache;
        for(auto& [object,candidate]:candidates) {
            for(const auto* solid:candidate.instances)for(const auto& page:solid->pages)if(page) {
                const auto& keys=solidPageKeys(page);
                candidate.pages.insert(keys.begin(),keys.end());
            }
            std::set<ContentKey> adjusted;
            decltype(plan.compact) trial;
            for(const auto* solid:candidate.instances) {
                const auto& shape=plan.shapes.at(solid);
                auto [entry,added]=nextCache.try_emplace(shape);
                if(added) {
                    if(const auto previous=compactSolidCache.find(shape);previous!=compactSolidCache.end())
                        entry->second=previous->second;
                    else {
                        auto data=std::make_shared<SolidCompactResource>();
                        data->pages=detail::compactNativeSolidPages(*solid);
                        data->keys.resize(data->pages.chunks.size());
                        for(size_t i=0;i<data->keys.size();++i)
                            data->keys[i].add(std::as_bytes(std::span(data->pages.chunks[i])));
                        entry->second=std::move(data);
                    }
                }
                const auto& resource=entry->second;
                if(!resource->pages.bricks.empty())trial.emplace(solid,resource);
                adjusted.insert(resource->keys.begin(),resource->keys.end());
                for(size_t i=0;i<solid->pages.size();++i) {
                    if(!solid->pages[i]||resource->pages.bricks.contains(i))continue;
                    const auto& keys=solidPageKeys(solid->pages[i]);
                    adjusted.insert(keys.begin(),keys.end());
                }
            }
            if(adjusted.size()<candidate.pages.size()) {
                candidate.pages=std::move(adjusted);
                plan.compact.merge(trial);
            }
        }
        compactSolidCache=std::move(nextCache);
        std::vector<const Candidate*> order;
        for(const auto& [object,candidate]:candidates)order.push_back(&candidate);
        std::stable_sort(order.begin(),order.end(),[](const Candidate* left,const Candidate* right) {
            if(left->mandatory!=right->mandatory)return left->mandatory;
            if(left->visible!=right->visible)return left->visible;
            return left->coverage>right->coverage;
        });
        std::set<ContentKey> selected;
        for(const auto* candidate:order) {
            const auto added=std::count_if(candidate->pages.begin(),candidate->pages.end(),
                [&](const auto& page){return !selected.contains(page);});
            const auto next=selected.size()+size_t(added);
            if(candidate->mandatory&&next>plan.hardSlots)
                throw std::runtime_error("selected native solid exceeds Vulkan storage range: "+std::string(candidate->object));
            if(!candidate->mandatory&&next>std::max(plan.softSlots,selected.size())) {
                stats.solidFallbackObjects.emplace_back(candidate->object);
                continue;
            }
            plan.objects.insert(candidate->object);
            selected.insert(candidate->pages.begin(),candidate->pages.end());
        }
        plan.workingSlots=selected.size();
        // Re-evaluate packing when the page budget changes to allow promotion
        // back to the dense format. Contested sets still use per-camera priority.
        if(!referenceSolidDirectory&&plan.objects.size()==candidates.size()&&plan.workingSlots<=plan.softSlots) {
            packedBudget=plan.softSlots;
            allFitSlots=plan.workingSlots;
            for(const auto& [object,candidate]:candidates)for(const auto* instance:candidate.instances) {
                const auto packed=plan.compact.find(instance);
                allFitDirectories.emplace_back(*instance,plan.shapes.at(instance),
                    packed==plan.compact.end()?nullptr:packed->second);
            }
        }
        stats.solidWorkingSetBytes=plan.workingSlots*pageBytes;
        return plan;
    }

    bool dynamicSharing()const{
        static const bool enabled=!std::getenv("VSGRAYSIM_NO_DYNAMIC_PAGES");
        return enabled&&memory.hub&&!productsLink&&!memory.pressure&&memory.hub->sharedPages();
    }

    Buffer& solidPool(const PreparedFrame& frame) const {
        return *(frame.replacementSolidPool?frame.replacementSolidPool:solidCells);
    }

    // First publication has canonical, dense DEM indices. Never change the
    // base's map after an edit. Reverting a key re-exposes the original slot.
    bool reservePrivateBricks(const SolidDemandPlan& demand,const SolidPageInputs& pages,size_t aliases,
                              PreparedFrame& frame,NativeVoxelFrame& stats) {
        using Table=detail::TerrainResidency;
        constexpr size_t bytes=sizeof(NativeSolidPage::Cells);
        if(!solidCells||!solidCells->physical||!solidBankBytes||solidCells->size>solidBankBytes||
           referenceSolidDirectory||memory.pressure||properties.limits.maxComputeSharedMemorySize<32768||
           std::getenv("VSGRAYSIM_NO_BRICK_OVERLAY")||std::getenv("VSGRAYSIM_CPU_TERRAIN_SLOTS")||
           std::getenv("VSGRAYSIM_REFERENCE_TERRAIN_UPLOAD"))return false;
        auto table=std::make_shared<Table>();
        table->overlay=true;
        table->base=uint32_t(solidCells->size/bytes);
        std::vector<Table::Item> delta;
        for(const auto& item:pages){
            if(solidSlots.contains(item.key)||(immutableTerrain&&immutableTerrain->ids.contains(item.key)))continue;
            if(!table->ids.try_emplace(item.key,uint32_t(delta.size())).second)continue;
            if(delta.size()>=std::min(memory.quality.overlaySlots,Table::maxPages))return false;
            delta.push_back({item.key,item.imagePage,1u+256u*item.ordinal,item.raster,item.ordinal,item.page});
            table->models+=!item.raster;
        }
        const auto capacity=std::max<size_t>(privateBricks?privateBricks->size/bytes:0,
            delta.empty()?0:std::bit_ceil(delta.size()));
        if(capacity>memory.quality.overlaySlots||capacity*bytes>solidBankBytes||table->base+capacity>demand.softSlots||
           Table::packetBound(delta,aliases)>properties.limits.maxStorageBufferRange||
           (table->models&&std::getenv("VSGRAYSIM_CPU_MODEL_SLOTS")))return false;
        frame.layered=true;
        frame.privateBricks=privateBricks;
        if(capacity&&(!privateBricks||privateBricks->size<capacity*bytes))
            frame.privateBricks=std::make_shared<Buffer>(device,memory,capacity*bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,false);
        if(!delta.empty()){
            table->capacity=uint32_t(capacity);
            frame.residency=std::move(table);
            frame.requests=std::move(delta);
        }
        stats.solidPagesReused=uint32_t(demand.workingSlots-frame.requests.size());
        stats.solidPagesResident=uint32_t(solidSlots.size()+(immutableTerrain?immutableTerrain->ids.size():0));
        stats.solidPoolBytes=solidCells->size+capacity*bytes;
        stats.solidPoolPeakBytes=stats.solidPoolBytes+
            (privateBricks&&privateBricks!=frame.privateBricks?privateBricks->size:0);
        return true;
    }

    void reserveSolidSlots(const SolidDemandPlan& demand,
                           const SolidPageInputs& pages,size_t aliases,
                           PreparedFrame& frame,NativeVoxelFrame& stats) {
        constexpr auto pageBytes=sizeof(NativeSolidPage::Cells);
        if(reservePrivateBricks(demand,pages,aliases,frame,stats))return;
        const auto required=std::max<size_t>(1,demand.workingSlots);
        const auto oldCapacity=solidCells?size_t(solidCells->size/pageBytes):0;
        const auto maxCapacity=std::min(demand.hardSlots,std::max(required,demand.softSlots));
        if(required<=oldCapacity/4)frame.solidLowWaterStart=solidLowWaterStart?solidLowWaterStart:stats.serial;
        const bool idle=frame.solidLowWaterStart&&stats.serial-frame.solidLowWaterStart>=24;
        const auto oneBank=solidBankBytes?size_t(solidBankBytes/pageBytes):demand.hardSlots;
        const auto capacity=GpuPageTable::capacity(required,oldCapacity,maxCapacity,oneBank,idle);
        // A published bank is immutable, even after its exporting viewport
        // closes. A projection-only change can continue using its addresses.
        const bool external=solidCells&&solidCells->physical;
        const bool detach=external&&(privateBricks||capacity!=oldCapacity||
            std::any_of(pages.begin(),pages.end(),[&](const auto& p){
                return p.raster||!solidSlots.contains(p.key);
            }));
        const bool resize=capacity!=oldCapacity||detach;
        if(detach)++stats.solidBankDetaches;
        // Replacing a pool never overlaps its predecessor. An in-place edit
        // may race previous readers, so keep that case on the ordered queue.
        frame.transferSolidPages=contextOwner->transfer&&(resize||!queued);
        const auto reserve=[&](const ContentKey& key,uint32_t index,uint64_t used) {
            frame.solidSlots.map(key,index,used);
        };
        frame.solidSlots.prepare(capacity,std::max(required,resize?size_t{0}:solidSlots.size()));
        std::vector<bool> busy(capacity);
        // Reserve a disjoint tail for the device allocator. Retained model
        // slots never move on an in-place update, even during a camera cut.
        using Residency=detail::TerrainResidency;
        if(capacity*pageBytes<=properties.limits.maxStorageBufferRange&&
           properties.limits.maxComputeSharedMemorySize>=32768&&!referenceSolidDirectory&&
           !std::getenv("VSGRAYSIM_REFERENCE_TERRAIN_UPLOAD")&&!std::getenv("VSGRAYSIM_CPU_TERRAIN_SLOTS")) {
            auto table=std::make_shared<Residency>();
            for(const auto& page:pages)if(page.raster&&table->ids.try_emplace(page.key,uint32_t(table->ids.size())).second)
                frame.requests.push_back({page.key,page.imagePage,1u+256u*page.ordinal,page.raster,page.ordinal});
            // Prioritize raster pages, then feed authored model chunks to
            // the same allocator. A key present in both is requested once.
            // Keep tiny slabs on the existing packed transfer path.
            if(required*pageBytes>=GpuComputeHub::minimumAssetBytes&&
               table->ids.size()<Residency::maxPages&&!std::getenv("VSGRAYSIM_CPU_MODEL_SLOTS")){
                for(const auto& page:pages){
                    if(page.raster||page.heightGrid||
                       !table->ids.try_emplace(page.key,uint32_t(table->ids.size())).second)continue;
                    frame.requests.push_back({page.key,0,0,nullptr,0,page.page});
                    ++table->models;
                    if(table->ids.size()==Residency::maxPages)break;
                }
            }
            const auto n=table->ids.size();
            if(n&&n<=Residency::maxPages&&Residency::packetBound(frame.requests,aliases)<=properties.limits.maxStorageBufferRange) {
                size_t first=demand.workingSlots-n;
                if(!resize)for(const auto& page:pages) {
                    if(table->ids.contains(page.key))continue;
                    if(auto old=solidSlots.find(page.key);old!=solidSlots.end())
                        first=std::max(first,size_t(old->second.index)+1);
                }
                if(first+n<=capacity) {
                    table->capacity=uint32_t(std::min<size_t>(capacity-first,Residency::maxPages));
                    table->base=uint32_t(capacity)-table->capacity;
                    std::fill(busy.begin()+table->base,busy.end(),true);
                    frame.residency=std::move(table);
                }
            }
            if(!n&&!resize&&publishedSolidDirectory&&publishedSolidDirectory->lastTerrain()) {
                const auto& old=publishedSolidDirectory->lastTerrain();
                // Respect the model's slot budget. Never preserve a partition
                // across relocation, resizing or a collision with a live slab.
                if(required<=old->base&&old->base+old->capacity==capacity&&
                   std::none_of(solidSlots.begin(),solidSlots.end(),[&](const auto& pair){
                       return pair.second.index>=old->base;
                   })) {
                    frame.dormant=old;
                    std::fill(busy.begin()+old->base,busy.end(),true);
                }
            }
            if(!frame.residency)frame.requests.clear();
        }
        // Cold banks use first-occurrence order for host slots and GPU
        // logical ordinal order for the independently managed tail.
        // No pointers, frame numbers or camera pose participate in identity.
        if(!solidCells&&dynamicSharing()&&capacity*pageBytes>=GpuComputeHub::minimumAssetBytes){
            ContentKey digest;
            const std::array root{uint64_t(capacity),uint64_t(pageBytes),
                uint64_t(frame.residency?frame.residency->base:capacity),uint64_t(frame.requests.size()),
                uint64_t(frame.residency?frame.residency->models:0)};
            digest.add(std::as_bytes(std::span(root)));
            for(const auto& request:frame.requests)digest.add(std::as_bytes(std::span(&request.key,1)));
            for(const auto& item:pages){
                digest.add(std::as_bytes(std::span(&item.key,1)));
                const std::array fields{item.ordinal,item.imagePage,uint32_t(item.heightGrid),uint32_t(item.raster!=nullptr)};
                digest.add(std::as_bytes(std::span(fields)));
            }
            auto shared=memory.hub->assetPage(frame.computeFrame,"solid-bank-v1/"+assetIdentity(digest),
                {GpuSharedPage::Kind::SolidBank,0,0,1,VK_FORMAT_UNDEFINED,capacity*pageBytes});
            if(shared){
                frame.adoptSolid=shared->published();
                if(frame.adoptSolid)stats.adoptedSolidBytes=shared->allocation();
                frame.replacementSolidPool=std::make_unique<Buffer>(device,capacity*pageBytes,std::move(shared));
            }
        }
        if(resize&&!frame.replacementSolidPool)
            frame.replacementSolidPool=std::make_unique<Buffer>(device,memory,capacity*pageBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT,false,0,true);
        const auto devicePage=[&](const ContentKey& key){return frame.residency&&frame.residency->ids.contains(key);};
        uint32_t free=0;
        // Directory order preserves locality. Multiple instances can
        // reference a slot, including while the pool is being relocated.
        for(const auto& item:pages)if(const auto slot=solidSlots.find(item.key);slot!=solidSlots.end()) {
            const auto& key=item.key;
            if(devicePage(key))continue;
            if(frame.solidSlots.contains(key))continue;
            const uint32_t index=resize?free++:slot->second.index;
            reserve(key,index,stats.serial);
            busy[index]=true;
            ++stats.solidPagesReused;
            if(resize){
                const VkBufferCopy next{slot->second.index*pageBytes,index*pageBytes,pageBytes};
                auto& copies=frame.solidPoolCopies;
                if(!copies.empty()&&copies.back().srcOffset+copies.back().size==next.srcOffset&&
                   copies.back().dstOffset+copies.back().size==next.dstOffset)copies.back().size+=pageBytes;
                else copies.push_back(next);
                stats.solidPoolCopyBytes+=pageBytes;
            }
        }
        // The first published DEM partition is a dense prefix. Preserve it
        // and its private GPU metadata on COW when the partition still fits.
        // The allocator can now issue only genuinely new raster jobs.
        if(detach&&frame.residency&&publishedSolidDirectory&&!publishedSolidDirectory->layered){
            const auto& old=publishedSolidDirectory->lastTerrain();
            if(old&&old->base==frame.residency->base&&old->capacity==frame.residency->capacity){
                const auto offset=old->base*pageBytes;
                const auto bytes=old->ids.size()*pageBytes;
                if(bytes){
                    frame.solidPoolCopies.push_back({offset,offset,bytes});
                    stats.solidPoolCopyBytes+=bytes;
                    frame.carryTerrain=true;
                }
            }
        }
        const auto bound=frame.solidSlots.size()+frame.requests.size();
        const auto available=solidSlots.victims(busy,demand.workingSlots-std::min(demand.workingSlots,bound),
                                                resize,solidDirectorySerial,solidDirectoryLastUsed);
        const auto& pool=solidPool(frame);
        const auto& limits=properties.limits;
        const size_t jobLimit=std::min<size_t>(limits.maxComputeWorkGroupCount[0],
            limits.maxStorageBufferRange/sizeof(detail::TerrainBuildJob));
        // Banked pools use the general transfer path. Keep one slot-local
        // input alive through its fence even if a subsequent view resizes.
        const bool buildOnGpu=pool.size<=limits.maxStorageBufferRange&&!referenceSolidDirectory&&
            std::getenv("VSGRAYSIM_REFERENCE_TERRAIN_UPLOAD")==nullptr;
        std::vector<detail::TerrainBuildJob> jobs;
        size_t nextSlot=0;
        for(const auto& item:pages) {
            const auto& key=item.key;
            const auto page=item.page;
            if(frame.solidSlots.contains(key)||devicePage(key))continue;
            const auto heightGrid=item.heightGrid;
            const auto index=available.at(nextSlot++);
            reserve(key,index,stats.serial);
            busy[index]=true;
            if(frame.adoptSolid){++stats.solidPagesReused;continue;}
            if(heightGrid&&buildOnGpu&&jobs.size()<jobLimit) {
                if(detail::encodeTerrainBrick(page,index,jobs.emplace_back())) {
                    ++stats.solidPagesUploaded;
                    continue;
                }
                jobs.pop_back();
            }
            appendUpload(frame,std::as_bytes(page),pool.buffer,index*pageBytes,nullptr,frame.transferSolidPages);
            stats.solidUploadBytes+=page.size_bytes();
            ++stats.solidPagesUploaded;
        }
        if(!jobs.empty()) {
            if(!terrainBuild) {
                constexpr VkDescriptorSetLayoutBinding bindings[]{
                    {0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
                    {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}};
                terrainBuild=std::make_unique<VulkanComputeDispatch>(device,native_voxel_terrain_build_comp,bindings,1);
            }
            const VkDeviceSize bytes=jobs.size()*sizeof(detail::TerrainBuildJob);
            ensureBuffer(slot().terrainJobs,std::bit_ceil(bytes),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            auto& input=*slot().terrainJobs;
            std::memcpy(input.mapped,jobs.data(),bytes);
            input.flush();
            const std::array descriptors{VkDescriptorBufferInfo{input.buffer,0,bytes},
                VkDescriptorBufferInfo{pool.buffer,0,pool.size}};
            terrainBuild->update(0,{},descriptors);
            stats.generatedTerrainBricks=frame.terrainBuildCount=uint32_t(jobs.size());
            stats.terrainBuildInputBytes=bytes;
            stats.solidUploadBytes+=bytes;
        }
        // Preserve spare completed backing slots until reused or aged out.
        if(!resize)for(const auto& [key,slot]:solidSlots) {
            const auto lastUsed=(slot.lastUsed==solidDirectorySerial?solidDirectoryLastUsed:slot.lastUsed);
            if(!busy[slot.index]&&!devicePage(key)&&!memory.pressure&&stats.serial-lastUsed<=24) {
                reserve(key,slot.index,lastUsed);
                frame.spareSolidPages.push_back(key);
            }
        }
        for(const auto& [key,slot]:solidSlots)if(!frame.solidSlots.contains(key))++stats.solidPagesEvicted;
        stats.solidPagesResident=uint32_t(frame.solidSlots.size());
        stats.solidPoolBytes=capacity*pageBytes;
        stats.solidPoolPeakBytes=(capacity+(resize?oldCapacity:0))*pageBytes;
        if(detach)stats.solidCowBytes=stats.solidPoolCopyBytes;
    }

    void prepareChartResidency(PreparedFrame& frame,uint32_t table) {
        auto& plan=frame.terrainPlan;
        plan.packet[0]=table;
        const auto headerBytes=plan.packet.size()*4;
        frame.chartPacketBytes=headerBytes+plan.payloads.size()*TerrainPool::bytes;
        auto& f=slot();
        constexpr auto storage=VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        ensureBuffer(f.chartPacket,std::bit_ceil(frame.chartPacketBytes),storage);
        ensureBuffer(f.chartCommands,TerrainPool::commandBytes,storage|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
        auto* words=static_cast<uint32_t*>(f.chartPacket->mapped);
        std::memcpy(words,plan.packet.data(),headerBytes);
        plan.pack({words+plan.packet.size(),plan.payloads.size()*TerrainPool::pixels});
        f.chartPacket->flush();
        if(!chartCache)chartCache=std::make_unique<Buffer>(device,memory,TerrainPool::cacheBytes,storage,false);
        constexpr auto stage=VK_SHADER_STAGE_COMPUTE_BIT;
        constexpr auto ssbo=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        if(!chartAllocator) {
            constexpr VkDescriptorSetLayoutBinding b[]={{0,ssbo,1,stage,nullptr},{1,ssbo,1,stage,nullptr},
                {2,ssbo,1,stage,nullptr},{3,ssbo,1,stage,nullptr}};
            chartAllocator=std::make_unique<VulkanComputeDispatch>(device,native_voxel_chart_allocate_comp,b,1);
        }
        const VkDescriptorBufferInfo packet{f.chartPacket->buffer,0,frame.chartPacketBytes};
        const VkDescriptorBufferInfo commands{f.chartCommands->buffer,0,TerrainPool::commandBytes};
        const std::array alloc{packet,VkDescriptorBufferInfo{chartCache->buffer,0,TerrainPool::cacheBytes},
            commands,VkDescriptorBufferInfo{f.solidDirectory->buffer,0,frame.solidDirectoryBytes}};
        chartAllocator->update(0,{},alloc);
        if(plan.payloads.empty())return;
        if(!chartPublish) {
            constexpr VkDescriptorSetLayoutBinding b[]={{0,ssbo,1,stage,nullptr},{1,ssbo,1,stage,nullptr},
                {2,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,stage,nullptr}};
            chartPublish=std::make_unique<VulkanComputeDispatch>(device,native_voxel_chart_publish_comp,b,1);
        }
        const VkDescriptorImageInfo dst{VK_NULL_HANDLE,frame.terrainPool->chartView,VK_IMAGE_LAYOUT_GENERAL};
        const std::array source{packet,commands};
        chartPublish->update(0,std::span(&dst,1),source);
    }

    void prepareTerrainResidency(PreparedFrame& frame,NativeVoxelFrame& stats,bool sameCut) {
        using Table=detail::TerrainResidency;
        const auto& table=*frame.publishedDirectory->terrain;
        const auto prior=publishedSolidDirectory&&(!frame.replacementSolidPool||frame.carryTerrain)&&
            (!table.overlay||(publishedSolidDirectory->layered&&privateBricks==frame.privateBricks))?
            publishedSolidDirectory->lastTerrain().get():nullptr;
        uint64_t modelPayload=0;
        auto packet=table.packet(frame.requests,prior,sameCut,stats.terrainElevationBytes,stats.terrainAverageBytes,
                                 frame.adoptSolid,&modelPayload);
        stats.solidUploadBytes+=modelPayload;
        if(frame.chartPacketBytes)packet[7]=frame.terrainPlan.packet[0]+1;
        frame.terrainPacketBytes=packet.size()*sizeof(uint32_t);
        if(frame.terrainPacketBytes>properties.limits.maxStorageBufferRange)
            throw std::length_error("native terrain residency packet exceeds storage range");
        stats.modelDevicePages=table.models;
        stats.terrainDevicePages=uint32_t(table.ids.size())-table.models;
        stats.terrainRequestBytes=frame.terrainPacketBytes-stats.terrainElevationBytes-stats.terrainAverageBytes-modelPayload;
        stats.solidUploadBytes+=stats.terrainElevationBytes+stats.terrainAverageBytes;
        auto& f=slot();
        const auto packetCapacity=frame.terrainPacketBytes<(1u<<20)?std::bit_ceil(frame.terrainPacketBytes):
            alignTo(frame.terrainPacketBytes,65536);
        ensureBuffer(f.terrainPacket,packetCapacity,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        ensureBuffer(f.terrainCommands,Table::indirectBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT);
        // The retired frame slot owns both the indirect append cursor
        // and statistics. No transfer pass or queue wait to clear them.
        auto* counters=static_cast<uint32_t*>(f.terrainCommands->mapped);
        std::fill_n(counters,8,0u);
        counters[1]=counters[2]=1u;
        f.terrainCommands->flush();
        std::memcpy(f.terrainPacket->mapped,packet.data(),frame.terrainPacketBytes);
        f.terrainPacket->flush();
        if(!terrainCache)terrainCache=std::make_unique<Buffer>(device,memory,Table::cacheBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,false);
        if(!terrainAllocator) {
            constexpr auto compute=VK_SHADER_STAGE_COMPUTE_BIT;
            constexpr auto storage=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            constexpr VkDescriptorSetLayoutBinding b[]={{0,storage,1,compute,nullptr},{1,storage,1,compute,nullptr},
                {2,storage,1,compute,nullptr},{3,storage,1,compute,nullptr}};
            terrainAllocator=std::make_unique<VulkanComputeDispatch>(device,native_voxel_terrain_residency_comp,b,1);
        }
        const VkDescriptorBufferInfo src{f.terrainPacket->buffer,0,frame.terrainPacketBytes};
        const VkDescriptorBufferInfo commands{f.terrainCommands->buffer,0,Table::indirectBytes};
        const std::array alloc{src,VkDescriptorBufferInfo{terrainCache->buffer,0,Table::cacheBytes},
            commands,VkDescriptorBufferInfo{f.solidDirectory->buffer,0,frame.solidDirectoryBytes}};
        terrainAllocator->update(0,{},alloc);
        if(sameCut||frame.adoptSolid)return;
        auto& raster=frame.terrainPool?terrainRaster:terrainUntextured;
        if(!raster) {
            constexpr auto compute=VK_SHADER_STAGE_COMPUTE_BIT;
            constexpr auto storage=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            constexpr VkDescriptorSetLayoutBinding b[]={{0,storage,1,compute,nullptr},{1,storage,1,compute,nullptr},
                {2,storage,1,compute,nullptr},{3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,compute,nullptr},
                {4,storage,1,compute,nullptr}};
            if(frame.terrainPool)raster=std::make_unique<VulkanComputeDispatch>(device,native_voxel_terrain_raster_comp,b,1);
            else raster=std::make_unique<VulkanComputeDispatch>(device,native_voxel_terrain_raster_comp_nochart,std::span(b).first<3>(),1);
        }
        const auto& pool=table.overlay?*frame.privateBricks:solidPool(frame);
        const std::array expand{src,commands,VkDescriptorBufferInfo{pool.buffer,0,pool.size}};
        if(frame.terrainPool) {
            const VkDescriptorImageInfo chart{terrainNearestSampler,frame.terrainPool->chartView,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const std::array textured{expand[0],expand[1],expand[2],alloc[3]};
            raster->update(0,std::span(&chart,1),textured);
        } else raster->update(0,{},expand);
    }

    void prepareSolidTrace(const NativeVoxelScene& scene,const NativeVoxelView& view,const GpuHeader& header,
                           const SolidDemandPlan& demand,PreparedFrame& frame,NativeVoxelFrame& stats,
                           std::unordered_map<std::string_view,uint32_t>& ids,bool historyUsable) {
        SolidPageInputs pages;
        std::vector<SolidDirectoryReference> references;
        size_t displayChunks=0,compactBricks=0,baseEntries=0;
        std::vector<PublishedSolidDirectory::Instance> shapeOrder;
        const bool cacheDirectory=!referenceSolidDirectory&&demand.workingSlots;
        if(cacheDirectory) {
            shapeOrder.reserve(demand.shapes.size());
            for(const auto& solid:scene.solids)
                if(demand.objects.contains(solid.object))shapeOrder.emplace_back(demand.shapes.at(&solid),demand.compact.contains(&solid));
        }
        constexpr auto pageBytes=sizeof(NativeSolidPage::Cells);
        const auto capacity=solidCells?size_t(solidCells->size/pageBytes):0;
        // The idle-pool shrink and spare-slot ageing policies still run on the
        // general path. A completed directory is valid only for this exact pool.
        const bool reuseDirectory=cacheDirectory&&publishedSolidDirectory&&
            (publishedSolidDirectory->layered?(!memory.pressure&&publishedSolidDirectory->activeSlots==demand.workingSlots):
             demand.workingSlots+spareSolidPages.size()==solidSlots.size()+
                (publishedSolidDirectory->terrain?publishedSolidDirectory->terrain->ids.size():0)&&demand.workingSlots>capacity/4&&
            capacity<=std::min(demand.hardSlots,std::max(demand.workingSlots,demand.softSlots)))&&publishedSolidDirectory->shapesInSceneOrder==shapeOrder;
        if(!reuseDirectory)pages.reserve(demand.workingSlots);
        std::vector<SolidInstanceInput> inputs;
        std::vector<std::shared_ptr<const std::vector<uint32_t>>> colorSources;
        uint32_t colorTiles=0;
        const auto maximumColorAtlasEdge=std::min(properties.limits.maxImageDimension2D,8192u)/8u*2u;
        const auto colorTileLimit=std::min(size_t(maximumColorAtlasEdge)*maximumColorAtlasEdge,
            2*NativeSolidInstance::maximumSurfaceTiles);
        // Each source starts at a four-tile boundary so its 8x8 charts
        // remain contiguous when uploads combine several archives.
        const auto packedColorTileCount=[](const auto& texels) {
            const auto count=texels.size()/NativeSolidInstance::texelsPerTile;
            return (count+3u)&~size_t{3u};
        };
        // Color charts are sampled only for camera hits. Under the atlas
        // budget, choose nearby visible instances ahead of distant ones.
        std::vector<std::pair<float,const NativeSolidInstance*>> colorCandidates;
        using ColorSource=std::shared_ptr<const std::vector<uint32_t>>;
        std::map<const std::vector<uint32_t>*,uint32_t> chartOffsets;
        std::vector<ColorSource> sceneCharts;
        size_t sceneColorTiles=0;
        // Keep immutable model UVs independent of the moving terrain cut.
        // The physical cache is bounded by the allocator and shared between
        // in-flight frames; publication remains ordered on the graphics queue.
        const uint32_t pageWidth=std::min(64u,properties.limits.maxImageDimension2D/TerrainPool::size);
        const uint32_t pageRows=uint32_t(std::min<uint64_t>(pageWidth,
            std::min<uint64_t>(32ull<<20,memory.cacheBudget()/8)/TerrainPool::bytes/pageWidth));
        const uint32_t capacityPages=pageWidth*pageRows;
        std::vector<ColorSource> terrainSources;
        std::set<const std::vector<uint32_t>*> terrainCharts;
        uint32_t assigned=0;
        // Admit regional voxel charts too, without splitting a DEM mapping
        // or displacing the planet's mandatory texture pages. Decide once for
        // the whole working set so a camera turn cannot re-pack model UVs.
        bool regional=stats.qualityBudgetMs>0&&capacityPages;
        if(regional){
            size_t pagesNeeded=0;
            std::set<const std::vector<uint32_t>*> unique;
            for(const auto& s:scene.solids){
                if(!s.terrain||!s.surfaceTexels||!demand.objects.contains(s.object)||
                   !unique.insert(s.surfaceTexels.get()).second)continue;
                pagesNeeded+=(s.surfaceTexels->size()+TerrainPool::pixels-1)/TerrainPool::pixels;
                if(pagesNeeded>capacityPages){regional=false;break;}
            }
        }
        const auto paged=[&](const NativeSolidInstance& s) {
            return capacityPages&&s.terrain&&(regional||s.object.starts_with("earth/"));
        };
        for(const auto& solid:scene.solids) {
            if(!solid.surfaceTexels||solid.surfaceTexels->empty()||!demand.objects.contains(solid.object))continue;
            if(!paged(solid)&&chartOffsets.emplace(solid.surfaceTexels.get(),0u).second) {
                sceneCharts.push_back(solid.surfaceTexels);
                sceneColorTiles+=packedColorTileCount(*solid.surfaceTexels);
            }
            const Bounds world=instanceBounds(solid.origin,solid.dimensions,solid.cellSize,solid.pose);
            if(!visibleBounds(world,header.cameraClip))continue;
            float distanceSquared=0.f;
            for(size_t axis=0;axis<3;++axis) {
                const auto eye=header.eye[axis];
                const float separation=std::max({world.low[axis]-eye,0.f,eye-world.high[axis]});
                distanceSquared+=separation*separation;
            }
            colorCandidates.emplace_back(distanceSquared,&solid);
        }
        std::stable_sort(colorCandidates.begin(),colorCandidates.end(),[](const auto& a,const auto& b) {
            return a.first<b.first;
        });
        std::set<const NativeSolidInstance*> colorAdmitted;
        std::set<const std::vector<uint32_t>*> visibleCharts;
        size_t residentColorTiles=0;
        for(const auto& [distance,solid]:colorCandidates) {
            (void)distance;
            if(paged(*solid)) {
                const auto& src=solid->surfaceTexels;
                if(!terrainCharts.contains(src.get())) {
                    const size_t count=(src->size()+TerrainPool::pixels-1)/TerrainPool::pixels;
                    if(count>capacityPages-assigned)continue;
                    assigned+=uint32_t(count);
                    terrainCharts.insert(src.get());
                    terrainSources.push_back(src);
                }
                colorAdmitted.insert(solid);
                continue;
            }
            if(!visibleCharts.contains(solid->surfaceTexels.get())) {
                const size_t count=packedColorTileCount(*solid->surfaceTexels);
                if(count>colorTileLimit-residentColorTiles)continue;
                residentColorTiles+=count;
                visibleCharts.insert(solid->surfaceTexels.get());
            }
            colorAdmitted.insert(solid);
        }
        // A camera can reveal one building while hiding another. Repacking
        // every chart on each visibility change uploads megabytes of unchanged
        // colours. Keep a stable directory if the scene fits, or retain recent
        // charts in the remaining budget after admitting all visible charts.
        constexpr size_t chartBytes=NativeSolidInstance::texelsPerTile*sizeof(uint32_t);
        const auto retentionLimit=std::min<uint64_t>(colorTileLimit,memory.cacheBudget()/8/chartBytes);
        if(!visibleCharts.empty()&&sceneColorTiles<=retentionLimit) {
            colorSources=std::move(sceneCharts);
        } else if(!visibleCharts.empty()) {
            auto selected=visibleCharts;
            for(const auto& source:solidColorSources) {
                if(!chartOffsets.contains(source.get())||selected.contains(source.get()))continue;
                const auto count=packedColorTileCount(*source);
                if(residentColorTiles+count>retentionLimit)continue;
                selected.insert(source.get());
                residentColorTiles+=count;
            }
            for(auto& source:sceneCharts)if(selected.contains(source.get()))colorSources.push_back(std::move(source));
        }
        for(const auto& source:colorSources) {
            chartOffsets.at(source.get())=colorTiles+1;
            colorTiles+=uint32_t(packedColorTileCount(*source));
        }
        if(!terrainSources.empty()) {
            const VkExtent2D extent=terrainPool?terrainPool->extent:VkExtent2D{pageWidth*TerrainPool::size,pageRows*TerrainPool::size};
            const auto width=extent.width/TerrainPool::size;
            const auto count=width*(extent.height/TerrainPool::size);
            auto& plan=frame.terrainPlan;
            const std::span<const NativeEarthDemand::TextureHint> hints=scene.earthDemand?
                std::span<const NativeEarthDemand::TextureHint>(scene.earthDemand->retainedColors):
                std::span<const NativeEarthDemand::TextureHint>{};
            const bool deviceCharts=properties.limits.maxComputeSharedMemorySize>=16384&&
                properties.limits.maxStorageBufferRange>=TerrainPool::maxSlots*(TerrainPool::bytes+32)+512&&
                !std::getenv("VSGRAYSIM_REFERENCE_CHART_UPLOAD");
            plan=terrainTextures.prepare(terrainSources,std::min(count,capacityPages),stats.serial,hints,deviceCharts);
            frame.terrainPool=terrainPool;
            if(!terrainPool&&deviceCharts&&dynamicSharing()&&!plan.payloads.empty()){
                ContentKey digest;
                // The request map is sorted by content. Include each logical
                // ordinal to disambiguate permutations and duplicate aliases.
                for(const auto& [key,ordinal]:plan.requests){
                    digest.add(std::as_bytes(std::span(&key,1)));
                    digest.add(std::as_bytes(std::span(&ordinal,1)));
                }
                auto shared=memory.hub->assetPage(frame.computeFrame,"chart-bank-v1/"+assetIdentity(digest),
                    {GpuSharedPage::Kind::ChartAtlas,extent.width,extent.height,1,VK_FORMAT_R8G8B8A8_UNORM,uint64_t(count)*TerrainPool::bytes});
                if(shared){
                    frame.adoptChart=shared->published();
                    if(frame.adoptChart){
                        stats.adoptedChartBytes=shared->allocation();
                        plan.packet[3]=2; // rebuild only the logical aliases
                        plan.payloads.clear();
                    }
                    frame.terrainPool=std::make_shared<Image>(device,extent,1,std::move(shared));
                    frame.terrainPool->publishedTiles=uint32_t(plan.requests.size());
                }
            }
            frame.detachChart=terrainPool&&terrainPool->physical&&(!plan.payloads.empty()||!plan.dirty.empty());
            if(!frame.terrainPool||frame.detachChart)
                frame.terrainPool=std::make_shared<Image>(device,memory,extent,VK_FORMAT_R8G8B8A8_SRGB,
                    VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_STORAGE_BIT,VK_IMAGE_ASPECT_COLOR_BIT,1,0,false,true);
            if(frame.detachChart)stats.chartCowBytes=uint64_t(terrainPool->publishedTiles)*TerrainPool::bytes;
            stats.terrainTextureCapacity=uint64_t(count)*TerrainPool::bytes;
            stats.terrainTextureUploads=uint32_t(plan.payloads.size());
            stats.terrainDeviceMapping=deviceCharts;
            stats.terrainTextureReused=uint32_t(plan.table.size()-plan.payloads.size());
            stats.terrainTextureBytes=plan.payloads.size()*TerrainPool::bytes;
            stats.terrainCandidateBytes=stats.terrainTextureBytes;
            stats.uploadedTexturePages+=stats.terrainTextureUploads;
            stats.textureUploadBytes+=stats.terrainTextureBytes;
            if(!plan.dirty.empty()) {
                appendUpload(frame,{},VK_NULL_HANDLE,0,frame.terrainPool.get(),false,stats.terrainTextureBytes);
                auto& upload=frame.uploads.back();
                upload.onTransfer=false;
                for(const auto index:plan.dirty) {
                    VkBufferImageCopy copy{};
                    copy.bufferOffset=upload.offset+frame.terrainCopies.size()*TerrainPool::bytes;
                    copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                    copy.imageOffset={int32_t(index%width*TerrainPool::size),int32_t(index/width*TerrainPool::size),0};
                    copy.imageExtent={TerrainPool::size,TerrainPool::size,1};
                    frame.terrainCopies.push_back(copy);
                }
            }
        }
        bool hierarchical=view.accelerateSolidInstances&&
            scene.solids.size()>=detail::NativeSolidInstanceHierarchy::minimumInstances;
        std::vector<Bounds> hierarchyBounds;
        if(hierarchical)hierarchyBounds.reserve(scene.solids.size());
        std::map<std::string_view,const NativeSurfaceDraw*> glassMaterials;
        std::unordered_set<std::string_view> facadeShells;
        for(const auto& draw:scene.draws) {
            if(surveyFacade(draw))facadeShells.emplace(draw.object);
            if(!draw.transparent)continue;
            const auto [at,inserted]=glassMaterials.try_emplace(draw.object,&draw);
            if(!inserted&&at->second&&(at->second->glassThicknessM!=draw.glassThicknessM||
                at->second->glassAttenuationDistanceM!=draw.glassAttenuationDistanceM||
                at->second->glassAttenuationColor!=draw.glassAttenuationColor))at->second=nullptr;
        }
        for(const auto& solid:scene.solids) {
            if(!demand.objects.contains(solid.object))continue;
            auto [id,added]=ids.try_emplace(solid.object,uint32_t(stats.objects.size()));
            if(added)stats.objects.push_back(solid.object);
            SolidInstanceInput input{inverted(solid.pose),solid.pose,{},
                {solid.origin[0],solid.origin[1],solid.origin[2],solid.cellSize},
                {solid.dimensions[0],solid.dimensions[1],solid.dimensions[2],uint32_t(baseEntries)},
                {id->second,uint32_t(solid.terrain),0,0},{1,1,1,0},{}};
            constexpr NativeMatrix identity{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
            input.flags[3]=uint32_t(scene.draws.size()+size_t(&solid-scene.solids.data()))<<2;
            if(solid.pose==identity)input.flags[3]|=2u;
            // Enter the fine world-space lattice before crossing a model's
            // shell. Test the local oriented bounds, not its world AABB.
            if(!frame.interiorProbes&&!solid.terrain&&
               *std::max_element(solid.dimensions.begin(),solid.dimensions.end())>=32) {
                const auto& inv=input.inversePose;
                bool near=true;
                for(size_t axis=0;axis<3;++axis) {
                    float p=inv[12+axis]-solid.origin[axis];
                    for(size_t i=0;i<3;++i)p+=inv[4*i+axis]*view.eye[i];
                    near&=p>=-1.f&&p<=solid.cellSize*float(solid.dimensions[axis])+1.f;
                }
                frame.interiorProbes=near;
            }
            if(!solid.terrain&&!solid.glass&&facadeShells.contains(solid.object)) {
                const float base=solid.pose[13]+solid.pose[5]*solid.origin[1];
                input.glassOptics={0.f,base,base+solid.pose[5]*solid.cellSize*float(solid.dimensions[1]),1.f};
            }
            if(colorAdmitted.contains(&solid))input.flags[2]=paged(solid)?
                TerrainPool::marker|frame.terrainPlan.bases.at(solid.surfaceTexels.get()):
                chartOffsets.at(solid.surfaceTexels.get());
            if(const auto material=glassMaterials.find(solid.object);solid.glass&&material!=glassMaterials.end()&&material->second) {
                const auto& draw=*material->second;
                input.glassAbsorption={draw.glassAttenuationColor[0],draw.glassAttenuationColor[1],draw.glassAttenuationColor[2],
                    draw.glassAttenuationDistanceM};
                input.glassOptics[0]=draw.glassThicknessM;
            }
            const auto packedResource=demand.compact.find(&solid);
            const auto resource=packedResource==demand.compact.end()?nullptr:packedResource->second;
            if(resource&&!reuseDirectory) {
                frame.compactSolids.push_back(resource);
                for(size_t i=0;i<resource->keys.size();++i)
                    pages.emplace_back(resource->keys[i],resource->pages.chunks[i]);
            }
            const NativeEarthDemand::Grid* raster=nullptr;
            if(!reuseDirectory&&!resource&&scene.earthDemand&&paged(solid)) {
                const auto it=scene.earthDemand->grids.find(solid.surfaceTexels.get());
                if(it!=scene.earthDemand->grids.end()&&it->second->source->pages==solid.pages&&
                    it->second->source->dimensions==solid.dimensions)raster=it->second.get();
            }
            baseEntries+=solid.pages.size();
            if(!reuseDirectory)for(size_t i=0;i<solid.pages.size();++i) {
                const auto& page=solid.pages[i];
                if(!page) {
                    references.emplace_back();
                    continue;
                }
                if(resource) {
                    const auto packed=resource->pages.bricks.find(i);
                    if(packed!=resource->pages.bricks.end()) {
                        references.push_back({nullptr,&packed->second,&resource->keys[packed->second.chunk]});
                        ++compactBricks;
                        continue;
                    }
                }
                const auto& keys=solidPageKeys(page);
                for(size_t index=0;index<keys.size();++index)
                    pages.push_back({keys[index],solidChunk(*page,index),
                        index==0&&solid.terrain&&(solidReferences.at(page.get()).bounds>>24)!=0,
                        raster,uint32_t(i),raster&&colorAdmitted.contains(&solid)?frame.terrainPlan.rasterIndex(frame.terrainPlan.bases.at(solid.surfaceTexels.get())+i):UINT32_MAX});
                references.push_back({&keys,nullptr,nullptr,page.get()});
                displayChunks+=keys.size()-1;
            }
            const HistoryKey key{solid.object,demand.shapes.at(&solid)};
            if(const auto old=previousSolidClips.find(key);historyUsable&&old!=previousSolidClips.end())
                input.previousClip=old->second;
            frame.solidClips.emplace(key,multiplyNativeMatrices(header.cameraClip,solid.pose));
            const auto bounds=instanceBounds(solid.origin,solid.dimensions,solid.cellSize,solid.pose);
            frame.solidProbeCasters.emplace(key,SolidProbeCaster{bounds,solid.pose,input.glassAbsorption,input.glassOptics[0]});
            if(hierarchical) {
                if(const auto conservative=solidHierarchyBounds(bounds,solid,input.inversePose))
                    hierarchyBounds.push_back(*conservative);
                else hierarchical=false;
            }
            frame.solidGlass|=solid.glass;
            inputs.push_back(input);
        }
        // Separate the divergent traversal from the material shader. A full
        // lattice keeps exact visibility for thin solid surfaces, unlike the
        // half-rate orthophoto path which needs planar neighbour witnesses.
        const bool promoteSun=stats.passTiers[PassQ::Lighting]&&VkDeviceSize(extent.width)*extent.height*4<=
            std::min<uint64_t>(memory.cacheBudget()/16,properties.limits.maxStorageBufferRange-solidProbeDataBytes);
        const auto lampCount=header.pointLightInfo[0];
        const bool cacheLamps=lampCount&&!std::getenv("VSGRAYSIM_REFERENCE_LOCAL_LIGHTS");
        frame.fullSolar=cacheLamps||promoteSun||(extent.width>=1280&&extent.width<2560&&demand.workingSlots>=256);
        if((frame.fullSolar||((!colorSources.empty()||frame.terrainPool)&&extent.width>=2560))&&!view.section&&view.layer==NativeVoxelLayer::Combined&&
           (cacheLamps||std::max({header.sun[0],header.sun[1],header.sun[2]})>0.f)&&
           std::getenv("VSGRAYSIM_REFERENCE_SOLID_SUN")==nullptr) {
            frame.solidSunBytes=VkDeviceSize((extent.width+1u)/2u)*((extent.height+1u)/2u)*sizeof(uint32_t);
            if(frame.fullSolar) {
                frame.solidSunBytes=VkDeviceSize(extent.width)*extent.height*sizeof(uint32_t);
                // Four packed receiver words follow the visibility plane. Do
                // not spend this cache on terrain or sacrifice page residency.
                if(frame.solidSunBytes*4<=std::min<uint64_t>(32ull<<20,memory.cacheBudget()/16)&&
                   frame.solidSunBytes*5+solidProbeDataBytes<=properties.limits.maxStorageBufferRange&&
                   !std::getenv("VSGRAYSIM_REFERENCE_MATERIAL_FIT")&&
                   std::any_of(inputs.begin(),inputs.end(),[](const auto& in){return !in.flags[1];})) {
                    frame.solidSunBytes*=5;
                    stats.materialFitBytes=frame.solidSunBytes/5*4;
                    // One RGB10 transmittance per receiver and lamp. The existing
                    // solar field and its generation/fence own the trailing planes.
                    const auto extra=frame.solidSunBytes/5*lampCount;
                    if(cacheLamps&&!memory.pressure&&extra<=std::min<uint64_t>(64ull<<20,memory.cacheBudget()/12)&&
                       solidProbeDataBytes+frame.solidSunBytes+extra<=properties.limits.maxStorageBufferRange) {
                        stats.pointVisibilityBytes=extra;
                        frame.solidSunBytes+=extra;
                    }
                    // Pane receivers have their own solar plane and RGB10
                    // transmittance planes. Never claim the opaque slot of a
                    // lamp whose shadow cache did not fit the device budget.
                    const auto panes=VkDeviceSize(extent.width)*extent.height*sizeof(uint32_t)*(1u+lampCount);
                    if(frame.solidGlass&&!memory.pressure&&(!lampCount||stats.pointVisibilityBytes)&&
                       panes+stats.pointVisibilityBytes<=std::min<uint64_t>(64ull<<20,memory.cacheBudget()/8)&&
                       solidProbeDataBytes+frame.solidSunBytes+panes<=properties.limits.maxStorageBufferRange&&
                       !std::getenv("VSGRAYSIM_REFERENCE_PANE_LIGHTS")) {
                        stats.glassVisibilityBytes=panes;
                        frame.solidSunBytes+=panes;
                    }
                }
            }
            frame.solarRange={std::max(4096.f,header.shadowEnds[3]),
                promoteSun?(stats.passTiers[PassQ::Lighting]==2?400.f:180.f):60.f};
            if(solidProbeDataBytes+frame.solidSunBytes>properties.limits.maxStorageBufferRange)frame.solidSunBytes=0;
        }
        frame.solidColorSet=prepareSolidColor(frame,stats,std::move(colorSources),colorTiles,maximumColorAtlasEdge);
        // The opaque-only edge specialization shares this predicate. On
        // these frames no consumer reads the glass entries of the hit buffer.
        const bool singleHit=!frame.solidGlass&&!inputs.empty();
        if(singleHit)inputs.front().flags[3]|=1u;
        const VkDeviceSize limit=properties.limits.maxStorageBufferRange;
        frame.solidInstanceBytes=sizeof(SolidFrameInput)+inputs.size()*sizeof(SolidInstanceInput);
        // Base entries are unchanged. A parallel table, when present, points
        // to small lists of auxiliary pool slots for each detailed brick.
        const size_t displayTable=reuseDirectory?publishedSolidDirectory->displayTable:(displayChunks?baseEntries:0);
        constexpr size_t compactHeaderWords=1+detail::NativeSolidCompactBrick{}.masksAndRanks.size();
        const size_t rawWords=baseEntries+displayTable+displayChunks+compactBricks*compactHeaderWords;
        const bool tight=cacheDirectory&&(baseEntries>=256||std::any_of(inputs.begin(),inputs.end(),
            [](const auto& input){return input.flags[1]!=0;}))&&baseEntries<=(1u<<21)&&
            rawWords+baseEntries<=limit/sizeof(uint32_t);
        const size_t brickBounds=reuseDirectory?publishedSolidDirectory->brickBounds:(tight?rawWords:0);
        const size_t directoryWords=reuseDirectory?publishedSolidDirectory->words.size():
            rawWords+(brickBounds?baseEntries:0);
        frame.solidDirectoryBytes=directoryWords*sizeof(uint32_t);
        std::span<const uint32_t> hierarchy;
        const auto suffixWords=frame.terrainPlan.mappingWords()+
            (frame.terrainPlan.table.empty()?0:TerrainPool::feedbackWords);
        if(hierarchical&&inputs.size()>=detail::NativeSolidInstanceHierarchy::minimumInstances&&
            frame.solidDirectoryBytes<=limit&&
            detail::NativeSolidInstanceHierarchy::packedWords(inputs.size())+suffixWords<=
                (limit-frame.solidDirectoryBytes)/sizeof(uint32_t)) {
            hierarchy=solidInstanceHierarchy.pack(hierarchyBounds);
            frame.solidDirectoryBytes+=hierarchy.size_bytes();
            stats.solidHierarchyNodes=hierarchy.empty()?0:uint32_t(detail::NativeSolidInstanceHierarchy::nodesFor(inputs.size()));
        }
        const size_t textureTable=frame.solidDirectoryBytes/sizeof(uint32_t);
        frame.solidDirectoryBytes+=suffixWords*sizeof(uint32_t);
        for(auto& input:inputs)if(input.flags[2]&TerrainPool::marker)
            input.flags[2]+=uint32_t(2*textureTable);
        frame.solidHitBytes=VkDeviceSize(extent.width)*extent.height*solidHitSize*(singleHit?1u:2u);
        if(frame.solidSunBytes)frame.solidArea=VkRect2D{{0,0},extent};
        const auto summaryBytes=VkDeviceSize((extent.width+7)/8)*((extent.height+7)/8)*solidHitSize;
        if(frame.solidArea&&frame.solidArea->extent.width==extent.width&&
           frame.solidArea->extent.height==extent.height&&extent.width>=512&&
           frame.solidHitBytes+summaryBytes<=limit&&!std::getenv("VSGRAYSIM_REFERENCE_SURFACE_QUEUE")) {
            frame.primaryRegion.summaries=uint32_t(frame.solidHitBytes/solidHitSize);
            frame.solidHitBytes+=summaryBytes;
            frame.tiledSea=header.ocean.spectral[1]!=0u;
            if(frame.tiledSea) {
                const auto& plane=header.ocean.phases[0];
                const auto crest=std::max(4.f,std::ceil(header.ocean.phases[2][3]));
                frame.primaryRegion.flags=1;
                frame.primaryRegion.ceiling={header.eye[1]-header.ocean.region[0]-crest-
                    plane[2]*header.eye[0]-plane[3]*header.eye[2],plane[2],plane[3],0.f};
            }
        }
        if(!frame.terrainPlan.table.empty())frame.primaryRegion.flags|=2;
        stats.solidHitBufferBytes=frame.solidHitBytes;
        if(frame.solidInstanceBytes>limit||frame.solidDirectoryBytes>limit||frame.solidHitBytes>limit)
            throw std::runtime_error("native solid frame exceeds Vulkan instance, directory or hit storage range");
        if(reuseDirectory) {
            frame.publishedDirectory=publishedSolidDirectory;
            frame.layered=publishedSolidDirectory->layered;
            frame.privateBricks=privateBricks;
            stats.solidDirectoryReused=true;
            stats.solidPagesReused=uint32_t(demand.workingSlots);
            stats.solidPagesResident=uint32_t(solidSlots.size());
            stats.solidPoolPeakBytes=stats.solidPoolBytes=solidCells->size+(privateBricks?privateBricks->size:0);
        } else {
            reserveSolidSlots(demand,pages,references.size()+displayChunks,frame,stats);
            if(frame.residency&&publishedSolidDirectory&&publishedSolidDirectory->lastTerrain()&&
               (!frame.replacementSolidPool||frame.carryTerrain)&&
               (!frame.layered||privateBricks==frame.privateBricks))
                frame.residency->retainOrdinals(frame.requests,*publishedSolidDirectory->lastTerrain());
        }
        const auto& pool=solidPool(frame);
        stats.privateBrickBytes=frame.privateBricks?frame.privateBricks->size:0;
        const bool banked=frame.privateBricks||(solidBankBytes&&pool.size>solidBankBytes);
        prepareSolidPipelines(banked);
        frame.cachedModel=(classifiedSurfaces[2]||deferredPipelines[3])&&stats.materialFitBytes&&frame.fullSolar&&frame.solidSunBytes&&
            (!lampCount||stats.pointVisibilityBytes)&&header.sunDirection[3]<=.5f&&
            scene.weather.surfaceWetness<=.002f&&scene.weather.snowCover<=.002f;
        stats.solidInstances=uint32_t(inputs.size());
        for(uint32_t i=0;i<inputs.size();++i)if(inputs[i].flags[1]==0u) {
            if(frame.singleTarget){frame.singleTarget=0;break;}
            frame.singleTarget=i+1;
        }
        ensureBuffer(slot().solidInstances,frame.solidInstanceBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        // Only the just-retired slot can reuse its GPU-patched prefix.
        // A different publication always invalidates even an identical size.
        const bool hotDirectory=reuseDirectory&&slot().solidDirectory&&
            slot().solidDirectory->size>=frame.solidDirectoryBytes&&
            slot().patchedDirectory.lock()==frame.publishedDirectory;
        slot().patchedDirectory.reset();
        ensureBuffer(slot().solidDirectory,frame.solidDirectoryBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        if(!solidHits||solidHits->size<frame.solidHitBytes) {
            solidHits=std::make_shared<Buffer>(device,memory,frame.solidHitBytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,false);
            lastPrimaryKey.reset();
        }
        frame.hitBacking=solidHits;
        SolidFrameInput gpu{header.inverseClip,header.cameraClip,header.eye,
            {extent.width,extent.height,uint32_t(inputs.size()),header.pointLightInfo[0]}};
        gpu.eye[3]=std::bit_cast<float>(uint32_t(brickBounds));
        gpu.lights=header.pointLights;
        if(frame.solidSunBytes) {
            stats.solarDiskRangeM=frame.solarRange[1];
            gpu.solarVisibility=header.sunDirection;
            gpu.solarVisibility[3]=std::tan(std::clamp(header.atmosphere[2],.0001f,.05f));
            if(frame.fullSolar)gpu.solarVisibility[3]*=-1.f; // negative denotes one entry per pixel
            if(cacheDirectory) {
                ContentKey key;
                key.add(std::as_bytes(std::span(scene.anchor)));
                key.add(std::as_bytes(std::span(gpu.frame)));
                // Intensity and colour are applied in the resolve. Neither
                // changes a shadow path. Position, radius and range do.
                if(stats.pointVisibilityBytes)for(uint32_t i=0;i<lampCount;++i) {
                    key.add(std::as_bytes(std::span(gpu.lights[i][0])));
                    key.add(std::as_bytes(std::span(&gpu.lights[i][1][3],1)));
                }
                for(size_t i=0;i<inputs.size();++i) {
                    key.add(std::as_bytes(std::span(&shapeOrder.at(i).first,1)));
                    key.add(std::as_bytes(std::span(inputs[i].pose)));
                    key.add(std::as_bytes(std::span(inputs[i].originCell)));
                    key.add(std::as_bytes(std::span(inputs[i].glassAbsorption)));
                    key.add(std::as_bytes(std::span(inputs[i].glassOptics)));
                    key.add(std::as_bytes(std::span(inputs[i].flags).subspan<1,1>()));
                }
                if(stats.pointVisibilityBytes&&lampCount>=2&&!std::getenv("VSGRAYSIM_REFERENCE_RECEIVERS"))
                    frame.receiverKey=key;
                // A remapped colour chart affects cached paint but leaves
                // local shadow paths through the same physical cells intact.
                for(const auto& input:inputs)key.add(std::as_bytes(std::span(input.flags).subspan<2,1>()));
                key.add(std::as_bytes(std::span(gpu.solarVisibility)));
                key.add(std::as_bytes(std::span(&frame.solidSunBytes,1)));
                key.add(std::as_bytes(std::span(frame.solarRange)));
                key.add(std::as_bytes(std::span(gpu.clip)));
                key.add(std::as_bytes(std::span(gpu.inverseClip)));
                key.add(std::as_bytes(std::span(gpu.eye).first<3>()));
                frame.solarKey=key;
            }
        }
        frame.solidProbePointLights=gpu.lights;
        if(view.section)if(const auto* solid=nativeSectionTarget(scene,*view.section)) {
            gpu.sectionPlane=nativeSectionPlane(*solid,*view.section);
            // Section control bit only. Object attachments always retain the original ID.
            gpu.sectionState[0]=ids.at(solid->object)|(view.section->occupancy?0x80000000u:0u);
        }
        gpu.sectionState[1]=uint32_t(displayTable);
        if(banked)gpu.sectionState[2]=uint32_t((frame.privateBricks?pool.size:solidBankBytes)/sizeof(NativeSolidCell));
        if(!hierarchy.empty())gpu.sectionState[3]=uint32_t(directoryWords);
        if(cacheDirectory&&!view.section) {
            // Primary summaries include light coverage. Only a position or
            // range change affects the mask, not lamp colour or intensity.
            ContentKey key;
            key.add(std::as_bytes(std::span(gpu.clip)));
            key.add(std::as_bytes(std::span(gpu.inverseClip)));
            key.add(std::as_bytes(std::span(gpu.eye)));
            key.add(std::as_bytes(std::span(gpu.frame)));
            if(frame.primaryRegion.summaries)for(uint32_t i=0;i<gpu.frame[3];++i) {
                key.add(std::as_bytes(std::span(gpu.lights[i][0]).first<3>()));
                key.add(std::as_bytes(std::span(&gpu.lights[i][1][3],1)));
            }
            key.add(std::as_bytes(std::span(gpu.sectionState)));
            key.add(std::as_bytes(std::span(inputs)));
            for(const auto& shape:shapeOrder)key.add(std::as_bytes(std::span(&shape.first,1)));
            key.add(std::as_bytes(std::span(&frame.primaryRegion,1)));
            frame.primaryKey=key;
            // The probe shader traces in world space. Neither the camera clip
            // matrices nor motion history affect this trace. Preserve instance
            // order, live page content and query layout (including LOD).
            ContentKey transport;
            transport.add(std::as_bytes(std::span(gpu.sectionState)));
            transport.add(std::as_bytes(std::span(gpu.frame).last<2>()));
            for(size_t i=0;i<inputs.size();++i){
                const auto& input=inputs[i];
                transport.add(std::as_bytes(std::span(&shapeOrder.at(i).first,1)));
                transport.add(std::as_bytes(std::span(input.pose)));
                transport.add(std::as_bytes(std::span(input.inversePose)));
                transport.add(std::as_bytes(std::span(input.originCell)));
                transport.add(std::as_bytes(std::span(input.dimensions)));
                transport.add(std::as_bytes(std::span(input.flags)));
                transport.add(std::as_bytes(std::span(input.glassAbsorption)));
                transport.add(std::as_bytes(std::span(input.glassOptics).first<1>()));
            }
            frame.probeInputs=transport;
        }
        std::memcpy(slot().solidInstances->mapped,&gpu,sizeof(gpu));
        std::memcpy(static_cast<std::byte*>(slot().solidInstances->mapped)+sizeof(gpu),inputs.data(),inputs.size()*sizeof(SolidInstanceInput));
        auto* mappedDirectory=static_cast<uint32_t*>(slot().solidDirectory->mapped);
        std::shared_ptr<PublishedSolidDirectory> nextDirectory;
        if(cacheDirectory&&!reuseDirectory) {
            nextDirectory=std::make_shared<PublishedSolidDirectory>();
            nextDirectory->shapesInSceneOrder=std::move(shapeOrder);
            nextDirectory->terrain=frame.residency;
            nextDirectory->activeSlots=demand.workingSlots;
            nextDirectory->layered=frame.layered;
            nextDirectory->dormant=frame.dormant;
            nextDirectory->words.resize(directoryWords);
            nextDirectory->displayTable=displayTable;
            nextDirectory->brickBounds=brickBounds;
            frame.publishedDirectory=nextDirectory;
        }
        auto* directory=nextDirectory?nextDirectory->words.data():mappedDirectory;
        size_t displayEntry=baseEntries+displayTable;
        size_t compactEntry=displayEntry+displayChunks;
        const auto offset=[&](const ContentKey& key,size_t dst)->uint32_t {
            if(frame.residency)if(auto it=frame.residency->ids.find(key);it!=frame.residency->ids.end()){
                frame.residency->patches.push_back({uint32_t(dst),it->second});
                return 0; // GPU resolves this address before query dispatch
            }
            if(frame.layered&&immutableTerrain)
                if(auto it=immutableTerrain->ids.find(key);it!=immutableTerrain->ids.end())
                    return (immutableTerrain->base+it->second)*NativeSolidPage::cellCount;
            return (frame.layered?solidSlots:frame.solidSlots).at(key).index*NativeSolidPage::cellCount;
        };
        for(size_t index=0;index<references.size();++index) {
            const auto& ref=references[index];
            const auto* keys=ref.dense;
            directory[index]=keys?offset(keys->front(),index):UINT32_MAX;
            if(ref.compact) {
                // The high bit selects a compact header in this directory.
                // Cell records still use the shared slot address space.
                directory[index]=0x80000000u|uint32_t(compactEntry);
                directory[compactEntry++]=offset(*ref.compactKey,compactEntry)+ref.compact->offset;
                compactEntry=size_t(std::copy(ref.compact->masksAndRanks.begin(),ref.compact->masksAndRanks.end(),
                    directory+compactEntry)-directory);
            }
            if(displayTable) {
                directory[references.size()+index]=UINT32_MAX;
                if(keys&&keys->size()>1) {
                    directory[references.size()+index]=uint32_t(displayEntry);
                    for(size_t chunk=1;chunk<keys->size();++chunk)
                        directory[displayEntry++]=offset((*keys)[chunk],displayEntry);
                }
            }
        }
        if(brickBounds&&!reuseDirectory) {
            for(size_t i=0;i<references.size();++i) {
                const auto* page=references[i].page;
                const auto bounds=page?solidReferences.at(page).bounds:0xffffffu;
                directory[brickBounds+i]=bounds;
                nextDirectory->heightBricks+=uint32_t((bounds>>24)!=0);
            }
            for(const auto& input:inputs) {
                const auto& d=input.dimensions;
                const std::array dims{(d[0]+7)/8,(d[1]+7)/8,(d[2]+7)/8};
                const size_t count=size_t(dims[0])*dims[1]*dims[2];
                detail::emptyBrickRuns({directory+d[3],count},{directory+brickBounds+d[3],count},dims);
            }
        }
        if(frame.publishedDirectory)stats.terrainHeightBricks=frame.publishedDirectory->heightBricks;
        if(hotDirectory&&frame.publishedDirectory->terrain) {
            // Non-coherent atoms can straddle the changing suffix.
            slot().solidDirectory->invalidate();
            stats.modelDevicePages=frame.publishedDirectory->terrain->models;
            stats.terrainDevicePages=uint32_t(frame.publishedDirectory->terrain->ids.size())-stats.modelDevicePages;
        }
        if(frame.publishedDirectory&&!hotDirectory)std::memcpy(mappedDirectory,frame.publishedDirectory->words.data(),directoryWords*sizeof(uint32_t));
        if(!hierarchy.empty())std::memcpy(mappedDirectory+directoryWords,hierarchy.data(),hierarchy.size_bytes());
        if(suffixWords) {
            if(frame.terrainPlan.deviceCapacity)prepareChartResidency(frame,uint32_t(textureTable));
            else frame.terrainPlan.writeMapping(mappedDirectory+textureTable);
            std::fill_n(mappedDirectory+textureTable+frame.terrainPlan.mappingWords(),TerrainPool::feedbackWords,0u);
        }
        slot().solidInstances->flush();slot().solidDirectory->flush();
        if(frame.publishedDirectory&&frame.publishedDirectory->terrain)
            stats.brickPartitions=frame.publishedDirectory->terrain->groups();
        if(!hotDirectory&&frame.publishedDirectory&&frame.publishedDirectory->terrain)
            prepareTerrainResidency(frame,stats,reuseDirectory);
        const auto firstRange=banked&&!frame.privateBricks?solidBankBytes:pool.size;
        const std::array binding{
            VkDescriptorBufferInfo{slot().solidInstances->buffer,0,frame.solidInstanceBytes},
            VkDescriptorBufferInfo{slot().solidDirectory->buffer,0,frame.solidDirectoryBytes},
            VkDescriptorBufferInfo{pool.buffer,0,firstRange},
            VkDescriptorBufferInfo{solidHits->buffer,0,frame.solidHitBytes},
            frame.privateBricks?VkDescriptorBufferInfo{frame.privateBricks->buffer,0,frame.privateBricks->size}:
                VkDescriptorBufferInfo{pool.buffer,firstRange,pool.size-firstRange}};
        const std::array primary{binding[0],binding[1],binding[2],binding[3],frame.visibility,binding[4]};
        solidCompute->update(0,{},std::span(primary).first(primary.size()-size_t(!banked)));
        const VkDeviceSize lightingBytes=solidProbeDataBytes+frame.solidSunBytes;
        if(reuseDirectory&&frame.solarKey&&(!solidProbesInitialized||frame.solarKey!=lastSolarKey)) {
            for(auto& [_,peer]:inactiveViews) {
                if(!peer.solidProbesInitialized||peer.lastSolarKey!=frame.solarKey||
                   peer.solidProbeAnchor!=scene.anchor||peer.solidProbeRevision>scene.revision||
                   peer.solidProbeTick>scene.tick||!peer.solidProbeData||peer.solidProbeData->size<lightingBytes)continue;
                std::swap(static_cast<ProbeBank&>(*this),static_cast<ProbeBank&>(peer));
                break;
            }
        }
        // A cold camera may inherit world-space transport from a different
        // projection. Copy-on-first-use keeps the donor writable on later
        // frames. Never transfer the view-dependent screen visibility suffix.
        if(!solidProbesInitialized&&reuseDirectory&&!inactiveViews.empty()) {
            const ProbeBank* donor=nullptr;
            size_t best=0;
            for(const auto& [_,peer]:inactiveViews) {
                if(!peer.solidProbesInitialized||!peer.solidProbeData||peer.solidProbeAnchor!=scene.anchor||
                   peer.solidProbeRevision!=scene.revision||peer.solidProbeTick>scene.tick)continue;
                size_t overlap=0;
                for(const auto& key:peer.previousSolidProbeKeys)if(key[3]==1) {
                    bool inside=true;
                    for(unsigned i=0;i<3;++i) {
                        const auto offset=key[i]-std::floor(header.eye[i]/solidProbeSpacing);
                        inside&=offset>=-solidProbeDimensions[i]/2&&offset<solidProbeDimensions[i]/2;
                    }
                    overlap+=inside;
                }
                if(overlap>best){donor=&peer;best=overlap;}
            }
            if(donor) {
                static_cast<ProbeBank&>(*this)=*donor;
                frame.previousProbeBacking=std::move(solidProbeData);
                lastSolarKey.reset();
            }
        }
        if(!solidProbeData||solidProbeData->size<lightingBytes) {
            if(solidProbesInitialized&&solidProbeData&&stats.qualityBudgetMs>0)
                frame.previousProbeBacking=solidProbeData;
            solidProbeData=std::make_shared<Buffer>(device,memory,lightingBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT,false);
            solidProbesInitialized=bool(frame.previousProbeBacking);
            lastSolarKey.reset();
        }
        frame.lightingBacking=solidProbeData;
        frame.reuseSolar=solidProbesInitialized&&reuseDirectory&&frame.solarKey&&frame.solarKey==lastSolarKey;
        stats.solarCacheHit=frame.reuseSolar;
        stats.materialFitReused=frame.reuseSolar&&stats.materialFitBytes;
        stats.pointVisibilityReused=frame.reuseSolar&&stats.pointVisibilityBytes;
        prepareSolidProbes(scene,header,frame,stats,binding);
        if(frame.solidSunBytes) {
            frame.receiver.range=frame.solarRange;
            frame.receiverClip=gpu.clip;
            const auto stride=5u+lampCount;
            const auto bytes=VkDeviceSize(stride)*sizeof(uint32_t)*extent.width*extent.height;
            if(bytes>properties.limits.maxStorageBufferRange||2*bytes>std::min<uint64_t>(192ull<<20,memory.cacheBudget()/4))
                frame.receiverKey.reset();
            if(frame.receiverKey&&!frame.reuseSolar) {
                if(reuseDirectory&&lastReceiverKey==frame.receiverKey&&receiverHistory&&receiverHistory->size>=bytes) {
                    frame.receiverRead=receiverHistory;
                    frame.receiver.previousClip=lastReceiverClip;
                    frame.receiver.valid=1;
                    stats.receiverHistoryEligible=true;
                }
                frame.receiver.stride=stride;
                frame.receiverWrite=receiverSpare&&receiverSpare->size>=bytes?receiverSpare:
                    std::make_shared<Buffer>(device,memory,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,false);
            }
            if(frame.receiverKey)stats.receiverHistoryBytes=(receiverHistory?receiverHistory->size:0)+
                (frame.receiverWrite?frame.receiverWrite->size:(receiverSpare?receiverSpare->size:0));
            const auto slotInfo=[&](const auto& bank) {
                return bank?VkDescriptorBufferInfo{bank->buffer,0,bytes}:binding[0];
            };
            const std::array sunBindings{binding[0],binding[1],binding[2],binding[3],
                VkDescriptorBufferInfo{solidProbeData->buffer,0,lightingBytes},
                slotInfo(frame.receiverRead),slotInfo(frame.receiverWrite),binding[4]};
            solidSunCompute->update(0,{},std::span(sunBindings).first(sunBindings.size()-size_t(!banked)));
            if(stats.glassVisibilityBytes&&!frame.reuseSolar) {
                if(!paneLightCompute) {
                    const auto code=banked?std::span<const uint32_t>(native_voxel_solid_pane_comp_banked):
                                           std::span<const uint32_t>(native_voxel_solid_pane_comp);
                    paneLightCompute=std::make_unique<VulkanComputeDispatch>(device,code,
                        std::span(solidProbeBindings).first(solidProbeBindings.size()-size_t(!banked)),1,sizeof(float));
                }
                const std::array panes{binding[0],binding[1],binding[2],binding[3],sunBindings[4],binding[4]};
                paneLightCompute->update(0,{},std::span(panes).first(panes.size()-size_t(!banked)));
            }
        }
        frame.solidSet=allocateSet(solidReadLayout);
        const std::array buffers{binding[3],binding[0],binding[1],binding[2],
            VkDescriptorBufferInfo{solidProbeData->buffer,0,lightingBytes},binding[4]};
        std::array<VkWriteDescriptorSet,buffers.size()> writes;
        const auto active=uint32_t(writes.size()-size_t(!banked));
        for(uint32_t index=0;index<active;++index)
            writes[index]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,frame.solidSet,
                index,0,1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&buffers[index],nullptr};
        vkUpdateDescriptorSets(device,active,writes.data(),0,nullptr);
    }

    VkDescriptorSet prepareSolidColor(PreparedFrame& frame,NativeVoxelFrame& stats,
        std::vector<std::shared_ptr<const std::vector<uint32_t>>> sources,uint32_t count,uint32_t maximumEdge) {
        if(!count) {
            solidColorSources.clear();
            solidColorAtlas={};
            if(!frame.terrainPool)return frame.skySet;
        }
        if(sources!=solidColorSources) {
            const uint32_t blocks=count/4u;
            const uint32_t blockColumns=std::min(blocks,maximumEdge/2u);
            NativeTexturePage atlas;
            atlas.width=8u*blockColumns;
            atlas.height=8u*((blocks+blockColumns-1u)/blockColumns);
            atlas.encoding=NativeTextureEncoding::Srgb;
            atlas.maximumMipLevels=1;
            atlas.rgba.resize(size_t(atlas.width)*atlas.height*4);
            uint32_t tile=0;
            for(const auto& texels:sources) {
                for(size_t base=0;base<texels->size();base+=NativeSolidInstance::texelsPerTile,++tile) {
                    const uint32_t block=tile/4u,quadrant=tile%4u;
                    const auto x=8u*(block%blockColumns)+4u*(quadrant%2u);
                    const auto y=8u*(block/blockColumns)+4u*(quadrant/2u);
                    const auto first=size_t(y)*atlas.width+x;
                    for(size_t row=0;row<4;++row)
                        std::memcpy(atlas.rgba.data()+4*(first+row*atlas.width),
                            texels->data()+base+4*row,4*sizeof(uint32_t));
                }
                tile=(tile+3u)&~3u;
            }
            solidColorAtlasKey=textureKey(atlas);
            solidColorAtlas=std::move(atlas);
            solidColorSources=std::move(sources);
        }
        const auto set=allocateSet(materialLayout);
        std::array<VkDescriptorImageInfo,2> info{};
        std::array<VkWriteDescriptorSet,2> writes{};
        std::array<VkCopyDescriptorSet,4> defaults{};
        uint32_t updated=0,copied=0;
        for(uint32_t i=0;i<4;++i) {
            if((i==0&&count)||(i==3&&frame.terrainPool)) {
                const auto* texture=i==0?&prepareTexture(frame,stats,solidColorAtlasKey,solidColorAtlas):nullptr;
                info[updated]={texture&&!texture->filtered?nearestSampler:linearSampler,
                    texture?texture->image->view:frame.terrainPool->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                writes[updated]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,i,0,1,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&info[updated],nullptr,nullptr};
                ++updated;
            } else defaults[copied++]={VK_STRUCTURE_TYPE_COPY_DESCRIPTOR_SET,nullptr,frame.skySet,i,0,set,i,0,1};
        }
        vkUpdateDescriptorSets(device,updated,writes.data(),copied,defaults.data());
        return set;
    }

    GeometryEntry& uploadGeometry(PreparedFrame& frame,NativeVoxelFrame& stats,const ContentKey& key,
                                         const NativeGeometryPage& page,const Bounds& bounds) {
        const auto vertices=std::as_bytes(std::span(page.vertices)),indices=std::as_bytes(std::span(page.indices));
        const auto indexOffset=alignTo(vertices.size(),alignof(uint32_t));
        const auto bytes=indexOffset+indices.size();
        auto physical=sharedAsset(frame,key,{GpuSharedPage::Kind::Geometry,0,0,1,VK_FORMAT_UNDEFINED,bytes});
        auto buffer=physical?std::make_unique<GeometrySlice>(std::make_shared<GeometrySlab>(device,bytes,physical),0,bytes,UINT64_MAX):
            geometryPool.allocate(device,memory,bytes,queued?frames[head].pending->stats.serial:0);
        if(physical&&physical->published()){
            stats.pageUploadBytesSaved+=bytes;
            return frame.newGeometry.emplace(key,GeometryEntry{std::move(buffer),bounds,indexOffset,uint32_t(page.indices.size())}).first->second;
        }
        const auto handle=buffer->slab->storage.buffer;
        appendUpload(frame,vertices,handle,buffer->offset,nullptr,true);
        appendUpload(frame,indices,handle,buffer->offset+indexOffset,nullptr,true);
        ++stats.uploadedGeometryPages;
        stats.geometryUploadBytes+=vertices.size()+indices.size();
        return frame.newGeometry.emplace(key,GeometryEntry{std::move(buffer),bounds,indexOffset,uint32_t(page.indices.size())}).first->second;
    }

    static std::string assetIdentity(const ContentKey& key){
        return std::to_string(key.digest)+"-"+std::to_string(key.second);
    }
    GpuSharedPage::Ptr sharedAsset(PreparedFrame& frame,const ContentKey& key,const GpuSharedPage::Layout& layout){
        if(!memory.hub||productsLink||memory.pressure||!memory.hub->sharedPages()||layout.bytes<GpuComputeHub::minimumAssetBytes)return {};
        // Keep the initial scene and large immutable pages discoverable by
        // later viewers. Creating an exportable allocation and Unix endpoint
        // per small LOD page costs more than the DMA when there is no peer.
        // Do not bypass an outstanding import or alter multi-client policy.
        if(!frame.computeFrame.cold&&memory.clients<=1&&layout.bytes<(2u<<20)&&
           frame.computeFrame.prefetch.empty())return {};
        return memory.hub->assetPage(frame.computeFrame,assetIdentity(key),layout);
    }

    TextureEntry allocateTexture(const NativeTexturePage& page,PreparedFrame* frame=nullptr,const ContentKey* key=nullptr) {
        const auto format=textureFormat(page.encoding);
        VkFormatProperties features{};
        vkGetPhysicalDeviceFormatProperties(adapter.physical,format,&features);
        constexpr auto required=VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT|VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        if(page.width>properties.limits.maxImageDimension2D||page.height>properties.limits.maxImageDimension2D||
           (features.optimalTilingFeatures&required)!=required)
            throw std::runtime_error("native voxel texture format or extent is unsupported by this device");
        constexpr auto mipFeatures=VK_FORMAT_FEATURE_BLIT_SRC_BIT|VK_FORMAT_FEATURE_BLIT_DST_BIT|
            VK_FORMAT_FEATURE_TRANSFER_SRC_BIT|VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT;
        const bool linear=(features.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)!=0;
        const uint32_t deviceLevels=(features.optimalTilingFeatures&mipFeatures)==mipFeatures?
            uint32_t(std::bit_width(std::max(page.width,page.height))):1u;
        const uint32_t levels=page.maximumMipLevels?std::min(deviceLevels,page.maximumMipLevels):deviceLevels;
        const VkImageUsageFlags usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT|
            (levels>1?VK_IMAGE_USAGE_TRANSFER_SRC_BIT:0);
        if(frame&&key){
            const auto kind=frame->terrainBindings.contains(*key)?GpuSharedPage::Kind::Terrain:GpuSharedPage::Kind::Texture;
            if(auto physical=sharedAsset(*frame,*key,{kind,page.width,page.height,levels,format,page.rgba.size()}))
                return {std::make_unique<Image>(device,VkExtent2D{page.width,page.height},levels,std::move(physical)),linear,++textureIncarnation};
        }
        auto image=std::make_unique<Image>(device,memory,VkExtent2D{page.width,page.height},format,usage,
            VK_IMAGE_ASPECT_COLOR_BIT,levels,0,true);
        return {std::move(image),linear,++textureIncarnation};
    }

    struct Promotion {TextureEntry page;uint32_t rows=0;};

    // Keep partial images out of descriptor tables. The owner commits row
    // cursors only after submission. All strips use the same graphics queue.
    void streamOrtho(const NativeVoxelScene& scene,std::span<const DrawDemand> demand,
                     PreparedFrame& frame,NativeVoxelFrame& stats,uint64_t geometryBytes) {
        const size_t limit=stats.qualityBudgetMs<=0?8u<<20:
            (std::array<size_t,3>{6,8,10}[stats.passTiers[PassQ::Ground]]<<20);
        // Share the staging allowance with geometry. Mandatory coarse pages
        // may exceed it, but never stack speculative promotion on such a cut.
        size_t remaining=std::min<uint64_t>(limit,(12u<<20)-std::min<uint64_t>(12u<<20,geometryBytes));
        // Limit optional strip copies under sustained GPU pressure. Keep
        // parent pages visible and always allow forward progress on a large
        // page. A 1 ms quality sentinel must not starve streaming indefinitely.
        if(stats.qualityBudgetMs>0&&filteredGpuMs>0.) {
            const double target=std::max(16.,double(stats.qualityBudgetMs));
            const double scale=std::clamp(1.25-filteredGpuMs/target*.5,.33,1.);
            remaining=std::min<size_t>(remaining,size_t(limit*scale));
        }
        // Only charge cold draws that can actually bind a texture. Charging
        // invisible pages here can otherwise starve an entire fixed view.
        std::vector<uint8_t> classified(scene.textures.size());
        std::vector<float> priority(scene.textures.size());
        for(const auto& item:scene.orthoCovers)if(item.index!=UINT32_MAX)classified.at(item.index)=1;
        for(size_t i=0;i<demand.size();++i) {
            const auto& draw=scene.draws[i];
            if(!demand[i].cameraCandidate&&!(demand[i].shadowMask&&draw.surface[3]>0.f))continue;
            if(draw.texture!=noTexture)priority[draw.texture]=std::max(priority[draw.texture],demand[i].projectedRadius);
            for(auto index:{draw.texture,draw.normalTexture,draw.surfaceTexture,draw.emissiveTexture}) {
                if(index==noTexture||classified[index]>=2)continue;
                const bool managed=classified[index]==1;
                classified[index]=2;
                if(managed)continue;
                const auto& page=scene.textures[index];
                if(!textures.contains(textureReferences.at(page.get()).second))
                    remaining-=std::min(remaining,page->rgba.size());
            }
        }
        VkDeviceSize pending=0;
        for(const auto& [key,job]:promotions)pending+=job.page.image->bytes;
        std::set<ContentKey> accepted;
        // Sort logical pages, not draws. Complete partial transfers first at
        // comparable coverage. A missing page stays on its own parent cover.
        std::vector<size_t> order;
        for(size_t i=0;i<scene.orthoCovers.size();++i){
            const auto index=scene.orthoCovers[i].index;
            if(index==UINT32_MAX||classified[index]!=2)continue;
            order.push_back(i);
            if(stats.qualityBudgetMs>0){
                const auto key=textureReferences.at(scene.textures[index].get()).second;
                if(promotions.contains(key))priority[index]*=1.5f;
            }
        }
        if(stats.qualityBudgetMs>0)std::stable_sort(order.begin(),order.end(),[&](auto a,auto b){
            return priority[scene.orthoCovers[a].index]>priority[scene.orthoCovers[b].index];
        });
        for(auto item:order) {
            const auto& [index,cover]=scene.orthoCovers[item];
            const auto& page=*scene.textures.at(index);
            const auto key=textureReferences.at(&page).second;
            if(textures.contains(key)||accepted.contains(key))continue;
            auto it=promotions.find(key);
            if(it==promotions.end()&&page.rgba.size()<=remaining) {
                remaining-=page.rgba.size();
                accepted.insert(key);
                continue;
            }
            if(!cover||!page.height||page.rgba.empty()||page.rgba.size()%page.height)
                throw std::invalid_argument("invalid streaming ortho cover");
            if(cover->encoding!=page.encoding)throw std::invalid_argument("terrain mip encoding mismatch");
            if(!textureReferences.contains(cover.get())) {
                validateNativeTexturePage(*cover);
                textureReferences.emplace(cover.get(),std::pair{std::weak_ptr(cover),textureKey(cover)});
            }
            if(frame.covers.emplace(index,cover.get()).second)++stats.terrainCoversBound;
            if(frame.nextRows.contains(key))continue;
            const size_t stride=page.rgba.size()/page.height;
            if(remaining<stride)continue;
            if(it==promotions.end()) {
                if(pending&&pending+page.rgba.size()>(128ull<<20))continue;
                it=promotions.emplace(key,Promotion{allocateTexture(page)}).first;
                pending+=it->second.page.image->bytes;
            }
            auto& job=it->second;
            const auto count=uint32_t(std::min<size_t>(page.height-job.rows,remaining/stride));
            const auto bytes=std::as_bytes(std::span(page.rgba)).subspan(job.rows*stride,count*stride);
            appendUpload(frame,bytes,VK_NULL_HANDLE,0,job.page.image.get());
            auto& u=frame.uploads.back();
            u.onTransfer=false;
            u.firstRow=job.rows;
            u.rowCount=count;
            frame.nextRows.emplace(key,job.rows+count);
            remaining-=bytes.size();
            stats.terrainStripBytes+=bytes.size();
            stats.textureUploadBytes+=bytes.size();
            if(job.rows+count==page.height)++stats.uploadedTexturePages;
        }
    }

    const TextureEntry& prepareTexture(PreparedFrame& frame,NativeVoxelFrame& stats,const ContentKey& key,
                                       const NativeTexturePage& page) {
        frame.touchedTextures.insert(key);
        if(const auto active=textures.find(key);active!=textures.end())return active->second;
        if(const auto pending=frame.newTextures.find(key);pending!=frame.newTextures.end())return pending->second;
        auto entry=allocateTexture(page,&frame,&key);
        if(entry.image->available()){
            stats.pageUploadBytesSaved+=page.rgba.size();
            return frame.newTextures.emplace(key,std::move(entry)).first->second;
        }
        appendUpload(frame,std::as_bytes(std::span(page.rgba)),VK_NULL_HANDLE,0,entry.image.get());
        ++stats.uploadedTexturePages;
        stats.textureUploadBytes+=page.rgba.size();
        return frame.newTextures.emplace(key,std::move(entry)).first->second;
    }

    VkDescriptorSet prepareMaterial(PreparedFrame& frame,NativeVoxelFrame& stats,const NativeVoxelScene& scene,
        const std::array<uint32_t,4>& indices,bool terrain=false,bool detailedGround=false) {
        std::array<const NativeTexturePage*,4> pages;
        const bool anisotropic=terrain&&(detailedGround||stats.passTiers[PassQ::Ground])&&terrainDetailSampler!=VK_NULL_HANDLE;
        MaterialKey key{{},uint8_t(terrain?(anisotropic?2:1):0)};
        auto& textures=key.first;
        for(unsigned i=0;i<pages.size();++i) {
            if(indices[i]==noTexture) {
                pages[i]=&fallbackTexture(i);
                textures[i]=textureKey(*pages[i]);
            } else {
                pages[i]=frame.texture(scene,indices[i]);
                textures[i]=textureReferences.at(pages[i]).second;
            }
        }
        if(const auto material=frame.materials.find(key);material!=frame.materials.end())return material->second;

        const auto set=allocateSet(materialLayout);
        std::array<VkDescriptorImageInfo,4> images;
        std::array<VkWriteDescriptorSet,4> writes;
        for(uint32_t i=0;i<pages.size();++i) {
            if(terrain&&indices[i]!=noTexture)frame.terrainBindings.insert(textures[i]);
            const auto& texture=prepareTexture(frame,stats,textures[i],*pages[i]);
            const auto groundSampler=i==0&&anisotropic?terrainDetailSampler:terrainSampler;
            const auto sampler=terrain?(texture.filtered?groundSampler:terrainNearestSampler):
                (texture.filtered?linearSampler:nearestSampler);
            images[i]={sampler,texture.image->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,set,i,0,1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                &images[i],nullptr,nullptr};
        }
        vkUpdateDescriptorSets(device,uint32_t(writes.size()),writes.data(),0,nullptr);
        frame.materials.emplace(key,set);
        return set;
    }

    static VoxelOpaqueCommand makeDraw(const NativeSurfaceDraw& draw,uint32_t index,const GeometryEntry& geometry,
        VkDescriptorSet material,VkPipelineLayout layout) {
        VoxelOpaqueCommand command;
        command.layout=layout;
        command.pushStages=VK_SHADER_STAGE_VERTEX_BIT;
        command.modelView=draw.pose;
        command.sets[1]=material;
        command.setCount=2;
        command.geometry.vertices[0]=geometry.memory->slab->storage.buffer;
        command.geometry.vertexBindings=1;
        command.geometry.indices=geometry.memory->slab->storage.buffer;
        command.geometry.offsets[0]=geometry.memory->offset;
        command.geometry.indexOffset=geometry.memory->offset+geometry.indexOffset;
        command.geometry.range={geometry.indexCount,1,0,0,index};
        return command;
    }

    ScenePageBudget planPageCosts(const NativeVoxelScene& scene,std::span<GeometryReference* const> refs) {
        ScenePageBudget budget;
        budget.geometryToPage.reserve(scene.geometry.size());
        budget.costs.reserve(scene.geometry.size());
        budget.bindings.reserve(scene.geometry.size());
        budget.requests.reserve(scene.draws.size());
        std::unordered_map<ContentKey,uint32_t,SolidKeyHash> unique;
        unique.reserve(scene.geometry.size());
        for(size_t i=0;i<scene.geometry.size();++i) {
            const auto& geometryPage=scene.geometry[i];
            const auto& key=refs[i]->key;
            const auto [found,added]=unique.try_emplace(key,uint32_t(budget.costs.size()));
            budget.geometryToPage.push_back(found->second);
            if(added) {
                const uint64_t bytes=geometryPage->vertices.size()*sizeof(NativeSurfaceVertex)+
                    geometryPage->indices.size()*sizeof(uint32_t);
                const auto foundPage=geometry.find(key);
                budget.bindings.push_back({foundPage!=geometry.end()?&foundPage->second:nullptr});
                budget.costs.push_back({alignTo(bytes,256),bytes,foundPage!=geometry.end()});
            }
        }
        return budget;
    }

    NativeClusterBudget geometryBudget(uint64_t selectedSolidBytes,float targetMs) const {
        uint64_t retained=std::max<uint64_t>(selectedSolidBytes,solidCells?solidCells->size:0);
        VkDeviceSize cold=0;
        const auto charge=[&](const GeometrySlab& slab) {
            retained+=slab.storage.size;
            if(slab.lastDraw&&slab.lastDraw<serial&&serial-slab.lastDraw<=24)
                cold+=slab.storage.size;
        };
        for(const auto& [key,entry]:geometry)if(entry.memory->mask==UINT64_MAX)
            charge(*entry.memory->slab);
        for(const auto& ref:geometryPool.slabs)if(auto slab=ref.lock())charge(*slab);
        for(const auto& [key,entry]:textures) {
            retained+=entry.image->bytes;
            if(entry.terrain&&entry.projected&&entry.lastUsed<serial&&serial-entry.projected<=48)
                cold+=entry.image->bytes;
        }
        retained-=std::min(cold,memory.returnCache);
        if(cloudTemporal)retained+=cloudTemporal->transportBytes();
        if(cloudRayQueue)retained+=cloudRayQueue->size;
        const auto budget=memory.cacheBudget();
        const auto nominal=std::clamp<uint64_t>(budget/24,4u<<20,24u<<20);
        // Reserve headroom for rendering during sustained overload. Mandatory
        // coverage still wins and a single large promotion must make progress.
        auto upload=nominal;
        if(targetMs>0.f&&filteredGpuMs>targetMs&&promotionStalls<3)
            upload=uint64_t(nominal*std::clamp(double(targetMs)/filteredGpuMs,.25,1.));
        return {budget-std::min<uint64_t>(budget,retained),upload};
    }

    void prepareSpatial(PreparedFrame& frame,NativeVoxelFrame& stats) {
        auto& f=slot();
        const auto data=spatial.gpuPackets();
        const auto groups=(stats.spatialLeaves+63u)/64u;
        if(data.size_bytes()>properties.limits.maxStorageBufferRange||groups>properties.limits.maxComputeWorkGroupCount[0])
            throw std::length_error("spatial packets exceed Vulkan dispatch limits");
        if(!spatialCompute) {
            constexpr std::array bindings{solidComputeBindings[0],solidComputeBindings[1],solidComputeBindings[2]};
            spatialCompute=std::make_unique<VulkanComputeDispatch>(device,native_voxel_spatial_comp,bindings,1,2*sizeof(NativeMatrix));
        }
        const bool replaced=!f.spatialNodes||f.spatialNodes->size<data.size_bytes();
        if((replaced&&!f.lastSpatial)||!f.spatialCoverage||f.spatialCoverage->size<stats.spatialLeaves*sizeof(uint32_t))
            f.projected.reset();
        frame.spatialEpoch=spatial.generation();
        // Only the immutable world-space packets can be shared. Visibility
        // masks, camera cuts and the history of each view remain private.
        if(dynamicSharing()&&data.size_bytes()&&data.size_bytes()<=4u*1024*1024){
            if(f.lastSpatial&&f.snapshotEpoch==frame.spatialEpoch){
                frame.spatialProduct=f.lastSpatial.retain();
            }else{
                frame.spatialNext.assign(data.begin(),data.end());
                ContentKey content;
                content.add(std::as_bytes(data));
                compute::Key key{"spatial-v1/"+assetIdentity(content)};
                GpuSharedPage::Ptr page;
                if(!contextOwner->computed.contains(key))
                    page=memory.hub->assetPage(frame.computeFrame,key.value,
                        {GpuSharedPage::Kind::SpatialIndex,0,0,1,VK_FORMAT_UNDEFINED,data.size_bytes()});
                frame.spatialProduct=contextOwner->computed.acquire<Buffer>(std::move(key),
                    "spatial.std430/"+std::to_string(data.size_bytes()),[&]{
                        if(page)return std::make_unique<Buffer>(device,data.size_bytes(),page);
                        return std::make_unique<Buffer>(device,memory,data.size_bytes(),
                            VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT,false);
                    },3,!page);
                if(page&&page->published()&&frame.spatialProduct.needsCompute()){
                    if(page->replica())frame.spatialProduct.prepared();else frame.spatialProduct.submitted();
                }
            }
            if(frame.spatialProduct.needsCompute()){
                // A moved instance updates only dirty ancestors and leaves.
                // Copy contiguous unchanged runs on the device, without
                // uploading or reading back the previous GPU packet.
                const size_t stride=sizeof(data.front());
                auto unchanged=[&](size_t k){
                    return f.lastSpatial&&k<f.spatialSnapshot.size()&&
                        !std::memcmp(&data[k],&f.spatialSnapshot[k],stride);
                };
                for(size_t i=0;i<data.size();){
                    const bool keep=unchanged(i);
                    const auto start=i++;
                    while(i<data.size()&&unchanged(i)==keep)++i;
                    auto& ranges=keep?frame.spatialCopies:frame.spatialWrites;
                    ranges.push_back({start*stride,start*stride,(i-start)*stride});
                    if(!keep)stats.spatialUploadBytes+=(i-start)*stride;
                }
                if(frame.spatialCopies.size()+frame.spatialWrites.size()>256){
                    frame.spatialCopies.clear();
                    frame.spatialWrites={{0,0,data.size_bytes()}};
                    stats.spatialUploadBytes=data.size_bytes();
                }
                if(!frame.spatialCopies.empty()){
                    frame.spatialSource=f.lastSpatial.retain();
                    frame.computeFrame.batch.use(frame.spatialSource.get<Buffer>().physical);
                }
            }else stats.adoptedSpatialBytes=data.size_bytes();
            frame.computeFrame.batch.use(frame.spatialProduct.get<Buffer>().physical);
        }else{
            ensureBuffer(f.spatialNodes,data.size_bytes(),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            stats.spatialUploadBytes=f.gpuScene.publishNodes(f.spatialNodes->mapped,data,frame.spatialEpoch,replaced);
            if(stats.spatialUploadBytes)f.spatialNodes->flush();
        }
        ensureBuffer(f.spatialCoverage,stats.spatialLeaves*sizeof(uint32_t),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        frame.visibility={f.spatialCoverage->buffer,0,stats.spatialLeaves*sizeof(uint32_t)};

    }

    VkBuffer spatialBuffer(const PreparedFrame& frame)const{
        return frame.spatialProduct?frame.spatialProduct.get<Buffer>().buffer:slot().spatialNodes->buffer;
    }
    static FrameSlot::VisibilityKey visibilityKey(const PreparedFrame& frame) {
        return {frame.spatialEpoch,frame.demandClip,frame.guardClip,frame.demandShadows,frame.demandError,
                frame.demandExtent.width,frame.demandExtent.height,uint32_t(frame.clusters.size())};
    }

    void bindClusterSlots(PreparedFrame& frame) {
        if(frame.clusters.empty())return;
        const auto count=uint32_t(frame.clusters.size());
        const auto outputSize=NativeGpuClusters::commandBytes(count);
        auto& clusterIndirect=slot().clusterIndirect;
        if(!clusterIndirect||clusterIndirect->size<outputSize)clusterIndirect=std::make_unique<Buffer>(device,memory,
            outputSize,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,false);
        for(const auto& [position,offset]:frame.indirectBindings) {
            auto& range=frame.opaque[position].geometry;
            range.indirect=clusterIndirect->buffer;
            range.indirectOffset=offset;
        }
    }

    void publishClusterCommands(PreparedFrame& frame,float pixelError,NativeVoxelFrame& stats) {
        if(frame.clusters.empty())return;
        const auto count=uint32_t(frame.clusters.size());
        auto& clusterIndirect=slot().clusterIndirect;
        const auto inputSize=NativeGpuClusters::inputBytes(count);
        const bool replaced=!slot().clusterInput||slot().clusterInput->size<inputSize;
        ensureBuffer(slot().clusterInput,inputSize,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        stats.clusterUploadBytes=slot().gpuScene.publishClusters(slot().clusterInput->mapped,frame.clusters,replaced);
        if(stats.clusterUploadBytes) {
            slot().projected.reset();
            slot().clusterInput->flush();
        }
        if(!stats.clusterUploadBytes&&slot().projected==visibilityKey(frame))
            stats.gpuCommandsReused=true;
        else gpuClusters->bindFrame(slot().clusterInput->buffer,clusterIndirect->buffer,frame.visibility,count,extent,pixelError,frame.demandClip,stats.gpuCountedSlots!=0);
        stats.gpuClusterCandidates=count;
        stats.gpuIndirectSlots=uint32_t(frame.indirectBindings.size());
    }

    struct FrameJob {
        std::future<void> task;
        ~FrameJob(){if(task.valid())task.wait();}
        void join(){if(task.valid())task.get();}
    };

    void prepare(const NativeVoxelScene& scene,const NativeVoxelView& view,const GpuHeader& header,
                 const NativeDirectionalShadow& shadow,NativeVoxelFrame& stats,PreparedFrame& frame,FrameJob& uploads,const CompletionSink& sink,DisplaySelection* selection) {
        frame.computeFrame.cold=stats.serial==1;
        frame.computeFrame.replicaBudget=memory.quality.replicaBytes;
        beginProducts(frame,header,scene.timeSeconds);
        CpuStageClock pageIndexClock(profileCpuStages);
        std::erase_if(geometryReferences,[](const auto& entry){return entry.second.first.expired();});
        std::erase_if(textureReferences,[](const auto& entry){return entry.second.first.expired();});
        // Workers only read the immutable snapshot. The owner publishes the
        // completed keys in source order, including on a camera cut.
        std::vector<size_t> newGeometry,newTextures;
        // Resolve immutable page IDs once. Pointers to unordered_map elements
        // survive rehash; no entry is retired during prepare().
        std::vector<GeometryReference*> indexed(scene.geometry.size());
        for(size_t i=0;i<scene.geometry.size();++i) {
            const auto it=geometryReferences.find(scene.geometry[i].get());
            if(it==geometryReferences.end())newGeometry.push_back(i);
            else indexed[i]=&it->second.second;
        }
        for(size_t i=0;i<scene.textures.size();++i)
            if(!textureReferences.contains(scene.textures[i].get()))newTextures.push_back(i);
        std::vector<GeometryReference> prepared(newGeometry.size());
        std::vector<ContentKey> keys(newTextures.size());
        const auto indexPages=[&](size_t first,size_t end) {
            for(size_t i=first;i<end;++i) {
                if(i<newGeometry.size()) {
                    const auto& page=scene.geometry[newGeometry[i]];
                    validateNativeGeometryPage(*page);
                    prepared[i]={geometryKey(*page),geometryBounds(*page)};
                    // Derive draw-only clusters in the indexing job. Do not
                    // reorder the source geometry or change physical pages.
                    if(page->indices.size()>3*8192)prepared[i].modelRanges=shadowIndexRanges(*page,false);
                } else {
                    const auto j=i-newGeometry.size();
                    const auto& page=scene.textures[newTextures[j]];
                    validateNativeTexturePage(*page);
                    keys[j]=textureKey(page);
                }
            }
        };
        const auto count=newGeometry.size()+newTextures.size();
        if(count>=8)VoxelTaskScheduler::shared().parallelFor(VoxelTaskScheduler::Kind::Voxel,count,indexPages);
        else indexPages(0,count);
        for(size_t i=0;i<newGeometry.size();++i) {
            const auto& page=scene.geometry[newGeometry[i]];
            const auto& entry=prepared[i];
            lighting.publishGeometryKey(page,entry.key.digest,entry.key.second,entry.bounds.low,entry.bounds.high);
            const auto it=geometryReferences.try_emplace(page.get(),std::weak_ptr(page),std::move(prepared[i])).first;
            indexed[newGeometry[i]]=&it->second.second;
        }
        for(size_t i=0;i<newTextures.size();++i) {
            const auto& page=scene.textures[newTextures[i]];
            textureReferences.try_emplace(page.get(),std::weak_ptr(page),keys[i]);
            lighting.publishTextureKey(page,keys[i].digest,keys[i].second);
        }
        // Overlap handle delivery with visibility and lighting. A hint never
        // imports memory, changes the working set or promotes an offscreen page.
        if(memory.clients>1&&memory.hub&&memory.hub->sharedPages()&&!memory.pressure&&!productsLink){
            unsigned requests=0;
            for(auto i:newGeometry){
                if(requests>=32)break;
                const auto& page=*scene.geometry[i];
                const auto bytes=page.vertices.size()*sizeof(page.vertices[0])+page.indices.size()*sizeof(page.indices[0]);
                if(bytes<GpuComputeHub::minimumAssetBytes||geometry.contains(indexed[i]->key))continue;
                memory.hub->prefetchAsset(frame.computeFrame,assetIdentity(indexed[i]->key));
                ++requests;
            }
            for(size_t i=0;i<newTextures.size()&&requests<64;++i){
                if(scene.textures[newTextures[i]]->rgba.size()<GpuComputeHub::minimumAssetBytes||textures.contains(keys[i]))continue;
                memory.hub->prefetchAsset(frame.computeFrame,assetIdentity(keys[i]));
                ++requests;
            }
        }
        // Keys are now immutable. The lighting owner can integrate probes
        // while this thread chooses visibility, geometry and page uploads.
        // Join on all exits before any reference to the input can expire.
        double lightTime=0.;
        FrameJob lightJob;
        const auto updateLighting=[this,&scene,&view,&lightTime,hybrid=stats.hybridLighting] {
            CpuStageClock timer(profileCpuStages);
            lighting.update(scene,view,hybrid);
            lightTime=timer.lap();
        };
        if(scene.draws.size()>=128) {
            if(!lightingWorker)lightingWorker.emplace(1);
            lightJob.task=lightingWorker->submit(VoxelTaskScheduler::Kind::Lighting,updateLighting);
        }
        if(stats.cpuTiming)stats.cpuTiming->pageIndexMs=pageIndexClock.lap();
        // Page accounting only reads the published geometry map. Run it
        // alongside spatial refits and solid admission, then join before
        // the first mutation. FrameJob also joins during exception unwinding.
        ScenePageBudget pages;
        FrameJob costJob;
        const auto account=[&]{pages=planPageCosts(scene,indexed);};
        if(scene.geometry.size()>=256)
            costJob.task=VoxelTaskScheduler::shared().submit(VoxelTaskScheduler::Kind::Voxel,account);
        else account();
        const auto getGeometry=[&](uint32_t index)->GeometryReference& {
            return *indexed.at(index);
        };

        const bool haveShadowLight=header.sunDirection[3]>0.f||std::max({header.sun[0],header.sun[1],header.sun[2]})>0.f;
        CpuStageClock demandClock(profileCpuStages);
        auto demandProjection=view.viewProjection;
        if(gpuClusters)for(size_t column=0;column<4;++column) {
            // A small demand guard permits geometry just outside the view to
            // stream before it is visible. The GPU tests the real frustum.
            demandProjection[4*column]*=.96f;demandProjection[4*column+1]*=.96f;
        }
        const size_t surfaces=scene.draws.size();
        stats.spatialLeaves=uint32_t(surfaces+scene.solids.size());
        spatial.begin(surfaces+scene.solids.size());
        for(size_t i=0;i<surfaces;++i) {
            const auto& draw=scene.draws[i];
            spatial.set(i,getGeometry(draw.geometry).bounds,draw.pose);
        }
        for(size_t i=0;i<scene.solids.size();++i) {
            const auto& solid=scene.solids[i];
            auto high=solid.origin;
            for(size_t axis=0;axis<3;++axis)high[axis]+=solid.cellSize*solid.dimensions[axis];
            spatial.set(surfaces+i,{solid.origin,high},solid.pose);
        }
        stats.spatialRefits=spatial.publish();
        uint32_t fromGpu=0;
        if(feedbackEpoch&&feedbackGuard==demandProjection)fromGpu|=1u;
        else spatial.query(demandProjection,1u);
        if(haveShadowLight)for(size_t i=0;i<header.shadow.size();++i) {
            if(feedbackEpoch&&feedbackShadows[i]==header.shadow[i])fromGpu|=2u<<i;
            else spatial.query(header.shadow[i],2u<<i);
        }
        if(fromGpu)spatial.applyProjection(coverageFeedback,feedbackEpoch,fromGpu);
        stats.gpuProjectionReuses=std::popcount(fromGpu);
        stats.spatialRejected=spatial.rejected();
        const auto solidDemand=planSolidDemand(scene,view,stats);
        if(stats.cpuTiming)stats.cpuTiming->solidDemandMs=demandClock.lap();
        const auto& solidObjects=solidDemand.objects;
        CpuStageClock geometryPlanClock(profileCpuStages);
        const auto errors=[](const NativeSurfaceDraw& draw){return std::array{0.f,draw.lod[0].geometricErrorM,draw.lod[1].geometricErrorM};};
        constexpr VkExtent2D shadowResolution{shadowTileResolution,shadowTileResolution};
        costJob.join();
        std::vector<DrawDemand> demand(scene.draws.size());
        for(size_t i=0;i<scene.draws.size();++i) {
            const auto& draw=scene.draws[i];
            const auto& fine=getGeometry(draw.geometry);
            const auto& sphere=scene.geometry[draw.geometry]->sphere;
            const auto mask=spatial.mask(i);
            // Admitted solids own both primary visibility and the shadow
            // projection. Never request the duplicate surface just for depth.
            if(!mask||(solidObjects.contains(draw.object)&&draw.detail!=NativeSurfaceDraw::Detail::FacadeRelief))continue;
            auto& visibility=demand[i];
            visibility.cameraClip=multiplyNativeMatrices(view.viewProjection,draw.pose);
            const auto demandClip=draw.transparent?visibility.cameraClip:multiplyNativeMatrices(demandProjection,draw.pose);
            visibility.cameraCandidate=(mask&1u)&&visibleBounds(fine.bounds,demandClip);
            const auto tiers=geometryTiers(draw);
            const bool layered=tiers[1]!=noTexture||tiers[2]!=noTexture;
            // An unversioned scene may replace LODs without changing bounds.
            const auto word=scene.contentRevision&&feedbackRevision==scene.contentRevision&&
                feedbackEpoch==spatial.generation()&&i<coverageFeedback.size()&&visibility.cameraCandidate?
                coverageFeedback[i]:0u;
            const auto tier=(word>>16)&3u;
            const bool useFeedback=layered&&tier&&!draw.transparent&&view.geometricErrorPixels>0.f&&
                feedbackClip==view.viewProjection&&feedbackError==view.geometricErrorPixels&&
                feedbackExtent.width==extent.width&&feedbackExtent.height==extent.height&&
                tiers[tier-1]!=noTexture;
            // A moving camera changes only push constants. If every
            // representation is already bound, the current GPU projection
            // decides the actual tier without a delayed feedback decision.
            visibility.gpuResidentLod=visibility.cameraCandidate&&gpuClusters&&!draw.transparent&&
                layered&&scene.draws.size()<=clusterLimit&&view.geometricErrorPixels>0.f&&
                std::all_of(tiers.begin(),tiers.end(),[&](uint32_t page) {
                    return page==noTexture||pages.costs[pages.geometryToPage[page]].resident;
                });
            if(visibility.gpuResidentLod)++stats.gpuResidentLodDraws;
            if(stats.qualityBudgetMs>0&&visibility.cameraCandidate&&draw.terrain){
                const auto radius=nativeClusterPixelsPerMetre(visibility.cameraClip,sphere,extent)*sphere[3];
                visibility.projectedRadius=std::isfinite(radius)?radius:float(std::max(extent.width,extent.height));
            }
            if(visibility.cameraCandidate&&layered&&!useFeedback&&!visibility.gpuResidentLod)
                visibility.cameraScale=nativeClusterPixelsPerMetre(visibility.cameraClip,sphere,extent);
            float ppm=visibility.cameraScale;
            if(haveShadowLight&&!draw.transparent&&!draw.vegetationUv)for(size_t cascade=0;cascade<header.shadow.size();++cascade) {
                if(!(mask&(2u<<cascade)))continue;
                const auto lightClip=multiplyNativeMatrices(header.shadow[cascade],draw.pose);
                if(!visibleBounds(fine.bounds,lightClip))continue;
                visibility.shadowMask|=1u<<cascade;
                if(layered&&!visibility.gpuResidentLod)ppm=std::max(ppm,nativeClusterPixelsPerMetre(lightClip,sphere,shadowResolution));
            }
            if(!visibility.cameraCandidate&&!visibility.shadowMask)continue;
            NativeClusterPageDemand request;
            const auto meters=errors(draw);
            if(useFeedback&&visibility.shadowMask&&!visibility.gpuResidentLod) {
                visibility.cameraScale=nativeClusterPixelsPerMetre(visibility.cameraClip,sphere,extent);
                ppm=std::max(ppm,visibility.cameraScale);
            }
            for(size_t tier=0;tier<tiers.size();++tier)if(tiers[tier]!=noTexture) {
                request.pages[tier]=pages.geometryToPage[tiers[tier]];
                request.projectedErrorPixels[tier]=tier?meters[tier]*ppm:0.f;
            }
            request.targetErrorPixels=std::max(0.f,view.geometricErrorPixels);
            request.priority=std::min(ppm*std::max(1.f,sphere[3]),1.e6f)*(visibility.cameraCandidate?1.f:.15f);
            if(useFeedback&&!visibility.shadowMask) {
                request.gpuTier=uint8_t(tier-1);
                request.priority=.5f*float(std::max(extent.width,extent.height))*(float(word&65535u)/65535.f);
                ++stats.gpuTierRequests;
            } else if(word)request.priority*=1.f+.25f*(float(word&65535u)/65535.f);
            visibility.streamIndex=uint32_t(pages.requests.size());
            pages.requests.push_back(request);
        }
        const bool progressive=std::any_of(scene.orthoCovers.begin(),scene.orthoCovers.end(),
            [](const auto& item){return item.index!=UINT32_MAX;});
        auto budget=geometryBudget(stats.solidWorkingSetBytes,view.frameBudgetMs);
        if(progressive)budget.uploadBytes=std::min<uint64_t>(budget.uploadBytes,8u<<20);
        stats.geometryUploadBudgetBytes=budget.uploadBytes;
        stats.uploadThrottled=view.frameBudgetMs>0.f&&filteredGpuMs>view.frameBudgetMs&&promotionStalls<3;
        // renderFrom replays the publisher's logical admission, not its
        // memory accounting: imported slabs and private slabs can have very
        // different sizes. Keep the same ortho promotion cadence as well.
        auto residency=planNativeClusterStreaming(pages.requests,pages.costs,budget);
        auto stagingCharge=residency.uploadBytes;
        if(selection&&view.frameBudgetMs==0.f) {
            if(!*selection) {
                *selection=std::make_shared<NativeDisplaySelection>(NativeDisplaySelection{
                    extent,view.viewProjection,scene.revision,scene.contentRevision,scene.tick,
                    demand.size(),residency.admittedTiers,stagingCharge,residency.pendingPromotions});
            } else {
                const auto& src=**selection;
                bool match=src.extent.width==extent.width&&src.extent.height==extent.height&&
                    src.clip==view.viewProjection&&src.revision==scene.revision&&
                    src.contentRevision==scene.contentRevision&&src.tick==scene.tick&&
                    src.draws==demand.size()&&src.tiers.size()==pages.requests.size();
                for(size_t i=0;match&&i<src.tiers.size();++i)
                    for(unsigned j=0;j<pages.requests[i].pages.size();++j)
                        if((src.tiers[i]&(1u<<j))&&pages.requests[i].pages[j]==NativeClusterPageDemand::missingPage)
                            match=false;
                if(match&&!memory.pressure) {
                    residency.admittedTiers=src.tiers;
                    residency.pendingPromotions=src.pending;
                    stagingCharge=src.stagedBytes;
                }
            }
        }
        if(progressive)streamOrtho(scene,demand,frame,stats,stagingCharge);
        if(stats.cpuTiming)stats.cpuTiming->geometryPlanMs=geometryPlanClock.lap();
        stats.plannedGeometryUploadBytes=residency.uploadBytes;
        stats.geometryBudgetOverflow=residency.mandatoryOverflow;
        stats.pendingGeometryPromotions=residency.pendingPromotions;
        std::vector<GpuDraw> gpuDraws;
        std::vector<NativeShadowReceiver> shadowReceivers;
        std::array<std::vector<NativeShadowCaster>,NativeDirectionalShadow::cascadeCount> shadowCasters;
        std::array<std::vector<std::span<const ShadowIndexRange>>,NativeDirectionalShadow::cascadeCount> shadowRanges;
        const auto bindGeometry=[&](uint32_t index)->const GeometryEntry& {
            auto& binding=pages.bindings[pages.geometryToPage[index]];
            if(!binding.page) {
                const auto& info=getGeometry(index);
                binding.page=&uploadGeometry(frame,stats,info.key,*scene.geometry[index],info.bounds);
            }
            if(!binding.recorded) {
                frame.touchedGeometry.push_back(binding.page);
                binding.recorded=true;
            }
            return *binding.page;
        };
        const size_t candidates=pages.requests.size();
        gpuDraws.reserve(candidates);
        shadowReceivers.reserve(candidates);
        frame.touchedGeometry.reserve(candidates);
        frame.opaque.reserve(candidates);
        frame.clusters.reserve(candidates);
        frame.indirectBindings.reserve(candidates);
        stats.objects.reserve(1+candidates+scene.solids.size());
        std::unordered_map<std::string_view,uint32_t> ids;
        ids.reserve(candidates+scene.solids.size());
        std::unordered_map<HistoryKey,size_t,HistoryHash> visibleHistory;
        visibleHistory.reserve(candidates);
        frame.previousDraws.reserve(candidates);
        const bool historyUsable=historyAnchor==scene.anchor&&scene.tick>=historyTick&&scene.revision>=historyRevision;
        stats.objects.emplace_back();
        resetDescriptors(uint32_t(scene.draws.size()+2));
        frame.demandRevision=scene.contentRevision;
        frame.demandClip=view.viewProjection;
        frame.guardClip=demandProjection;
        frame.demandShadows=header.shadow;
        frame.demandError=view.geometricErrorPixels;
        frame.demandExtent=extent;
        if(scene.earthDemand&&!std::atomic_load(&scene.earthDemand->ready)) {
            const auto& limits=scene.earthDemand->parameters.limits;
            if(!limits[0]||limits[0]>NativeEarthDemand::levels||limits[1]!=NativeEarthDemand::side||limits[3]>1u)
                throw std::invalid_argument("invalid Earth demand buffer dimensions");
            frame.earthDemand=scene.earthDemand;
            if(!earthStreaming)earthStreaming=std::make_unique<detail::VoxelGpuStreaming>(device);
            ensureBuffer(slot().earthRequests,sizeof(NativeEarthDemand::Output),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            ensureBuffer(slot().earthResidency,sizeof(NativeEarthDemand::Input),VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
            if(!slot().earthQueue)slot().earthQueue=std::make_unique<Buffer>(device,memory,NativeEarthDemand::queueBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,false);
            auto& scratch=slot().earthShortlist;
            if(!scratch)scratch=std::make_unique<Buffer>(device,memory,NativeEarthDemand::storageBytes,
                VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,false);
            const auto& blocked=frame.earthDemand->input;
            std::memcpy(slot().earthResidency->mapped,&blocked,sizeof(blocked));
            slot().earthResidency->flush();
        }
        CpuStageClock materialClock(profileCpuStages);
        frame.skySet=prepareMaterial(frame,stats,scene,{noTexture,noTexture,noTexture,noTexture});
        deliverReady(sink);
        if(lightJob.task.valid()) {
            // A long CPU probe integration must not hold the previous image.
            // Only check the readback during an existing dependency wait.
            while(sink&&queued&&lightJob.task.wait_for(std::chrono::milliseconds(1))==std::future_status::timeout)
                deliverReady(sink);
            lightJob.join();
        } else updateLighting();
        const auto lightWaitMs=materialClock.lap();
        if(stats.cpuTiming)stats.cpuTiming->lightingMs=lightTime;
        const auto lightingSamples=lighting.draws();
        const auto& lightingStats=lighting.stats();
        stats.sharedLightingProbes=lightingStats.sharedProbes;
        stats.terrainProbesReused=lightingStats.terrainProbesReused;
        stats.pendingLightingProbes=lightingStats.pendingProbes;
        stats.refreshedLightingProbes=lightingStats.refreshedProbes;
        stats.pendingLightingGeometry=lightingStats.pendingGeometry;
        stats.deferredLightingGeometry=lightingStats.deferredGeometry;
        stats.deferredLightingTriangles=lightingStats.deferredTriangles;

        // Reuse each page's original image view and sampler. No array
        // image conversion, atlas gutters, extra mip generation or copies.
        std::array<VkDescriptorImageInfo,imagesPerBatch*4> tileImages{};
        BindingIds bindings{};
        struct MaterialSlot {VkDescriptorSet set;uint32_t index;};
        std::map<MaterialKey,MaterialSlot> tableSlots;
        ImageTable overflow;
        ImageTable* table=nullptr;
        uint32_t usedImages=0;
        const auto finishTiles=[&] {
            if(!usedImages)return;
            // Each instance selects the same lane in all four descriptor
            // arrays. Populate the unused tail even on devices without
            // partially-bound descriptors.
            for(uint32_t i=0;i<4;++i) {
                const auto first=i*imagesPerBatch;
                std::fill_n(tileImages.begin()+first+usedImages,imagesPerBatch-usedImages,tileImages[first]);
                std::fill_n(bindings.begin()+first+usedImages,imagesPerBatch-usedImages,bindings[first]);
            }
            usedImages=0;
            if(table->bindings==bindings) {
                ++stats.gpuTablesReused;
                return;
            }
            std::array<VkWriteDescriptorSet,4> writes{};
            for(uint32_t b=0;b<4;++b)
                writes[b]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,table->set,b,0,imagesPerBatch,
                    VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&tileImages[b*imagesPerBatch],nullptr,nullptr};
            vkUpdateDescriptorSets(device,uint32_t(writes.size()),writes.data(),0,nullptr);
            table->bindings=bindings;
        };
        const auto bindTile=[&](const NativeSurfaceDraw& draw) -> MaterialSlot {
            ++stats.gpuMaterialInstances;
            const uint8_t mode=!draw.terrain?0:(draw.groundMaterialDetail||stats.passTiers[PassQ::Ground])&&terrainDetailSampler?2:1;
            const std::array indices{draw.texture,draw.normalTexture,draw.surfaceTexture,draw.emissiveTexture};
            std::array<const NativeTexturePage*,4> pages;
            MaterialKey key{{},mode};
            for(unsigned i=0;i<4;++i) {
                const bool fallback=indices[i]==noTexture;
                pages[i]=fallback?&fallbackTexture(i):frame.texture(scene,indices[i]);
                key.first[i]=fallback?textureKey(*pages[i]):textureReferences.at(pages[i]).second;
            }
            auto [entry,added]=tableSlots.try_emplace(key);
            if(!added)return entry->second;
            ++stats.gpuMaterialImages;
            if(usedImages==imagesPerBatch)finishTiles();
            if(!usedImages) {
                const auto index=stats.gpuMaterialTables++;
                if(index<FrameSlot::tableLimit)table=&imageTable(index);
                else {
                    overflow={allocateSet(tileSetLayout),{}};
                    table=&overflow;
                }
            }
            for(unsigned i=0;i<4;++i) {
                if(draw.terrain&&indices[i]!=noTexture)frame.terrainBindings.insert(key.first[i]);
                const auto& tex=prepareTexture(frame,stats,key.first[i],*pages[i]);
                const auto sampler=mode==0?(tex.filtered?linearSampler:nearestSampler):
                    !tex.filtered?terrainNearestSampler:(i==0&&mode==2)?terrainDetailSampler:terrainSampler;
                const auto slotIndex=i*imagesPerBatch+usedImages;
                bindings[slotIndex]={tex.incarnation,sampler};
                tileImages[slotIndex]={sampler,tex.image->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            }
            entry->second={table->set,usedImages++};
            return entry->second;
        };

        std::array<uint32_t,18> groundMask{};
        for(size_t i=0;i<scene.draws.size();++i) {
            const auto& draw=scene.draws[i];
            const auto& visibility=demand[i];
            if(visibility.streamIndex==UINT32_MAX)continue;
            const auto mask=residency.admittedTiers[visibility.streamIndex];
            const auto tiers=geometryTiers(draw);
            const auto meters=errors(draw);
            const auto cameraClip=visibility.cameraClip;
            const auto& localSphere=scene.geometry[draw.geometry]->sphere;
            const auto desired=pages.requests[visibility.streamIndex].gpuTier;
            const bool ready=desired<tiers.size()&&(mask&(1u<<desired));
            const auto screenScale=!ready&&desired<tiers.size()?
                nativeClusterPixelsPerMetre(cameraClip,localSphere,extent):visibility.cameraScale;
            const auto selected=tiers[ready?desired:
                admittedTier(mask,{0.f,meters[1]*screenScale,meters[2]*screenScale},view.geometricErrorPixels)];
            const auto& fine=getGeometry(draw.geometry);
            const auto& main=getGeometry(selected);
            const bool useIndirect=gpuClusters&&!draw.transparent&&frame.clusters.size()<clusterLimit;
            const bool show=visibility.cameraCandidate&&(useIndirect||visibleBounds(fine.bounds,cameraClip));
            const auto shadowVisibility=visibility.shadowMask;
            if(!show&&!shadowVisibility)continue;
            const NativeShadowReceiver shadowBounds{fine.bounds.low,fine.bounds.high,draw.pose};
            if(stats.qualityBudgetMs>0&&show&&draw.terrain){
                // Union conservative screen bounds; overlapping chunks must
                // not receive additional budget just because they overlap.
                const auto& s=localSphere;
                const auto clip=project(cameraClip,{s[0],s[1],s[2]});
                float r=visibility.projectedRadius;
                if(!(r>0))r=nativeClusterPixelsPerMetre(cameraClip,s,extent)*s[3];
                if(clip[3]<=1.e-4f||!std::isfinite(r)){
                    groundMask.fill(UINT32_MAX);
                }else{
                    const auto bin=[&](int axis,float sign,int n){
                        const float size=axis?extent.height:extent.width;
                        return std::clamp((.5f+.5f*clip[axis]/clip[3]+sign*r/size)*n,0.f,float(n));
                    };
                    const auto l=uint32_t(bin(0,-1,32)),h=uint32_t(std::ceil(bin(0,1,32)));
                    const auto bits=uint32_t((uint64_t(1)<<h)-(uint64_t(1)<<l));
                    const auto end=uint32_t(std::ceil(bin(1,1,18)));
                    for(auto j=uint32_t(bin(1,-1,18));j<end;++j)groundMask[j]|=bits;
                }
            }
            if(show&&draw.terrain&&draw.texture!=noTexture&&memory.returnCache)
                frame.projectedCharts.emplace_back(uint32_t(i),textureReferences.at(frame.texture(scene,draw.texture)).second);
            if(show&&haveShadowLight&&!draw.vegetationUv)shadowReceivers.push_back(shadowBounds);
            const bool woody=draw.detail==NativeSurfaceDraw::Detail::Wood;
            const bool masked=draw.surface[3]>0.f||woody;
            const bool tiled=tilePipeline&&show&&useIndirect&&!masked&&!draw.vegetationUv&&
                !draw.groundBoundary&&(draw.texture!=noTexture||draw.normalTexture!=noTexture||
                draw.surfaceTexture!=noTexture||draw.emissiveTexture!=noTexture);
            const auto binding=tiled?bindTile(draw):MaterialSlot{};
            const auto material=tiled?binding.set:show?prepareMaterial(frame,stats,scene,
                {draw.texture,draw.normalTexture,draw.surfaceTexture,draw.emissiveTexture},draw.terrain,draw.groundMaterialDetail):
                masked?prepareMaterial(frame,stats,scene,{draw.texture,noTexture,noTexture,noTexture},draw.terrain):
                VK_NULL_HANDLE;
            const auto depth=project(cameraClip,{localSphere[0],localSphere[1],localSphere[2]})[3];

            GpuDraw data;
            data.pose=draw.pose;
            data.tint=draw.tint;
            data.surface=draw.surface;
            data.flags[2]=draw.normalTexture!=noTexture&&!draw.vegetationUv&&!draw.groundBoundary;
            data.flags[3]=draw.terrain?(1u|(draw.groundMaterialDetail<<1u)):0u;
            if(tiled)data.flags[3]|=binding.index<<16u;
            if(draw.terrain&&draw.groundMaterialDetail==5)data.vegetationUv=draw.woodyProfile;
            if(woody) {
                data.flags[3]|=4096u;
                data.vegetationUv=draw.woodyProfile;
            }
            if(draw.detail==NativeSurfaceDraw::Detail::Stone)data.flags[3]|=8192u;
            if(draw.detail==NativeSurfaceDraw::Detail::Understory)data.flags[3]|=16384u;
            if(draw.groundBoundary)data.flags[3]|=512u;
            if(draw.surfaceTexture!=noTexture)data.flags[3]|=1024u;
            if(draw.emissiveTexture!=noTexture)data.flags[3]|=2048u;
            if(draw.vegetationUv) {
                data.flags[3]|=256u;
                data.vegetationUv=*draw.vegetationUv;
            }
            data.lighting=lightingSamples[i];
            data.glass={draw.glassAttenuationColor[0],draw.glassAttenuationColor[1],draw.glassAttenuationColor[2],
                draw.glassThicknessM};
            data.glassOptics={draw.glassAttenuationDistanceM,0.f,0.f,0.f};
            // Opaque relief has its own physical reveals. Correct the depth
            // at each shadow tap on its plane without applying atlas relief twice.
            if(draw.detail==NativeSurfaceDraw::Detail::FacadeRelief)
                data.glassOptics[3]=float(std::max(1u,draw.groundMaterialDetail));
            // Survey shells only. Never override authored PBR/glass assets.
            // Reuse spare optical lanes to carry the local wall bounds.
            if(!woody&&surveyFacade(draw)) {
                data.flags[3]|=32768u;
                data.glassOptics[1]=draw.pose[13]+fine.bounds.low[1]*draw.pose[5];
                data.glassOptics[2]=draw.pose[13]+fine.bounds.high[1]*draw.pose[5];
            }
            const auto gpuIndex=uint32_t(gpuDraws.size());
            if(show&&draw.transparent) {
                const auto& geometry=bindGeometry(selected);
                auto command=makeDraw(draw,gpuIndex,geometry,material,layout);
                command.pipeline=transparentPipeline->handle();
                command.depth=depth;
                command.setCount=3;
                frame.transparent.push_back(command);
            } else if(show) {
                const auto surface=(tiled?tilePipeline:masked?surfacePipeline:draw.vegetationUv?grassBladePipeline:earlyOpaquePipeline)->handle();
                auto [id,added]=ids.try_emplace(draw.object,uint32_t(stats.objects.size()));
                if(added)stats.objects.push_back(draw.object);
                data.flags[0]=id->second;
                auto historyGeometry=fine.key;
                // In GPU LOD mode the stable identity is the whole resident
                // set. Do not key motion history by a guessed CPU tier.
                if(visibility.gpuResidentLod) {
                    for(size_t t=1;t<tiers.size();++t)if(tiers[t]!=noTexture)
                        historyGeometry.add(std::as_bytes(std::span(&getGeometry(tiers[t]).key,1)));
                } else if(selected!=draw.geometry)historyGeometry.add(std::as_bytes(std::span(&main.key,1)));
                const HistoryKey key{draw.object,historyGeometry};
                auto [frameRecord,unique]=visibleHistory.try_emplace(key,gpuIndex);
                if(unique) {
                    if(const auto prior=previousDraws.find(key);historyUsable&&prior!=previousDraws.end()) {
                        data.previousClip=prior->second;
                        data.flags[1]=1;
                    }
                    frame.previousDraws.emplace(key,cameraClip);
                } else {
                    gpuDraws[frameRecord->second].flags[1]=0;
                    frame.previousDraws.erase(key);
                }
                if(useIndirect) {
                    NativeGpuCluster cluster;
                    cluster.localToWorld=draw.pose;
                    cluster.low={fine.bounds.low[0],fine.bounds.low[1],fine.bounds.low[2],0};
                    cluster.high={fine.bounds.high[0],fine.bounds.high[1],fine.bounds.high[2],0};
                    cluster.sphere=localSphere;
                    cluster.geometricErrorM={meters[0],meters[1],meters[2],0};
                    cluster.instance[0]=gpuIndex;
                    cluster.instance[1]=uint32_t(i);
                    for(uint32_t tier=0;tier<tiers.size();++tier)
                        if(tiers[tier]!=noTexture)cluster.instance[2]|=1u<<tier;
                    const auto item=uint32_t(frame.clusters.size());
                    const auto start=frame.opaque.size();
                    bool sharedSlab=true;
                    for(uint32_t tier=0;tier<tiers.size();++tier)if(mask&(1u<<tier)) {
                        const auto page=tiers[tier];
                        const auto& resident=bindGeometry(page);
                        auto drawCommand=makeDraw(draw,gpuIndex,resident,material,tiled?tileLayout:layout);
                        // The vertex shader indexes this transform by
                        // firstInstance. Only shadow draws use the pose push.
                        drawCommand.modelView={};
                        drawCommand.pipeline=surface;
                        drawCommand.depth=depth;
                        cluster.indexCount[tier]=resident.indexCount;
                        auto& range=drawCommand.geometry;
                        if(range.offsets[0]%sizeof(NativeSurfaceVertex)==0&&range.indexOffset%4==0&&
                           range.offsets[0]/sizeof(NativeSurfaceVertex)<=INT32_MAX&&range.indexOffset/4<=UINT32_MAX) {
                            cluster.vertexOffset[tier]=int32_t(range.offsets[0]/sizeof(NativeSurfaceVertex));
                            cluster.firstIndex[tier]=uint32_t(range.indexOffset/4);
                            range.offsets[0]=range.indexOffset=0;
                        } else sharedSlab=false;
                        if(frame.opaque.size()>start&&frame.opaque[start].geometry.indices!=range.indices)
                            sharedSlab=false;
                        frame.indirectBindings.emplace_back(frame.opaque.size(),NativeGpuClusters::commandOffset(item,tier));
                        frame.opaque.push_back(drawCommand);
                    }
                    if(sharedSlab&&frame.opaque.size()>start) {
                        const auto n=frame.opaque.size()-start;
                        frame.opaque.resize(start+1);
                        frame.indirectBindings.resize(frame.indirectBindings.size()-(n-1));
                        frame.indirectBindings.back().second=NativeGpuClusters::commandOffset(item,0);
                        cluster.instance[3]=1;
                    }
                    frame.clusters.push_back(cluster);
                } else {
                    const auto& geometry=bindGeometry(selected);
                    auto command=makeDraw(draw,gpuIndex,geometry,material,layout);
                    command.pipeline=surface;
                    command.depth=depth;
                    frame.opaque.push_back(command);
                }
            }
            for(size_t cascade=0;shadowVisibility&&cascade<header.shadow.size();++cascade) {
                if(!(shadowVisibility&(1u<<cascade)))continue;
                // Receiver-camera resolution cannot select a coarser mesh for
                // an offscreen caster. Choose from that cascade's own texels.
                const auto shadowScale=nativeClusterPixelsPerMetre(multiplyNativeMatrices(header.shadow[cascade],draw.pose),
                    localSphere,shadowResolution);
                const auto page=tiers[admittedTier(mask,{0.f,meters[1]*shadowScale,meters[2]*shadowScale},1.f)];
                auto& resource=getGeometry(page);
                const auto& geometry=bindGeometry(page);
                auto command=makeDraw(draw,gpuIndex,geometry,material,layout);
                command.pipeline=(masked?shadowPipeline:opaqueShadowPipeline)->handle();
                if(!masked) {
                    command.setCount=0;
                    command.sets={};
                }
                const auto* alpha=masked&&draw.texture!=noTexture?frame.texture(scene,draw.texture):nullptr;
                auto alphaKey=alpha?textureReferences.at(alpha).second:ContentKey{};
                if(woody&&draw.woodyProfile[3]>0.f&&(header.grassWind[0]!=0.f||header.grassWind[1]!=0.f)) {
                    // The virtual shadow tile must follow the same wind phase as the primary pass.
                    static_assert(sizeof(header.grassWind)==2*sizeof(uint64_t));
                    auto windKey=std::bit_cast<std::array<uint64_t,2>>(header.grassWind);
                    alphaKey.digest^=windKey[0];
                    alphaKey.second^=windKey[1];
                }
                if(woody&&draw.woodyProfile[0]<0.f) {
                    // The crown base changes vertex positions independently of the instance pose.
                    alphaKey.digest^=uint64_t(std::bit_cast<uint32_t>(draw.woodyProfile[1]))<<32;
                    alphaKey.second^=std::bit_cast<uint32_t>(draw.surface[2]);
                }
                const auto addCaster=[&](const Bounds& bounds,const ContentKey& content,uint32_t first,uint32_t count) {
                    shadowCasters[cascade].push_back({{bounds.low,bounds.high,draw.pose},
                        {content.digest,content.second,alphaKey.digest,alphaKey.second},draw.surface[3],draw.tint[3],
                        uint32_t(frame.shadow[cascade].size())});
                    command.geometry.range.firstIndex=first;
                    command.geometry.range.indexCount=count;
                    frame.shadow[cascade].push_back(command);
                    shadowRanges[cascade].push_back(draw.terrain?std::span<const ShadowIndexRange>{}:
                        std::span<const ShadowIndexRange>(resource.modelRanges));
                };
                if(draw.terrain&&!masked&&geometry.indexCount>3*320&&
                    localSphere[3]*shadowScale>NativeShadowPages::pagePixels) {
                    if(resource.shadowRanges.empty())resource.shadowRanges=shadowIndexRanges(*scene.geometry[page]);
                    for(const auto& range:resource.shadowRanges)
                        addCaster(range.bounds,range.positions,range.first,range.count);
                } else addCaster(resource.bounds,resource.key,0,geometry.indexCount);
            }
            gpuDraws.push_back(data);
        }

        finishTiles();
        for(auto row:groundMask)stats.passCoverage[PassQ::Ground]+=float(std::popcount(row));
        const auto bindingsMs=materialClock.lap();
        stats.passCoverage[PassQ::Ground]/=32.f*18.f;
        if(!frame.clusters.empty()||!solidObjects.empty())prepareSpatial(frame,stats);
        if(!solidObjects.empty()) {
            CpuStageClock solidClock(profileCpuStages);
            const bool mask=extent.width>=512&&!std::getenv("VSGRAYSIM_REFERENCE_PRIMARY_MASK");
            auto& occupancy=frame.primaryRegion.occupancy;
            frame.solidArea=solidScreenArea(scene,solidObjects,view,extent,true,mask?&occupancy:nullptr);
            if(!mask)occupancy.fill(UINT32_MAX);
            prepareSolidTrace(scene,view,header,solidDemand,frame,stats,ids,historyUsable);
            if(stats.cpuTiming)stats.cpuTiming->solidTraceMs=solidClock.lap();

            if(!frame.solidArea)frame.solidGlass=false;
            if(frame.primaryKey&&frame.solidArea) {
                frame.primaryKey->add(std::as_bytes(std::span(&*frame.solidArea,1)));
                frame.reusePrimary=stats.solidDirectoryReused&&lastPrimaryKey==frame.primaryKey;
                stats.solidPrimaryReused=frame.reusePrimary;
            } else frame.primaryKey.reset();
            if(frame.solidArea&&edgeCoverageEnabled&&!view.section&&
                (view.layer==NativeVoxelLayer::Combined||view.layer==NativeVoxelLayer::BaseColor))
                frame.solidEdgeArea=solidScreenArea(scene,solidObjects,view,extent,false);
            auto& edgePipeline=frame.solidGlass?solidEdgePipeline:solidOpaqueEdgePipeline;
            if(frame.solidEdgeArea&&!tiledSolidEdges(frame)&&!edgePipeline) {
                // Reuse the color-only composite state with depth writes disabled.
                const std::span<const uint32_t> coverageCode=frame.solidGlass?
                    (solidPipelinesBanked?std::span<const uint32_t>(native_voxel_solid_edge_frag_banked):
                        std::span<const uint32_t>(native_voxel_solid_edge_frag)):
                    (solidPipelinesBanked?std::span<const uint32_t>(native_voxel_solid_edge_frag_opaque_banked):
                        std::span<const uint32_t>(native_voxel_solid_edge_frag_opaque));
                const Shader vertex(device,native_voxel_vert),coverage(device,coverageCode);
                edgePipeline=makePipeline(device,transparentPass,solidLayout,vertex.module,coverage.module,DrawMode::SolidGlass);
            }
            uint32_t instance=0;
            if(haveShadowLight)for(const auto& solid:scene.solids) {
                if(!solidObjects.contains(solid.object))continue;
                const auto& lo=solid.origin;
                const NativeVec3 hi{lo[0]+solid.dimensions[0]*solid.cellSize,lo[1]+solid.dimensions[1]*solid.cellSize,
                    lo[2]+solid.dimensions[2]*solid.cellSize};
                if(visibleBounds({lo,hi},multiplyNativeMatrices(view.viewProjection,solid.pose)))
                    shadowReceivers.push_back({lo,hi,solid.pose});
                const auto& shape=solidDemand.shapes.at(&solid);
                const NativeShadowCaster caster{{lo,hi,solid.pose},{shape.digest,shape.second,0x564f58454cull,0},
                    0.f,1.f,voxelCasterTag|instance++};
                ++stats.voxelShadowCasters;
                for(size_t c=0;c<header.shadow.size();++c)
                    if(visibleBounds({lo,hi},multiplyNativeMatrices(header.shadow[c],solid.pose)))
                        shadowCasters[c].push_back(caster);
            }
        }
        const auto skyTexture=[&](const NativeTexturePage& page,const ContentKey& key) {
            const auto& texture=prepareTexture(frame,stats,key,page);
            return VkDescriptorImageInfo{texture.filtered?linearSampler:nearestSampler,texture.image->view,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        };
        VkDescriptorImageInfo stars{nearestSampler,shadowImage->view,VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkDescriptorImageInfo moon=stars;
        if(header.options[2]) {
            static const auto starKey=textureKey(nativeStarAtlas()),moonKey=textureKey(nativeMoonAtlas());
            stars=skyTexture(nativeStarAtlas(),starKey);
            moon=skyTexture(nativeMoonAtlas(),moonKey);
        }
        // Prefetch is opportunistic. Do not bind off-screen pages or refresh
        // their LRU age on hits. Never source a partially written image.
        constexpr size_t prefetchLimit=8u<<20;
        if(!memory.pressure&&stats.textureUploadBytes<prefetchLimit&&stats.geometryUploadBytes<(4u<<20)&&memory.cacheBudget()>=256ull<<20)
            for(const auto& [index,cover]:scene.orthoCovers) {
                if(index!=UINT32_MAX||!cover||cover->rgba.size()>prefetchLimit-stats.textureUploadBytes)continue;
                // A known page that was evicted under budget pressure must
                // not be prefetched repeatedly while outside the frustum.
                if(textureReferences.contains(cover.get()))continue;
                validateNativeTexturePage(*cover);
                const auto key=textureKey(cover);
                textureReferences.emplace(cover.get(),std::pair{std::weak_ptr(cover),key});
                if(textures.contains(key)||frame.newTextures.contains(key)||promotions.contains(key))continue;
                frame.terrainBindings.insert(key);
                prepareTexture(frame,stats,key,*cover);
            }
        // All upload spans are now fixed. Overlap the copies with shadow planning.
        const auto spatialMs=materialClock.lap();
        uploads.task=prepareUploads(frame);
        auto frameHeader=header;
        frameHeader.options[1]=((!frame.transparent.empty()||frame.solidGlass)&&view.layer==NativeVoxelLayer::Transmission)||
            (stats.hybridLighting&&view.layer!=NativeVoxelLayer::Combined);
        if(haveShadowLight)appendOceanShadowReceivers(header.ocean,view,shadowReceivers);
        std::array<std::span<const NativeShadowCaster>,NativeDirectionalShadow::cascadeCount> castRanges;
        for(size_t i=0;i<castRanges.size();++i)castRanges[i]=shadowCasters[i];
        CpuStageClock shadowClock(profileCpuStages);
        frame.shadowPages=virtualShadows.prepare(shadow,view.viewProjection,shadowReceivers,castRanges);
        frameHeader.shadowPageTable=frame.shadowPages->pageTable;
        shareVirtualShadows(frame,stats,castRanges,view);
        stats.shadowPagesRequested=frame.shadowPages->requestedPages;
        stats.shadowPagesRedrawn=uint32_t(frame.shadowPages->dirtyPages.size());
        stats.shadowPagesReused=frame.shadowPages->reusedPages;
        stats.shadowPagesLit=frame.shadowPages->litPages;
        stats.shadowPagesMissing=frame.shadowPages->missingPages;
        stats.shadowPagesEvicted=frame.shadowPages->evictedPages;
        // Keep coarse model stamps in the cache. Expand only dirty pages,
        // clipping contiguous index ranges against the actual guttered tile.
        // This avoids sorting thousands of model clusters on every cache hit.
        for(auto& page:frame.shadowPages->dirtyPages) {
            auto& commands=frame.shadow[page.cascade];
            std::vector<uint32_t> visible;
            frame.hasVoxelShadowDraws|=!page.voxelCasters.empty();
            stats.voxelShadowPageDraws+=uint32_t(page.voxelCasters.size());
            for(const auto caster:page.casters) {
                const auto ranges=shadowRanges[page.cascade][caster];
                if(ranges.empty()) {
                    visible.push_back(caster);
                    stats.shadowTrianglesSubmitted+=commands[caster].geometry.range.indexCount/3u;
                    continue;
                }
                auto draw=commands[caster];
                const auto clip=multiplyNativeMatrices(page.clip,draw.modelView);
                auto& range=draw.geometry.range;
                range.indexCount=0;
                const auto flush=[&] {
                    if(!range.indexCount)return;
                    visible.push_back(uint32_t(commands.size()));
                    commands.push_back(draw);
                    stats.shadowTrianglesSubmitted+=range.indexCount/3u;
                    range.indexCount=0;
                };
                for(const auto& block:ranges) {
                    if(!visibleBounds(block.bounds,clip)){flush();continue;}
                    if(!range.indexCount)range.firstIndex=block.first;
                    range.indexCount+=block.count;
                }
                flush();
            }
            page.casters=std::move(visible);
        }
        const auto stagingMs=materialClock.lap();
        if(stats.cpuTiming)stats.cpuTiming->shadowPlanMs=shadowClock.lap();
        if(profileCpuStages)
            std::fprintf(stderr,"publication %llu wait %.3f bindings %.3f spatial %.3f staging %.3f draws %zu textures %zu geometry %zu strips %llu bytes %llu vertices %llu\n",
                static_cast<unsigned long long>(stats.serial),lightWaitMs,bindingsMs,spatialMs,stagingMs,
                scene.draws.size(),newTextures.size(),newGeometry.size(),static_cast<unsigned long long>(stats.terrainStripBytes),
                static_cast<unsigned long long>(stats.textureUploadBytes),static_cast<unsigned long long>(stats.geometryUploadBytes));
        frame.drawDataBytes=sizeof(GpuHeader)+gpuDraws.size()*sizeof(GpuDraw);
        if(productsLink)productsLink->poll();
        frame.frameSet=publishFrameData(frameHeader,gpuDraws,frame,stats,stars,moon);
        bindClusterSlots(frame);
        auto& order=slot().opaqueOrder;
        auto& bands=slot().depthBands;
        auto& materialKeys=slot().materialKeys;
        auto& byMaterial=slot().materialOrder;
        const auto opaqueCount=frame.opaque.size();
        bool rekey=materialKeys.size()!=opaqueCount;
        bool reorder=rekey||order.size()!=opaqueCount;
        materialKeys.resize(opaqueCount);bands.resize(opaqueCount);
        for(size_t i=0;i<opaqueCount;++i) {
            auto& draw=frame.opaque[i];
            draw.sets[0]=frame.frameSet;
            draw.pushStages=0;
            const auto depth=std::max(1.f,float(draw.depth));
            const auto band=uint8_t(std::isfinite(depth)?std::ilogb(depth):128);
            rekey|=materialKeys[i]!=draw.sets[1];
            reorder|=bands[i]!=band;
            materialKeys[i]=draw.sets[1];bands[i]=band;
        }
        // Material order is independent of the eye. Keep it across camera
        // moves and use a stable linear scatter only when a depth band changes.
        if(rekey||byMaterial.size()!=opaqueCount) {
            byMaterial.resize(opaqueCount);
            // Stable linear partition by bound table. GPU firstInstance
            // selects individual pages; never comparison-sort image handles.
            auto& groups=slot().materialGroups;
            auto& buckets=slot().materialBuckets;
            auto& offsets=slot().materialOffsets;
            groups.clear();
            offsets.clear();
            buckets.resize(opaqueCount);
            for(size_t i=0;i<opaqueCount;++i) {
                const auto [it,inserted]=groups.try_emplace(materialKeys[i],uint32_t(groups.size()));
                if(inserted)offsets.push_back(0);
                buckets[i]=it->second;
                ++offsets[buckets[i]];
            }
            uint32_t cursor=0;
            for(auto& value:offsets){auto size=value;value=cursor;cursor+=size;}
            for(uint32_t i=0;i<opaqueCount;++i)byMaterial[offsets[buckets[i]]++]=i;
            reorder=true;
        }
        if(reorder) {
            std::array<uint32_t,129> offsets{};
            for(auto band:bands)++offsets[band];
            uint32_t cursor=0;
            for(auto& value:offsets){auto size=value;value=cursor;cursor+=size;}
            order.resize(opaqueCount);
            for(auto i:byMaterial)order[offsets[bands[i]]++]=i;
        } else stats.opaqueOrderReused=opaqueCount!=0;
        if(frame.visibility.buffer&&frame.clusters.empty()&&slot().projected==visibilityKey(frame))
            stats.gpuCommandsReused=true;
        // Map sorted slots, emit material runs and mark GPU scan heads in
        // one walk. Only copy the first draw of a compatible binding run.
        const auto clusterCount=uint32_t(frame.clusters.size());
        const bool packed=clusterCount&&frame.indirectBindings.size()==clusterCount&&
            std::all_of(frame.clusters.begin(),frame.clusters.end(),[](const auto& c){return c.instance[3]==1u;});
        const bool counted=packed&&contextOwner->indexing.drawIndirectCount;
        const auto batchLimit=contextOwner->features.features.multiDrawIndirect?
            std::min(properties.limits.maxDrawIndirectCount,counted?512u:UINT32_MAX):1u;
        auto& batches=slot().ordered;
        batches.clear();
        batches.reserve(order.size());
        const auto closeBatch=[&] {
            if(!counted||batches.empty())return;
            auto& g=batches.back().geometry;
            if(!g.indirect||g.indirectCount<2)return;
            const auto first=uint32_t(g.indirectOffset/sizeof(VkDrawIndexedIndirectCommand));
            // Packed slots leave the second third of the buffer for counters.
            g.countOffset=VkDeviceSize(clusterCount+first)*sizeof(VkDrawIndexedIndirectCommand);
            frame.clusters[first].indexCount[3]=g.indirectCount;
            for(auto i=(first&~63u)+64u;i<first+g.indirectCount;i+=64u)
                frame.clusters[i].indexCount[3]=0x80000000u|(first+g.indirectCount-i);
            stats.gpuCountedSlots+=g.indirectCount;
        };
        uint32_t dest=0;
        for(auto index:order) {
            auto& draw=frame.opaque[index];
            auto& b=draw.geometry;
            if(b.indirect) {
                if(packed) {
                    const auto source=b.indirectOffset/NativeGpuClusters::commandBytes(1);
                    frame.clusters[source].instance[3]=2u+dest;
                    frame.clusters[dest].firstIndex[3]=uint32_t(source);
                    b.indirectOffset=VkDeviceSize(dest++)*sizeof(VkDrawIndexedIndirectCommand);
                } else b.indirectStride=uint32_t(NativeGpuClusters::commandBytes(1));
            }
            if(!batches.empty()&&b.indirect&&batchLimit>1) {
                auto& prior=batches.back();
                auto& a=prior.geometry;
                const auto stride=a.indirectStride;
                if(a.indirect==b.indirect&&b.indirectStride==stride&&a.indirectCount<batchLimit&&
                   b.indirectOffset==a.indirectOffset+VkDeviceSize(a.indirectCount)*stride&&
                   a.indices==b.indices&&a.indexOffset==b.indexOffset&&a.indexType==b.indexType&&
                   a.vertices==b.vertices&&a.offsets==b.offsets&&a.vertexBindings==b.vertexBindings&&
                   a.firstBinding==b.firstBinding&&prior.pipeline==draw.pipeline&&prior.layout==draw.layout&&
                   prior.sets==draw.sets&&prior.setCount==draw.setCount&&prior.pushStages==draw.pushStages&&
                   prior.modelView==draw.modelView) {
                    ++a.indirectCount;
                    continue;
                }
            }
            closeBatch();
            if(b.indirect)++stats.gpuIndirectBatches;
            batches.push_back(draw);
        }
        closeBatch();
        frame.opaque.swap(batches);
        batches.clear();
        publishClusterCommands(frame,std::max(0.f,view.geometricErrorPixels),stats);
        slot().projected.reset();
        if(frame.visibility.buffer&&!stats.gpuCommandsReused) {
            static_assert(offsetof(GpuHeader,shadow)==0&&NativeDirectionalShadow::cascadeCount==4);
            const std::array descriptors{VkDescriptorBufferInfo{spatialBuffer(frame),0,spatial.gpuPackets().size_bytes()},
                frame.visibility,VkDescriptorBufferInfo{slot().drawBuffer->buffer,0,sizeof(header.shadow)}};
            spatialCompute->update(0,{},descriptors);
        }
        for(auto& cascade:frame.shadow)for(auto& draw:cascade)if(draw.setCount)draw.sets[0]=frame.frameSet;
        const bool guideClouds=header.cloudHistorySampling[2]!=0u;
        if(header.exhaustInfo[0]>0.f||!frame.transparent.empty()||frame.solidGlass||frame.solidEdgeArea||localInView||(header.cloudOrigin[3]>0.f&&!guideClouds))
            frame.transmissionSet=prepareTransmission();
        if(guideClouds)frame.cloudGuidedSet=prepareTransmission(false,false,true,header.cloudHistorySampling[3]!=0u);
        if(frame.solidEdgeArea&&tiledSolidEdges(frame))prepareSolidEdgeCompute(frame);
        if(header.precipitation[0]>0.f||header.precipitation[1]>0.f||header.surfaceField.counts[3]||header.surfaceField.counts[0]||
           header.environment.medium[0]>0.f)
            frame.precipitationSet=prepareSceneDepth(frame,header.surfaceField.counts[0]!=0,header.environment.medium[0]>0.f);
        if(header.ocean.spectral[1]!=0u)frame.oceanSet=prepareTransmission(true,header.oceanDisturbance.counts[2]!=0u,false,false,header.ocean.spectral[3]!=0u);
        prepareSurfaceQueue(frame,stats);
        if(computeOcean&&frame.oceanSet)prepareOceanCompute(frame,frameHeader,stats);
        prepareSolidMedia(frame);
        if(!frame.transparent.empty()) {
            for(auto& draw:frame.transparent) {
                draw.pushStages=0;
                draw.sets[0]=frame.frameSet;
                draw.sets[2]=frame.transmissionSet;
            }
            std::stable_sort(frame.transparent.begin(),frame.transparent.end(),[](const auto& a,const auto& b){
                return a.depth>b.depth;
            });
        }
    }

    std::future<void> prepareUploads(const PreparedFrame& frame) {
        if(frame.uploads.empty())return {};
        if(!slot().staging||slot().staging->size<frame.stagingBytes)
            slot().staging=std::make_unique<Buffer>(device,memory,frame.stagingBytes,VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                true,VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,true);
        const auto copy=[dest=slot().staging.get(),&frame] {
            for(const auto& upload:frame.uploads) {
                auto* out=static_cast<std::byte*>(dest->mapped)+upload.offset;
                if(upload.packedBytes)
                    frame.terrainPlan.pack({reinterpret_cast<uint32_t*>(out),size_t(upload.packedBytes/4)});
                else std::memcpy(out,upload.bytes.data(),upload.bytes.size());
            }
            dest->flush();
        };
        if(frame.stagingBytes>=256*1024||!frame.terrainCopies.empty())
            return VoxelTaskScheduler::shared().submit(VoxelTaskScheduler::Kind::Upload,copy);
        copy();
        return {};
    }

    // Independent page copies have no active users. Graphics consumes
    // this slot's binary semaphore before blits or vertex fetch. Its fence then
    // retires both command pools, the staging range and the semaphore together.
    void recordTransfer(const NativeFramePlan& plan,const PreparedFrame& frame,NativeVoxelFrame& stats) {
        stats.transferFamily=adapter.transfer;
        for(const auto& u:frame.uploads)if(u.onTransfer)stats.transferQueueBytes+=u.bytes.size();
        if(plan.transfers().empty()!=!stats.transferQueueBytes)throw std::logic_error("unplanned voxel DMA");
        if(plan.transfers().empty())return;
        auto& f=slot();
        require(vkResetCommandPool(device,f.transferPool,0),"reset voxel transfer commands");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        require(vkBeginCommandBuffer(f.transferCommand,&begin),"begin voxel page transfer");
        // A completed slot can reacquire the same pool range (also through
        // a fresh VkBuffer handle). Order DMA writes across submissions on
        // this queue, independently of the graphics semaphore wait.
        const VkMemoryBarrier reuse{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,
            VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT};
        vkCmdPipelineBarrier(f.transferCommand,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
            0,1,&reuse,0,nullptr,0,nullptr);
        plan.recordTransfers(f.transferCommand);
        require(vkEndCommandBuffer(f.transferCommand),"end voxel page transfer");
    }

    void executeTransfer(VkCommandBuffer cmd,const PreparedFrame& frame) const {
        for(const auto& u:frame.uploads)if(u.onTransfer) {
            if(u.image)copyTextureBase(cmd,slot().staging->buffer,u);
            else {
                const VkBufferCopy copy{u.offset,u.bufferOffset,u.bytes.size()};
                vkCmdCopyBuffer(cmd,slot().staging->buffer,u.buffer,1,&copy);
            }
        }
    }

    void executeUploads(const PreparedFrame& frame) const {
        if(!frame.solidPoolCopies.empty())
            vkCmdCopyBuffer(command,solidCells->buffer,solidPool(frame).buffer,
                uint32_t(frame.solidPoolCopies.size()),frame.solidPoolCopies.data());
        for(const auto& upload:frame.uploads) {
            if(upload.image&&upload.image==frame.terrainPool.get()) {
                vkCmdCopyBufferToImage(command,slot().staging->buffer,upload.image->image,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,uint32_t(frame.terrainCopies.size()),frame.terrainCopies.data());
            } else if(upload.rowCount) {
                VkBufferImageCopy strip{};
                strip.bufferOffset=upload.offset;
                strip.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                strip.imageOffset.y=int32_t(upload.firstRow);
                strip.imageExtent={upload.image->extent.width,upload.rowCount,1};
                vkCmdCopyBufferToImage(command,slot().staging->buffer,upload.image->image,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&strip);
                if(upload.firstRow+upload.rowCount==upload.image->extent.height)finishTexture(command,*upload.image);
            } else if(upload.image) {
                if(!upload.onTransfer)copyTextureBase(command,slot().staging->buffer,upload);
                finishTexture(command,*upload.image);
            } else if(!upload.onTransfer) {
                const VkBufferCopy copy{upload.offset,upload.bufferOffset,upload.bytes.size()};
                vkCmdCopyBuffer(command,slot().staging->buffer,upload.buffer,1,&copy);
            }
        }
    }

    // Keep page tables and LRU state private. Only exchange the resolved
    // D32 texels of a bounded batch, including the two-texel page gutter.
    void shareVirtualShadows(PreparedFrame& frame,NativeVoxelFrame& stats,
        const std::array<std::span<const NativeShadowCaster>,4>& ranges,const NativeVoxelView& view) {
        auto& dirty=frame.shadowPages->dirtyPages;
        if(dirty.empty()||view.section||memory.pressure||contextOwner->viewCount.load()<2||
           !contextOwner->computed.stats().budget)return;
        constexpr auto side=NativeShadowPages::stride;
        constexpr VkDeviceSize bytes=side*side*sizeof(float);
        ContentKey content;
        auto add=[&](const auto& value){content.add(std::as_bytes(std::span(&value,1)));};
        auto include=[&](const NativeShadowCaster& caster){
            add(caster.content);add(caster.bounds.pose);add(caster.bounds.low);add(caster.bounds.high);
            add(caster.alphaCutoff);add(caster.alphaMultiplier);
        };
        for(const auto& page:dirty) {
            if(frame.shadowCopies.size()==16)break;
            const auto& sources=ranges[page.cascade];
            // Masked and animated foliage stays on the view-local path.
            if(std::any_of(page.casters.begin(),page.casters.end(),[&](uint32_t i){
                return i>=sources.size()||sources[i].commandIndex!=i||sources[i].alphaCutoff>0.f||
                    frame.shadow[page.cascade][i].pipeline!=opaqueShadowPipeline->handle();
            }))break;
            add(page.cascade);add(page.clip);add(page.rect.offset);
            add(uint32_t(page.casters.size()));add(uint32_t(page.voxelCasters.size()));
            for(auto i:page.casters)include(sources[i]);
            for(const auto& voxel:page.voxelCasters) {
                const auto it=std::find_if(sources.begin(),sources.end(),[&](const auto& item){
                    return item.commandIndex==(voxelCasterTag|voxel.instance);
                });
                if(it==sources.end())throw std::logic_error("missing shadow caster stamp");
                include(*it);add(voxel.scissor);
            }
            VkBufferImageCopy copy{};
            copy.bufferOffset=frame.shadowCopies.size()*bytes;
            copy.imageSubresource={VK_IMAGE_ASPECT_DEPTH_BIT,0,0,1};
            copy.imageOffset={page.rect.offset.x,page.rect.offset.y,0};
            copy.imageExtent={side,side,1};
            frame.shadowCopies.push_back(copy);
        }
        if(frame.shadowCopies.empty())return;
        const auto count=uint32_t(frame.shadowCopies.size());
        static const compute::Registry recipes({{"lighting.shadowPages",1,compute::Scope::World,{}}});
        auto plan=recipes.plan({"lighting.shadowPages"},[&](const auto&){
            return compute::Stamp{{content.second,count,side,depthFormat},content.digest};
        });
        frame.shadowBatch=contextOwner->computed.acquire<Buffer>(std::move(plan.jobs.back().key),
            "lighting.shadowPages.d32."+std::to_string(count),[&]{
            return std::make_unique<Buffer>(device,memory,bytes*count,
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,false);
        });
        if(!frame.shadowBatch.needsCompute()){
            stats.sharedShadowPages=count;
            frame.shadowPages->reusedPages+=count;
            dirty.erase(dirty.begin(),dirty.begin()+count);
        }
    }

    void renderShadow(const PreparedFrame& frame) const {
        beginVoxelRenderScope(command,shadowPass,shadowTarget,{{0,0},shadowExtent});
        VkClearAttachment clear{};
        clear.aspectMask=VK_IMAGE_ASPECT_DEPTH_BIT;
        clear.clearValue.depthStencil={0.f,0};
        if(!haveShadowAtlas) {
            const VkClearRect whole{{{0,0},shadowExtent},0,1};
            vkCmdClearAttachments(command,1,&clear,1,&whole);
        } else if(!frame.shadowPages->dirtyPages.empty()) {
            // Each dirty physical slot is unique for this submission. Clear
            // them together before drawing, so page updates don't alternate
            // between depth clears and opaque draws hundreds of times.
            std::array<VkClearRect,NativeShadowPages::capacity> rects;
            size_t count=0;
            for(const auto& page:frame.shadowPages->dirtyPages)rects[count++]={page.rect,0,1};
            vkCmdClearAttachments(command,1,&clear,uint32_t(count),rects.data());
        }
        std::vector<VoxelOpaqueCommand> casters;
        for(const auto& page:frame.shadowPages->dirtyPages) {
            const VkViewport viewport{float(page.rect.offset.x),float(page.rect.offset.y),
                float(page.rect.extent.width),float(page.rect.extent.height),0,1};
            vkCmdSetViewport(command,0,1,&viewport);vkCmdSetScissor(command,0,1,&page.rect);
            casters.clear();
            for(auto index:page.casters) {
                const auto& next=frame.shadow[page.cascade][index];
                if(!casters.empty()) {
                    auto& previous=casters.back().geometry;
                    const auto& current=next.geometry;
                    // firstInstance identifies the complete original draw state.
                    if(previous.range.firstInstance==current.range.firstInstance&&
                        previous.indices==current.indices&&previous.indexOffset==current.indexOffset&&
                        previous.range.firstIndex+previous.range.indexCount==current.range.firstIndex) {
                        previous.range.indexCount+=current.range.indexCount;
                        continue;
                    }
                }
                casters.push_back(next);
            }
            std::stable_sort(casters.begin(),casters.end(),[](const auto& a,const auto& b){
                if(a.pipeline!=b.pipeline)return std::less<VkPipeline>{}(a.pipeline,b.pipeline);
                return std::less<VkDescriptorSet>{}(a.sets[1],b.sets[1]);
            });
            recordVoxelOpaqueCommands(command,page.clip,casters);
            if(!page.voxelCasters.empty()) {
                const auto inverse=inverted(page.clip);
                vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,solidShadowPipeline->handle());
                vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,solidLayout,3,1,&frame.solidSet,0,nullptr);
                vkCmdPushConstants(command,solidLayout,VK_SHADER_STAGE_VERTEX_BIT,0,sizeof(inverse),inverse.data());
                for(const auto& draw:page.voxelCasters) {
                    vkCmdSetScissor(command,0,1,&draw.scissor);
                    vkCmdDraw(command,3,1,0,draw.instance);
                }
            }
        }
        vkCmdEndRenderPass(command);
    }

    uint32_t renderOpaque(const PreparedFrame& frame,const NativeVoxelView& view) const {
        std::array<VkClearValue,5+lightingSurfaceCount> clear{};
        clear[3].depthStencil={0.f,0};
        beginVoxelRenderScope(command,opaquePass,opaqueTarget,{{0,0},extent},
            std::span(clear.data(),screenLighting?clear.size():outputs.size()+1));
        setViewport(command,extent);

        // Preserve the exact indexed/indirect ranges and the original
        // reverse-Z tie order. Masked casters perform the same cutout test.
        const VoxelPipelineMap owners{{
            {earlyOpaquePipeline->handle(),opaqueOwner->handle()},
            {surfacePipeline->handle(),maskedOwner->handle()},
            {grassBladePipeline->handle(),grassOwner->handle()},
            {tilePipeline?tilePipeline->handle():VK_NULL_HANDLE,tileOwner?tileOwner->handle():VK_NULL_HANDLE}}};
        recordVoxelOpaqueCommands(command,view.viewProjection,frame.opaque,&owners);
        if(frame.solidArea)resolveSolid(frame,false,true);
        vkCmdNextSubpass(command,VK_SUBPASS_CONTENTS_INLINE);
        const auto recorded=recordVoxelOpaqueCommands(command,view.viewProjection,frame.opaque);
        if(opaqueQuery)vkCmdWriteTimestamp(command,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,slot().timestamps,opaqueQuery);
        if(frame.solidArea&&!deferredMaterials)resolveSolid(frame,false);
        if(opaqueQuery)vkCmdWriteTimestamp(command,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,slot().timestamps,opaqueQuery+1);
        // Test the populated depth attachment before integrating sky radiance.
        // Surviving background pixels still carry the clear depth and ID.
        const VkDeviceSize skyOffset=0;
        const std::array sets{frame.frameSet,frame.skySet};
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,skyPipeline->handle());
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,uint32_t(sets.size()),sets.data(),0,nullptr);
        vkCmdBindVertexBuffers(command,0,1,&skyVertices->buffer,&skyOffset);
        vkCmdDraw(command,3,1,0,0);

        vkCmdEndRenderPass(command);
        return recorded;
    }

    void snapshotAttachment(const Image& source,const Image& target) const {
        snapshotAttachment(source,target,{{0,0},extent});
    }

    void snapshotAttachment(const Image& source,const Image& target,VkRect2D region) const {
        const VkImageSubresourceLayers layer{source.aspect,0,0,1};
        const VkOffset3D offset{region.offset.x,region.offset.y,0};
        const VkImageCopy copy{layer,offset,layer,offset,VkExtent3D{region.extent.width,region.extent.height,1}};
        vkCmdCopyImage(command,source.image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,target.image,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
    }

    void clearTransmissionLayer() const {
        const VkClearColorValue zero{};
        const VkImageSubresourceRange layer{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
        vkCmdClearColorImage(command,outputs[0]->image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&zero,1,&layer);
    }

    uint32_t renderTransparent(const PreparedFrame& frame,const NativeVoxelView& view) const {
        beginVoxelRenderScope(command,transparentPass,transparentTarget,{{0,0},extent});
        setViewport(command,extent);
        const auto recorded=recordVoxelOpaqueCommands(command,view.viewProjection,frame.transparent);
        if(frame.solidGlass)resolveSolid(frame,true);
        vkCmdEndRenderPass(command);
        return recorded;
    }

    void prepareSurfaceQueue(PreparedFrame& frame,NativeVoxelFrame& stats) {
        // A scissored primary pass leaves the other hit records undefined.
        // Keep its tighter rectangle and never scan uninitialised pixels.
        if(!frame.primaryRegion.summaries)return;
        frame.tileCapacity=((extent.width+15)/16)*((extent.height+15)/16);
        stats.surfaceTileCapacity=((extent.width+7)/8)*((extent.height+7)/8);
        const VkDeviceSize bytes=tileBytes(frame.tileCapacity);
        auto& queue=slot().surfaceQueue;
        if(!queue||queue->size<bytes) {
            slot().surfaceKey.reset();
            queue=std::make_unique<Buffer>(device,memory,bytes,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|
                VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|
                VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT|VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,false);
        }
        // Inside the wave envelope tracePixel conservatively marks every
        // ray as potentially wet. The dense launch avoids tile scatter,
        // redundant history clears and rasterising thousands of tiny quads.
        const bool canCullSea=frame.primaryRegion.ceiling[0]>2.f;
        if(computeOcean&&frame.solidSet&&frame.oceanSet&&frame.tiledSea&&canCullSea&&frame.tileCapacity<=properties.limits.maxComputeWorkGroupCount[1]&&
           !std::getenv("VSGRAYSIM_DIRECT_OCEAN")) {
            frame.waterWork=queue->buffer;
            stats.oceanIndirect=true;
        }
        if(profileGpuPasses||stats.qualityBudgetMs>0)ensureBuffer(slot().surfaceCounts,tileHeader,VK_BUFFER_USAGE_TRANSFER_DST_BIT);
        if(frame.primaryKey) {
            frame.tileKey=frame.primaryKey;
            const uint32_t indirect=uint32_t(frame.waterWork!=VK_NULL_HANDLE);
            frame.tileKey->add(std::as_bytes(std::span(&indirect,1)));
            stats.surfaceQueueReused=frame.reusePrimary&&frame.tileKey==slot().surfaceKey;
        }
        if(stats.surfaceQueueReused)return;
        slot().surfaceKey.reset();
        if(!classifySurfaces) {
            constexpr auto stage=VK_SHADER_STAGE_COMPUTE_BIT;
            constexpr auto storage=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            constexpr VkDescriptorSetLayoutBinding b[]={{0,storage,1,stage,nullptr},{1,storage,1,stage,nullptr}};
            classifySurfaces=std::make_unique<VulkanComputeDispatch>(device,native_voxel_surface_queue_comp,b,1,16);
        }
        const std::array buffers{VkDescriptorBufferInfo{solidHits->buffer,0,frame.solidHitBytes},VkDescriptorBufferInfo{queue->buffer,0,bytes}};
        classifySurfaces->update(0,{},buffers);
    }

    void drawScreenTiles(uint32_t capacity,bool visibility=false,bool cached=false) const {
        if(!capacity) {
            constexpr VkDeviceSize offset=0;
            vkCmdBindVertexBuffers(command,0,1,&skyVertices->buffer,&offset);
            vkCmdDraw(command,3,1,0,0);
            return;
        }
        const auto buffer=slot().surfaceQueue->buffer;
        // Each pixel belongs to exactly one list. Zero counts cost no
        // fragment work and don't require a CPU counter readback.
        for(uint32_t bucket=0;bucket<3;++bucket) {
            const auto& pipeline=visibility?visibilityPipeline:(bucket==1&&cached)?classifiedSurfaces[2]:
                bucket<2&&classifiedSurfaces[bucket]?classifiedSurfaces[bucket]:solidPipeline;
            vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline->handle());
            const VkDeviceSize offset=tilePlane(capacity,bucket);
            vkCmdBindVertexBuffers(command,0,1,&buffer,&offset);
            const auto commandIndex=bucket==0?0:bucket+1;
            vkCmdDrawIndirect(command,buffer,commandIndex*sizeof(VkDrawIndirectCommand),1,sizeof(VkDrawIndirectCommand));
        }
    }

    void dispatchVisibleMaterials(VkCommandBuffer cmd,const PreparedFrame& frame) const {
        const auto targets=allocateSet(resolveTargetsLayout);
        std::array<VkDescriptorImageInfo,8> images{};
        images[0]={nearestSampler,visibilityOwners->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        for(size_t i=0;i<3;++i)images[i+1]={VK_NULL_HANDLE,outputs[i]->view,VK_IMAGE_LAYOUT_GENERAL};
        for(size_t i=0;i<4;++i)images[i+4]={VK_NULL_HANDLE,surfaceLighting[i]->view,VK_IMAGE_LAYOUT_GENERAL};
        std::array<VkWriteDescriptorSet,9> writes{};
        for(uint32_t i=0;i<8;++i)
            writes[i]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,targets,i,0,1,
                       i?VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,&images[i],nullptr,nullptr};
        const bool sparse=frame.tileCapacity!=0;
        const VkDescriptorBufferInfo list{sparse?slot().surfaceQueue->buffer:solidHits->buffer,0,
                                           sparse?tileBytes(frame.tileCapacity):sizeof(uint32_t)};
        writes[8]={VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,nullptr,targets,8,0,1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,nullptr,&list,nullptr};
        vkUpdateDescriptorSets(device,uint32_t(writes.size()),writes.data(),0,nullptr);
        const std::array sets{frame.frameSet,frame.solidColorSet,targets,frame.solidSet};
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,deferredLayout,0,uint32_t(sets.size()),sets.data(),0,nullptr);
        // Lists are disjoint by construction. The mixed list must retain
        // per-pixel classification and the direct path covers scissored views.
        for(uint32_t bucket=0;bucket<(sparse?3u:1u);++bucket) {
            const uint32_t mode=!sparse||bucket==2||!deferredPipelines[1]?0u:bucket==1&&frame.cachedModel?3u:bucket+1;
            vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,deferredPipelines[mode]);
            const std::array params{sparse?frame.tileCapacity:0u,bucket};
            vkCmdPushConstants(cmd,deferredLayout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(params),params.data());
            if(sparse)vkCmdDispatchIndirect(cmd,list.buffer,dispatchOffset+16*(bucket+1));
            else vkCmdDispatch(cmd,(extent.width+7)/8,(extent.height+7)/8,1);
        }
    }

    void resolveSolid(const PreparedFrame& frame,bool glass,bool visibility=false) const {
        vkCmdSetScissor(command,0,1,&*frame.solidArea);
        const auto& pipeline=visibility?visibilityPipeline:glass?solidGlassPipeline:solidPipeline;
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline->handle());
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,solidLayout,0,1,&frame.frameSet,0,nullptr);
        if(!glass)vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,solidLayout,1,1,&frame.solidColorSet,0,nullptr);
        if(glass)vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,solidLayout,2,1,&frame.transmissionSet,0,nullptr);
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,solidLayout,3,1,&frame.solidSet,0,nullptr);
        if(glass&&frame.tileCapacity) {
            const auto buffer=slot().surfaceQueue->buffer;
            const VkDeviceSize offset=tileHeader+VkDeviceSize(frame.tileCapacity)*13*12;
            vkCmdBindVertexBuffers(command,0,1,&buffer,&offset);
            vkCmdDrawIndirect(command,buffer,8*16,1,sizeof(VkDrawIndirectCommand));
        } else drawScreenTiles(glass?0:frame.tileCapacity,visibility,frame.cachedModel);
        const VkRect2D full{{0,0},extent};
        vkCmdSetScissor(command,0,1,&full);
    }

    void drawMedium(const PreparedFrame& frame,VkPipeline pipeline,VkDescriptorSet source,VkExtent2D raster,
                    bool traceSolids=false,std::optional<VkRect2D> clip={}) const {
        setViewport(command,raster);
        if(clip)vkCmdSetScissor(command,0,1,&*clip);
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
        const auto selectedLayout=traceSolids?solidLayout:layout;
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,selectedLayout,0,1,&frame.frameSet,0,nullptr);
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,selectedLayout,2,1,&source,0,nullptr);
        if(traceSolids)vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,selectedLayout,3,1,&frame.solidSet,0,nullptr);
        if(frame.waterWork&&source==frame.oceanSet) {
            const VkDeviceSize offset=tilePlane(frame.tileCapacity,3);
            vkCmdBindVertexBuffers(command,0,1,&frame.waterWork,&offset);
            vkCmdDrawIndirect(command,frame.waterWork,sizeof(VkDrawIndirectCommand),1,sizeof(VkDrawIndirectCommand));
        } else drawScreenTiles(0);
    }

    void renderMedium(const PreparedFrame& frame,bool ocean) const {
        beginVoxelRenderScope(command,ocean?oceanPass:transparentPass,
            ocean?oceanTarget:transparentTarget,{{0,0},extent});
        const bool traceSolids=ocean&&frame.solidSet&&!frame.computeWater;
        const auto& pipeline=ocean?(frame.computeWater?oceanPublishPipeline:traceSolids?solidOceanPipeline:oceanPipeline):(frame.cloudBackdropSet?cloudBackdropPipeline:cloudPipeline);
        drawMedium(frame,pipeline->handle(),ocean?frame.oceanSet:(frame.cloudBackdropSet?frame.cloudBackdropSet:frame.transmissionSet),extent,traceSolids);
        vkCmdEndRenderPass(command);
    }

    void rasterCloud(const PreparedFrame& frame,bool packed,bool guided,bool guide) const {
        const VkExtent2D raster=guide?cloudTemporal->guideExtent():VkExtent2D{packed?(extent.width+1u)/2u:extent.width,extent.height};
        const std::array<VkClearValue,2> clear{};
        beginVoxelRenderScope(command,cloudTemporal->tracePass(),cloudTemporal->traceTarget(guide),{{0,0},raster},clear);
        const auto& pipeline=guide?cloudGuidePipeline:(guided?cloudGuidedPipeline:cloudTracePipeline);
        drawMedium(frame,pipeline->handle(),guided?frame.cloudGuidedSet:frame.transmissionSet,raster);
        vkCmdEndRenderPass(command);
    }

    void renderPrecipitation(const PreparedFrame& frame,const GpuHeader& header,bool showRollers) const {
        beginVoxelRenderScope(command,transparentPass,transparentTarget,{{0,0},extent});
        setViewport(command,extent);
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,precipitationPipeline->handle());
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,0,1,&frame.frameSet,0,nullptr);
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,2,1,&frame.precipitationSet,0,nullptr);
        constexpr uint32_t candidatesPerCohort=3*16*16*12,cohortsPerKind=3;
        if(header.environment.medium[0]>0.f)vkCmdDraw(command,4,1,0,6*candidatesPerCohort+1);
        const auto draw=[&](float rate,float moderate,float heavy,uint32_t firstCohort) {
            if(rate>0.f) {
                // The shader fades additional independent cohorts in
                // above these thresholds as the authored rate increases. Each
                // candidate uses a four-vertex strip with two shared corners.
                const uint32_t cohorts=1u+uint32_t(rate>moderate)+uint32_t(rate>heavy);
                vkCmdDraw(command,4,candidatesPerCohort*cohorts,0,candidatesPerCohort*firstCohort);
            }
        };
        // The first instance after the two precipitation cohorts is a
        // fullscreen strip. Composite the water volume behind airborne drops.
        if(showRollers&&header.surfaceField.counts[0])vkCmdDraw(command,4,1,0,6*candidatesPerCohort);
        draw(header.precipitation[0],2.4f,12.f,0);
        draw(header.precipitation[1],.70f,2.7f,cohortsPerKind);
        const uint32_t drops=header.surfaceField.counts[3]*96+(header.surfaceField.counts[0]?320*320*8:0);
        if(drops)vkCmdDraw(command,4,drops,0,candidatesPerCohort*6+2);
        vkCmdEndRenderPass(command);
    }

    void renderOverlays(const PreparedFrame& frame,const NativeVoxelView& view) const {
        struct OverlayCamera {
            NativeMatrix clip;
            std::array<float,2> pixelSize;
        };
        const OverlayCamera camera{view.viewProjection,{1.f/extent.width,1.f/extent.height}};
        const VkClearValue clear{};
        beginVoxelRenderScope(command,overlayPass,overlayTarget,{{0,0},extent},std::span(&clear,1));
        setViewport(command,extent);
        vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,overlayPipeline->handle());
        vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,2,1,&frame.overlayDepthSet,0,nullptr);
        vkCmdPushConstants(command,layout,VK_SHADER_STAGE_VERTEX_BIT,0,sizeof(camera),&camera);
        constexpr VkDeviceSize start=0;
        vkCmdBindVertexBuffers(command,0,1,&slot().overlayVertices->buffer,&start);
        vkCmdDraw(command,6,frame.overlayCount,0,0);
        vkCmdEndRenderPass(command);
    }

    void recordReadback(bool colorOnly,bool overlays) const {
        const auto count=colorOnly?1:outputs.size();
        for(size_t i=0;i<count;++i) {
            VkBufferImageCopy copy{};
            copy.bufferOffset=slot().offset[i];
            copy.imageSubresource={outputs[i]->aspect,0,0,1};
            copy.imageExtent={extent.width,extent.height,1};
            vkCmdCopyImageToBuffer(command,outputs[i]->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                slot().readback->buffer,1,&copy);
        }
        if(overlays) {
            VkBufferImageCopy copy{};
            copy.bufferOffset=slot().overlayOffset;
            copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
            copy.imageExtent={extent.width,extent.height,1};
            vkCmdCopyImageToBuffer(command,displayOverlay->image,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                slot().readback->buffer,1,&copy);
        }
    }

    NativeFramePlan schedule(const NativeVoxelScene& scene,PreparedFrame& frame,const NativeVoxelView& view,const GpuHeader& header,
                             NativeVoxelFrame& stats,std::optional<NativeVoxelReadback> readbackMode,
                             const NativeTemporalFrame& history,const std::shared_ptr<ExternalDisplayBuffer>& mirror) const {
        using Access=NativeGraphAccess;
        constexpr VkPipelineStageFlags transfer=VK_PIPELINE_STAGE_TRANSFER_BIT;
        constexpr VkPipelineStageFlags fragment=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        constexpr VkPipelineStageFlags colorOutput=VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        constexpr VkPipelineStageFlags depthOutput=VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|
            VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        constexpr VkPipelineStageFlags shaderReads=VK_PIPELINE_STAGE_VERTEX_SHADER_BIT|fragment;
        constexpr VkAccessFlags vertexReads=VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_INDEX_READ_BIT;
        constexpr VkImageLayout undefined=VK_IMAGE_LAYOUT_UNDEFINED;
        constexpr VkImageLayout readOnly=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        constexpr VkImageLayout depthReadOnly=VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        constexpr VkImageLayout transferSource=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

        constexpr auto compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        NativeFrameGraph graph;
        const auto finishPlan=[&] {
            auto plan=slot().graphicsPlans.compile(graph);
            stats.graphCacheHit=slot().graphicsPlans.hit();
            return plan;
        };
        const auto image=[&](const Image& allocation,VkImageLayout layout,VkPipelineStageFlags stages,VkAccessFlags access) {
            return graph.importImage({allocation.image,{allocation.aspect,0,allocation.levels,0,1},layout,stages,access});
        };
        const auto read=[&](NativeGraphImageId id,VkImageLayout layout,VkPipelineStageFlags stages,VkAccessFlags access) {
            return NativeGraphImageUse{id,{},stages,access,layout,Access::Read};
        };
        const auto write=[&](NativeGraphImageId id,VkImageLayout layout,VkImageLayout final,
                             VkPipelineStageFlags stages,VkAccessFlags access) {
            return NativeGraphImageUse{id,{},stages,access,layout,Access::Write,final};
        };

        std::array<NativeGraphImageId,4> attachments;
        for(size_t i=0;i<attachments.size();++i) {
            const auto readStage=i==0?colorReadStage:0;
            const bool shaderRead=readStage!=0;
            attachments[i]=image(*outputs[i],haveOutput?(shaderRead?readOnly:transferSource):undefined,
                haveOutput?(shaderRead?readStage:transfer):0,
                haveOutput?(shaderRead?VK_ACCESS_SHADER_READ_BIT:VK_ACCESS_TRANSFER_READ_BIT):0);
        }
        const auto shadowMap=image(*shadowImage,haveShadowAtlas?depthReadOnly:undefined,
            haveShadowAtlas?(fragment|compute):0,haveShadowAtlas?VK_ACCESS_SHADER_READ_BIT:0);

        NativeGraphPass upload{"publish voxel pages",{},{},{},[&](VkCommandBuffer){executeUploads(frame);}};
        NativeGraphPass dma{"transfer voxel pages",{},{},{},[this,&frame](VkCommandBuffer cmd){executeTransfer(cmd,frame);},
                            false,NativeGraphQueue::Transfer};
        auto& copy=contextOwner->transfer?dma:upload;
        if(frame.stagingBytes) {
            const auto stagingId=graph.importBuffer({slot().staging->buffer,frame.stagingBytes,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
            for(const auto& entry:frame.uploads)
                (entry.onTransfer?dma:upload).buffers.push_back({stagingId,entry.offset,entry.length(),transfer,VK_ACCESS_TRANSFER_READ_BIT,Access::Read});
        }

        std::vector<NativeGraphBufferUse> drawInputs;
        const auto instanceData=graph.importBuffer({slot().drawBuffer->buffer,frame.drawDataBytes,
            VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
        drawInputs.push_back({instanceData,0,VK_WHOLE_SIZE,shaderReads,VK_ACCESS_SHADER_READ_BIT,Access::Read});
        std::optional<NativeGraphBufferId> coverage;
        if(frame.solidSet||!frame.clusters.empty()) {
            const auto nodes=graph.importBuffer({spatialBuffer(frame),spatial.gpuPackets().size_bytes(),
                frame.spatialProduct?VkPipelineStageFlags(transfer):VkPipelineStageFlags(VK_PIPELINE_STAGE_HOST_BIT),
                frame.spatialProduct?VkAccessFlags(VK_ACCESS_TRANSFER_WRITE_BIT):VkAccessFlags(VK_ACCESS_HOST_WRITE_BIT)});
            if(frame.spatialProduct&&frame.spatialProduct.needsCompute()){
                NativeGraphPass build{"initialize immutable voxel spatial index"};
                build.buffers.push_back({nodes,0,VK_WHOLE_SIZE,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,Access::Write});
                if(frame.spatialSource){
                    auto& source=frame.spatialSource.get<Buffer>();
                    auto old=graph.importBuffer({source.buffer,source.size,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,true});
                    build.buffers.push_back({old,0,VK_WHOLE_SIZE,transfer,VK_ACCESS_TRANSFER_READ_BIT,Access::Read});
                }
                build.commands=[&frame,dst=spatialBuffer(frame),data=std::as_bytes(spatial.gpuPackets())](VkCommandBuffer cmd){
                    if(frame.spatialSource)vkCmdCopyBuffer(cmd,frame.spatialSource.get<Buffer>().buffer,dst,
                        uint32_t(frame.spatialCopies.size()),frame.spatialCopies.data());
                    for(const auto& range:frame.spatialWrites)
                        for(size_t offset=0;offset<range.size;offset+=65536)
                            vkCmdUpdateBuffer(cmd,dst,range.dstOffset+offset,std::min<size_t>(65536,range.size-offset),
                                              data.data()+range.srcOffset+offset);
                };
                graph.addPass(std::move(build));
            }
            const bool cached=stats.gpuCommandsReused;
            coverage=graph.importBuffer({frame.visibility.buffer,frame.visibility.range,
                cached?VkPipelineStageFlags(compute):0u,cached?VkAccessFlags(VK_ACCESS_SHADER_WRITE_BIT):0u,cached});
            if(!cached)graph.addPass({"project unified voxel spatial index",{},
                {{nodes,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                 {instanceData,0,sizeof(header.shadow),compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                 {*coverage,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}},
                {},[this,clip=std::array{view.viewProjection,frame.guardClip},groups=(stats.spatialLeaves+63u)/64u](VkCommandBuffer cmd){
                    spatialCompute->bind(cmd);
                    spatialCompute->dispatch(cmd,0,{groups,1,1},std::as_bytes(std::span(clip)));
                }});

        }
        std::map<VkBuffer,NativeGraphBufferId> slabIds;
        for(const auto* page:frame.touchedGeometry) {
            const auto& slice=*page->memory;
            const auto& slab=slice.slab->storage;
            frame.computeFrame.batch.use(slab.physical);
            const auto [entry,first]=slabIds.try_emplace(slab.buffer);
            // Active ranges are immutable. Recycled ones have already passed
            // the preceding fence, even if a different range is still in use.
            if(first) {
                entry->second=graph.importBuffer({slab.buffer,slab.size});
                // A slab has only vertex/index readers. Partition it at DMA
                // write boundaries, not at every immutable resident slice.
                drawInputs.push_back({entry->second,0,VK_WHOLE_SIZE,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,vertexReads,Access::Read});
            }
        }
        for(const auto& [_,page]:frame.newGeometry) {
            const auto& slice=*page.memory;
            const auto& shared=slice.slab->storage.physical;
            if(shared&&shared->published())continue;
            copy.buffers.push_back({slabIds.at(slice.slab->storage.buffer),slice.offset,slice.size,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,Access::Write});
        }

        std::vector<NativeGraphImageUse> textureInputs;
        for(const auto& key:frame.touchedTextures) {
            const auto fresh=frame.newTextures.find(key);
            const auto& page=fresh==frame.newTextures.end()?textures.at(key):fresh->second;
            const bool resident=fresh==frame.newTextures.end()||page.image->available();
            frame.computeFrame.batch.use(page.image->physical);
            const auto sampled=fragment|VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
            const auto initial=resident?readOnly:contextOwner->transfer?VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL:undefined;
            const auto id=image(*page.image,resident?readOnly:undefined,
                resident?sampled:0,resident?VK_ACCESS_SHADER_READ_BIT:0);
            // The upload callback carries out the bounded mip blits. The
            // final layout makes their result an explicit graph resource.
            if(!resident) {
                if(contextOwner->transfer)dma.images.push_back(write(id,undefined,initial,transfer,VK_ACCESS_TRANSFER_WRITE_BIT));
                upload.images.push_back(write(id,initial,readOnly,transfer,VK_ACCESS_TRANSFER_WRITE_BIT));
            }
            textureInputs.push_back(read(id,readOnly,sampled,VK_ACCESS_SHADER_READ_BIT));
        }
        for(const auto& strip:frame.uploads)if(strip.rowCount) {
            constexpr auto dst=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            const auto id=image(*strip.image,strip.firstRow?dst:undefined,strip.firstRow?transfer:0,
                                strip.firstRow?VK_ACCESS_TRANSFER_WRITE_BIT:0);
            const bool last=strip.firstRow+strip.rowCount==strip.image->extent.height;
            upload.images.push_back(write(id,dst,last?readOnly:dst,transfer,VK_ACCESS_TRANSFER_WRITE_BIT));
        }
        NativeGraphImageId terrainChart;
        if(frame.terrainPool) {
            const bool resident=frame.adoptChart||(terrainPool&&!frame.detachChart);
            const auto id=image(*frame.terrainPool,resident?readOnly:undefined,
                resident?VkPipelineStageFlags(fragment|compute):0u,resident?VK_ACCESS_SHADER_READ_BIT:0);
            frame.computeFrame.batch.use(frame.terrainPool->physical);
            if(frame.detachChart){
                // Preserve old hot and dormant physical addresses in a private
                // atlas. GPU eviction and updates can now run independently.
                frame.computeFrame.batch.use(terrainPool->physical);
                const auto old=image(*terrainPool,readOnly,compute|fragment,VK_ACCESS_SHADER_READ_BIT);
                constexpr auto dst=VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
                graph.addPass({"detach shared terrain atlas",
                    {read(old,transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT),write(id,dst,dst,transfer,VK_ACCESS_TRANSFER_WRITE_BIT)},
                    {},{},[src=terrainPool->image,out=frame.terrainPool->image,width=terrainPool->extent.width,
                           count=terrainPool->publishedTiles](VkCommandBuffer cmd){
                        // Copy full rows plus a possible tail. Unpopulated
                        // physical slots have no contents worth migrating.
                        constexpr uint32_t side=TerrainPool::size;
                        const uint32_t columns=width/side,rows=count/columns;
                        std::array<VkImageCopy,2> regions{};
                        uint32_t n=0;
                        auto rectangle=[&](uint32_t y,uint32_t w,uint32_t h){
                            auto& region=regions[n++];
                            region.srcSubresource=region.dstSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                            region.srcOffset.y=region.dstOffset.y=int32_t(y);
                            region.extent={w,h,1};
                        };
                        if(rows)rectangle(0,width,side*rows);
                        if(count%columns)rectangle(rows*side,(count%columns)*side,side);
                        vkCmdCopyImage(cmd,src,VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,out,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,n,regions.data());
                    }});
                graph.addPass({"release original terrain atlas",{read(old,readOnly,compute,VK_ACCESS_SHADER_READ_BIT)},{},{},{}});
            }
            terrainChart=id;
            if(!frame.terrainCopies.empty())upload.images.push_back(write(id,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,transfer,VK_ACCESS_TRANSFER_WRITE_BIT));
            textureInputs.push_back(read(id,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
        }
        std::optional<NativeGraphBufferId> solidHit;
        std::optional<NativeGraphBufferId> solidPageBuffer,privatePageBuffer;
        NativeGraphBufferId instances,directory;
        if(frame.solidSet) {
            instances=graph.importBuffer({slot().solidInstances->buffer,frame.solidInstanceBytes,
                VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
            directory=graph.importBuffer({slot().solidDirectory->buffer,frame.solidDirectoryBytes,
                VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
            const auto& pool=solidPool(frame);
            frame.computeFrame.batch.use(pool.physical);
            if(frame.privateBricks)privatePageBuffer=graph.importBuffer({frame.privateBricks->buffer,frame.privateBricks->size,
                compute|fragment,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,true});
            if(!frame.solidPoolCopies.empty())frame.computeFrame.batch.use(solidCells->physical);
            const bool previous=frame.adoptSolid||(!frame.replacementSolidPool&&(!solidSlots.empty()||publishedSolidDirectory)&&!frame.transferSolidPages);
            solidPageBuffer=graph.importBuffer({pool.buffer,pool.size,
                previous?VkPipelineStageFlags(compute|fragment):0u,
                previous?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):0u,true});
            if(!frame.solidPoolCopies.empty()) {
                // Earlier page writes were made visible to shaders only.
                // Resizing introduces a transfer reader on the previous
                // generation, including pages copied during a prior resize.
                const auto oldPool=graph.importBuffer({solidCells->buffer,solidCells->size,
                    compute|fragment|transfer,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT,true});
                upload.buffers.push_back({oldPool,0,VK_WHOLE_SIZE,transfer,VK_ACCESS_TRANSFER_READ_BIT,Access::Read});
            }
            // Coalesce consecutive writes, keeping relocation copies separate
            // from new pages in a growing pool. In-place DMA is fence guarded.
            auto addRange=[&](NativeGraphPass& pass,VkDeviceSize offset,VkDeviceSize size) {
                if(!pass.buffers.empty()) {
                    auto& last=pass.buffers.back();
                    if(last.buffer.value==solidPageBuffer->value&&last.offset+last.size==offset) {
                        last.size+=size;
                        return;
                    }
                }
                pass.buffers.push_back({*solidPageBuffer,offset,size,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,Access::Write});
            };
            for(const auto& range:frame.solidPoolCopies)addRange(upload,range.dstOffset,range.size);
            for(const auto& u:frame.uploads)if(u.buffer==pool.buffer)
                addRange(u.onTransfer?dma:upload,u.bufferOffset,u.bytes.size());
        }
        // Page consumers declare their own reads. No artificial upload fence
        // for a fully resident frame, and no dependency on unrelated pages.
        // New pages are published to the next frame even when no active
        // camera currently reads them. Only empty publication can disappear.
        upload.discardable=upload.images.empty()&&upload.buffers.empty();
        if(!dma.buffers.empty())graph.addPass(std::move(dma));
        graph.addPass(std::move(upload));
        if(frame.terrainBuildCount) {
            const auto jobs=graph.importBuffer({slot().terrainJobs->buffer,stats.terrainBuildInputBytes,
                VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
            // Publish the combined pool after DMA and relocation. The shader
            // owns only freshly allocated slots. Existing pages pass through.
            graph.addPass({"generate changed terrain bricks",{},
                {{jobs,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                 {*solidPageBuffer,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,Access::ReadWrite}},
                {},[this,count=frame.terrainBuildCount](VkCommandBuffer cmd) {
                    terrainBuild->bind(cmd);
                    terrainBuild->dispatch(cmd,0,{count,1,1});
                }});
        }
        if(frame.chartPacketBytes) {
            constexpr VkAccessFlags rw=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            const auto packet=graph.importBuffer({slot().chartPacket->buffer,frame.chartPacketBytes,
                VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
            const auto cache=graph.importBuffer({chartCache->buffer,TerrainPool::cacheBytes,compute,rw});
            const auto cmd=graph.importBuffer({slot().chartCommands->buffer,TerrainPool::commandBytes,0,0,false});
            graph.addPass({"allocate virtual terrain textures",{},
                {{packet,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                 {cache,0,VK_WHOLE_SIZE,compute,rw,Access::ReadWrite},
                 {directory,0,VK_WHOLE_SIZE,compute,rw,Access::ReadWrite},
                 {cmd,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}},
                {},[this](VkCommandBuffer cb){
                    chartAllocator->bind(cb);
                    chartAllocator->dispatch(cb,0,{1,1,1});
                }});
            if(!frame.terrainPlan.payloads.empty())
                graph.addPass({"populate missed terrain textures",
                    {write(terrainChart,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,compute,VK_ACCESS_SHADER_WRITE_BIT)},
                    {{packet,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                     {cmd,0,VK_WHOLE_SIZE,compute|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                       VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT,Access::Read}},
                    {},[this](VkCommandBuffer cb){
                        chartPublish->bind(cb);
                        chartPublish->dispatchIndirect(cb,0,slot().chartCommands->buffer);
                    }});
            graph.addPass({"publish terrain texture counters",{},
                {{cmd,0,32,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT,Access::Read}},{},{}});
        }
        if(frame.terrainPacketBytes) {
            using Table=detail::TerrainResidency;
            constexpr VkAccessFlags rw=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            const auto packet=graph.importBuffer({slot().terrainPacket->buffer,frame.terrainPacketBytes,
                VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
            const auto cache=graph.importBuffer({terrainCache->buffer,Table::cacheBytes,compute,rw});
            const auto cmd=graph.importBuffer({slot().terrainCommands->buffer,Table::indirectBytes,
                VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
            graph.addPass({"allocate and retire voxel brick slots",{},
                {{packet,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                 {cache,0,VK_WHOLE_SIZE,compute,rw,Access::ReadWrite},
                 {directory,0,VK_WHOLE_SIZE,compute,rw,Access::ReadWrite},
                 {cmd,0,VK_WHOLE_SIZE,compute,rw,Access::ReadWrite}},
                {},[this,groups=frame.publishedDirectory->terrain->groups()](VkCommandBuffer cb){
                    terrainAllocator->bind(cb);
                    terrainAllocator->dispatch(cb,0,{groups,1,1});
                }});
            if(!stats.solidDirectoryReused&&!frame.adoptSolid) {
                auto* raster=frame.terrainPool?terrainRaster.get():terrainUntextured.get();
                std::vector<NativeGraphImageUse> charts;
                if(frame.terrainPool)charts.push_back(read(terrainChart,readOnly,compute,VK_ACCESS_SHADER_READ_BIT));
                graph.addPass({"publish DEM and authored bricks",std::move(charts),
                    {{packet,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                     {directory,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                     {cmd,0,VK_WHOLE_SIZE,compute|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                       VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT,Access::Read},
                     {privatePageBuffer.value_or(*solidPageBuffer),0,VK_WHOLE_SIZE,compute,rw,Access::ReadWrite}},
                    {},[this,raster](VkCommandBuffer cb){
                        raster->bind(cb);
                        raster->dispatchIndirect(cb,0,slot().terrainCommands->buffer);
                    }});
            }
            graph.addPass({"publish terrain allocation counters",{},
                {{cmd,0,32,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT,Access::Read}},{},{}});
        }
        if(privatePageBuffer)graph.addPass({"publish private brick addresses",{},
            {{*privatePageBuffer,0,VK_WHOLE_SIZE,compute|fragment,VK_ACCESS_SHADER_READ_BIT,Access::Read},
             {directory,0,VK_WHOLE_SIZE,compute|fragment,VK_ACCESS_SHADER_READ_BIT,Access::Read}},{},{}});
        if(!haveShadowAtlas||!frame.shadowPages->dirtyPages.empty()) {
            auto shadowImages=textureInputs;
            shadowImages.push_back({shadowMap,{},depthOutput,
                VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
                haveShadowAtlas?Access::ReadWrite:Access::Write,depthReadOnly});
            auto shadowInputs=drawInputs;
            if(frame.hasVoxelShadowDraws)for(auto id:{instances,directory,*solidPageBuffer})
                shadowInputs.push_back({id,0,VK_WHOLE_SIZE,fragment,VK_ACCESS_SHADER_READ_BIT,Access::Read});
            graph.addPass({"refresh dirty virtual shadow pages",std::move(shadowImages),std::move(shadowInputs),{},
                [&](VkCommandBuffer){renderShadow(frame);}});
        }

        if(frame.shadowBatch) {
            auto& batch=frame.shadowBatch.get<Buffer>();
            const bool produce=frame.shadowBatch.needsCompute();
            const auto pages=graph.importBuffer({batch.buffer,batch.size,produce?0:VkPipelineStageFlags(transfer),
                produce?0:VkAccessFlags(VK_ACCESS_TRANSFER_WRITE_BIT),!produce});
            const auto layout=produce?VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL:VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            graph.addPass({produce?"publish virtual shadow tiles":"restore virtual shadow tiles",
                {{shadowMap,{},transfer,produce?VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_TRANSFER_WRITE_BIT,
                    layout,produce?Access::Read:Access::Write}},
                {{pages,0,VK_WHOLE_SIZE,transfer,produce?VK_ACCESS_TRANSFER_WRITE_BIT:VK_ACCESS_TRANSFER_READ_BIT,
                    produce?Access::Write:Access::Read}},{},
                [this,&frame,produce,layout,buffer=batch.buffer](VkCommandBuffer cmd){
                    const auto n=uint32_t(frame.shadowCopies.size());
                    if(produce)vkCmdCopyImageToBuffer(cmd,shadowImage->image,layout,buffer,n,frame.shadowCopies.data());
                    else vkCmdCopyBufferToImage(cmd,buffer,shadowImage->image,layout,n,frame.shadowCopies.data());
                }});
            graph.addPass({"publish local shadow atlas",{read(shadowMap,depthReadOnly,compute|fragment,VK_ACCESS_SHADER_READ_BIT)}});
        }

        const auto volume=graph.importBuffer({localCloudBuffer->buffer,localCloudBuffer->size,
            VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
        const auto density=image(frame.densityProduct.get<Image>(),localCloudUpload?undefined:readOnly,
            localCloudUpload?0:VkPipelineStageFlags(compute|fragment),localCloudUpload?0:VK_ACCESS_SHADER_READ_BIT);
        if(localCloudUpload) {
            graph.addPass({"upload published cloud density",
                {write(density,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                    transfer,VK_ACCESS_TRANSFER_WRITE_BIT)},
                {{volume,64,VK_WHOLE_SIZE,transfer,VK_ACCESS_TRANSFER_READ_BIT,Access::Read}},{},
                [this,&frame](VkCommandBuffer cmd) {
                    VkBufferImageCopy copy{};
                    copy.bufferOffset=64;
                    copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
                    copy.imageExtent={localCloudShape[0],localCloudShape[1],localCloudShape[2]};
                    vkCmdCopyBufferToImage(cmd,localCloudBuffer->buffer,frame.densityProduct.get<Image>().image,
                        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&copy);
                }});
        }
        const auto optics=frame.brickProduct?image(frame.brickProduct.get<Image>(),localLightDirty?undefined:readOnly,
            localLightDirty?0:VkPipelineStageFlags(compute|fragment),localLightDirty?0:VK_ACCESS_SHADER_READ_BIT):density;
        const PublishedCloudResources local{volume,density,optics};
        if(localLightDirty) {
            NativeGraphPass pass{"integrate published cloud brick lighting",{
                read(density,readOnly,compute,VK_ACCESS_SHADER_READ_BIT),
                {optics,{},compute,VK_ACCESS_SHADER_WRITE_BIT,VK_IMAGE_LAYOUT_GENERAL,Access::Write}},
                {{volume,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read}},{},
                [this,partial=bool(frame.priorBricks)](VkCommandBuffer cmd) {
                    localLightDispatch->bind(cmd);
                    std::array push{localLightDirection,localDirtyLo,localDirtyHi};
                    push[0][3]=partial?1.f:0.f;
                    localLightDispatch->dispatch(cmd,0,{(localLightShape[0]+3)/4,(localLightShape[1]+3)/4,
                        (localLightShape[2]+3)/4},std::as_bytes(std::span(push)));
                }};
            if(frame.priorBricks) {
                const auto prior=image(frame.priorBricks.get<Image>(),readOnly,compute|fragment,VK_ACCESS_SHADER_READ_BIT);
                pass.images.push_back(read(prior,readOnly,compute,VK_ACCESS_SHADER_READ_BIT));
            }
            graph.addPass(std::move(pass));
        }
        if(localCloudUpload||localLightDirty) {
            // The next frame imports these persistent images in sampled layout, including
            // when no receiver or camera ray in this frame samples the local domain.
            NativeGraphPass ready{"publish sampled cloud field",{},{},{},[](VkCommandBuffer){}};
            local.read(ready,solidComputeAvailable?VkPipelineStageFlags(compute|fragment):fragment,true);
            graph.addPass(std::move(ready));
        }
        // One linear radiance field for shells, traced surfaces, glazing
        // and ocean. A single import also orders later compute readers.
        auto computedResource=[](const GpuComputedResourcePool::Lease& lease){
            NativeGraphImage resource{lease.get<Image>().image,{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1}};
            if(!lease.needsCompute()){
                resource.layout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                resource.stages=VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
                resource.access=VK_ACCESS_SHADER_READ_BIT;
            }
            return resource;
        };
        std::optional<NativeGraphImageUse> cloudTransmittance;
        if(frame.shadowProduct) {
            const auto& product=frame.shadowProduct;
            std::optional<NativeGraphImageId> prior;
            if(frame.previousShadow)prior=graph.importImage(computedResource(frame.previousShadow));
            const auto cloudMap=graph.computedImage(product.key(),computedResource(product),[&](NativeGraphImageId id){
                constexpr auto outer=NativeCloudShadow::resolution,inner=NativeCloudShadow::localResolution;
                const uint32_t phase=prior?pendingShadow->phase:0;
                stats.cloudShadowTilesUpdated=(outer*outer+inner*inner)/(phase>4?128u:(phase?256u:64u));
                auto pass=cloudShadow->producer(id,instanceData,local,header.cloudShadowWindow,phase);
                if(prior)pass.images.push_back(read(*prior,readOnly,compute,VK_ACCESS_SHADER_READ_BIT));
                return pass;
            });
            cloudTransmittance=read(cloudMap,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT);
        }
        std::optional<NativeGraphImageUse> skyReflection;
        if(header.ocean.spectral[2]!=0u) {
            const auto& sky=frame.skyProduct;
            stats.skyRadianceUsed=true;
            stats.skyRadianceReused=!sky.needsCompute();
            const auto reflection=graph.computedImage(sky.key(),computedResource(sky),
                [&](NativeGraphImageId id){return oceanSky->producer(id,instanceData,local);});
            skyReflection=read(reflection,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT);
        }
        auto surfaceImages=textureInputs;
        if(skyReflection)surfaceImages.push_back(*skyReflection);
        surfaceImages.push_back(read(shadowMap,depthReadOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
        if(cloudTransmittance)surfaceImages.push_back(*cloudTransmittance);
        std::vector<NativeGraphImageUse> deferredImages;
        if(deferredMaterials&&frame.solidArea) {
            deferredImages=surfaceImages;
            for(auto& input:deferredImages)input.stages=compute;
            const auto owners=image(*visibilityOwners,undefined,0,0);
            surfaceImages.push_back(write(owners,undefined,readOnly,colorOutput,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT));
            deferredImages.push_back(read(owners,readOnly,compute,VK_ACCESS_SHADER_READ_BIT));
        }
        for(size_t i=0;i<3;++i)surfaceImages.push_back(write(attachments[i],undefined,transferSource,colorOutput,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT));
        surfaceImages.push_back(write(attachments[3],undefined,transferSource,depthOutput,VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT));
        std::array<NativeGraphImageId,lightingSurfaceCount> lightingAttachments;
        if(screenLighting)for(size_t i=0;i<lightingAttachments.size();++i) {
            lightingAttachments[i]=image(*surfaceLighting[i],undefined,0,0);
            surfaceImages.push_back(write(lightingAttachments[i],undefined,readOnly,colorOutput,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT));
        }
        auto opaqueDrawInputs=drawInputs;
        std::vector<NativeGraphBufferUse> solidResolveInputs;
        std::vector<NativeGraphPassId> beforeOpaque;
        if(frame.solidSet) {
            solidHit=graph.importBuffer({solidHits->buffer,frame.solidHitBytes,
                lastPrimaryKey?VkPipelineStageFlags(compute|fragment):0,
                lastPrimaryKey?VkAccessFlags(VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT):0,
                bool(lastPrimaryKey)});
            const auto computeRead=[&](NativeGraphBufferId id) {
                return NativeGraphBufferUse{id,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read};
            };
            const auto probeData=graph.importBuffer({solidProbeData->buffer,solidProbeDataBytes+frame.solidSunBytes,
                solidProbesInitialized?VkPipelineStageFlags(compute|fragment|transfer):0,
                solidProbesInitialized?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT):0,
                solidProbesInitialized});
            if(frame.previousProbeBacking){
                // On camera adoption or visibility resize preserve the spatial
                // probe prefix; dirty cells still pass through normal validation.
                const auto src=frame.previousProbeBacking->buffer;
                const auto old=graph.importBuffer({src,solidProbeDataBytes,compute|fragment|transfer,
                    VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_TRANSFER_WRITE_BIT|VK_ACCESS_TRANSFER_READ_BIT,true});
                beforeOpaque.push_back(graph.addPass({"retain world-space lighting probes",{},
                    {{old,0,solidProbeDataBytes,transfer,VK_ACCESS_TRANSFER_READ_BIT,Access::Read},
                     {probeData,0,solidProbeDataBytes,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,Access::Write}},
                    {},[src,dst=solidProbeData->buffer](VkCommandBuffer cmd){
                        const VkBufferCopy copy{0,0,solidProbeDataBytes};
                        vkCmdCopyBuffer(cmd,src,dst,1,&copy);
                    }}));
                stats.retainedProbeBytes=solidProbeDataBytes;
            }
            if(!frame.solidProbeJobs.empty()) {
                const auto jobs=graph.importBuffer({slot().solidProbeJobs->buffer,frame.solidProbeJobs.size()*sizeof(SolidProbeJob),
                    VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
                beforeOpaque.push_back(graph.addPass({"refresh dirty solid voxel probes",{},
                    {computeRead(instances),computeRead(directory),computeRead(*solidPageBuffer),computeRead(jobs),
                     {probeData,0,solidProbeDataBytes,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}},
                    {},[&](VkCommandBuffer cmd) {
                        solidProbeCompute->bind(cmd);
                        solidProbeCompute->dispatch(cmd,0,{uint32_t(frame.solidProbeJobs.size()),1,1},
                            std::as_bytes(std::span(frame.solidProbeLight)));
                    }}));
            }
            // Restore only valid cells. The dispatch above always handles
            // missing probes and key invalidations in the private bank.
            for(bool publish:{false,true}){
                NativeGraphPass pass{publish?"store lighting blocks":"restore lighting blocks"};
                for(const auto& block:frame.probeBlocks){
                    if(block.product.needsCompute()!=publish)continue;
                    const auto size=block.copies.size()*(solidProbeDataBytes/solidProbeCount);
                    const auto id=graph.importBuffer({block.product.get<Buffer>().buffer,size,
                        publish?0u:VkPipelineStageFlags(transfer),publish?0u:VkAccessFlags(VK_ACCESS_TRANSFER_WRITE_BIT),!publish});
                    pass.buffers.push_back({id,0,size,transfer,publish?VK_ACCESS_TRANSFER_WRITE_BIT:VK_ACCESS_TRANSFER_READ_BIT,
                        publish?Access::Write:Access::Read});
                }
                if(pass.buffers.empty())continue;
                pass.buffers.push_back({probeData,0,solidProbeDataBytes,transfer,
                    publish?VK_ACCESS_TRANSFER_READ_BIT:VK_ACCESS_TRANSFER_WRITE_BIT,publish?Access::Read:Access::Write});
                pass.commands=[publish,bank=solidProbeData->buffer,&frame](VkCommandBuffer cmd){
                    for(const auto& block:frame.probeBlocks)if(block.product.needsCompute()==publish){
                        auto shared=block.product.get<Buffer>().buffer;
                        vkCmdCopyBuffer(cmd,publish?bank:shared,publish?shared:bank,
                            uint32_t(block.copies.size()),block.copies.data());
                    }
                };
                beforeOpaque.push_back(graph.addPass(std::move(pass)));
            }
            auto traceDirectory=computeRead(directory);
            const bool writeFeedback=frame.solidArea&&!frame.reusePrimary&&!frame.terrainPlan.table.empty();
            if(writeFeedback) {
                traceDirectory.access|=VK_ACCESS_SHADER_WRITE_BIT;
                traceDirectory.mode=Access::ReadWrite;
            }
            if(!frame.reusePrimary)graph.addPass({"trace sparse solid voxels",{},
                {computeRead(instances),traceDirectory,computeRead(*solidPageBuffer),computeRead(*coverage),
                 {*solidHit,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}},
                {},[this,area=frame.solidArea,region=frame.primaryRegion](VkCommandBuffer cmd) mutable {
                    if(!area)throw std::logic_error("unconsumed primary rays survived graph compilation");
                    // Populate a halo for projected normal/paint taps and the
                    // last partially occupied 16x16 edge group. Keep full pitch
                    // and global pixel centres for previous-frame reprojection.
                    const std::array origin{uint32_t(std::max(0,area->offset.x-2)),
                                            uint32_t(std::max(0,area->offset.y-2))};
                    const auto width=std::min(extent.width,uint32_t(area->offset.x)+area->extent.width+16)-origin[0];
                    const auto height=std::min(extent.height,uint32_t(area->offset.y)+area->extent.height+16)-origin[1];
                    solidCompute->bind(cmd);
                    region.origin=origin;
                    solidCompute->dispatch(cmd,0,{(width+7u)/8u,(height+7u)/8u,1},std::as_bytes(std::span(&region,1)));
                },true});
            if(writeFeedback)graph.addPass({"publish terrain texture demand",{},
                {{directory,0,VK_WHOLE_SIZE,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT,Access::Read}},{},{}});
            if(frame.solidSunBytes&&!frame.reuseSolar) {
                std::vector<NativeGraphBufferUse> uses{computeRead(instances),computeRead(directory),
                    computeRead(*solidPageBuffer),computeRead(*solidHit),
                    {probeData,solidProbeDataBytes,frame.solidSunBytes-stats.glassVisibilityBytes,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}};
                if(stats.glassVisibilityBytes) {
                    const auto start=solidProbeDataBytes+frame.solidSunBytes-stats.glassVisibilityBytes;
                    beforeOpaque.push_back(graph.addPass({"cache voxel pane light paths",{},
                        {computeRead(instances),computeRead(directory),computeRead(*solidPageBuffer),computeRead(*solidHit),
                         {probeData,start,stats.glassVisibilityBytes,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}},
                        {},[&,lamps=header.pointLightInfo[0]](VkCommandBuffer cmd) {
                            paneLightCompute->bind(cmd);
                            paneLightCompute->dispatch(cmd,0,{(extent.width+7)/8,(extent.height+7)/8,1u+lamps},
                                std::as_bytes(std::span(frame.solarRange).first<1>()));
                        }}));
                }
                if(frame.receiverRead)uses.push_back(computeRead(graph.importBuffer({frame.receiverRead->buffer,
                    frame.receiverRead->size,compute,VK_ACCESS_SHADER_WRITE_BIT,true})));
                if(frame.receiverWrite) {
                    const auto bank=graph.importBuffer({frame.receiverWrite->buffer,frame.receiverWrite->size,
                        compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,true});
                    uses.push_back({bank,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write});
                }
                beforeOpaque.push_back(graph.addPass({"cache voxel solar visibility",{},std::move(uses),
                    {},[&](VkCommandBuffer cmd) {
                        solidSunCompute->bind(cmd);
                        const uint32_t group=frame.fullSolar?8:16;
                        solidSunCompute->dispatch(cmd,0,{(extent.width+group-1)/group,(extent.height+group-1)/group,1},
                            std::as_bytes(std::span(&frame.receiver,1)));
                    }}));
            }
            for(const auto id:{*solidHit,instances,directory,*solidPageBuffer,probeData})
                solidResolveInputs.push_back({id,0,VK_WHOLE_SIZE,fragment,VK_ACCESS_SHADER_READ_BIT,Access::Read});
            if(frame.solidArea)
                opaqueDrawInputs.insert(opaqueDrawInputs.end(),solidResolveInputs.begin(),solidResolveInputs.end());
        }
        std::optional<NativeGraphBufferUse> tileDraw;
        if(frame.tileCapacity) {
            const auto buffer=slot().surfaceQueue->buffer;
            const auto size=tileBytes(frame.tileCapacity);
            const auto cached=stats.surfaceQueueReused;
            const auto work=graph.importBuffer({buffer,size,cached?VkPipelineStageFlags(compute):0u,
                cached?VkAccessFlags(VK_ACCESS_SHADER_WRITE_BIT):0u,cached});
            if(!cached) {
                graph.addPass({"initialize surface lists",{},{{work,0,tileHeader,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,Access::Write}},
                    {},[buffer,columns=uint32_t(1+(uint64_t(frame.tileCapacity)*4-1)/properties.limits.maxComputeWorkGroupCount[1])](VkCommandBuffer cmd) {
                        // A 4K view can have more than 65535 visible groups.
                        // Fan the compact work list out over both dispatch axes.
                        const VkDrawIndirectCommand commands[9]={{6,0,0,0},{6,0,0,0},{6,0,0,0},{6,0,0,0},
                            {4,0,1,0},{columns,0,1,0},{columns,0,1,0},{columns,0,1,0},{6,0,0,0}};
                        static_assert(sizeof(commands)==tileHeader);
                        vkCmdUpdateBuffer(cmd,buffer,0,sizeof(commands),commands);
                    }});
                const std::array<uint32_t,4> params{(extent.width+7)/8,(extent.height+7)/8,
                    frame.primaryRegion.summaries,frame.waterWork?2u:uint32_t(frame.tiledSea)};
                beforeOpaque.push_back(graph.addPass({"compact opaque and ocean tiles",{},
                    {{*solidHit,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                     {work,0,tileHeader,compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,Access::ReadWrite},
                     {work,tileHeader,size-tileHeader,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}},
                    {},[this,params](VkCommandBuffer cmd) {
                        classifySurfaces->bind(cmd);
                        classifySurfaces->dispatch(cmd,0,{(params[0]+15)/16,(params[1]+15)/16,1},
                            std::as_bytes(std::span(params)));
                    }}));
            }
            tileDraw=NativeGraphBufferUse{work,0,VK_WHOLE_SIZE,
                VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT|VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                VK_ACCESS_INDIRECT_COMMAND_READ_BIT|VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,Access::Read};
            opaqueDrawInputs.push_back(*tileDraw);
            if(profileGpuPasses||stats.qualityBudgetMs>0) {
                const auto dest=slot().surfaceCounts->buffer;
                const auto counts=graph.importBuffer({dest,tileHeader,0,0,false});
                graph.addPass({"sample surface counters",{},
                    {{work,0,tileHeader,transfer,VK_ACCESS_TRANSFER_READ_BIT,Access::Read},
                     {counts,0,tileHeader,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,Access::Write}}, {},
                    [buffer,dest](VkCommandBuffer cmd){const VkBufferCopy copy{0,0,tileHeader};vkCmdCopyBuffer(cmd,buffer,dest,1,&copy);}});
                graph.addPass({"publish surface counters",{},{{counts,0,tileHeader,VK_PIPELINE_STAGE_HOST_BIT,
                    VK_ACCESS_HOST_READ_BIT,Access::Read}},{},{}});
            }
        }
        if(!frame.clusters.empty()) {
            constexpr VkPipelineStageFlags compute=VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
            const auto clusterCount=uint32_t(frame.clusters.size());
            const auto clusterMetadata=graph.importBuffer({slot().clusterInput->buffer,NativeGpuClusters::inputBytes(clusterCount),
                VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
            const bool cached=stats.gpuCommandsReused;
            const auto indirect=graph.importBuffer({slot().clusterIndirect->buffer,NativeGpuClusters::commandBytes(clusterCount),
                cached?VkPipelineStageFlags(compute):0u,cached?VkAccessFlags(VK_ACCESS_SHADER_WRITE_BIT):0u,cached});
            if(!cached)beforeOpaque.push_back(graph.addPass({"GPU cluster cull and resident LOD selection",{},
                {{clusterMetadata,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                 {*coverage,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,Access::ReadWrite},
                 {indirect,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}},
                {},[this](VkCommandBuffer cmd){gpuClusters->record(cmd);}}));
            opaqueDrawInputs.push_back({indirect,0,VK_WHOLE_SIZE,VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
                VK_ACCESS_INDIRECT_COMMAND_READ_BIT,Access::Read});
        }
        if(coverage)graph.addPass({"publish spatial streaming demand",{},
                {{*coverage,0,VK_WHOLE_SIZE,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT,Access::Read}},{},{}});
        const auto surfaces=graph.addPass({"opaque voxel surfaces and sky",std::move(surfaceImages),std::move(opaqueDrawInputs),std::move(beforeOpaque),
            [&](VkCommandBuffer){stats.draws=renderOpaque(frame,view);}});

        // One graph identity spans two non-overlapping logical lifetimes.
        // The lighting copy must finish reading it before water/glass/edge
        // snapshots overwrite it. WAR is generated even without explicit edges.
        const bool water=frame.oceanSet!=VK_NULL_HANDLE;
        const bool glass=!frame.transparent.empty()||frame.solidGlass;
        const bool snapshotNeeded=water||glass||frame.solidEdgeArea;
        NativeGraphPoolId hdrPool;
        NativeGraphImageId background,breakerImage,rollerImage;
        if(stats.hybridLighting||snapshotNeeded) {
            const bool sampled=scratchLayout==readOnly;
            const std::array storage{NativeGraphImage{opaqueSnapshot->image,
                {opaqueSnapshot->aspect,0,opaqueSnapshot->levels,0,1},scratchLayout,
                sampled?VkPipelineStageFlags(fragment|compute):scratchLayout==transferSource?VkPipelineStageFlags(transfer):0,
                sampled?VkAccessFlags(VK_ACCESS_SHADER_READ_BIT):scratchLayout==transferSource?VkAccessFlags(VK_ACCESS_TRANSFER_READ_BIT):0}};
            hdrPool=graph.transientPool(storage);
            if(stats.hybridLighting)background=graph.transientImage(hdrPool);
            if(stats.hybridLighting&&snapshotNeeded)
                stats.sharedAttachmentBytes=uint64_t(extent.width)*extent.height*(formats[0]==VK_FORMAT_R16G16B16A16_SFLOAT?8:16);
        }
        auto composed=surfaces;
        if(!deferredImages.empty()) {
            // Preserve non-solid samples in all seven planes. Depth is final
            // at the end of visibility and is never re-derived from distance.
            const auto preserve=[&](NativeGraphImageId plane) {
                deferredImages.push_back({plane,{},compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,
                                          VK_IMAGE_LAYOUT_GENERAL,Access::ReadWrite});
            };
            for(size_t i=0;i<3;++i)preserve(attachments[i]);
            // The external solar layer stays read-only through the solid pass.
            for(size_t i=0;i<4;++i)preserve(lightingAttachments[i]);
            auto buffers=solidResolveInputs;
            buffers.push_back(drawInputs.front());
            for(auto& b:buffers)b.stages=compute;
            if(tileDraw) {
                auto work=*tileDraw;
                work.stages=compute|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
                work.access=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_INDIRECT_COMMAND_READ_BIT;
                buffers.push_back(work);
            }
            composed=graph.addPass({"resolve visible voxel materials",std::move(deferredImages),std::move(buffers),{surfaces},
                [&](VkCommandBuffer cmd){dispatchVisibleMaterials(cmd,frame);}});
        }
        if(stats.hybridLighting) {
            const NativeScreenLightingInputs inputs{attachments[0],attachments[3],lightingAttachments[0],lightingAttachments[1],
                lightingAttachments[2],lightingAttachments[3],attachments[2],attachments[1],outputs[2]->view,outputs[1]->view,
                background,opaqueSnapshot->image,opaqueSnapshot->view,outputs[0]->image,outputs[0]->view,outputs[3]->view,
                surfaceLighting[0]->view,surfaceLighting[1]->view,surfaceLighting[2]->view,surfaceLighting[3]->view,
                lightingAttachments[4],surfaceLighting[4]->view};
            composed=screenLighting->append(graph,inputs,composed,
                {view.viewProjection,header.inverseClip,view.eye,14.f,100.f,view.layer,header.sunDirection,header.sun,activeView,history.allowHistory,
                 header.pointLightInfo,header.pointLights,header.sky,scene.radiancePatches});
            stats.worldRadiancePatches=screenLighting->worldPatchCount();
        }
        if(stats.temporalResolved&&!upscaling()) {
            composed=temporal->append(graph,{attachments[0],attachments[2],attachments[3],attachments[1],
                outputs[0]->image,outputs[0]->view,outputs[2]->view,outputs[3]->view,outputs[1]->view},composed,history);
        }
        const auto compositeColor=NativeGraphImageUse{attachments[0],{},colorOutput,
            VK_ACCESS_COLOR_ATTACHMENT_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,Access::ReadWrite};
        const auto copyDestination=[&](NativeGraphImageId id){return write(id,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,transfer,VK_ACCESS_TRANSFER_WRITE_BIT);};
        if(water) {
            const auto sceneDepth=image(*depthSnapshot,haveDepthSnapshot?readOnly:undefined,
                haveDepthSnapshot?(fragment|compute):0,haveDepthSnapshot?VK_ACCESS_SHADER_READ_BIT:0);
            background=graph.transientImage(hdrPool);
            const auto snapshot=graph.addPass({"opaque scene snapshot for ocean",{
                    read(attachments[0],transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT),copyDestination(background),
                    read(attachments[3],transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT),copyDestination(sceneDepth)},
                {},{composed},[&](VkCommandBuffer){
                    snapshotAttachment(*outputs[0],*opaqueSnapshot);snapshotAttachment(*outputs[3],*depthSnapshot);
                }});
            auto waterImages=std::vector<NativeGraphImageUse>{
                    read(background,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT),
                    read(sceneDepth,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT),compositeColor,
                    {attachments[3],{},depthOutput,VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                        VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,Access::ReadWrite}};
            if(cloudTransmittance)waterImages.push_back(*cloudTransmittance);
            waterImages.push_back(read(shadowMap,depthReadOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
            if(skyReflection)waterImages.push_back(*skyReflection);
            if(header.oceanDisturbance.counts[2]!=0u) {
                const auto wake=graph.importImage(oceanWakeField->resource());
                breakerImage=oceanWakeField->append(graph,wake,instanceData,rollerImage);
                waterImages.push_back(read(wake,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
            }
            if(header.ocean.spectral[3]!=0u) {
                const auto& allocation=*slot().oceanBounds;
                const auto bounds=image(allocation,undefined,0,0);
                graph.addPass({"bound ocean secondary rays",{
                        read(sceneDepth,readOnly,compute,VK_ACCESS_SHADER_READ_BIT),
                        write(bounds,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,compute,VK_ACCESS_SHADER_WRITE_BIT)},
                    {},{snapshot},[this,size=allocation.extent](VkCommandBuffer cmd) {
                        oceanBoundsDispatch->bind(cmd);
                        oceanBoundsDispatch->dispatch(cmd,0,{size.width,size.height,1});
                    }});
                waterImages.push_back(read(bounds,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
            }
            auto oceanInputs=drawInputs;
            if(frame.tiledSea)oceanInputs.push_back(solidResolveInputs.front());
            if(frame.solidSet)oceanInputs.insert(oceanInputs.end(),std::next(solidResolveInputs.begin()),std::prev(solidResolveInputs.end()));
            auto waterReady=snapshot;
            if(frame.computeWater) {
                constexpr auto general=VK_IMAGE_LAYOUT_GENERAL;
                const auto result=image(*oceanPixels,haveWaterImages?general:undefined,
                    haveWaterImages?fragment:0,haveWaterImages?VK_ACCESS_SHADER_READ_BIT:0);
                const auto prior=image(*oceanSpreads[waterIndex],haveWaterImages?general:undefined,
                    haveWaterImages?compute:0,haveWaterImages?VK_ACCESS_SHADER_WRITE_BIT:0);
                const auto next=image(*oceanSpreads[1-waterIndex],haveWaterImages?general:undefined,
                    haveWaterImages?compute:0,haveWaterImages?VK_ACCESS_SHADER_READ_BIT:0);
                if(!haveWaterImages) {
                    graph.addPass({"initialize ocean history",{copyDestination(prior)}, {},{},
                        [this](VkCommandBuffer cmd) {
                            constexpr VkClearColorValue zero{};
                            constexpr VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                            vkCmdClearColorImage(cmd,oceanSpreads[waterIndex]->image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&zero,1,&range);
                        }});
                }
                std::vector<NativeGraphImageUse> publish{waterImages[2],waterImages[3],
                    read(result,general,fragment,VK_ACCESS_SHADER_READ_BIT)};
                waterImages.erase(waterImages.begin()+2,waterImages.begin()+4);
                for(auto& use:waterImages)use.stages=compute;
                waterImages.push_back(read(prior,general,compute,VK_ACCESS_SHADER_READ_BIT));
                // Sparse and direct dispatch use identical tile ownership.
                // Alias the water output as a quarter-rate hit cache.
                auto reflectionImages=waterImages;
                reflectionImages.push_back(write(result,general,general,compute,VK_ACCESS_SHADER_WRITE_BIT));
                if(frame.waterWork) {
                    // A skipped tile must not expose a reflection from two frames ago.
                    graph.addPass({"invalidate sparse ocean history",{copyDestination(next)}, {},{},
                        [this](VkCommandBuffer cmd) {
                            constexpr VkClearColorValue zero{};
                            constexpr VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                            vkCmdClearColorImage(cmd,oceanSpreads[1-waterIndex]->image,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&zero,1,&range);
                        }});
                    waterImages.push_back({next,{},compute,VK_ACCESS_SHADER_WRITE_BIT,general,Access::ReadWrite});
                } else waterImages.push_back(write(next,general,general,compute,VK_ACCESS_SHADER_WRITE_BIT));
                waterImages.push_back({result,{},compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,general,Access::ReadWrite});
                // Carry only the frame header and actually bound query inputs.
                // Off-screen reflectors need their directory, never a primary dispatch.
                oceanInputs.erase(oceanInputs.begin()+1,oceanInputs.begin()+drawInputs.size());
                for(auto& use:oceanInputs)use.stages=compute;
                OceanReprojection pc{previousWaterClip,{previousEye[0],previousEye[1],previousEye[2],
                    frame.reuseWater?1.f:0.f}};
                pc.work[1]=waterIndex; // alternate spatial reflection witnesses
                if(frame.waterWork) {
                    pc.work[0]=uint32_t(tilePlane(frame.tileCapacity,3)/sizeof(float));
                    auto work=*tileDraw;
                    work.stages=compute|VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT;
                    work.access=VK_ACCESS_INDIRECT_COMMAND_READ_BIT|VK_ACCESS_SHADER_READ_BIT;
                    oceanInputs.push_back(work);
                }
                const auto lobe=image(*sceneLobe,haveWaterImages?general:undefined,
                    haveWaterImages?compute:0,haveWaterImages?VK_ACCESS_SHADER_READ_BIT:0);
                const auto& wave=frame.waveProduct;
                stats.oceanSpectrumReused=!wave.needsCompute();
                const auto waves=graph.computedImage(wave.key(),computedResource(wave),[&](NativeGraphImageId id){
                    return NativeGraphPass{"generate ocean spectrum",{write(id,general,general,compute,VK_ACCESS_SHADER_WRITE_BIT)},
                        {oceanInputs.front()},{},[this,&frame,pc](VkCommandBuffer cmd) {
                            spectrumKernel->record(cmd,frame,{512,256},pc,true);
                        }};
                });
                const auto spectrumRead=read(waves,readOnly,compute,VK_ACCESS_SHADER_READ_BIT);
                reflectionImages.push_back(spectrumRead);
                if(frame.waterWork) {
                    graph.addPass({"clear sparse reflection guide",{copyDestination(lobe)},{},{},[this](VkCommandBuffer cmd) {
                        constexpr VkClearColorValue zero{};
                        constexpr VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                        vkCmdClearColorImage(cmd,sceneLobe->image,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,&zero,1,&range);
                    }});
                    reflectionImages.push_back({lobe,{},compute,VK_ACCESS_SHADER_WRITE_BIT,general,Access::ReadWrite});
                } else reflectionImages.push_back(write(lobe,general,general,compute,VK_ACCESS_SHADER_WRITE_BIT));
                graph.addPass({"trace half ocean reflection",std::move(reflectionImages),oceanInputs,{snapshot},
                    [this,&frame,pc](VkCommandBuffer cmd) {
                        (frame.solidSet?solidReflectionKernel:reflectionKernel)->record(cmd,frame,extent,pc);
                    }});
                waterImages.push_back(spectrumRead);
                waterImages.push_back(read(lobe,general,compute,VK_ACCESS_SHADER_READ_BIT));
                waterReady=graph.addPass({"compute ocean radiance",std::move(waterImages),std::move(oceanInputs),{snapshot},
                    [this,&frame,pc](VkCommandBuffer cmd) {
                        (frame.solidSet?solidOceanKernel:oceanKernel)->record(cmd,frame,extent,pc);
                    }});
                waterImages=std::move(publish);
                oceanInputs=drawInputs;
                if(frame.waterWork)oceanInputs.push_back(*tileDraw);
            }
            composed=graph.addPass({"ocean surface and water path",std::move(waterImages),std::move(oceanInputs),{waterReady},
                [&](VkCommandBuffer){renderMedium(frame,true);}});
        }
        if(stats.cloudTemporalResolved) {
            const NativeCloudTemporalInputs inputs{attachments[0],attachments[3],local,
                profileGpuPasses&&stats.cloudRayQueueBytes?slot().cloudRayCounters->buffer:VK_NULL_HANDLE,
                outputs[0]->view,outputs[3]->view};
            const std::array cloudInputs{NativeGraphBufferUse{instanceData,0,VK_WHOLE_SIZE,shaderReads,
                VK_ACCESS_SHADER_READ_BIT,Access::Read}};
            const NativeCloudFlash flash{header.inverseClip,header.lightningLower,header.lightningUpper,
                {header.eye[0],header.eye[1],header.eye[2],header.atmosphere[0]}};
            composed=cloudTemporal->append(graph,inputs,composed,cloudInputs,stats.cloudHistoryReused,
                stats.cloudCheckerboard,header.cloudHistorySampling[1],flash,header.cloudHistorySampling[2]!=0u,
                [&](bool guide){rasterCloud(frame,stats.cloudCheckerboard,header.cloudHistorySampling[2]!=0u,guide);});
        } else if(header.cloudOrigin[3]>0.f||localInView) {
            auto mediumInputs=drawInputs;
            NativeGraphPass clouds{"depth-clipped single-object clouds",{
                    read(attachments[3],depthReadOnly,fragment,VK_ACCESS_SHADER_READ_BIT),compositeColor},
                std::move(mediumInputs),{composed},[&](VkCommandBuffer){renderMedium(frame,false);}};
            local.read(clouds,fragment,true);
            if(frame.cloudBackdropSet) {
                const auto backdrop=image(*cloudBackdrop,undefined,0,0);
                graph.addPass({"integrate regional cloud backdrop",{
                        read(attachments[3],depthReadOnly,compute,VK_ACCESS_SHADER_READ_BIT),
                        write(backdrop,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL,compute,VK_ACCESS_SHADER_WRITE_BIT)},
                    {{instanceData,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read},
                     {volume,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read}},{composed},
                    [this](VkCommandBuffer cmd) {
                        cloudBackdropDispatch->bind(cmd);
                        cloudBackdropDispatch->dispatch(cmd,0,{(cloudBackdrop->extent.width+7)/8,
                            (cloudBackdrop->extent.height/3+7)/8,1});
                    }});
                clouds.images.push_back(read(backdrop,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
            }
            composed=graph.addPass(std::move(clouds));
        }
        if(glass) {
            background=graph.transientImage(hdrPool);
            const auto snapshot=graph.addPass({"opaque color snapshot",{
                    read(attachments[0],transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT),
                    copyDestination(background)},{},{composed},
                [&](VkCommandBuffer){snapshotAttachment(*outputs[0],*opaqueSnapshot);}});
            auto ready=snapshot;
            if(view.layer==NativeVoxelLayer::Transmission)ready=graph.addPass({"isolate transmission lighting",{
                    write(attachments[0],VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                        transfer,VK_ACCESS_TRANSFER_WRITE_BIT)},{},{snapshot},[&](VkCommandBuffer){clearTransmissionLayer();}});

            auto glassImages=textureInputs;
            glassImages.push_back(read(shadowMap,depthReadOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
            glassImages.push_back(read(background,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
            glassImages.push_back(read(attachments[3],depthReadOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
            if(cloudTransmittance)glassImages.push_back(*cloudTransmittance);
            if(skyReflection)glassImages.push_back(*skyReflection);
            glassImages.push_back(compositeColor);
            auto glassInputs=drawInputs;
            if(frame.solidGlass&&tileDraw)glassInputs.push_back(*tileDraw);
            if(frame.solidGlass)glassInputs.insert(glassInputs.end(),solidResolveInputs.begin(),solidResolveInputs.end());
            composed=graph.addPass({"sorted linear glass composite",std::move(glassImages),std::move(glassInputs),{ready},
                [&](VkCommandBuffer){stats.draws+=renderTransparent(frame,view);}});
        }

        if(frame.solidEdgeArea) {
            background=graph.transientImage(hdrPool);
            const auto snapshot=graph.addPass({"snapshot target edge radiance",{
                    read(attachments[0],transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT),copyDestination(background)},
                {},{composed},[this,area=*frame.solidEdgeArea](VkCommandBuffer) {
                    // Include the one-pixel witness halo outside the scissor.
                    const int32_t x=std::max(0,area.offset.x-1),y=std::max(0,area.offset.y-1);
                    const uint32_t right=std::min(extent.width,uint32_t(area.offset.x)+area.extent.width+1);
                    const uint32_t bottom=std::min(extent.height,uint32_t(area.offset.y)+area.extent.height+1);
                    snapshotAttachment(*outputs[0],*opaqueSnapshot,{{x,y},{right-uint32_t(x),bottom-uint32_t(y)}});
                }});
            auto buffers=solidResolveInputs;
            if(tiledSolidEdges(frame)) {
                stats.expandedEdgeSampling=stats.passTiers[PassQ::Solid]>0;
                for(auto& buffer:buffers)buffer.stages=compute;
                const auto cache=graph.importBuffer({edgeIntersections->buffer,edgeIntersections->size,
                    compute,VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,true});
                buffers.push_back({cache,0,VK_WHOLE_SIZE,compute,
                    VK_ACCESS_SHADER_WRITE_BIT|VK_ACCESS_SHADER_READ_BIT,Access::ReadWrite});
                composed=graph.addPass({"target edge subpixel coverage",{
                        read(background,readOnly,compute,VK_ACCESS_SHADER_READ_BIT),
                        read(attachments[3],depthReadOnly,compute,VK_ACCESS_SHADER_READ_BIT),
                        {attachments[0],{},compute,VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT,
                            VK_IMAGE_LAYOUT_GENERAL,Access::ReadWrite}},std::move(buffers),{snapshot},
                    [this,area=*frame.solidEdgeArea,target=frame.singleTarget,mode=frame.edgeCacheMode,extra=uint32_t(stats.expandedEdgeSampling)](VkCommandBuffer cmd) {
                        const uint32_t x=uint32_t(area.offset.x),y=uint32_t(area.offset.y);
                        const std::array bounds{x,y,x+area.extent.width,y+area.extent.height,target,mode,extra};
                        solidEdgeCompute->bind(cmd);
                        solidEdgeCompute->dispatch(cmd,0,{(area.extent.width+15u)/16u,(area.extent.height+15u)/16u,1},
                            std::as_bytes(std::span(bounds)));
                    }});
            } else {
                buffers.push_back(drawInputs.front());
                composed=graph.addPass({"target edge subpixel coverage",{
                        read(background,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT),
                        read(attachments[3],depthReadOnly,fragment,VK_ACCESS_SHADER_READ_BIT),compositeColor},
                    std::move(buffers),{snapshot},[&](VkCommandBuffer) {
                        beginVoxelRenderScope(command,transparentPass,transparentTarget,*frame.solidEdgeArea);
                        const auto& edgePipeline=frame.solidGlass?solidEdgePipeline:solidOpaqueEdgePipeline;
                        drawMedium(frame,edgePipeline->handle(),frame.transmissionSet,extent,true,frame.solidEdgeArea);
                        vkCmdEndRenderPass(command);
                    }});
            }
        }

        if(frame.precipitationSet) {
            std::vector<NativeGraphImageUse> particleImages{
                read(attachments[3],depthReadOnly,fragment,VK_ACCESS_SHADER_READ_BIT),compositeColor};
            if(breakerImage.value!=UINT32_MAX)particleImages.push_back(read(breakerImage,VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT));
            else particleImages.front().stages|=VK_PIPELINE_STAGE_VERTEX_SHADER_BIT;
            if(rollerImage.value!=UINT32_MAX)particleImages.push_back(read(rollerImage,VK_IMAGE_LAYOUT_GENERAL,
                VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,VK_ACCESS_SHADER_READ_BIT));
            if(cloudTransmittance)particleImages.push_back(*cloudTransmittance);
            if(header.environment.medium[0]>0.f) {
                const auto grid=image(*mediumGrid,mediumValid?VK_IMAGE_LAYOUT_GENERAL:undefined,
                    mediumValid?fragment:0,mediumValid?VK_ACCESS_SHADER_READ_BIT:0);
                constexpr auto general=VK_IMAGE_LAYOUT_GENERAL;
                const auto old=image(*mediumSource[mediumIndex],mediumReady?general:undefined,
                    mediumReady?compute:0,mediumReady?VK_ACCESS_SHADER_WRITE_BIT:0);
                const auto next=image(*mediumSource[1-mediumIndex],mediumReady?general:undefined,
                    mediumReady?compute:0,mediumReady?VK_ACCESS_SHADER_READ_BIT:0);
                if(!mediumReady) {
                    graph.addPass({"initialize air history",{write(old,general,general,transfer,VK_ACCESS_TRANSFER_WRITE_BIT)},
                        {},{},[this](VkCommandBuffer cmd) {
                            constexpr VkClearColorValue zero{};
                            constexpr VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
                            vkCmdClearColorImage(cmd,mediumSource[mediumIndex]->image,VK_IMAGE_LAYOUT_GENERAL,&zero,1,&all);
                        }});
                }
                std::vector<NativeGraphImageUse> inputs{read(shadowMap,depthReadOnly,compute,VK_ACCESS_SHADER_READ_BIT),
                    read(old,general,compute,VK_ACCESS_SHADER_READ_BIT),
                    write(next,general,general,compute,VK_ACCESS_SHADER_WRITE_BIT),
                    write(grid,general,general,compute,VK_ACCESS_SHADER_WRITE_BIT)};
                if(cloudTransmittance) {
                    inputs.push_back(*cloudTransmittance);
                    inputs.back().stages=compute;
                }
                // Reproject local source terms only. Integrated columns from
                // the old eye would leave streaks across disoccluded ridges.
                FogReprojection pc=previousFog;
                const float dt=header.precipitation[2]-previousFog.windWeight[3];
                pc.windWeight[2]=frame.reuseFog&&dt>0.f&&dt<.17f?
                    std::exp(-6.f*dt):0.f;
                for(unsigned i=0;i<2;++i)pc.windWeight[i]=.32f*(header.precipitationTravel[i]-pc.windWeight[i]);
                if(std::hypot(pc.windWeight[0],pc.windWeight[1])>12.f)pc.windWeight[2]=0.f;
                stats.fogHistoryReused=pc.windWeight[2]>0.f;
                graph.addPass({"integrate stratified fog and light shafts",std::move(inputs),
                    {{instanceData,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_READ_BIT,Access::Read}},{},
                    [this,pc](VkCommandBuffer cmd){
                        mediumDispatch->bind(cmd);
                        mediumDispatch->dispatch(cmd,0,{20,12,1},std::as_bytes(std::span(&pc,1)));
                    }});
                particleImages.push_back(read(grid,VK_IMAGE_LAYOUT_GENERAL,fragment,VK_ACCESS_SHADER_READ_BIT));
            }
            composed=graph.addPass({"depth-aware rain, snow and breaking spray",std::move(particleImages),
                drawInputs,{composed},[&](VkCommandBuffer){renderPrecipitation(frame,header,view.showBreakerVolume);}});
        }

        if(header.exhaustInfo[0]>0.f) {
            composed=graph.addPass({"scene-clock optical exhaust",{
                    read(attachments[3],depthReadOnly,fragment,VK_ACCESS_SHADER_READ_BIT),compositeColor},
                drawInputs,{composed},[&](VkCommandBuffer) {
                    beginVoxelRenderScope(command,transparentPass,transparentTarget,{{0,0},extent});
                    drawMedium(frame,exhaustPipeline->handle(),frame.transmissionSet,extent);
                    vkCmdEndRenderPass(command);
                }});
        }
        std::optional<NativeGraphImageId> overlay;
        if(frame.overlayCount) {
            overlay=image(*displayOverlay,undefined,0,0);
            const auto vertices=graph.importBuffer({slot().overlayVertices->buffer,frame.overlayCount*sizeof(OverlayInstance),
                VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_WRITE_BIT});
            composed=graph.addPass({"display overlay lines",{
                    read(attachments[3],depthReadOnly,fragment,VK_ACCESS_SHADER_READ_BIT),
                    write(*overlay,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                        colorOutput,VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT)},
                {{vertices,0,VK_WHOLE_SIZE,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,Access::Read}},
                {composed},[&](VkCommandBuffer){renderOverlays(frame,view);}});
        }

        // The upscaled history is the display input. Avoid copying it
        // back into the smaller opaque attachment or resolving twice.
        auto colorSource=attachments[0];
        if(upscaling()) {
            composed=temporal->append(graph,{attachments[0],attachments[2],attachments[3],attachments[1],
                outputs[0]->image,outputs[0]->view,outputs[2]->view,outputs[3]->view,outputs[1]->view},
                composed,history,&colorSource);
        }
        if(!readbackMode) {
            auto publication=std::vector<NativeGraphImageUse>{
                    read(colorSource,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT),
                    read(attachments[1],transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT),
                    read(attachments[2],transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT),
                    read(attachments[3],transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT)};
            if(overlay)publication.push_back(read(*overlay,readOnly,fragment,VK_ACCESS_SHADER_READ_BIT));
            graph.addPass({"publish native GPU color",std::move(publication),{},{composed},{}});
            return finishPlan();
        }

        const auto& external=stats.externalDisplay;
        const auto host=graph.importBuffer({external?external->buffer():slot().readback->buffer,
            external?external->bytes():stats.hostReadbackBytes,0,0,false});
        std::vector<NativeGraphImageUse> readAttachments;
        const auto begin=stats.gpuDisplayConversion?std::next(attachments.begin()):attachments.begin();
        for(auto it=begin;it!=attachments.end();++it)
            readAttachments.push_back(read(*it,transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT));
        const auto hostWrite=NativeGraphBufferUse{host,0,VK_WHOLE_SIZE,transfer,VK_ACCESS_TRANSFER_WRITE_BIT,Access::Write};
        NativeGraphPassId copied;
        if(stats.gpuDisplayConversion) {
            const bool direct=*readbackMode==NativeVoxelReadback::MappedDisplay;
            const auto pixelBuffer=direct?host:graph.importBuffer({displayPixels->buffer,stats.hostReadbackBytes,0,0,false});
            auto mapping=std::vector<NativeGraphImageUse>{read(colorSource,readOnly,compute,VK_ACCESS_SHADER_READ_BIT)};
            if(overlay)mapping.push_back(read(*overlay,readOnly,compute,VK_ACCESS_SHADER_READ_BIT));
            // The next frame expects the same final auxiliary attachment
            // layouts, even when there is no intermediate device-local copy.
            if(direct)mapping.insert(mapping.end(),readAttachments.begin(),readAttachments.end());
            struct DisplayParameters {float exposure;uint32_t hasOverlay;};
            const DisplayParameters display{view.exposure,uint32_t(overlay.has_value())};
            std::vector<NativeGraphBufferUse> outputsUsed{{pixelBuffer,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write}};
            if(mirror) {
                auto id=graph.importBuffer({mirror->buffer(),mirror->bytes(),0,0,false});
                outputsUsed.push_back({id,0,VK_WHOLE_SIZE,compute,VK_ACCESS_SHADER_WRITE_BIT,Access::Write});
            }
            const auto mapped=graph.addPass({"tone map display color on GPU",std::move(mapping),std::move(outputsUsed),{composed},
                [this,display,external,mirror](VkCommandBuffer cmd) {
                    if(external)external->acquire(cmd);
                    if(mirror)mirror->acquire(cmd);
                    const auto& outputPipeline=displayCompute[bool(mirror)];
                    outputPipeline->bind(cmd);
                    outputPipeline->dispatch(cmd,0,{(displayExtent().width+15u)/16u,(displayExtent().height+7u)/8u,1},
                        std::as_bytes(std::span(&display,1)));
                    if(external)external->release(cmd);
                    if(mirror)mirror->release(cmd);
                }});
            if(direct)copied=mapped;
            else copied=graph.addPass({"copy displayed sRGB8 color",std::move(readAttachments),
                {{pixelBuffer,0,VK_WHOLE_SIZE,transfer,VK_ACCESS_TRANSFER_READ_BIT,Access::Read},hostWrite},{mapped},
                [this,bytes=stats.hostReadbackBytes](VkCommandBuffer cmd) {
                    const VkBufferCopy copy{0,0,bytes};
                    vkCmdCopyBuffer(cmd,displayPixels->buffer,slot().readback->buffer,1,&copy);
                }});
        } else {
            const bool colorOnly=*readbackMode!=NativeVoxelReadback::AllAttachments;
            if(overlay)readAttachments.push_back(read(*overlay,transferSource,transfer,VK_ACCESS_TRANSFER_READ_BIT));
            copied=graph.addPass({colorOnly?"copy displayed HDR color":"copy displayed frame attachments",
                std::move(readAttachments),{hostWrite},{composed},
                [this,colorOnly,hasOverlay=overlay.has_value()](VkCommandBuffer){recordReadback(colorOnly,hasOverlay);}});
        }
        if(external)graph.addPass({"publish external display",{}, {},{copied},{}});
        else graph.addPass({"publish host pixels",{},
            {{host,0,VK_WHOLE_SIZE,VK_PIPELINE_STAGE_HOST_BIT,VK_ACCESS_HOST_READ_BIT,Access::Read}},{copied},{}});
        return finishPlan();
    }

    void ensureTimestampPool(uint32_t count) {
        if(count<=slot().timestampCapacity)return;
        VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        info.queryType=VK_QUERY_TYPE_TIMESTAMP;
        info.queryCount=count;
        VkQueryPool pool=VK_NULL_HANDLE;
        require(vkCreateQueryPool(device,&info,nullptr,&pool),"create native voxel timestamp query");
        vkDestroyQueryPool(device,slot().timestamps,nullptr);
        slot().timestamps=pool;
        slot().timestampCapacity=count;
    }

    std::optional<VoxelTaskScheduler> completionWorker;
    void notifyOnCompletion(std::function<void()> wake) {
        if(!queued||!wake)throw std::logic_error("missing offscreen submission or callback");
        auto& f=frames[(head+queued-1)%frames.size()];
        if(!f.pending->readback||f.pending->notification.valid())
            throw std::logic_error("invalid offscreen completion subscription");
        if(!completionWorker)completionWorker.emplace(1);
        f.pending->notification=completionWorker->submit(VoxelTaskScheduler::Kind::Upload,
            [dev=device,fence=f.fence,wake=std::move(wake)] {
                // Wake on device loss too. The owner observes the actual
                // result during collection before any slot can be recycled.
                vkWaitForFences(dev,1,&fence,VK_TRUE,UINT64_MAX);
                wake();
            });
    }
    std::shared_future<NativeDisplayCompletion> displayCompletion() {
        if(!queued)return {};
        auto& f=frames[(head+queued-1)%frames.size()];
        auto& pending=*f.pending;
        if(pending.delivery.valid())return pending.delivery;
        if(pending.stats.externalDisplay||pending.readback!=NativeVoxelReadback::MappedDisplay||!pending.stats.gpuDisplayConversion)return {};
        std::erase_if(displayLeases,[](const auto& lease){return lease.expired();});
        if(displayLeases.size()>=4||f.readback->size>64ull*1024*1024)return {};
        if(!completionWorker)completionWorker.emplace(1);
        auto lease=std::make_shared<DisplayLease>(DisplayLease{contextOwner,f.readback});
        auto pixels=std::shared_ptr<const uint8_t>(lease,static_cast<const uint8_t*>(f.readback->mapped));
        displayLeases.emplace_back(pixels);
        // No mutable slot or scene access. Fence reset and destruction join
        // this task first. A single worker preserves submission order.
        pending.delivery=completionWorker->submit(VoxelTaskScheduler::Kind::Upload,
            [pixels,dev=device,fence=f.fence,buffer=f.readback,size=displayExtent(),serial=pending.stats.serial] {
                require(vkWaitForFences(dev,1,&fence,VK_TRUE,UINT64_MAX),"wait mapped display");
                buffer->invalidate();
                return NativeDisplayCompletion{pixels,size,serial,std::chrono::steady_clock::now()};
            }).share();
        return pending.delivery;
    }

    // Keep the public owning-vector contract. Only the worker touches the
    // mapped slot until the future is consumed; never hand out recycled pixels.
    void dispatchReadback() {
        auto& f=slot();
        auto& p=*f.pending;
        if(p.readback!=NativeVoxelReadback::DisplayRgba8||!p.stats.gpuDisplayConversion||
           p.stats.externalDisplay||std::getenv("VSGRAYSIM_SYNC_DISPLAY_READBACK"))return;
        try {
            if(!completionWorker)completionWorker.emplace(1);
            p.packedReadback=completionWorker->submit(VoxelTaskScheduler::Kind::Upload,
                [dev=device,fence=f.fence,buffer=f.readback,bytes=size_t(p.stats.hostReadbackBytes)] {
                    require(vkWaitForFences(dev,1,&fence,VK_TRUE,UINT64_MAX),"wait for packed display");
                    buffer->invalidate();
                    auto first=static_cast<const uint8_t*>(buffer->mapped);
                    return std::vector<uint8_t>(first,first+bytes);
                });
        } catch(const std::exception&) {
            // Submission is already live. Fall back to the original collector.
        }
    }

    void completeReadback(NativeVoxelFrame& output,NativeVoxelReadback mode,float exposure,bool overlays) {
        slot().readback->invalidate();
        const auto* bytes=static_cast<const std::byte*>(slot().readback->mapped);
        if(output.gpuDisplayConversion) {
            // The fence protects the mapped pixels. Copy directly into the
            // returned vector's storage without first clearing a full frame.
            const auto* rgba=static_cast<const uint8_t*>(slot().readback->mapped);
            if(mode==NativeVoxelReadback::MappedDisplay) {
                std::erase_if(displayLeases,[](const auto& lease){return lease.expired();});
                // Never exhaust the host-visible heap if a consumer keeps
                // frames indefinitely. An occupied slot is replaced on reuse.
                if(displayLeases.size()<4&&slot().readback->size<=64ull*1024*1024) {
                    auto lease=std::make_shared<DisplayLease>(DisplayLease{contextOwner,slot().readback});
                    output.mappedDisplay=std::shared_ptr<const uint8_t>(lease,rgba);
                    displayLeases.emplace_back(output.mappedDisplay);
                    return;
                }
            }
            output.displayRgba.assign(rgba,rgba+output.hostReadbackBytes);
        }
        else if(formats[0]==VK_FORMAT_R16G16B16A16_SFLOAT) {
            const auto* hdr=bytes+slot().offset[0];
            for(size_t i=0;i<output.rgba.size();++i) {
                uint16_t half;
                std::memcpy(&half,hdr+i*sizeof(half),sizeof(half));
                output.rgba[i]=decodeHalf(half);
            }
        } else std::memcpy(output.rgba.data(),bytes+slot().offset[0],output.rgba.size()*sizeof(float));
        if(mode==NativeVoxelReadback::AllAttachments) {
            std::memcpy(output.objectIds.data(),bytes+slot().offset[1],output.objectIds.size()*sizeof(uint32_t));
            std::memcpy(output.motion.data(),bytes+slot().offset[2],output.motion.size()*sizeof(float));
            // Strip internal vegetation and wet-film coverage before publishing motion validity.
            for(size_t i=3;i<output.motion.size();i+=4)
                if(std::abs(output.motion[i])>=2.f)output.motion[i]=output.motion[i]>0.f?1.f:0.f;
            std::memcpy(output.depth.data(),bytes+slot().offset[3],output.depth.size()*sizeof(float));
        }
        if(isDisplayReadback(mode)&&!output.gpuDisplayConversion) {
            std::span<const uint8_t> overlay;
            if(overlays)overlay={reinterpret_cast<const uint8_t*>(bytes+slot().overlayOffset),output.displayRgba.size()};
            const auto rgb=nativeSrgbPreview(output,exposure,overlay);
            for(size_t pixel=0;pixel<rgb.size()/3;++pixel) {
                std::copy_n(rgb.data()+3*pixel,3,output.displayRgba.data()+4*pixel);
                output.displayRgba[4*pixel+3]=255;
            }
            std::vector<float>().swap(output.rgba);
        }
    }

    void completeGpuTiming(NativeVoxelFrame& output) const {
        uint64_t values[2]{};
        require(vkGetQueryPoolResults(device,slot().timestamps,0,2,sizeof(values),values,sizeof(uint64_t),
            VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT),"read native voxel timestamps");
        const auto mask=timestampBits==64?UINT64_MAX:(uint64_t(1)<<timestampBits)-1;
        const auto milliseconds=[&](uint64_t first,uint64_t last) {
            return double((last-first)&mask)*double(properties.limits.timestampPeriod)*1.e-6;
        };
        output.gpuMs=milliseconds(values[0],values[1]);
        auto& timings=output.gpuPassTimings;
        if(!timings.empty()) {
            std::vector<uint64_t> completions(timings.size());
            require(vkGetQueryPoolResults(device,slot().timestamps,2,uint32_t(completions.size()),
                completions.size()*sizeof(uint64_t),completions.data(),sizeof(uint64_t),
                VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT),"read native voxel pass timestamps");
            std::array<uint64_t,2> inner;
            require(vkGetQueryPoolResults(device,slot().timestamps,2u+uint32_t(timings.size()),2,
                sizeof(inner),inner.data(),sizeof(uint64_t),VK_QUERY_RESULT_64_BIT|VK_QUERY_RESULT_WAIT_BIT),
                "read native opaque stage timestamps");
            auto previous=values[0];
            for(size_t i=0;i<timings.size();++i) {
                if(timings[i].name=="opaque voxel surfaces and sky") {
                    output.opaqueStagesMs={milliseconds(previous,inner[0]),milliseconds(inner[0],inner[1]),
                                           milliseconds(inner[1],completions[i])};
                }
                timings[i].gpuMs=milliseconds(previous,completions[i]);
                if(timings[i].name=="resolve visible voxel materials")output.opaqueStagesMs[1]+=timings[i].gpuMs;
                previous=completions[i];
            }
        }
    }

    void commit(PreparedFrame& frame,const std::array<double,4>& anchor,NativeVoxelFrame& output) {
        lastEdgeCached=frame.edgeCacheMode!=0;
        if(lastEdgeCached)lastEdgeArea=*frame.solidEdgeArea;
        geometry.merge(frame.newGeometry);
        textures.merge(frame.newTextures);
        for(const auto& [key,rows]:frame.nextRows) {
            auto& job=promotions.at(key);
            job.rows=rows;
            job.page.lastUsed=output.serial;
            if(rows==job.page.image->extent.height) {
                job.page.terrain=true;
                textures.try_emplace(key,std::move(job.page));
                promotions.erase(key);
            }
        }
        if(frame.terrainPool) {
            terrainPool=frame.terrainPool;
            terrainTextures.commit(frame.terrainPlan);
            terrainPoolLastUse=output.serial;
        } else if(terrainPool&&(memory.pressure||output.serial-terrainPoolLastUse>96||terrainPool->bytes>memory.cacheBudget()/8)) {
            terrainPool.reset();
            terrainTextures.reset();
        }
        for(auto* entry:frame.touchedGeometry)entry->lastUsed=entry->memory->slab->lastDraw=output.serial;
        frame.touchedGeometry.clear();
        for(const auto& key:frame.touchedTextures)textures.at(key).lastUsed=output.serial;
        for(const auto& key:frame.terrainBindings)textures.at(key).terrain=true;

        // Keep recently visible pages for rapid view changes, while never
        // retiring a resource recorded by this frame. All retired pages are
        // released after the queue fence, not after a snapshot edit alone.
        output.terrainCacheBytes=terrainPool?terrainPool->bytes:0;
        VkDeviceSize retained=output.solidPoolBytes+output.terrainCacheBytes;
        std::map<const GeometrySlab*,size_t> residents;
        for(const auto& [key,value]:geometry) {
            const auto& slab=value.memory->slab;
            if(++residents[slab.get()]==1)retained+=slab->storage.size;
        }
        for(const auto& [key,value]:textures){
            retained+=value.image->bytes;
            (value.terrain?output.terrainCacheBytes:output.textureCacheBytes)+=value.image->bytes;
        }
        for(auto it=promotions.begin();it!=promotions.end();) {
            const auto last=it->second.page.lastUsed;
            if((memory.pressure&&last!=output.serial)||textures.contains(it->first)||output.serial-last>8||(!last&&it->second.rows==0))it=promotions.erase(it);
            else {
                retained+=it->second.page.image->bytes;
                output.textureCacheBytes+=it->second.page.image->bytes;
                ++it;
            }
        }
        // Local ortho pages are sampled through material descriptors.
        // Let completed GPU projection protect a bounded return set, but
        // keep the mandatory working set independent of this reserve.
        VkDeviceSize mandatory=retained,returnBytes=0;
        bool protectedView=false;
        for(const auto& [slab,count]:residents) {
            if(slab->lastDraw==output.serial)continue;
            mandatory-=slab->storage.size;
            if(slab->lastDraw&&output.serial-slab->lastDraw<=24) {
                returnBytes+=slab->storage.size;
                protectedView=true;
            }
        }
        for(const auto& [key,entry]:textures)if(entry.lastUsed!=output.serial) {
            mandatory-=entry.image->bytes;
            if(entry.terrain&&output.serial-entry.lastUsed<=48) {
                returnBytes+=entry.image->bytes;
                protectedView|=entry.projected&&output.serial-entry.projected<=48;
            }
        }
        // Unlink idle storage now. The submitting fence owns physical retirement.
        if(output.cloudRayQueueBytes)idleRayFrames=0;
        else if(cloudRayQueue&&++idleRayFrames>=48)cloudRayQueue.reset();
        output.cloudTransportBytes=cloudTemporal?cloudTemporal->transportBytes():0;
        const auto cloudBytes=output.cloudTransportBytes+(cloudRayQueue?cloudRayQueue->size:0);
        output.lightingCacheBytes=cloudBytes+shadowImage->bytes;
        auto budget=memory.cacheBudget()-std::min<uint64_t>(output.lightingCacheBytes,memory.cacheBudget());
        if(output.pendingGeometryPromotions)budget-=std::min<VkDeviceSize>(budget/16,12u<<20);
        // Mandatory in-flight resources cannot be evicted. Account for their
        // excess first, otherwise each trim shrinks its own budget on the
        // following frame and eventually evicts the entire return set.
        // Transitioning ortho pages can displace a complete return view.
        // Borrow only actual excess, including other ground maps bundled
        // with a projected tile. Never promote demand from this allowance.
        const auto wanted=mandatory+returnBytes;
        const auto reserve=protectedView?std::min(memory.returnCache,wanted-std::min(wanted,budget)):0;
        output.pageBudgetBytes=memory.cacheBudget()+reserve;
        budget+=reserve;
        if(memory.pressure)budget=std::min<VkDeviceSize>(budget,mandatory);
        // Budget pressure always overrides the longer terrain return window.
        struct UnusedPage {ContentKey key;uint64_t lastUsed;VkDeviceSize bytes;bool texture;unsigned lifetime=24;bool projected=false;unsigned priority=1;};
        // A borrowed page is cheaper to reacquire than a local upload.
        // Protect supplier allocations last, after visible/forecast demand.
        auto priority=[](const GpuSharedPage::Ptr& p){return !p?1u:p->imported()?0u:2u;};
        std::vector<UnusedPage> unused;
        // Free whole cold slabs first. Evicting a slice of a bound slab
        // cannot pay down the byte deficit and only forces a future upload.
        for(const auto& [key,entry]:geometry) {
            const auto last=entry.memory->slab->lastDraw;
            if(entry.lastUsed!=output.serial&&(output.serial-entry.lastUsed>24||
                (retained>budget&&last!=output.serial)))
                unused.push_back({key,entry.lastUsed,entry.memory->size,false,24,last==output.serial,priority(entry.memory->slab->storage.physical)});
        }
        for(const auto& [key,entry]:textures) {
            const unsigned lifetime=entry.terrain?96:24;
            if(entry.lastUsed!=output.serial&&(retained>budget||output.serial-entry.lastUsed>lifetime))
                unused.push_back({key,entry.lastUsed,entry.image->bytes,true,lifetime,
                    entry.terrain&&entry.projected&&output.serial-entry.projected<=48,priority(entry.image->physical)});
        }
        if(retained>budget)
            std::sort(unused.begin(),unused.end(),[](const auto& left,const auto& right){
                if(left.projected!=right.projected)return !left.projected;
                if(left.priority!=right.priority)return left.priority<right.priority;
                if(left.lastUsed==right.lastUsed)return left.bytes>right.bytes;
                return left.lastUsed<right.lastUsed;
            });
        for(const auto& page:unused) {
            if(retained<=budget&&output.serial-page.lastUsed<=page.lifetime)continue;
            if(page.texture) {
                (textures.at(page.key).terrain?output.terrainCacheBytes:output.textureCacheBytes)-=page.bytes;
                retained-=page.bytes;
                textures.erase(page.key);
                ++output.retiredTexturePages;
            }
            else {
                const auto* slab=geometry.at(page.key).memory->slab.get();
                if(!--residents.at(slab))retained-=slab->storage.size;
                geometry.erase(page.key);
                ++output.retiredGeometryPages;
            }
        }

        output.residentPageBytes=retained;
        output.geometryCacheBytes=retained-output.terrainCacheBytes-output.textureCacheBytes;
        promotionStalls=output.pendingGeometryPromotions&&!output.uploadedGeometryPages?
            std::min(3u,promotionStalls+1):0u;
        serial=output.serial;
        historyTick=output.tick;
        historyRevision=output.revision;
        historyAnchor=anchor;
        previousDraws=std::move(frame.previousDraws);
        previousSolidClips=std::move(frame.solidClips);
        if(frame.solidSet) {
            if(frame.replacementSolidPool){
                solidCells=std::move(frame.replacementSolidPool);
                immutableTerrain=solidCells->physical?frame.residency:nullptr;
            }
            privateBricks=frame.privateBricks;
            if(output.solidDirectoryReused) {
                // Active slots share a generation timestamp. A few cold pages
                // left by a view switch must not rebuild the entire directory
                // or receive the active generation's lease on every frame.
                std::erase_if(spareSolidPages,[&](const auto& key) {
                    const auto it=solidSlots.find(key);
                    if(!memory.pressure&&output.serial-it->second.lastUsed<=24)return false;
                    solidSlots.erase(it);
                    ++output.solidPagesEvicted;
                    return true;
                });
                output.solidPagesResident=uint32_t(solidSlots.size());
            } else if(!frame.layered) {
                solidSlots=std::move(frame.solidSlots);
                spareSolidPages=std::move(frame.spareSolidPages);
                solidDirectorySerial=output.serial;
            }
            solidDirectoryLastUsed=output.serial;
            slot().patchedDirectory=frame.publishedDirectory;
            publishedSolidDirectory=std::move(frame.publishedDirectory);
            solidLowWaterStart=frame.solidLowWaterStart;
            previousSolidProbeCasters=std::move(frame.solidProbeCasters);
            previousSolidProbeKeys=frame.solidProbeKeys;
            previousProbeHistory=frame.probeHistory;
            previousSolidProbePointLights=frame.solidProbePointLights;
            if(frame.receiverWrite) {
                receiverSpare=std::move(receiverHistory);
                receiverHistory=frame.receiverWrite;
                lastReceiverKey=frame.receiverKey;
                lastReceiverClip=frame.receiverClip;
            } else if(!frame.receiverKey) {
                lastReceiverKey.reset();
                receiverHistory.reset();
                receiverSpare.reset();
            }
            lastSolarKey=frame.solarKey;
            lastPrimaryKey=frame.primaryKey;
            if(frame.tileCapacity)slot().surfaceKey=frame.tileKey;
            solidProbesInitialized=true;
            solidProbeAnchor=anchor;
            solidProbeRevision=output.revision;
            solidProbeTick=output.tick;
        } else if(solidCells) {
            output.solidPagesEvicted=uint32_t(solidSlots.size());
            output.solidPoolPeakBytes=solidCells->size;
            solidSlots.clear();
            spareSolidPages.clear();
            solidDirectorySerial=solidDirectoryLastUsed=0;
            publishedSolidDirectory.reset();
            solidCells.reset();privateBricks.reset();immutableTerrain.reset();
            solidHits.reset();
            lastPrimaryKey.reset();
            slot().solidDirectory.reset();
            slot().solidInstances.reset();
            solidProbesInitialized=false;
            lastReceiverKey.reset();receiverHistory.reset();receiverSpare.reset();
            solidLowWaterStart=0;
        }
    }

    void deliverReady(const CompletionSink& sink) {
        if(!sink||!queued)return;
        // Reap only on this renderer's owner thread. Both the selected slot
        // and its command buffer must be restored before recording continues.
        const auto recording=selectedSlot;
        try {
            auto previous=collectFor(0);
            selectSlot(recording);
            if(previous)sink(std::move(*previous));
        } catch(...) {
            selectSlot(recording);
            throw;
        }
    }

    void submitFrame(const NativeVoxelScene& scene,const NativeVoxelView& camera,
                     std::optional<NativeVoxelReadback> readbackMode={},bool sampleGpu=false,
                     std::shared_ptr<ExternalDisplayBuffer> external={},std::shared_ptr<ExternalDisplayBuffer> mirror={},
                     const CompletionSink& sink={},DisplaySelection* selection=nullptr) {
        if(poisoned)throw std::runtime_error("native voxel device is unusable after a submission failure");
        CpuStageClock clock(profileCpuStages);
        if(queued==frames.size())throw std::logic_error("voxel frame queue full");
        if(camera.section!=previousSection)clearHistory();
        std::optional<NativeVoxelView> jittered;
        std::array<float,2> jitter{};
        if(upscaling()) {
            if((readbackMode&&!isDisplayReadback(*readbackMode))||camera.layer!=NativeVoxelLayer::Combined)
                throw std::invalid_argument("upscaling requires combined display readback");
            // Centred rotated grid. Offset clip XY by W so depth and the
            // projective transform retain their original precision.
            constexpr float offsets[8][2]={{-.375f,.125f},{.125f,.375f},{.375f,-.125f},{-.125f,-.375f},
                {-.375f,-.125f},{.125f,-.375f},{.375f,.125f},{-.125f,.375f}};
            const auto& phase=offsets[reconstructionPhase%8];
            jitter={phase[0]/extent.width,phase[1]/extent.height};
            auto& m=jittered.emplace(camera).viewProjection;
            for(unsigned i=0;i<16;i+=4) {
                m[i]+=2*jitter[0]*m[i+3];m[i+1]+=2*jitter[1]*m[i+3];
            }
        }
        const auto& view=jittered?*jittered:camera;
        selectSlot(nextSlot());
        memory.beginFrame(view.resourcePriority,uint64_t(extent.width)*extent.height,solidSlots.size());
        VoxelFrameContext::Recording recording(selectedSlot,queued?&frames[head]:nullptr);
        validateNativeVoxelScene(scene,false);
        const auto finite=[](const auto& values) {
            return std::all_of(values.begin(),values.end(),[](float x){return std::isfinite(x);});
        };
        if(!std::isfinite(view.frameBudgetMs)||view.frameBudgetMs<0.f)
            throw std::invalid_argument("invalid native voxel frame budget");
        if(view.pointLights.size()>NativeVoxelView::maxPointLights||
            !std::all_of(view.pointLights.begin(),view.pointLights.end(),[&](const NativeVoxelPointLight& light) {
                return finite(light.position)&&finite(light.intensity)&&
                    std::all_of(light.intensity.begin(),light.intensity.end(),[](float x){return x>=0.f;})&&
                    std::isfinite(light.radiusM)&&std::isfinite(light.rangeM)&&light.radiusM>0.f&&light.rangeM>light.radiusM;
            }))throw std::invalid_argument("invalid native voxel point lights");
        if(view.overlayLines.size()>maxNativeVoxelOverlayLines||
            !std::all_of(view.overlayLines.begin(),view.overlayLines.end(),[&](const auto& line) {
                return finite(line.from)&&finite(line.to)&&line.widthPixels>=.25f&&line.widthPixels<=128.f&&
                    (line.space==NativeVoxelOverlaySpace::Scene||line.space==NativeVoxelOverlaySpace::Pixels)&&
                    std::all_of(line.color.begin(),line.color.end(),[](float x){return x>=0.f&&x<=1.f;});
            }))throw std::invalid_argument("invalid native voxel overlay");
        if(!finite(view.eye)||!finite(view.viewProjection)||!finite(view.sunlight)||!finite(view.skyLight)||
           !finite(view.skyHorizon)||!finite(view.skyZenith)||!finite(view.fogColor)||!finite(view.moonDirection)||!finite(view.moonlight)||
           (view.sunlightBeforeClouds&&!finite(*view.sunlightBeforeClouds))||
           (view.moonlightBeforeAir&&(!finite(*view.moonlightBeforeAir)||
            std::ranges::any_of(*view.moonlightBeforeAir,[](float x){return x<0.f;})))||
           !finite(view.lunarSurface.primeMeridian)||!finite(view.lunarSurface.northPole)||
           !(view.lunarSurface.moonToSunRangeRatio>=0.f&&view.lunarSurface.moonToSunRangeRatio<1.f)||
           !(view.lunarCloudTransmission>=1.e-6f&&view.lunarCloudTransmission<=1.f)||
           !(view.lunarDiscRadianceScale>=0.f&&std::isfinite(view.lunarDiscRadianceScale))||
           !(view.diffuseDeckCoverage>=0.f&&view.diffuseDeckCoverage<=1.f)||
           !finite(view.regionalCloudDeck)||view.regionalCloudDeck[0]<0.f||view.regionalCloudDeck[0]>1.f||
           view.regionalCloudDeck[1]<0.f||
           !finite(std::array{view.fogExtinction,view.fogHeightM,view.moonPhase,view.sunAngularRadius,view.moonAngularRadius,
               view.aerosolDensity,view.skyCloudTransmission})||!std::isfinite(view.greenwichSiderealRadians)||
           !(view.exposure>0.f)||!std::isfinite(view.exposure))throw std::invalid_argument("invalid native voxel view");
        if(!(std::isfinite(view.solarIrradianceScale)&&view.solarIrradianceScale>0.f&&view.planetaryBlend>=0.f&&
            view.planetaryBlend<=1.f&&view.planetaryCloud.cover>=0.f&&view.planetaryCloud.cover<=1.f)||
            !finite(std::array{view.planetaryCloud.baseM,view.planetaryCloud.topM})||
            !finite(view.planetaryCloud.advectionRadians))
            throw std::invalid_argument("invalid native planetary environment");
        if(!finite(view.lightning.lower)||!finite(view.lightning.upper)||
            !std::isfinite(view.lightning.radiance)||view.lightning.radiance<0.f)
            throw std::invalid_argument("invalid native lightning event");

        const auto light=unit(view.sunDirection);
        const auto vector4=[](const NativeVec3& a,float w=0.f){return std::array<float,4>{a[0],a[1],a[2],w};};
        const auto inverse=inverted(view.viewProjection);
        // Reuse the directional atlas at regional night. Planetary views can
        // still see a sunlit hemisphere when the observer is in darkness.
        const bool lunarShadow=view.planetaryBlend==0.f&&view.moonDirection[1]>0.f&&
            *std::max_element(view.sunlight.begin(),view.sunlight.end())==0.f&&
            *std::max_element(view.moonlight.begin(),view.moonlight.end())>0.f;
        const bool nearCanopy=std::ranges::any_of(scene.draws,[](const auto& draw){
            return draw.detail==NativeSurfaceDraw::Detail::Wood&&draw.woodyProfile[0]<-1.5f;
        });
        const auto shadow=fitNativeDirectionalShadow(view,inverse,lunarShadow?unit(view.moonDirection):light,
            shadowTileResolution,NativeShadowPages::grid,nearCanopy);
        GpuHeader header{shadow.clip,inverse,view.viewProjection,shadow.endsM,vector4(light,lunarShadow?1.f:0.f),vector4(view.sunlight),
            vector4(view.skyLight),vector4(view.eye),
            {1.f/extent.width,1.f/extent.height,scene.weather.surfaceWetness,scene.weather.snowCover},
            {uint32_t(view.layer),0,uint32_t(view.skyParametersValid),0},
            vector4(view.skyHorizon,view.diffuseDeckCoverage),vector4(view.skyZenith,view.lunarDiscRadianceScale),vector4(view.fogColor),
            vector4(view.moonDirection,1.f/view.lunarCloudTransmission),
            vector4(view.moonlight,view.moonPhase),{view.fogExtinction,view.fogHeightM,view.sunAngularRadius,view.moonAngularRadius},
            {},{}};
        if(view.surfaceSky)for(size_t i=0;i<2;++i) {
            if(!finite((*view.surfaceSky)[i]))throw std::invalid_argument("invalid native diffuse daylight");
            header.surfaceSky[i]=vector4((*view.surfaceSky)[i],1.f);
        }
        header.moonIncident=vector4(view.moonlightBeforeAir.value_or(view.moonlight));
        header.lunarPrime=vector4(view.lunarSurface.primeMeridian,view.lunarSurface.moonToSunRangeRatio);
        header.lunarPole=vector4(view.lunarSurface.northPole);
        if(!view.moonlightBeforeAir)for(size_t i=0;i<3;++i)header.moonIncident[i]/=view.lunarCloudTransmission;
        if(view.exhaustMedia.size()>16)throw std::invalid_argument("too many exhaust media");
        header.exhaustInfo[0]=float(view.exhaustMedia.size());
        for(size_t i=0;i<view.exhaustMedia.size();++i) {
            for(float value:view.exhaustMedia[i])if(!std::isfinite(value))throw std::invalid_argument("nonfinite exhaust medium");
            header.exhaustMedia[i]=view.exhaustMedia[i];
        }
        header.pointLightInfo[0]=uint32_t(view.pointLights.size());
        header.regionalDeck={view.regionalCloudDeck[0],view.regionalCloudDeck[1],0.f,0.f};
        // Legacy manually constructed views can supply just the daytime
        // diffuse boundary. Preserve their opaque covered fraction.
        if(view.regionalCloudDeck[0]==0.f&&view.diffuseDeckCoverage>0.f)
            header.regionalDeck={view.diffuseDeckCoverage,20.f,0.f,0.f};
        for(size_t i=0;i<view.pointLights.size();++i) {
            const auto& lamp=view.pointLights[i];
            header.pointLights[i]={vector4(lamp.position,lamp.radiusM),vector4(lamp.intensity,lamp.rangeM)};
        }
        if(view.skyParametersValid) {
            const auto earth=nativeEarthChart(scene.anchor);
            const auto center=earth.toLocal({0,0,0});
            header.planetCentre={float(center[0]),float(center[1]),float(center[2]),0};
            header.planetAxis={float(earth.east[2]),float(earth.up[2]),float(earth.south[2]),0};
            const auto cosine=std::cos(view.greenwichSiderealRadians),sine=std::sin(view.greenwichSiderealRadians);
            const auto equatorialX=[&](const NativeEarthVector& axis){return float(axis[0]*cosine-axis[1]*sine);};
            const auto equatorialY=[&](const NativeEarthVector& axis){return float(axis[0]*sine+axis[1]*cosine);};
            header.stellarX={equatorialX(earth.east),equatorialX(earth.up),equatorialX(earth.south),view.aerosolDensity};
            header.stellarY={equatorialY(earth.east),equatorialY(earth.up),equatorialY(earth.south),view.skyCloudTransmission};
            header.celestial={view.solarIrradianceScale,view.planetaryBlend,float(cosine),float(sine)};
            const auto& cloud=view.planetaryCloud;
            header.planetaryCloud={cloud.cover,cloud.baseM,cloud.topM,
                nature::CloudRuntime::shellWeight(view.planetaryBlend)};
            const auto east=-cloud.advectionRadians[0],north=-cloud.advectionRadians[1];
            header.planetaryCloudAdvection={std::cos(east),std::sin(east),std::cos(north),std::sin(north)};
        }
        // Sky and sea lighting also use the wind and cloud layer in the
        // diagnostic outputs. The weather-particle draw remains combined-only.
        const auto natureFrame=nature::evaluate(view.nature,{scene.timeSeconds,scene.anchor[3],
            scene.weather.windAzimuthDegrees,scene.weather.windSpeedMps,scene.weather.surfaceWetness,
            scene.weather.snowCover,scene.ocean?scene.ocean->currentMps:std::array<float,2>{}});
        header.nature=natureFrame.surface;
        header.precipitationWind={natureFrame.windXZ[0],natureFrame.windXZ[1],
            scene.weather.cloudBaseM,scene.weather.cloudTopM};
        header.grassWind=natureFrame.grassWind;
        const bool continuousGrassTime=haveOutput&&historyAnchor==scene.anchor&&
            scene.timeSeconds>=historySeconds&&scene.timeSeconds-historySeconds<1.5;
        header.previousGrassWind=continuousGrassTime?previousGrassWind:header.grassWind;
        // Only the phase varies over a stationary wind interval. One
        // normalized basis feeds shadow, geometry and motion-vector draws.
        auto basis=[](const auto& w) {
            const float strength=std::sqrt(w[0]*w[0]+w[1]*w[1]);
            if(strength<.0001f)return std::array<float,4>{};
            return std::array{w[0]/strength,w[1]/strength,strength,0.f};
        };
        header.grassBasis=basis(header.grassWind);
        header.previousGrassBasis=header.previousGrassWind==header.grassWind?
            header.grassBasis:basis(header.previousGrassWind);
        header.precipitationOptics=nativePrecipitationOptics(view.fogExtinction,scene.weather.rainMmHour,
            scene.weather.snowMmHour,scene.weather.cloudBaseM,scene.weather.cloudTopM);
        if(view.layer==NativeVoxelLayer::Combined) {
            const float weatherTime=float(std::remainder(scene.timeSeconds,16384.));
            header.precipitation={std::max(0.f,scene.weather.rainMmHour),std::max(0.f,scene.weather.snowMmHour),
                weatherTime,std::clamp(scene.weather.overcast,0.f,1.f)};
            if(header.precipitation[0]>0.f||header.precipitation[1]>0.f||view.skyParametersValid) {
                const auto travel=view.precipitationWindTravelXZ.value_or(std::array{
                    double(header.precipitationWind[0])*weatherTime,double(header.precipitationWind[1])*weatherTime});
                if(!std::isfinite(float(travel[0]))||!std::isfinite(float(travel[1])))
                    throw std::invalid_argument("invalid precipitation wind travel");
                header.precipitationTravel={float(travel[0]),float(travel[1]),0.f,0.f};
            }
            header.lightningLower=vector4(view.lightning.lower,view.lightning.radiance);
            header.lightningUpper=vector4(view.lightning.upper,float(view.lightning.seed&0x007fffffu));
        }
        if(scene.ocean&&view.layer==NativeVoxelLayer::Combined&&scene.localOceanCoverage>0) {
            if(oceanWakeField)waterSurface.update(header.surfaceField,scene,view,natureFrame.waterState);
            for(auto& zone:view.waterZones) {
                auto& n=header.waterCounts[0];
                bool river=zone.profile.body==nature::WaterBody::River;
                if(zone.nodes.size()<(river?2u:3u)||zone.nodes.size()+3>header.waterZones.size()-n)
                    throw std::invalid_argument("invalid or oversized water zone chart");
                auto state=water::evaluate(zone.profile,scene.timeSeconds,scene.ocean->currentMps);
                header.waterZones[n++]={float(zone.nodes.size()),float(river),float(zone.profile.currentMps.has_value()),0};
                header.waterZones[n++]=state.optics;
                header.waterZones[n++]=state.flow;
                for(auto node:zone.nodes)header.waterZones[n++]=node;
            }
        }
        if(view.skyParametersValid) {
            const auto& w=scene.weather;
            const nature::SkyConditions conditions{header.sunDirection,header.moonDirection,w.cloudCover,
                w.overcast,w.humidity,w.windSpeedMps,w.rainMmHour,w.snowMmHour,view.fogExtinction,
                header.precipitationOptics[0]+header.precipitationOptics[1],view.fogHeightM,
                view.eye[1]+float(scene.anchor[2]),w.cloudBaseM,w.cloudTopM,lunarShadow};
            auto& env=header.environment;
            env.cloud=nature::CloudRuntime::profile(conditions);
            env.lighting=nature::EnvironmentLighting::project(conditions);
            if(view.layer==NativeVoxelLayer::Combined&&localLightDispatch)
                env.medium=nature::VolumetricMediumRuntime::volume(conditions);
        }
        publishOcean(header,scene,view,natureFrame.waterState,bool(oceanWakeField));
        const bool reflectiveScene=view.clouds&&(!scene.draws.empty()||!scene.solids.empty())&&
            (view.layer==NativeVoxelLayer::Combined||view.layer==NativeVoxelLayer::Specular)&&
            header.celestial[1]<1.f;
        header.ocean.spectral[2]=bool(oceanSky)&&(header.ocean.spectral[1]!=0u||reflectiveScene);
        localInView=publishedCloudVisible(view);
        preparePublishedCloud(view.clouds&&(view.layer==NativeVoxelLayer::Combined||view.layer==NativeVoxelLayer::Direct||
                                           view.layer==NativeVoxelLayer::Specular)?
            view.publishedCloud:nullptr);
        header.cloudSun=vector4(view.sunlightBeforeClouds.value_or(view.sunlight),std::numeric_limits<float>::infinity());
        publishClouds(header,view,bool(cloudShadow),header.ocean.spectral[2]!=0u);
        publishCloudScreenCoverage(header,view);
        if(header.lightningLower[3]>0.f&&cloudTemporal&&header.cloudOrigin[3]>0.f)
            header.lightningUpper[3]+=float(0x800000u);
        if(header.cloudOrigin[3]>0.f)publishCloudLightBlockers(header);

        auto pendingFrame=std::make_unique<PendingNativeFrame>();
        auto& stats=pendingFrame->stats;
        stats.externalDisplay=std::move(external);
        pendingFrame->ownerView=activeView;
        pendingFrame->mirror=mirror;
        stats.sharedSceneOutput=bool(mirror);
        const bool interactive=timestampBits&&view.layer==NativeVoxelLayer::Combined&&!view.section;
        pendingFrame->qualityTicket=adaptive.select(interactive?view.frameBudgetMs:0.f,
                                                    memory.quality.priority,memory.pressure);
        stats.qualityTier=pendingFrame->qualityTicket.tier;
        stats.qualityBudgetMs=pendingFrame->qualityTicket.budgetMs;
        pendingFrame->passTicket=passQuality.select(stats.qualityBudgetMs,memory.quality.priority,memory.pressure);
        stats.passTiers=pendingFrame->passTicket.tier;
        stats.passBudgets=pendingFrame->passTicket.allowance;
        if(pendingFrame->passTicket.active){
            header.waterCounts[1]=1+stats.passTiers[PassQ::Ground];
            header.waterCounts[2]=1+stats.passTiers[PassQ::Ocean];
            header.waterCounts[3]=(1+stats.passTiers[PassQ::Solid])|(uint32_t(stats.passTiers[PassQ::Clouds])<<8u);
        }
        if(profileCpuStages)stats.cpuTiming.emplace();
        pendingFrame->anchor=scene.anchor;
        pendingFrame->eye=view.eye;
        pendingFrame->forward=unit({view.viewProjection[3],view.viewProjection[7],view.viewProjection[11]});
        pendingFrame->sun=view.sunlight;pendingFrame->sky=view.skyLight;
        pendingFrame->pointLights=header.pointLights;
        pendingFrame->lightningRadiance=header.lightningLower[3];
        pendingFrame->timeSeconds=scene.timeSeconds;
        pendingFrame->grassWind=header.grassWind;
        pendingFrame->exposure=view.exposure;
        pendingFrame->readback=readbackMode;
        stats.extent=displayExtent();
        stats.renderExtent=extent;
        stats.serial=serial+1;
        stats.revision=scene.revision;
        stats.contentRevision=scene.contentRevision;
        stats.tick=scene.tick;
        NativeEnvironmentHistory environment(scene,view);
        const bool sameSky=previousEnvironment&&environment.acceptsSky(*previousEnvironment);
        // The temporal/guide path also owns the local published cloud.  It
        // now receives the same field/density/optics bindings as the direct
        // path, so close cloud views no longer force a full-resolution
        // integral merely because the authoritative local volume is present.
        stats.cloudTemporalResolved=bool(cloudTemporal)&&header.cloudOrigin[3]>0.f;
        if(stats.cloudTemporalResolved) {
            cloudTemporal->resize(extent);
            const auto diff=[](const NativeVec3& a,const NativeVec3& b) {
                return std::hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]);
            };
            const auto elapsed=scene.timeSeconds-historySeconds;
            const bool sameTimeline=cloudTemporal->hasHistory()&&historyAnchor==scene.anchor&&
                historyTick<=scene.tick&&historyRevision<=scene.revision&&elapsed>=0.&&elapsed<1.5;
            const bool continuity=sameTimeline&&sameSky&&diff(pendingFrame->forward,previousForward)<.44f&&
                diff(view.eye,previousEye)<1600.f&&diff(view.sunlight,previousSun)<.16f&&
                diff(view.skyLight,previousSky)<.10f;
            pendingFrame->cloudFrame=publishCloudReprojection(header,continuity?&previousCloudFrame:nullptr,
                float(elapsed),stats.cloudHistoryReused);
            const auto rotation=diff(pendingFrame->forward,previousForward);
            const auto travel=diff(view.eye,previousEye);
            const bool closeViews=elapsed<=.085&&rotation<.017f&&travel<=std::min(7.f,.7f+130.f*float(elapsed));
            // Published snapshots arrive less often than displayed views.
            // On a continuous route the spatial estimate still uses actual
            // current rays. Its per-pixel motion and depth gate can then
            // reject old clouds without giving up interleaved tracing.
            const bool continuousSnapshots=scene.tick>historyTick&&elapsed>.085&&elapsed<=.7&&rotation<.19f&&
                travel<=std::min(480.f,950.f*float(elapsed));
            // A paused view with unchanged projection also has a valid
            // history. Either parity can be resolved from the same cloud
            // state without tracing the same full image again.
            const bool pausedView=elapsed==0.&&rotation<1.e-5f&&travel<1.e-4f&&
                previousCloudFrame.clip==view.viewProjection;
            const bool reference=std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE")!=nullptr;
            const bool guide=extent.width>=256&&extent.height>=256&&!reference;
            // Simulation clocks can advance while the archive tick stays fixed.
            // Spatial reconstruction uses neighbouring rays *from this frame*;
            // matching old cloud objects is required only for temporal blending.
            // The pilot and the foreground depth test remain active through a
            // weather morph. After a cut or a flash trace every current pixel.
            const bool spatialFlight=guide&&sameTimeline&&elapsed>0.&&elapsed<=.35&&rotation<.27f&&
                travel<=std::min(180.f,950.f*float(elapsed))&&
                header.lightningLower[3]<=0.f&&historyLightningRadiance<=0.f;
            // Local published clouds are now traced by the temporal path too.
            // Keep the current-frame guide/curvature gates active, then trace
            // one checkerboard parity; silhouettes and thin filaments that do
            // not pass the guide tests still execute the exact pixel integral.
            stats.cloudCheckerboard=stats.passTiers[PassQ::Clouds]<2&&!reference&&stats.cloudTemporalResolved&&
                (guide?(stats.cloudTemporalResolved||localInView||spatialFlight||
                    (stats.cloudHistoryReused&&((elapsed>0.&&(closeViews||continuousSnapshots))||pausedView))):
                    (spatialFlight||stats.cloudHistoryReused||pausedView));
            header.cloudHistorySampling={uint32_t(stats.cloudCheckerboard),uint32_t(stats.serial&1u),
                guide?cloudTemporal->guideStride():0u,
                guide?std::min(cloudTemporal->transportCapacity(memory.cacheBudget()/8),uint32_t(header.cloudOrigin[3])):0u};
        }
        stats.cloudVisibleObjects=uint32_t(header.cloudOrigin[3]);
        if(stats.cloudVisibleObjects&&pendingFrame->passTicket.active){
            unsigned occupied=0;
            for(auto& x:header.cloudScreenColumns)for(auto& y:header.cloudScreenRows)
                occupied+=((x[0]&y[0])|(x[1]&y[1]))!=0;
            stats.passCoverage[PassQ::Clouds]=float(occupied)/(header.cloudScreenColumns.size()*header.cloudScreenRows.size());
        }
        stats.cloudFieldObjects=header.cloudHistorySampling[3];
        for(uint32_t slot=0;slot<stats.cloudFieldObjects;++slot)
            stats.cloudCoarseLightObjects+=(header.cloudLightBlockers[slot]>>16u)&1u;
        const bool overlays=!view.overlayLines.empty()&&(!readbackMode||isDisplayReadback(*readbackMode));
        if(overlays)prepareOverlayTarget();
        if(readbackMode) {
            prepareReadback(*readbackMode,overlays,stats,mirror);
            const auto pixels=size_t(extent.width)*extent.height;
            if(!stats.gpuDisplayConversion)stats.rgba.resize(pixels*4);
            if(isDisplayReadback(*readbackMode)&&!stats.gpuDisplayConversion)
                stats.displayRgba.resize(pixels*4);
            if(*readbackMode==NativeVoxelReadback::AllAttachments) {
                stats.motion.resize(pixels*4);
                stats.depth.resize(pixels);
                stats.objectIds.resize(pixels);
            }
        }

        // Only reuse a command and descriptor arena after its own fence.
        require(vkResetCommandPool(device,slot().commands,0),"reset native voxel command pool");
        auto& frame=pendingFrame->pages;
        const bool hasOpaque=(view.traceSolidVoxels&&!scene.solids.empty())||
            std::any_of(scene.draws.begin(),scene.draws.end(),[](const auto& draw){return !draw.transparent;});
        stats.temporalResolved=bool(temporal)&&(hasOpaque||upscaling())&&view.layer==NativeVoxelLayer::Combined;
        stats.hybridLighting=bool(screenLighting)&&hasOpaque&&(view.layer==NativeVoxelLayer::Combined||
            view.layer==NativeVoxelLayer::Indirect||view.layer==NativeVoxelLayer::Specular);
        if(stats.cpuTiming)stats.cpuTiming->setupMs=clock.lap();
        FrameJob uploads;
        const bool historyInFlight=queued!=0;
        prepare(scene,view,header,shadow,stats,frame,uploads,sink,selection);
        deliverReady(sink);
        if(stats.hybridLighting)ensureHdrScratch();
        if(cloudTemporal&&stats.cloudFieldObjects)stats.cloudFieldUpdates=cloudTemporal->dirtyTransportSlots();
        if(stats.cpuTiming)stats.cpuTiming->prepareMs=clock.lap();
        if(overlays)prepareOverlays(view.overlayLines,frame);
        if(stats.cpuTiming)stats.cpuTiming->uploadsMs=clock.lap();
        const auto delta=[](const NativeVec3& a,const NativeVec3& b){return std::hypot(a[0]-b[0],a[1]-b[1],a[2]-b[2]);};
        const float viewTurn=delta(pendingFrame->forward,previousForward);
        const auto distance=delta(view.eye,previousEye);
        // World-space source terms have no pixel ID, texture page or
        // ocean LOD dependency. Reject cuts here. Newly visible occluders
        // are handled per froxel against the current shadowed source.
        frame.reuseFog=mediumContinuous&&haveOutput&&sameSky&&historyAnchor==scene.anchor&&
            historyTick<=scene.tick&&historyRevision<=scene.revision&&
            scene.timeSeconds>historySeconds&&scene.timeSeconds-historySeconds<.17&&
            header.lightningLower[3]<=0.f&&historyLightningRadiance<=0.f&&
            viewTurn<.26f&&distance<64.f&&previousPointLights==header.pointLights&&
            delta(view.sunlight,previousSun)<.18f&&delta(view.skyLight,previousSky)<.10f;
        const NativeTemporalFrame temporalState{haveOutput&&sameSky&&environment.acceptsSurfaces(*previousEnvironment)&&
            header.lightningLower[3]<=0.f&&historyLightningRadiance<=0.f&&
            viewTurn<.38f&&distance<250.f+std::abs(view.eye[1])*.12f&&
            historyAnchor==scene.anchor&&historyContent==scene.contentRevision&&historyRevision<=scene.revision&&historyTick<=scene.tick&&
            historySeconds<=scene.timeSeconds&&scene.timeSeconds-historySeconds<3.&&previousObjects==stats.objects&&
            previousPointLights==header.pointLights&&
            delta(view.sunlight,previousSun)<.18f&&delta(view.skyLight,previousSky)<.10f,true,jitter,lastJitter};
        stats.oceanCompute=frame.computeWater;
        stats.waterShoal=header.surfaceField.counts[0]&1u;
        stats.waterGpuSteps=header.surfaceField.counts[0]?oceanWakeField->stepCount():0;
        stats.waterHulls=header.surfaceField.counts[1];
        stats.waterTrailSegments=header.surfaceField.counts[2];
        stats.waterSprays=header.surfaceField.counts[3];
        stats.waterZones=header.waterCounts[0]?uint32_t(view.waterZones.size()):0;
        stats.oceanHistoryEligible=frame.computeWater&&haveWaterHistory&&temporalState.allowHistory&&
            header.ocean.spectral[2]!=0u&&viewTurn<.04f&&distance<20.f&&
            previousWaterProfile==view.nature.water&&delta(view.sunDirection,previousWaterSun)<.01f&&
            scene.timeSeconds>historySeconds&&scene.timeSeconds-historySeconds<.125&&
            !std::getenv("VSGRAYSIM_NO_OCEAN_HISTORY");
        frame.reuseWater=stats.oceanHistoryEligible;
        // Slot-private tree, residency and feedback buffers never cross queue
        // families. The graphics queue needs no result until the frame retires.
        VulkanFrameSubmission background;
        auto& active=slot();
        NativeFramePlan streamingPlan;
        if(frame.earthDemand) {
            NativeFrameGraph graph;
            auto params=frame.earthDemand->parameters;
            params.budget[2]=active.residentEarthLevels;
            earthStreaming->schedule(graph,params,active.earthResidency->buffer,active.earthShortlist->buffer,
                                     active.earthRequests->buffer,active.earthQueue->buffer);
            streamingPlan=active.earthPlans.compile(graph);
            stats.earthGraphCacheHit=active.earthPlans.hit();
        }
        if(frame.earthDemand&&active.computeCommand) {
            stats.asyncEarth=true;
            stats.computeFamily=adapter.compute;
            require(vkResetCommandPool(device,active.computePool,0),"reset streaming command pool");
            VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            require(vkBeginCommandBuffer(active.computeCommand,&begin),"begin streaming commands");
            streamingPlan.record(active.computeCommand);
            require(vkEndCommandBuffer(active.computeCommand),"end streaming commands");
            background.command(active.computeCommand);
            background.signal(active.computeReady);
        }
        const auto plan=schedule(scene,frame,view,header,stats,readbackMode,temporalState,mirror);
        auto& shared=frame.computeFrame.batch;
        for(auto* product:{&frame.skyProduct,&frame.waveProduct,&frame.shadowProduct,&frame.previousShadow})
            if(*product)shared.use(product->get<Image>().physical);
        recordTransfer(plan,frame,stats);
        const bool measureFrame=timestampBits&&(readbackMode.has_value()||sampleGpu||view.frameBudgetMs>0.f);
        stats.culledPasses=plan.culledPasses();
        pendingFrame->timestamped=measureFrame;
        if(measureFrame&&(profileGpuPasses||stats.qualityBudgetMs>0)) {
            stats.gpuPassTimings.reserve(plan.passes().size()+streamingPlan.passes().size());
            if(!stats.asyncEarth)for(const auto& pass:streamingPlan.passes())stats.gpuPassTimings.push_back({pass.name});
            for(const auto& pass:plan.passes())stats.gpuPassTimings.push_back({pass.name});
        }
        if(stats.cpuTiming)stats.cpuTiming->scheduleMs=clock.lap();
        opaqueQuery=stats.gpuPassTimings.empty()?0u:2u+uint32_t(stats.gpuPassTimings.size());
        const auto queries=opaqueQuery?opaqueQuery+2u:2u;
        if(measureFrame)ensureTimestampPool(queries);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        require(vkBeginCommandBuffer(command,&begin),"begin native voxel frame");
        // The shared surface vertex module statically references the page
        // projection even in camera specializations. On devices without
        // maintenance4 it must be defined before the first indirect draw,
        // including frames without a shadow page update.
        vkCmdPushConstants(command,layout,VK_SHADER_STAGE_VERTEX_BIT,0,
                           sizeof(view.viewProjection),view.viewProjection.data());
        shared.barrier(command,adapter.graphics,true);
        if(historyInFlight)slot().orderHistory();
        else if(!frame.probeBlocks.empty()||!frame.solidPoolCopies.empty()||std::any_of(frame.uploads.begin(),frame.uploads.end(),
                [](const auto& u){return !u.onTransfer&&!u.image;})) {
            // Reallocated slabs may alias a completed DMA upload through a
            // different VkBuffer. Include transfer writes in the new scope.
            const VkMemoryBarrier reuse{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,
                VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_TRANSFER_WRITE_BIT};
            vkCmdPipelineBarrier(command,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,
                0,1,&reuse,0,nullptr,0,nullptr);
        }
        if(measureFrame) {
            vkCmdResetQueryPool(command,slot().timestamps,0,queries);
            vkCmdWriteTimestamp(command,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,slot().timestamps,0);
        }
        auto passQueries=stats.gpuPassTimings.empty()?VK_NULL_HANDLE:slot().timestamps;
        uint32_t queryBase=2;
        if(frame.earthDemand&&!stats.asyncEarth) {
            streamingPlan.record(command,passQueries,queryBase);
            queryBase+=uint32_t(streamingPlan.passes().size());
        }
        plan.record(command,passQueries,queryBase);
        shared.barrier(command,adapter.graphics,false);
        if(measureFrame)vkCmdWriteTimestamp(command,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,slot().timestamps,1);
        require(vkEndCommandBuffer(command),"end native voxel frame");
        if(stats.cpuTiming)stats.cpuTiming->recordMs=clock.lap();
        // Scheduling and command recording overlap staging. Borrowed page
        // spans and non-coherent flushes must finish before queue submission.
        uploads.join();
        if(stats.cpuTiming)stats.cpuTiming->uploadsMs+=clock.lap();
        previousSection=view.section;
        require(vkResetFences(device,1,&slot().fence),"reset native voxel completion fence");
        auto batches=plan.submissions(command,slot().transferCommand,slot().transferReady);
        for(const auto& surface:{stats.externalDisplay,mirror})if(surface) {
            batches.graphics.wait(surface->returned(),VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            batches.graphics.signal(surface->ready());
        }
        if(!background.empty())batches.graphics.wait(active.computeReady,VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        ++active.queueEpoch;
        VoxelFrameContext::QueueValues transferValues,computeValues,graphicsValues;
        const auto graphics=graphicsValues.bind(batches.graphics.arguments(),active);
        const auto compute=computeValues.bind(background.arguments(),active);
        if(!batches.transfer.empty())
            require(contextOwner->submitTransfer(transferValues.bind(batches.transfer.arguments(),active)),"submit voxel page transfer");
        if(!background.empty()) {
            const auto status=contextOwner->submitCompute(compute);
            if(status!=VK_SUCCESS) {
                poisoned=true;
                contextOwner->waitIdle();
                require(status,"submit async Earth streaming");
            }
        }
        const auto submitted=(shared.size()||!frame.computeFrame.copies.empty())?memory.hub->submit(frame.computeFrame,graphics,slot().fence):
            contextOwner->submit(graphics,slot().fence);
        stats.localPageHits=frame.computeFrame.localHits;
        stats.importedGeometryPages=frame.computeFrame.geometryImports;
        stats.importedTerrainPages=frame.computeFrame.terrainImports;
        stats.importedTexturePages=frame.computeFrame.textureImports;
        stats.sharedPageCount=shared.size();
        stats.pageTimelineWaits=shared.waits();
        stats.readReplicaBytes=frame.computeFrame.replicaBytes;
        stats.readReplicaWaits=frame.computeFrame.copyWaits;
        stats.readReplicaBudget=memory.quality.replicaBytes;
        stats.weatherCacheVersions=memory.quality.weatherVersions;
        stats.probeCacheVersions=memory.quality.probeVersions;
        stats.assetWaitUs=uint32_t(frame.computeFrame.assetWait.count());
        if(submitted!=VK_SUCCESS) {
            poisoned=true;
            if(stats.transferQueueBytes||!background.empty()||frame.computeFrame.copyWaits)contextOwner->waitIdle();
        }
        require(submitted,"submit native voxel frame");
        frame.airColumns.submitted();frame.scattering.submitted();
        frame.densityProduct.submitted();
        frame.brickProduct.submitted();
        densityHistory=frame.densityProduct.retain();
        brickHistory=frame.brickProduct?frame.brickProduct.retain():GpuComputedResourcePool::Lease{};
        frame.spatialProduct.submitted();
        if(frame.spatialProduct){
            if(!frame.spatialNext.empty())active.spatialSnapshot=std::move(frame.spatialNext);
            active.snapshotEpoch=frame.spatialEpoch;
            active.lastSpatial=frame.spatialProduct.retain();
        }else{
            active.lastSpatial={};
            active.spatialSnapshot.clear();
        }
        frame.shadowBatch.submitted();
        for(auto& block:frame.probeBlocks)block.product.submitted();
        frame.shadowProduct.submitted();
        if(frame.shadowProduct)shadowHistory=frame.shadowProduct.retain();
        frame.skyProduct.submitted();
        frame.waveProduct.submitted();
        if(!productsLink&&memory.hub){
            memory.hub->submitted(frame.computeFrame);
            stats.autoExportsTotal=memory.hub->served();
            stats.discoveryFallbacks=frame.computeFrame.fallbacks;
            stats.asyncRequests=frame.computeFrame.requests;
            stats.readyOnArrival=frame.computeFrame.ready;
            stats.discoveryWaitUs=uint32_t(frame.computeFrame.waitSpent.count());
        }
        stats.computeClients=memory.clients;
        stats.globalComputeBudgetBytes=memory.hub?memory.hub->cap():0;
        if(productsLink&&productsLink->sender()){
            exchangeProduct(frame,stats,GpuProductChannel::Sky,frame.skyProduct,true);
            exchangeProduct(frame,stats,GpuProductChannel::Waves,frame.waveProduct,true);
            exchangeProduct(frame,stats,GpuProductChannel::Shadow,frame.shadowProduct,true);
        }
        if(stats.externalDisplay)stats.externalDisplay->submitted();
        if(mirror)mirror->submitted();
        if(stats.cpuTiming)stats.cpuTiming->submitMs=clock.lap();
        slot().pending=std::move(pendingFrame);
        slot().submitted();
        ++queued;
        stats.framesInFlight=queued;
        mediumContinuous=header.environment.medium[0]>0.f;
        if(mediumContinuous) {
            mediumReady=mediumValid=true;
            mediumIndex^=1;
            previousFog={header.cameraClip,{view.eye[0],view.eye[1],view.eye[2],header.environment.medium[1]},
                {header.precipitationTravel[0],header.precipitationTravel[1],0.f,header.precipitation[2]}};
        }
        localCloudUpload=false;
        localDensityChanged=false;
        localPartial=false;
        if(brickHistory)completedLightDirection=localLightDirection;
        // Publish the logical state only after successful submission.
        // The next submission consumes these histories through orderHistory.
        VoxelFrameContext::Recording publishing(selectedSlot,&slot());
        auto& finished=slot().pending;
        if(upscaling()){++reconstructionPhase;lastJitter=jitter;}
        dispatchReadback();
        if(!haveOutput&&!upscaling())detail::checkpointPipelineCache(device);
        haveOutput=true;
        colorReadStage=upscaling()?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:!finished->readback?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:
            stats.gpuDisplayConversion?VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT:0;
        if(pendingShadow)submittedShadow=pendingShadow;
        virtualShadows.commit(*frame.shadowPages);
        haveShadowAtlas=true;
        if(temporal) {
            if(stats.temporalResolved)temporal->commit();
            else temporal->reset();
        }
        if(cloudTemporal) {
            if(stats.cloudTemporalResolved)cloudTemporal->commit();
            else cloudTemporal->reset();
            previousCloudFrame=std::move(finished->cloudFrame);
        }
        if(stats.hybridLighting) {
            stats.radianceHistoryBound=screenLighting->priorBound();
            screenLighting->commit();
        }
        else if(screenLighting)screenLighting->invalidate();
        haveWaterHistory=frame.computeWater;
        if(frame.computeWater) {
            previousWaterClip=header.cameraClip;
            previousWaterSun=view.sunDirection;
            previousWaterProfile=view.nature.water;
            waterIndex^=1;
            haveWaterImages=true;
        }
        if(oceanWakeField) {
            if(frame.oceanSet&&header.oceanDisturbance.counts[2])oceanWakeField->commit();
            else oceanWakeField->invalidate();
        }
        // Publish only with the submitted histories. A failed prepare or
        // abandoned frame cannot change the next frame's acceptance key.
        previousEnvironment=std::move(environment);
        previousEye=finished->eye;previousForward=finished->forward;
        previousSun=finished->sun;previousSky=finished->sky;
        previousGrassWind=finished->grassWind;
        previousPointLights=finished->pointLights;
        historyLightningRadiance=finished->lightningRadiance;
        historyContent=stats.contentRevision;historySeconds=finished->timeSeconds;
        previousObjects=stats.objects;
        haveDepthSnapshot|=frame.oceanSet!=VK_NULL_HANDLE;
        if(frame.oceanSet||!frame.transparent.empty()||frame.solidGlass||frame.solidEdgeArea)
            scratchLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        else if(stats.hybridLighting)scratchLayout=VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        commit(frame,finished->anchor,stats);
        const auto products=contextOwner->computed.stats();
        stats.computedResidentBytes=products.resident;
        stats.computedBudgetBytes=products.budget;
        const auto usage=contextOwner->allocator.stats();
        const auto residency=contextOwner->allocator.budget(contextOwner->viewCount.load());
        stats.globalResidentBytes=residency.globalBytes;
        stats.globalResidencyLimit=residency.globalLimit;
        stats.residencyMembers=residency.members;
        stats.residencyPressure=residency.pressure;
        stats.gpuAllocatedBytes=usage.liveBytes;
        stats.gpuReservedBytes=usage.reservedBytes;
        stats.gpuPeakReservedBytes=usage.peakReservedBytes;
        stats.gpuMemoryBlocks=usage.blocks;
        stats.gpuSuballocations=usage.allocations;
        if(stats.cpuTiming)stats.cpuTiming->historyMs=clock.lap();
    }

    VkResult waitOldest(uint64_t timeout) {
        auto& f=frames[head];
        if(f.presentationSerial) {
            const auto result=presentation->waitForSource(f.presentationSerial,timeout);
            if(result!=VK_SUCCESS)return result;
            f.presentationSerial=0;
        }
        return f.wait(timeout);
    }

    NativeVoxelFrame completeFrame(bool signalled=false) {
        if(!queued)return {};
        selectSlot(head);
        CpuStageClock clock(profileCpuStages);
        const auto complete=signalled?VK_SUCCESS:waitOldest(UINT64_MAX);
        if(complete!=VK_SUCCESS) {
            poisoned=true;
            contextOwner->waitIdle();
            require(complete,"wait for native voxel renderer");
        }
        if(slot().pending->notification.valid())slot().pending->notification.get();
        if(slot().pending->delivery.valid())slot().pending->delivery.wait();
        auto finished=std::move(slot().pending);
        head=(head+1)%frames.size();
        --queued;
        contextOwner->computed.retireFrame();
        auto& frame=finished->pages;
        auto& stats=finished->stats;
        // Large model packets are normally cold-only. Drop their mapped
        // staging after the owning fence, keeping the actual brick pool and
        // patch counters alive. Small incremental packets stay slot-local.
        if(slot().terrainPacket&&slot().terrainPacket->size>(8ull<<20))
            slot().terrainPacket.reset();
        if(stats.cpuTiming)stats.cpuTiming->fenceWaitMs=clock.lap();
        uint32_t coveredGroups=0;
        if((profileGpuPasses||stats.qualityBudgetMs>0)&&frame.tileCapacity) {
            slot().surfaceCounts->invalidate();
            const auto* counts=static_cast<const uint32_t*>(slot().surfaceCounts->mapped);
            coveredGroups=counts[19];
            stats.solidTileClasses={counts[1],counts[9],counts[13]};
            if(frame.cachedModel)stats.cachedModelTiles=counts[9];
            stats.solidTilesSubmitted=counts[1]+counts[9]+counts[13];
            stats.oceanTilesSubmitted=counts[5];
            stats.glassTilesSubmitted=counts[33];
            stats.visibleMaterialGroups=counts[20]==1?counts[21]+counts[25]+counts[29]:counts[23]+counts[27]+counts[31];
            if(stats.oceanIndirect)stats.oceanWorkgroups=counts[16]*counts[17]*counts[18];
        }
        if(!frame.reusePrimary&&!frame.terrainPlan.table.empty()&&frame.solidArea) {
            slot().solidDirectory->invalidate();
            const auto* end=static_cast<const uint32_t*>(slot().solidDirectory->mapped)+frame.solidDirectoryBytes/4;
            std::span<const uint32_t> feedback{end-TerrainPool::feedbackWords,TerrainPool::feedbackWords};
            stats.terrainTextureFeedback=frame.chartPacketBytes?terrainTextures.deviceFeedback(feedback,stats.serial):
                terrainTextures.feedback(feedback,stats.serial);
        }
        if(frame.chartPacketBytes) {
            slot().chartCommands->invalidate();
            const auto* counters=static_cast<const uint32_t*>(slot().chartCommands->mapped);
            const auto actual=counters[0];
            stats.terrainTextureEvictions=counters[3];
            const auto spared=stats.terrainTextureUploads-actual;
            stats.uploadedTexturePages-=spared;
            stats.textureUploadBytes-=spared*TerrainPool::bytes;
            stats.terrainTextureReused+=spared;
            stats.terrainTextureUploads=actual;
            stats.terrainTextureBytes=actual*TerrainPool::bytes;
        }
        if(stats.terrainDevicePages||stats.modelDevicePages) {
            // Reused prefix still owns the same counters in this frame slot.
            slot().terrainCommands->invalidate();
            const auto* counters=static_cast<const uint32_t*>(slot().terrainCommands->mapped);
            stats.modelDeviceMisses=frame.terrainPacketBytes?counters[5]:0;
            stats.terrainDeviceMisses=frame.terrainPacketBytes?counters[0]-stats.modelDeviceMisses:0;
            stats.generatedTerrainBricks+=stats.terrainDeviceMisses;
            stats.terrainBuildInputBytes+=stats.terrainElevationBytes+stats.terrainAverageBytes;
            stats.terrainDeviceEvicted=frame.terrainPacketBytes?counters[3]:0;
            stats.terrainDeviceResident=counters[4];
            stats.solidPagesUploaded+=stats.terrainDeviceMisses+stats.modelDeviceMisses;
            if(!stats.solidDirectoryReused)stats.solidPagesReused+=stats.terrainDevicePages+stats.modelDevicePages-counters[0];
            stats.solidPagesResident+=counters[4];
            stats.solidPagesEvicted+=stats.terrainDeviceEvicted;
        }
        if(frame.earthDemand) {
            slot().earthRequests->invalidate();
            auto result=std::make_shared<NativeEarthDemand::Output>();
            std::memcpy(result.get(),slot().earthRequests->mapped,sizeof(*result));
            const auto levels=frame.earthDemand->parameters.limits[0];
            slot().residentEarthLevels=levels;
            stats.earthLevelsUpdated=result->updatedLevels;
            stats.earthLevelsClassified=result->classifiedLevels;
            for(uint32_t level=0;level<levels;++level)stats.earthNodesRebuilt+=result->rebuilt[level];
            // Only a completed slot may publish. Another pending frame can
            // reference the same mailbox while warming a fixed camera.
            std::shared_ptr<const NativeEarthDemand::Output> expected;
            if(std::atomic_compare_exchange_strong(&frame.earthDemand->feedback,&expected,
                    std::shared_ptr<const NativeEarthDemand::Output>(result)))
                std::atomic_store(&frame.earthDemand->ready,
                    std::shared_ptr<const NativeEarthDemand::Pages>(result,&result->requests));
        }
        if(frame.visibility.buffer) {
            // Publish the command cache only after the slot fence. Geometry
            // edits invalidate the cluster table even at constant leaf bounds.
            slot().projected=visibilityKey(frame);
            // The other camera may be recording by the time this fence signals.
            auto& owner=finished->ownerView==activeView?static_cast<NativeViewHistory&>(*this):
                inactiveViews.at(finished->ownerView);
            owner.feedbackRevision=frame.demandRevision;
            owner.feedbackClip=frame.demandClip;
            owner.feedbackGuard=frame.guardClip;
            owner.feedbackShadows=frame.demandShadows;
            owner.feedbackError=frame.demandError;
            owner.feedbackExtent=frame.demandExtent;
            slot().spatialCoverage->invalidate();
            const auto* coverage=static_cast<const uint32_t*>(slot().spatialCoverage->mapped);
            owner.coverageFeedback.assign(coverage,coverage+stats.spatialLeaves);
            // Indices are frame-local. Resolve to immutable content keys
            // before the slot gets reused or draw order changes.
            for(const auto& [index,key]:frame.projectedCharts) {
                if(index>=stats.spatialLeaves||!(coverage[index]&65535u))continue;
                if(auto it=textures.find(key);it!=textures.end()&&it->second.projected!=stats.serial) {
                    it->second.projected=stats.serial;
                    ++stats.terrainProjectedTextures;
                }
            }
            owner.feedbackEpoch=frame.spatialEpoch;
            stats.spatialGpuVisible=uint32_t(std::count_if(owner.coverageFeedback.begin(),owner.coverageFeedback.end(),
                [](uint32_t pixels){return (pixels&65535u)!=0;}));
        }
        if(profileGpuPasses&&stats.cloudRayQueueBytes) {
            slot().cloudRayCounters->invalidate();
            const auto* values=static_cast<const uint32_t*>(slot().cloudRayCounters->mapped);
            stats.cloudRaysIntegrated=values[3];
            std::copy_n(values+5,stats.cloudRayReasons.size(),stats.cloudRayReasons.begin());
        }
        if(finished->packedReadback.valid())stats.displayRgba=finished->packedReadback.get();
        else if(finished->delivery.valid())stats.mappedDisplay=finished->delivery.get().pixels;
        else if(finished->readback&&!stats.externalDisplay)completeReadback(stats,*finished->readback,finished->exposure,frame.overlayCount!=0);
        if(stats.cpuTiming)stats.cpuTiming->readbackMs=clock.lap();
        if(finished->timestamped)completeGpuTiming(stats);
        auto& history=finished->ownerView==activeView?static_cast<NativeViewHistory&>(*this):
            inactiveViews.at(finished->ownerView);
        history.adaptive.complete(finished->qualityTicket,stats.gpuMs);
        resolution.completed(stats.gpuMs,upscaling());
        if(finished->passTicket.active&&stats.gpuMs>0){
            // Conservative projected occupancy, without a second full-screen reduction.
            auto& area=stats.passCoverage;
            auto ratio=[&](uint32_t n){return frame.tileCapacity?std::min(1.f,float(n)/frame.tileCapacity):1.f;};
            if(frame.solidArea)area[PassQ::Solid]=stats.surfaceTileCapacity?float(coveredGroups)/stats.surfaceTileCapacity:1.f;
            if(frame.oceanSet)area[PassQ::Ocean]=stats.oceanIndirect?ratio(stats.oceanTilesSubmitted):1.f;
            if(stats.solidTilesSubmitted) {
                const float weight=area[PassQ::Solid]/stats.solidTilesSubmitted;
                area[PassQ::Ground]=std::max(weight*stats.solidTileClasses[0],
                    area[PassQ::Ground]*(1.f-weight*stats.solidTileClasses[1]));
            }
            area[PassQ::Lighting]=std::max(area[PassQ::Solid],area[PassQ::Ground]);
            auto& cost=stats.passCosts;
            cost[PassQ::Ground]=float(stats.opaqueStagesMs[0]);
            cost[PassQ::Solid]=float(stats.opaqueStagesMs[1]);
            for(const auto& t:stats.gpuPassTimings){
                const auto& name=t.name;
                if(name.find("cloud")!=std::string::npos)cost[PassQ::Clouds]+=t.gpuMs;
                else if(name.find("ocean")!=std::string::npos)cost[PassQ::Ocean]+=t.gpuMs;
                else if(name=="target edge subpixel coverage")cost[PassQ::Solid]+=t.gpuMs;
                else if(name.find("lighting")!=std::string::npos||name.find("shadow")!=std::string::npos||
                        name.find("solar")!=std::string::npos||name.find("probe")!=std::string::npos)
                    cost[PassQ::Lighting]+=t.gpuMs;
            }
            history.passQuality.retire(finished->passTicket,float(stats.gpuMs),cost,area);
        }
        if(stats.gpuMs>0.)history.filteredGpuMs=history.filteredGpuMs>0.?
            std::lerp(history.filteredGpuMs,stats.gpuMs,.18):stats.gpuMs;
        auto result=std::move(stats);
        finished.reset();
        if(result.cpuTiming)result.cpuTiming->retireMs=clock.lap();
        return result;
    }

    void finishPresentation() {
        while(queued) {
            if(frames[head].pending->readback)throw std::logic_error("collect queued voxel readbacks first");
            completeFrame();
        }
    }

    void enqueue(const NativeVoxelScene& scene,const NativeVoxelView& view,NativeVoxelReadback mode) {
        if(queued&&!frames[head].pending->readback)finishPresentation();
        if(mode!=NativeVoxelReadback::MappedDisplay&&!configureGrid(displayExtent(),false))
            throw std::logic_error("collect previews before exact readback");
        submitFrame(scene,view,mode);
    }

    std::optional<NativeVoxelFrame> collectFor(uint64_t timeoutNs) {
        if(!queued)return {};
        if(!frames[head].pending->readback)throw std::logic_error("cannot poll presentation as readback");
        const auto start=std::chrono::steady_clock::now();
        const auto& owner=frames[head].pending;
        const auto ready=[timeoutNs](const auto& result){
            return !result.valid()||result.wait_for(std::chrono::nanoseconds(timeoutNs))==std::future_status::ready;
        };
        if(timeoutNs!=UINT64_MAX&&(!ready(owner->packedReadback)||!ready(owner->delivery)))return {};
        const bool worker=owner->packedReadback.valid()||owner->delivery.valid();
        const auto status=waitOldest(worker&&timeoutNs!=UINT64_MAX?0:timeoutNs);
        if(status==VK_NOT_READY||status==VK_TIMEOUT)return {};
        if(status==VK_ERROR_DEVICE_LOST)poisoned=true;
        require(status,"poll native voxel readback");
        const auto waited=std::chrono::steady_clock::now()-start;
        auto result=completeFrame(true);
        if(result.cpuTiming)result.cpuTiming->fenceWaitMs+=std::chrono::duration<double,std::milli>(waited).count();
        return result;
    }

    NativeVoxelFrame collect() {
        if(!queued||!frames[head].pending->readback)throw std::logic_error("no queued voxel readback");
        return completeFrame();
    }

    NativeVoxelFrame render(const NativeVoxelScene& scene,const NativeVoxelView& view,NativeVoxelReadback readbackMode) {
        finishPresentation();
        configureGrid(displayExtent(),false);
        enqueue(scene,view,readbackMode);
        return collect();
    }

    detail::InteractionResolution resolution;
    bool fixedUpscale=false;
    bool canPreview(const NativeVoxelView& view) const {
        return temporal&&solidComputeAvailable&&!view.section&&view.overlayLines.empty()&&
            view.layer==NativeVoxelLayer::Combined&&!std::getenv("VSGRAYSIM_NATIVE_FIXED_RESOLUTION");
    }
    bool configureGrid(VkExtent2D output,bool motion) {
        if(fixedUpscale)return true;
        const auto scale=resolution.choose(motion&&output.width>=320&&output.height>=180);
        const VkExtent2D grid{resolution.scaled(output.width,scale),resolution.scaled(output.height,scale)};
        if(scale==resolution.percent&&output.width==displayExtent().width&&output.height==displayExtent().height)return true;
        if(queued)return false;
        const auto previous=upscaleExtent;
        upscaleExtent=scale==100?VkExtent2D{}:output;
        try {resizeTargets(grid);}
        catch(...){upscaleExtent=previous;throw;}
        resolution.applied(scale);
        // Reduced frames contain the entire composite. Native TAA only
        // contains opaque color. Never feed one history into the other.
        auto invalidate=[](NativeViewHistory& h) {
            if(h.temporal)h.temporal->reset();
            if(h.cloudTemporal)h.cloudTemporal->reset();
            h.reconstructionPhase=0;h.lastJitter={};h.previousEnvironment.reset();
            h.haveWaterHistory=false;h.previousCloudFrame={};
        };
        invalidate(*this);
        for(auto& [key,h]:inactiveViews)invalidate(h);
        return true;
    }

    NativeVoxelPresentResult present(const NativeVoxelScene& scene,const NativeVoxelView& view,
        VkExtent2D windowExtent,uint64_t acquireTimeoutNs,bool sampleGpu,bool latestOnly) {
        if(!presentation)return {VK_ERROR_INITIALIZATION_FAILED};
        if(!windowExtent.width||!windowExtent.height) {
            NativeVoxelPresentResult suspended;
            suspended.suspended=true;
            return suspended;
        }
        if(queued&&frames[head].pending->readback)throw std::logic_error("collect queued voxel readbacks first");
        NativeVoxelFrame completed;
        const bool preview=latestOnly&&canPreview(view);
        const bool resizing=windowExtent.width!=displayExtent().width||windowExtent.height!=displayExtent().height||
            (!preview&&upscaling());
        // Retire signalled slots before selecting residency. When the caller
        // has a frame budget and the GPU is already over it, leave the next
        // view with the UI instead of submitting a second stale camera.
        const auto limit=latestOnly||(view.frameBudgetMs>0.f&&filteredGpuMs>view.frameBudgetMs)?1u:frames.size();
        while(queued) {
            const bool required=resizing||queued>=limit;
            // Yield to input instead of waiting on the Qt thread. Preserve
            // the swapchain acquire timeout for an actual new submission.
            const auto ready=waitOldest(required&&!latestOnly?acquireTimeoutNs:0);
            if(ready==VK_TIMEOUT||ready==VK_NOT_READY) {
                if(!required)break;
                NativeVoxelPresentResult busy;
                busy.status=ready;
                if(completed.gpuMs>0.)busy.previousGpuMs=completed.gpuMs;
                return busy;
            }
            if(ready==VK_ERROR_DEVICE_LOST)poisoned=true;
            require(ready,"poll previous native voxel frame");
            completed=completeFrame(true);
        }
        if(!configureGrid(windowExtent,preview))return {VK_NOT_READY};
        submitFrame(scene,view,std::nullopt,sampleGpu||preview);
        const auto& pending=slot().pending;
        const NativeVoxelHdrSource source{upscaling()?temporal->resolvedImage():outputs[0]->image,
            upscaling()?temporal->resolvedView():outputs[0]->view,displayExtent(),
            VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            VK_ACCESS_SHADER_READ_BIT,view.exposure,VK_NULL_HANDLE,pending->pages.overlayCount?displayOverlay->view:VK_NULL_HANDLE};
        // HDR publication and sampling are ordered on the same graphics queue.
        auto result=presentation->present(windowExtent,source,acquireTimeoutNs);
        slot().presentationSerial=result.submissionSerial;
        result.pendingLightingProbes=pending->stats.pendingLightingProbes;
        result.refreshedLightingProbes=pending->stats.refreshedLightingProbes;
        result.pendingLightingGeometry=pending->stats.pendingLightingGeometry;
        result.pendingGeometryPromotions=pending->stats.pendingGeometryPromotions;
        result.solidInstances=pending->stats.solidInstances;
        result.solidFallbackObjects=pending->stats.solidFallbackObjects;
        result.geometryStreamingProgress=pending->stats.uploadedGeometryPages!=0||pending->stats.uploadThrottled;
        if(completed.gpuMs>0.)result.previousGpuMs=completed.gpuMs;
        if(result.status==VK_ERROR_DEVICE_LOST)poisoned=true;
        return result;
    }

    void replaceSurface(std::shared_ptr<VulkanSurface> surface) {
        if(!presentation||!surface||surface->instance()!=instance->vk())
            throw std::invalid_argument("replacement Vulkan surface must use the renderer's window context");
        finishPresentation();
        presentation->replaceSurface(std::move(surface));
    }

    void selectView(uint64_t key) {
        if(key==activeView)return;
        if(presentation)throw std::logic_error("selectView requires offscreen rendering");
        auto& current=static_cast<NativeViewHistory&>(*this);
        NativeViewHistory next;
        if(auto found=inactiveViews.find(key);found!=inactiveViews.end()) {
            next=std::move(found->second);
            inactiveViews.erase(found);
        } else {
            if(temporal){
                next.temporal=std::make_unique<NativeTemporalResolve>(adapter.physical,device,formats[0]);
                next.temporal->resize(displayExtent());
            }
            if(cloudTemporal){
                next.cloudTemporal=std::make_unique<NativeCloudTemporal>(adapter.physical,device,formats[0]);
                next.cloudTemporal->shareTransientPool(*cloudTemporal);
                if(next.cloudTemporal->transportCapacity(memory.cacheBudget()/8)&&
                   !std::getenv("VSGRAYSIM_NATIVE_CLOUD_RASTER")&&!std::getenv("VSGRAYSIM_NATIVE_CLOUD_FULL_TRACE"))
                    next.cloudTemporal->buildQueuePipelines();
            }
        }
        lighting.selectView(key);
        inactiveViews.emplace(activeView,std::move(current));
        current=std::move(next);
        activeView=key;
    }
    void releaseView(uint64_t key){
        if(queued||presentation)throw std::logic_error("releaseView requires drained offscreen rendering");
        if(activeView==key){
            if(inactiveViews.empty()){clearHistory();return;}
            selectView(inactiveViews.begin()->first);
        }
        lighting.releaseView(key);
        inactiveViews.erase(key);
    }

    void resetHistory() {
        finishPresentation();
        if(oceanWakeField)oceanWakeField->invalidate();
        waterSurface={};
        clearHistory();
    }
    void clearHistory() {
        lastReceiverKey.reset();receiverHistory.reset();receiverSpare.reset();
        reconstructionPhase=0;lastJitter={};
        shadowHistory={};
        submittedShadow.reset();
        mediumContinuous=false;
        haveWaterHistory=false;
        filteredGpuMs=0.;
        adaptive.reset();
        passQuality.reset();
        promotionStalls=0;
        previousDraws.clear();
        previousSolidClips.clear();
        previousObjects.clear();
        if(temporal)temporal->reset();
        if(cloudTemporal)cloudTemporal->reset();
        previousCloudFrame={};
        previousEnvironment.reset();
        solidProbesInitialized=false;
        lighting.reset();
    }

    void release() noexcept {
        // The history base would otherwise outlive the contextOwner member.
        // All submissions have retired before either history can be released.
        inactiveViews.clear();
        static_cast<NativeViewHistory&>(*this)=NativeViewHistory{};
        surfacePipeline.reset();
        for(auto& f:frames)vkDestroyDescriptorPool(device,f.tablePool,nullptr);
        tilePipeline.reset();
        opaqueOwner.reset();maskedOwner.reset();grassOwner.reset();tileOwner.reset();
        earlyOpaquePipeline.reset();
        grassBladePipeline.reset();
        skyPipeline.reset();
        shadowPipeline.reset();
        opaqueShadowPipeline.reset();
        transparentPipeline.reset();
        exhaustPipeline.reset();
        cloudBackdropPipeline.reset();
        cloudPipeline.reset();
        cloudTracePipeline.reset();
        cloudGuidePipeline.reset();
        cloudGuidedPipeline.reset();
        precipitationPipeline.reset();
        overlayPipeline.reset();
        classifySurfaces.reset();
        oceanBoundsDispatch.reset();
        oceanKernel.reset();reflectionKernel.reset();spectrumKernel.reset();oceanPublishPipeline.reset();
        oceanPipeline.reset();
        releaseSolidPipelines();
        vkDestroyPipelineLayout(device,layout,nullptr);
        vkDestroyPipelineLayout(device,tileLayout,nullptr);
        vkDestroyDescriptorSetLayout(device,tileSetLayout,nullptr);
        vkDestroyDescriptorSetLayout(device,materialLayout,nullptr);
        vkDestroyDescriptorSetLayout(device,transmissionLayout,nullptr);
        vkDestroyDescriptorSetLayout(device,frameLayout,nullptr);
        vkDestroyFramebuffer(device,opaqueTarget,nullptr);
        vkDestroyFramebuffer(device,shadowTarget,nullptr);
        vkDestroyFramebuffer(device,transparentTarget,nullptr);
        vkDestroyFramebuffer(device,oceanTarget,nullptr);
        vkDestroyFramebuffer(device,overlayTarget,nullptr);
        vkDestroyRenderPass(device,opaquePass,nullptr);
        vkDestroyRenderPass(device,shadowPass,nullptr);
        vkDestroyRenderPass(device,transparentPass,nullptr);
        vkDestroyRenderPass(device,oceanPass,nullptr);
        vkDestroyRenderPass(device,overlayPass,nullptr);
        vkDestroySampler(device,linearSampler,nullptr);
        vkDestroyDescriptorSetLayout(device,resolveTargetsLayout,nullptr);
        vkDestroySampler(device,nearestSampler,nullptr);
        vkDestroySampler(device,terrainSampler,nullptr);
        vkDestroySampler(device,terrainDetailSampler,nullptr);
        vkDestroySampler(device,terrainNearestSampler,nullptr);
        vkDestroySampler(device,shadowSampler,nullptr);
    }

    std::shared_ptr<VulkanInstance> instance;
    VulkanAdapter adapter;
    detail::NativeVoxelSpatialIndex spatial;
    std::shared_ptr<VoxelDeviceContext> contextOwner;
    std::unique_ptr<GpuProductChannel> productsLink;
    // Only the rendering thread accesses this list. A consumer returning
    // its last lease makes the backing buffer eligible without a callback.
    std::array<std::shared_ptr<Buffer>,2> retiredReadbacks{};
    // Vulkan children must be destroyed before the last device reference.
    std::unique_ptr<VulkanComputeDispatch> spatialCompute;
    std::unique_ptr<detail::VoxelGpuStreaming> earthStreaming;
    std::unique_ptr<VulkanComputeDispatch> terrainBuild,terrainAllocator,terrainRaster,terrainUntextured;
    std::unique_ptr<Buffer> terrainCache,chartCache;
    std::unique_ptr<VulkanComputeDispatch> chartAllocator,chartPublish;
    VkDevice device;
    DeviceMemory memory;
    VkExtent2D extent{},upscaleExtent{};
    bool upscaling() const {return upscaleExtent.width!=0;}
    VkExtent2D displayExtent() const {return upscaling()?upscaleExtent:extent;}
    VkPhysicalDeviceProperties properties{};
    std::string name;
    std::array<FrameSlot,VoxelFrameContext::count> frames;
    uint32_t head=0,queued=0,selectedSlot=0;
    VkCommandBuffer command=VK_NULL_HANDLE;
    uint32_t timestampBits=0,opaqueQuery=0;
    const bool referenceSolidDirectory=std::getenv("VSGRAYSIM_NATIVE_REFERENCE_SOLID_DIRECTORY")!=nullptr;
    const bool profileCpuStages=std::getenv("VSGRAYSIM_NATIVE_CPU_STAGE_TIMINGS")!=nullptr;
    const bool profileGpuPasses=std::getenv("VSGRAYSIM_NATIVE_GPU_PASS_TIMINGS")!=nullptr;
    const bool edgeCoverageEnabled=[] {
        const char* value=std::getenv("VSGRAYSIM_NATIVE_SOLID_EDGE_COVERAGE");
        return !value||std::string_view(value)!="0";
    }();
    const bool referenceSolidEdges=std::getenv("VSGRAYSIM_NATIVE_SOLID_EDGE_REFERENCE")!=nullptr;
    bool poisoned=false,haveOutput=false,haveDepthSnapshot=false;
    VkImageLayout scratchLayout=VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags colorReadStage=0;
    bool haveShadowAtlas=false;
    bool deferredMaterials=false;
    VkDescriptorSetLayout resolveTargetsLayout=VK_NULL_HANDLE;
    VkPipelineLayout deferredLayout=VK_NULL_HANDLE;
    std::array<VkPipeline,4> deferredPipelines{};
    bool solidComputeAvailable=false,solidPipelinesBanked=false,packetTrace=false;
    VkDeviceSize solidBankBytes=0;

    VkFormat ownerFormat=VK_FORMAT_R32_UINT;
    std::span<const uint32_t> visibilityShader(std::span<const uint32_t> draw,
                                               std::span<const uint32_t> primitive) const {
        return ownerFormat==VK_FORMAT_R32G32_UINT?primitive:draw;
    }
    std::unique_ptr<Image> visibilityOwners;
    std::array<std::unique_ptr<Image>,4> outputs;
    std::array<std::unique_ptr<Image>,lightingSurfaceCount> surfaceLighting;
    std::array<VkFormat,4> formats{VK_FORMAT_UNDEFINED,VK_FORMAT_R32_UINT,VK_FORMAT_R32G32B32A32_SFLOAT,depthFormat};
    std::array<uint32_t,4> pixelBytes{0,4,16,4};
    std::unique_ptr<OceanKernel> oceanKernel,solidOceanKernel;
    std::unique_ptr<VulkanGraphicsPipeline> oceanPublishPipeline;
    std::unique_ptr<OceanKernel> spectrumKernel,reflectionKernel,solidReflectionKernel;
    std::unique_ptr<Image> oceanPixels,sceneLobe;
    bool computeOcean=false;
    std::unique_ptr<Image> shadowImage,opaqueSnapshot,depthSnapshot;
    std::unique_ptr<Image> displayOverlay;
    ContentKey residentDensity;
    std::shared_ptr<const PublishedCloudVolume> residentCloud;
    std::unique_ptr<Buffer> localCloudBuffer;
    std::unique_ptr<Image> mediumGrid;
    std::unique_ptr<VulkanComputeDispatch> mediumDispatch;
    bool mediumValid=false; // shared integrated grid layout
    GpuComputedResourcePool::Lease densityHistory,brickHistory;
    std::unique_ptr<VulkanComputeDispatch> localLightDispatch,cloudBackdropDispatch;
    std::unique_ptr<Image> cloudBackdrop;
    std::array<float,4> localLightDirection{},completedLightDirection{};
    std::array<float,4> localDirtyLo{},localDirtyHi{};
    bool localDensityChanged=true,localPartial=false;
    bool localLightDirty=false,localInView=false;
    GpuComputedResourcePool::Lease shadowHistory;
    std::optional<ShadowSnapshot> submittedShadow,pendingShadow;
    std::array<uint32_t,3> localLightShape{};
    std::array<uint32_t,3> localCloudShape{};
    bool localCloudFilter=false,localCloudUpload=false;
    std::unique_ptr<Buffer> skyVertices;
    std::unique_ptr<Buffer> displayPixels;
    std::array<std::unique_ptr<VulkanComputeDispatch>,2> displayCompute;
    std::unique_ptr<Buffer> cloudRayQueue;
    uint32_t idleRayFrames=0;
    std::unique_ptr<VulkanComputeDispatch> classifySurfaces,oceanBoundsDispatch;
    std::unique_ptr<Buffer> solidCells;
    std::shared_ptr<Buffer> privateBricks;
    std::shared_ptr<const detail::TerrainResidency> immutableTerrain;
    std::shared_ptr<Buffer> solidHits;
    detail::NativeSolidInstanceHierarchy solidInstanceHierarchy;
    std::vector<std::shared_ptr<const std::vector<uint32_t>>> solidColorSources;
    TerrainPool terrainTextures;
    std::shared_ptr<Image> terrainPool;
    uint64_t terrainPoolLastUse=0;
    NativeTexturePage solidColorAtlas;
    ContentKey solidColorAtlasKey;
    uint64_t clusterLimit=0;
    VkRenderPass opaquePass=VK_NULL_HANDLE,shadowPass=VK_NULL_HANDLE,transparentPass=VK_NULL_HANDLE,oceanPass=VK_NULL_HANDLE;
    VkFramebuffer opaqueTarget=VK_NULL_HANDLE,shadowTarget=VK_NULL_HANDLE,transparentTarget=VK_NULL_HANDLE,oceanTarget=VK_NULL_HANDLE;
    VkRenderPass overlayPass=VK_NULL_HANDLE;
    VkFramebuffer overlayTarget=VK_NULL_HANDLE;
    VkSampler linearSampler=VK_NULL_HANDLE,nearestSampler=VK_NULL_HANDLE,shadowSampler=VK_NULL_HANDLE;
    VkSampler terrainSampler=VK_NULL_HANDLE,terrainDetailSampler=VK_NULL_HANDLE,terrainNearestSampler=VK_NULL_HANDLE;
    VkDescriptorSetLayout frameLayout=VK_NULL_HANDLE,materialLayout=VK_NULL_HANDLE,transmissionLayout=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkPipelineLayout solidLayout=VK_NULL_HANDLE;
    VkDescriptorSetLayout solidReadLayout=VK_NULL_HANDLE;
    std::unique_ptr<VulkanGraphicsPipeline> surfacePipeline,skyPipeline,shadowPipeline,transparentPipeline,cloudPipeline,oceanPipeline,exhaustPipeline;
    std::unique_ptr<VulkanGraphicsPipeline> earlyOpaquePipeline,grassBladePipeline;
    std::unique_ptr<VulkanGraphicsPipeline> opaqueOwner,maskedOwner,grassOwner,tileOwner;
    std::unique_ptr<VulkanGraphicsPipeline> opaqueShadowPipeline;
    std::unique_ptr<VulkanGraphicsPipeline> cloudTracePipeline,cloudGuidePipeline,cloudGuidedPipeline,precipitationPipeline,overlayPipeline;
    std::array<std::unique_ptr<VulkanGraphicsPipeline>,3> classifiedSurfaces;
    std::unique_ptr<VulkanGraphicsPipeline> visibilityPipeline,solidPipeline,solidGlassPipeline,solidOceanPipeline,solidShadowPipeline;
    std::unique_ptr<VulkanGraphicsPipeline> solidEdgePipeline,solidOpaqueEdgePipeline;
    std::unique_ptr<Buffer> edgeIntersections;
    bool lastEdgeCached=false;
    VkRect2D lastEdgeArea{};
    std::unique_ptr<VulkanComputeDispatch> solidEdgeCompute;
    std::unique_ptr<VulkanComputeDispatch> solidCompute;
    std::unique_ptr<VulkanComputeDispatch> solidProbeCompute,solidSunCompute,paneLightCompute;
    std::optional<ContentKey> lastPrimaryKey;
    GpuPageTable solidSlots;
    std::shared_ptr<const PublishedSolidDirectory> publishedSolidDirectory;
    std::vector<ContentKey> spareSolidPages;
    uint64_t solidDirectorySerial=0,solidDirectoryLastUsed=0,solidLowWaterStart=0;
    std::unordered_map<const NativeSolidPage*,PageIdentity> solidReferences;
    // The moving Earth cover and persistent model directories change at
    // different rates. Keep one bounded set of non-terrain hashes per view.
    std::vector<SolidInstanceDirectory> modelDirectories;
    std::unordered_set<ContentKey,SolidKeyHash> modelChunks;
    std::vector<SolidInstanceDirectory> allFitDirectories;
    size_t allFitSlots=0;
    std::optional<size_t> packedBudget;
    std::map<ContentKey,std::shared_ptr<const SolidCompactResource>> compactSolidCache;

    NativeVoxelLighting lighting;
    std::optional<VoxelTaskScheduler> lightingWorker;
    std::unique_ptr<NativeCloudShadow> cloudShadow;
    std::unique_ptr<VulkanGraphicsPipeline> cloudBackdropPipeline;
    // Scratch mip chain shared on the ordered graphics queue. Uniforms
    // and descriptor sets are indexed by the recording frame slot.
    std::unique_ptr<NativeScreenLighting> screenLighting;
    std::unique_ptr<NativeOceanSky> oceanSky;
    std::unique_ptr<NativeOceanWakeField> oceanWakeField;
    std::unique_ptr<NativeGpuClusters> gpuClusters;
    NativeShadowPages virtualShadows;
    GeometryPool geometryPool;
    std::map<ContentKey,GeometryEntry> geometry;
    std::map<ContentKey,TextureEntry> textures;
    std::map<ContentKey,Promotion> promotions;
    std::unordered_map<const NativeGeometryPage*,std::pair<std::weak_ptr<const NativeGeometryPage>,GeometryReference>> geometryReferences;
    std::unordered_map<const NativeTexturePage*,std::pair<std::weak_ptr<const NativeTexturePage>,ContentKey>> textureReferences;
    uint64_t serial=0,activeView=0;
    std::map<uint64_t,NativeViewHistory> inactiveViews;
    std::unique_ptr<NativeVoxelPresentation> presentation;
};

NativeVoxelRenderer::NativeVoxelRenderer(VkExtent2D extent):NativeVoxelRenderer(extent,1.f) {}
NativeVoxelRenderer::NativeVoxelRenderer(VkExtent2D extent,std::shared_ptr<VulkanInstance> instance,
    std::shared_ptr<VulkanSurface> surface):NativeVoxelRenderer(extent,std::move(instance),std::move(surface),1.f) {}
NativeVoxelRenderer::NativeVoxelRenderer(VkExtent2D extent,float expectedExposure)
    :NativeVoxelRenderer(extent,VoxelDeviceContext::defaultInstance(),{},expectedExposure) {}
NativeVoxelRenderer::NativeVoxelRenderer(VkExtent2D extent,std::shared_ptr<VulkanInstance> instance,
    std::shared_ptr<VulkanSurface> surface,float expectedExposure):impl_(std::make_unique<Impl>(extent,std::move(instance),std::move(surface),expectedExposure)) {}
NativeVoxelRenderer::NativeVoxelRenderer(VkExtent2D extent,float exposure,VkExtent2D output)
    :impl_(std::make_unique<Impl>(extent,VoxelDeviceContext::defaultInstance(),nullptr,exposure,VulkanWorkload::SceneAndSensors,output)) {}
NativeVoxelRenderer::NativeVoxelRenderer(VkExtent2D extent,DisplayWorker worker)
    :impl_(std::make_unique<Impl>(extent,VoxelDeviceContext::defaultInstance(),nullptr,1.f,VulkanWorkload::Display,worker.presentationExtent)) {}
NativeVoxelRenderer::~NativeVoxelRenderer()=default;

NativeVoxelFrame NativeVoxelRenderer::render(const NativeVoxelScene& scene,const NativeVoxelView& view,NativeVoxelReadback readbackMode) {
    return impl_->render(scene,view,readbackMode);
}

std::shared_future<NativeDisplayCompletion> NativeVoxelRenderer::displayCompletion() {
    return impl_->displayCompletion();
}

void NativeVoxelRenderer::enqueue(const NativeVoxelScene& scene,const NativeVoxelView& view,NativeVoxelReadback mode) {
    impl_->enqueue(scene,view,mode);
}
void NativeVoxelRenderer::enqueuePipelined(const NativeVoxelScene& scene,const NativeVoxelView& view,
                                             NativeVoxelReadback mode,const CompletionSink& sink) {
    if(impl_->queued&&!impl_->frames[impl_->head].pending->readback)impl_->finishPresentation();
    if(!impl_->configureGrid(impl_->displayExtent(),false))throw std::logic_error("collect previews before pipelined capture");
    impl_->submitFrame(scene,view,mode,false,{},{},sink);
}
void NativeVoxelRenderer::enqueueDisplay(const NativeVoxelScene& scene,const NativeVoxelView& view,
                                         DisplaySelection& selection,const CompletionSink& sink) {
    if(impl_->queued&&!impl_->frames[impl_->head].pending->readback)impl_->finishPresentation();
    if(!impl_->configureGrid(impl_->displayExtent(),false))throw std::logic_error("collect previews before selection");
    impl_->submitFrame(scene,view,NativeVoxelReadback::DisplayRgba8,false,{},{},sink,&selection);
}
std::shared_ptr<ExternalDisplayBuffer> NativeVoxelRenderer::createExternalDisplay() {
    if(!impl_->solidComputeAvailable||std::endian::native!=std::endian::little||
       uint64_t(impl_->displayExtent().width)*impl_->displayExtent().height*4>impl_->properties.limits.maxStorageBufferRange)
        throw std::runtime_error("external display requires GPU display conversion");
    return ExternalDisplayBuffer::create(impl_->contextOwner,impl_->adapter.physical,impl_->displayExtent());
}
void NativeVoxelRenderer::enqueueExternal(const NativeVoxelScene& scene,const NativeVoxelView& view,
                                          std::shared_ptr<ExternalDisplayBuffer> surface,std::shared_ptr<ExternalDisplayBuffer> mirror) {
    if(!surface)throw std::invalid_argument("missing external display");
    if(impl_->queued&&!impl_->frames[impl_->head].pending->readback)impl_->finishPresentation();
    impl_->submitFrame(scene,view,NativeVoxelReadback::MappedDisplay,false,std::move(surface),std::move(mirror));
}
void NativeVoxelRenderer::notifyOnCompletion(std::function<void()> wake) {
    impl_->notifyOnCompletion(std::move(wake));
}
NativeVoxelFrame NativeVoxelRenderer::collect() {return impl_->collect();}
std::optional<NativeVoxelFrame> NativeVoxelRenderer::tryCollect() {return impl_->collectFor(0);}
std::optional<NativeVoxelFrame> NativeVoxelRenderer::collectFor(uint64_t timeoutNs) {return impl_->collectFor(timeoutNs);}

NativeVoxelPresentResult NativeVoxelRenderer::present(const NativeVoxelScene& scene,const NativeVoxelView& view,
    VkExtent2D windowExtent,uint64_t acquireTimeoutNs,bool sampleGpu,bool latestOnly) {
    return impl_->present(scene,view,windowExtent,acquireTimeoutNs,sampleGpu,latestOnly);
}

void NativeVoxelRenderer::replaceSurface(std::shared_ptr<VulkanSurface> surface) {
    impl_->replaceSurface(std::move(surface));
}

void NativeVoxelRenderer::setOverlayFactory(NativeOverlayFactory factory) {
    if(!impl_->presentation)throw std::logic_error("no presentation surface");
    impl_->presentation->setOverlayFactory(std::move(factory));
}
void NativeVoxelRenderer::setPresentationCallbacks(void* context,NativeVoxelPresentCallback before,
    NativeVoxelPresentCallback after) {
    if(!impl_->presentation)throw std::logic_error("native voxel renderer has no presentation surface");
    impl_->presentation->setPresentationCallbacks(context,before,after);
}

bool NativeVoxelRenderer::trySetInteraction(const NativeVoxelView& view,bool moving) {
    const auto output=impl_->displayExtent();
    const bool compatible=std::endian::native==std::endian::little&&
        uint64_t(output.width)*output.height*4<=impl_->properties.limits.maxStorageBufferRange;
    return impl_->configureGrid(output,compatible&&moving&&impl_->canPreview(view));
}
VkExtent2D NativeVoxelRenderer::renderExtent() const {return impl_->displayExtent();}
void NativeVoxelRenderer::selectView(uint64_t key) {impl_->selectView(key);}
void NativeVoxelRenderer::releaseView(uint64_t key) {impl_->releaseView(key);}
void NativeVoxelRenderer::resetHistory() {impl_->resetHistory();}
uint64_t NativeVoxelRenderer::terrainImageryBudgetBytes() const {
    const auto& context=*impl_->contextOwner;
    // Reserve half of this viewport's page allowance for geometry and other
    // maps. The remaining 3/4 accounts for a complete colour mip pyramid.
    return context.allocator.pageBudget(context.viewCount.load())*3/8;
}

void NativeVoxelRenderer::connectProducts(int socket,bool publisher) {
    if(impl_->queued)throw std::logic_error("drain GPU queue before reconnect");
    impl_->productsLink=socket<0?nullptr:std::make_unique<GpuProductChannel>(socket,publisher);
}
void NativeVoxelRenderer::prewarmProducts() {
    if(!impl_->contextOwner->computed.stats().budget)return;
    PreparedFrame seed;
    NativeVoxelFrame stats;
    impl_->prepareOpticalTables(seed,stats);
    seed.airColumns.submitted();
    seed.scattering.submitted();
}
foundation::DeviceId NativeVoxelRenderer::deviceId() const {return impl_->contextOwner->deviceId();}
const std::string& NativeVoxelRenderer::deviceName() const {return impl_->name;}

}
