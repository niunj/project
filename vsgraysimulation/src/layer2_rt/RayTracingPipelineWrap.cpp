#include <rocky_env/SensorSubmission.h>
#include <VulkanRayScene.h>
#include "vsgraysim/layer2_rt/RayTracingPipelineWrap.h"

#include <spdlog/spdlog.h>
#include <algorithm>
#include <cstring>
#include <fstream>
#include <type_traits>
#include <vector>

#include <vulkan/vulkan.h>


namespace vsgraysim {

// ============================================================================
// Helper: load SPIR-V binary from file
// ============================================================================
static std::vector<uint32_t> loadSpirV(const std::string& path) {
    std::ifstream f(path,std::ios::binary|std::ios::ate);
    const auto bytes=f.tellg();
    if(bytes<=0||std::streamoff(bytes)%4!=0)throw std::runtime_error("invalid shader: "+path);
    std::vector<uint32_t> data(size_t(bytes)/4);
    f.seekg(0);
    if(!f.read(reinterpret_cast<char*>(data.data()),bytes))throw std::runtime_error("short shader: "+path);
    return data;
}

// ============================================================================
// Internal buffer allocator
// ============================================================================
struct SSBO {
    VkBuffer       buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize   size   = 0;
};

static bool allocateSSBO(VkDevice device, VkPhysicalDevice physDev,
                          SSBO& s, VkDeviceSize size, VkBufferUsageFlags usage,
                          bool exportable = false) {
    if (!device || size <= 0) return false;
    if (s.buffer) { vkDestroyBuffer(device, s.buffer, nullptr); s.buffer = VK_NULL_HANDLE; }
    if (s.memory) { vkFreeMemory(device, s.memory, nullptr); s.memory = VK_NULL_HANDLE; }
    s.size = 0;

    VkBufferCreateInfo bci{};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    VkExternalMemoryBufferCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO};
    external.handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    if(exportable)bci.pNext=&external;
    bci.size  = size;
    bci.usage = usage;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(device, &bci, nullptr, &s.buffer) != VK_SUCCESS) {
        spdlog::error("Layer2: vkCreateBuffer failed");
        return false;
    }
    VkMemoryRequirements mr{};
    vkGetBufferMemoryRequirements(device, s.buffer, &mr);
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(physDev, &mp);
    uint32_t type_index = 0;
    bool found = false;
    constexpr VkMemoryPropertyFlags host=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < mp.memoryTypeCount; ++i) {
        if ((mr.memoryTypeBits & (1u << i)) &&
            (mp.memoryTypes[i].propertyFlags & host)==host) {
            type_index = i;
            found = true;
            break;
        }
    }
    if (!found) {
        spdlog::error("Layer2: no host-visible memory type found");
        vkDestroyBuffer(device, s.buffer, nullptr);
        s.buffer = VK_NULL_HANDLE;
        return false;
    }

    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = type_index;

    VkExportMemoryAllocateInfo export_info{};
    export_info.sType = VK_STRUCTURE_TYPE_EXPORT_MEMORY_ALLOCATE_INFO;
    export_info.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;
    if (exportable) {
        mai.pNext = &export_info;
    }

    if (vkAllocateMemory(device, &mai, nullptr, &s.memory) != VK_SUCCESS) {
        spdlog::error("Layer2: vkAllocateMemory failed");
        vkDestroyBuffer(device, s.buffer, nullptr);
        s.buffer = VK_NULL_HANDLE;
        return false;
    }
    if(vkBindBufferMemory(device,s.buffer,s.memory,0)!=VK_SUCCESS) {
        vkDestroyBuffer(device,s.buffer,nullptr);
        vkFreeMemory(device,s.memory,nullptr);
        s={};
        return false;
    }
    s.size = size;
    return true;
}

static bool writeSSBO(VkDevice device, SSBO& s, const void* data, VkDeviceSize size) {
    if (!s.buffer || size > s.size) return false;
    void* mapped = nullptr;
    if (vkMapMemory(device, s.memory, 0, size, 0, &mapped) != VK_SUCCESS) return false;
    std::memcpy(mapped, data, static_cast<std::size_t>(size));
    vkUnmapMemory(device, s.memory);
    return true;
}

static void destroySSBO(VkDevice device, SSBO& s) {
    if (s.buffer) { vkDestroyBuffer(device, s.buffer, nullptr); s.buffer = VK_NULL_HANDLE; }
    if (s.memory) { vkFreeMemory(device, s.memory, nullptr); s.memory = VK_NULL_HANDLE; }
    s.size = 0;
}

// ============================================================================
// RayTracingPipelineWrap::Impl
// ============================================================================
struct RayTracingPipelineWrap::Impl {
    // Device handles
    VkDevice         device         = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    VkCommandPool    command_pool   = VK_NULL_HANDLE;
    VkCommandBuffer  cmd_buffer     = VK_NULL_HANDLE;
    std::unique_ptr<rockyenv::sensor::SensorSubmission> submission;
    uint32_t         width          = 0;
    uint32_t         height         = 0;
    std::string      shader_dir     = "shaders";
    rockyenv::sensor::SensorDevicePtr sensorDevice;
    std::shared_ptr<const render::VulkanRayScene> scene;

    PFN_vkGetMemoryFdKHR getMemoryFd{};
    std::shared_ptr<const void> bindingLease;
    VkDescriptorBufferInfo camera{},sensorIds{};
    VkImageView output{};

    // SSBOs
    SSBO geo_buf;
    SSBO atm_buf;
    SSBO band_map_buf;
    SSBO scatter_buf;
    SSBO aperture_buf;
    SSBO route_buf;
    std::size_t      scatter_capacity = 0;

    // Ray-tracing pipeline
    std::unique_ptr<render::VulkanRayKernel> kernel;
    VkPipelineLayout pipeline_layout  = VK_NULL_HANDLE;
    VkDescriptorSetLayout ds_layout   = VK_NULL_HANDLE;
    VkDescriptorSet  descriptor_set   = VK_NULL_HANDLE;
    VkDescriptorPool desc_pool        = VK_NULL_HANDLE;

    // Initialise Vulkan handles, create pipeline and SBT
    // ------------------------------------------------------------------
    bool init(const RTPipelineDescriptor& desc) {
        if(bool(desc.sensorDevice)!=bool(desc.scene))return false;
        if(desc.scene) {
            if(desc.scene->device()!=desc.sensorDevice->vk()||!desc.sensorDevice->rayTracing())return false;
            device=desc.sensorDevice->vk();
            physical_device=desc.sensorDevice->physical();
            if(!desc.bindingLease||!desc.camera.buffer||!desc.sensorIds.buffer||!desc.output||
               !desc.camera.range||!desc.sensorIds.range||!desc.width||!desc.height)return false;
            scene=desc.scene;
            bindingLease=desc.bindingLease;
            camera=desc.camera;
            sensorIds=desc.sensorIds;
            output=desc.output;
        }
        width           = desc.width;
        height          = desc.height;
        shader_dir      = desc.shader_dir;
        sensorDevice    = desc.sensorDevice;

        if (!device || !physical_device) {
            spdlog::warn("Layer2: no VkDevice; running CPU-stub mode");
            scatter_capacity = static_cast<std::size_t>(std::max<uint32_t>(width, 1)) *
                               std::max<uint32_t>(height, 1) * 8;
            return true;
        }

        scatter_capacity = static_cast<std::size_t>(width) * height * 8;

        getMemoryFd=reinterpret_cast<PFN_vkGetMemoryFdKHR>(vkGetDeviceProcAddr(device,"vkGetMemoryFdKHR"));
        if(!allocateSSBO(device,physical_device,scatter_buf,scatter_capacity*sizeof(ScatterPoint),
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         getMemoryFd!=nullptr))return false;

        submission=std::make_unique<rockyenv::sensor::SensorSubmission>(sensorDevice);
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.queueFamilyIndex=sensorDevice->queueFamily();
        pool.flags=VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        if(vkCreateCommandPool(device,&pool,nullptr,&command_pool)!=VK_SUCCESS)return false;
        VkCommandBufferAllocateInfo cbai{};
        cbai.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cbai.commandPool        = command_pool;
        cbai.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cbai.commandBufferCount = 1;
        if (vkAllocateCommandBuffers(device, &cbai, &cmd_buffer) != VK_SUCCESS) {
            spdlog::error("Layer2: failed to allocate command buffer");
            return false;
        }

        // Create descriptor set layout
        if(!createDescriptorSetLayout()||!createDescriptorSet())return false;

        if(!pipeline_layout||!descriptor_set)return false;
        try {
            const auto gen=loadSpirV(shader_dir+"/raygen.rgen.spv");
            const auto miss=loadSpirV(shader_dir+"/miss.rmiss.spv");
            const auto hit=loadSpirV(shader_dir+"/closesthit.rchit.spv");
            const std::array<std::span<const uint32_t>,3> code{gen,miss,hit};
            kernel=std::make_unique<render::VulkanRayKernel>(physical_device,device,pipeline_layout,code);
        } catch(const std::exception& e) {
            spdlog::error("Layer2: {}",e.what());
            return false;
        }

        spdlog::info("Layer2: RT pipeline initialised ({}x{}, {} SSBO, pipeline={})",
                     width, height,
                     scatter_capacity * sizeof(ScatterPoint) / (1024*1024), "VK");
        return true;
    }

    // ------------------------------------------------------------------
    bool createDescriptorSetLayout() {
        // Bindings:
        // 0: CameraParams (SSBO)
        // 1: AtmParamsBuf (SSBO)
        // 2: GeoPhysBuf (SSBO)
        // 3: BandParamMapBuf (SSBO)
        // 4: SensorList (SSBO)
        // 5: ScatterPoints (SSBO)
        // 6: ApertureBuf (SSBO)
        // 7: RouteBuf (SSBO)
        // 8: output_image (storage image)
        // 9: TLAS (acceleration structure)
        std::vector<VkDescriptorSetLayoutBinding> bindings(10);

        auto setupBind = [&](uint32_t i, VkDescriptorType t, VkShaderStageFlags s) {
            bindings[i].binding         = i;
            bindings[i].descriptorCount = 1;
            bindings[i].descriptorType  = t;
            bindings[i].stageFlags      = s;
        };

        VkShaderStageFlags rtStages = VK_SHADER_STAGE_RAYGEN_BIT_KHR |
                                      VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR |
                                      VK_SHADER_STAGE_MISS_BIT_KHR;

        setupBind(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, rtStages);
        setupBind(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, rtStages);
        setupBind(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, rtStages);
        setupBind(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, rtStages);
        setupBind(4, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_RAYGEN_BIT_KHR);
        setupBind(5, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_RAYGEN_BIT_KHR);
        setupBind(6, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR);
        setupBind(7, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR);
        setupBind(8, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,  VK_SHADER_STAGE_RAYGEN_BIT_KHR);
        setupBind(9, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, VK_SHADER_STAGE_RAYGEN_BIT_KHR);

        VkDescriptorSetLayoutCreateInfo dslci{};
        dslci.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        dslci.bindingCount = static_cast<uint32_t>(bindings.size());
        dslci.pBindings    = bindings.data();
        if(vkCreateDescriptorSetLayout(device, &dslci, nullptr, &ds_layout)!=VK_SUCCESS)return false;

        // Pipeline layout with push constants
        VkPushConstantRange pcr{};
        pcr.stageFlags = VK_SHADER_STAGE_RAYGEN_BIT_KHR;
        pcr.offset     = 0;
        pcr.size       = sizeof(TracePush); // scalar layout shared with raygen.rgen

        VkPipelineLayoutCreateInfo plci{};
        plci.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        plci.setLayoutCount         = 1;
        plci.pSetLayouts            = &ds_layout;
        plci.pushConstantRangeCount = 1;
        plci.pPushConstantRanges    = &pcr;
        return vkCreatePipelineLayout(device, &plci, nullptr, &pipeline_layout)==VK_SUCCESS;
    }

    // ------------------------------------------------------------------
    bool createDescriptorSet() {
        VkDescriptorPoolSize pool_sizes[]={
            {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,8},
            {VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1},
            {VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,1}
        };

        VkDescriptorPoolCreateInfo dpci{};
        dpci.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        dpci.maxSets       = 1;
        dpci.poolSizeCount = 3;
        dpci.pPoolSizes    = pool_sizes;
        if(vkCreateDescriptorPool(device, &dpci, nullptr, &desc_pool)!=VK_SUCCESS)return false;

        VkDescriptorSetAllocateInfo dsai{};
        dsai.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        dsai.descriptorPool     = desc_pool;
        dsai.descriptorSetCount = 1;
        dsai.pSetLayouts        = &ds_layout;
        return vkAllocateDescriptorSets(device, &dsai, &descriptor_set)==VK_SUCCESS;
    }

    // ------------------------------------------------------------------
    // Update descriptor set to point to the actual SSBOs.
    // Called before each trace dispatch.
    void updateDescriptorSet() {
        if (!descriptor_set) return;

        std::vector<VkWriteDescriptorSet> writes;
        std::vector<VkDescriptorBufferInfo> buf_infos(8);
        std::vector<VkDescriptorImageInfo> img_infos(1);

        // Helper: add a buffer descriptor write
        auto addBuf = [&](uint32_t binding, SSBO& ssbo, VkDescriptorType type) {
            uint32_t idx = static_cast<uint32_t>(writes.size());
            buf_infos[idx].buffer = ssbo.buffer;
            buf_infos[idx].offset = 0;
            buf_infos[idx].range  = ssbo.size;

            writes.emplace_back();
            writes.back().sType            = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes.back().dstSet           = descriptor_set;
            writes.back().dstBinding       = binding;
            writes.back().descriptorCount  = 1;
            writes.back().descriptorType   = type;
            writes.back().pBufferInfo      = &buf_infos[idx];
        };

        SSBO cameraBuffer{camera.buffer,{},camera.range};
        SSBO sensorBuffer{sensorIds.buffer,{},sensorIds.range};
        addBuf(0,cameraBuffer,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        buf_infos[0].offset=camera.offset;
        addBuf(1, atm_buf, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addBuf(2, geo_buf, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addBuf(3, band_map_buf, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addBuf(4, sensorBuffer, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        buf_infos[4].offset=sensorIds.offset;
        addBuf(5, scatter_buf, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addBuf(6, aperture_buf, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);
        addBuf(7, route_buf, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER);

        // Binding 8: output_image (storage image)
        img_infos[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL;
        img_infos[0].imageView   = output;
        writes.emplace_back();
        writes.back().sType            = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes.back().dstSet           = descriptor_set;
        writes.back().dstBinding       = 8;
        writes.back().descriptorCount  = 1;
        writes.back().descriptorType   = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
        writes.back().pImageInfo      = &img_infos[0];

        // Binding 9: TLAS (acceleration structure)
        VkWriteDescriptorSetAccelerationStructureKHR as_write{};
        as_write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR;
        as_write.accelerationStructureCount = 1;
        const auto tlas=scene->handle();
        as_write.pAccelerationStructures    = &tlas;
        writes.emplace_back();
        writes.back().sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes.back().pNext           = &as_write;
        writes.back().dstSet          = descriptor_set;
        writes.back().dstBinding      = 9;
        writes.back().descriptorCount = 1;
        writes.back().descriptorType  = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;

        vkUpdateDescriptorSets(device,
                               static_cast<uint32_t>(writes.size()),
                               writes.data(), 0, nullptr);
    }

    // ------------------------------------------------------------------
    void destroy() {
        submission.reset();
        destroySSBO(device, geo_buf);
        destroySSBO(device, atm_buf);
        destroySSBO(device, band_map_buf);
        destroySSBO(device, scatter_buf);
        destroySSBO(device, aperture_buf);
        destroySSBO(device, route_buf);
        kernel.reset();
        if (pipeline_layout) { vkDestroyPipelineLayout(device, pipeline_layout, nullptr); pipeline_layout = VK_NULL_HANDLE; }
        if (ds_layout) { vkDestroyDescriptorSetLayout(device, ds_layout, nullptr); ds_layout = VK_NULL_HANDLE; }
        if (desc_pool) { vkDestroyDescriptorPool(device, desc_pool, nullptr); desc_pool = VK_NULL_HANDLE; }
        if(command_pool)vkDestroyCommandPool(device,command_pool,nullptr);
    }

    ~Impl() {
        destroy();
    }
};

// ============================================================================
// Public API
// ============================================================================

RayTracingPipelineWrap::RayTracingPipelineWrap()
    : impl_(std::make_unique<Impl>()) {}

RayTracingPipelineWrap::~RayTracingPipelineWrap() = default;

bool RayTracingPipelineWrap::initialise(const RTPipelineDescriptor& desc) {
    auto next=std::make_unique<Impl>();
    if(!next->init(desc))return false;
    impl_=std::move(next);
    return true;
}

void RayTracingPipelineWrap::uploadGeoPhys(const std::vector<GeoUnitPhysParams>& params, bool) {
    if (!impl_->device || params.empty()) return;
    if(!impl_->submission)return;
    impl_->submission->wait();
    VkDeviceSize sz = params.size() * sizeof(GeoUnitPhysParams);
    if (impl_->geo_buf.size < sz)
        allocateSSBO(impl_->device, impl_->physical_device, impl_->geo_buf, sz,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    writeSSBO(impl_->device, impl_->geo_buf, params.data(), sz);
}

void RayTracingPipelineWrap::uploadAtmosphere(const std::vector<AtmLayerParams>& layers) {
    if (!impl_->device || layers.empty()) return;
    if(!impl_->submission)return;
    impl_->submission->wait();
    VkDeviceSize sz = layers.size() * sizeof(AtmLayerParams);
    if (impl_->atm_buf.size < sz)
        allocateSSBO(impl_->device, impl_->physical_device, impl_->atm_buf, sz,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    writeSSBO(impl_->device, impl_->atm_buf, layers.data(), sz);
}

void RayTracingPipelineWrap::uploadBandMap(const std::vector<BandParamMap>& map) {
    if (!impl_->device || map.empty()) return;
    if(!impl_->submission)return;
    impl_->submission->wait();
    VkDeviceSize sz = map.size() * sizeof(BandParamMap);
    if (impl_->band_map_buf.size < sz)
        allocateSSBO(impl_->device, impl_->physical_device, impl_->band_map_buf, sz,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    writeSSBO(impl_->device, impl_->band_map_buf, map.data(), sz);
}

void RayTracingPipelineWrap::uploadApertures(const std::vector<ApertureDescGPU>& aps) {
    if (!impl_->device || aps.empty()) return;
    if(!impl_->submission)return;
    impl_->submission->wait();
    VkDeviceSize sz = aps.size() * sizeof(ApertureDescGPU);
    if (impl_->aperture_buf.size < sz)
        allocateSSBO(impl_->device, impl_->physical_device, impl_->aperture_buf, sz,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    writeSSBO(impl_->device, impl_->aperture_buf, aps.data(), sz);
}

void RayTracingPipelineWrap::uploadRoutes(const std::vector<RouteDescGPU>& routes) {
    if (!impl_->device || routes.empty()) return;
    if(!impl_->submission)return;
    impl_->submission->wait();
    VkDeviceSize sz = routes.size() * sizeof(RouteDescGPU);
    if (impl_->route_buf.size < sz)
        allocateSSBO(impl_->device, impl_->physical_device, impl_->route_buf, sz,
                     VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    writeSSBO(impl_->device, impl_->route_buf, routes.data(), sz);
}

void RayTracingPipelineWrap::trace(const TracePush& push) {
    traceBatch({push});
}

void RayTracingPipelineWrap::traceBatch(const std::vector<TracePush>& pushes) {
    if (!impl_->device || !impl_->kernel) {
        spdlog::debug("Layer2: traceBatch() no-op (CPU stub mode)");
        return;
    }
    if (pushes.empty()) return;
    for(const auto& push:pushes)
        if(push.sensor_idx>=8||push.sensor_idx>=impl_->sensorIds.range/sizeof(uint32_t))
            throw std::out_of_range("sensor index exceeds trace bindings");

    // The prior submission must retire before descriptor updates or pool reuse.
    impl_->submission->wait();
    if(!impl_->geo_buf.buffer||!impl_->atm_buf.buffer||!impl_->band_map_buf.buffer||
       !impl_->aperture_buf.buffer||!impl_->route_buf.buffer)
        throw std::logic_error("incomplete ray tracing storage bindings");
    impl_->updateDescriptorSet();

    VkCommandBufferBeginInfo cbbi{};
    cbbi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    cbbi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if(vkBeginCommandBuffer(impl_->cmd_buffer,&cbbi)!=VK_SUCCESS)throw std::runtime_error("begin trace commands");

    // Bind descriptor set
    vkCmdBindDescriptorSets(impl_->cmd_buffer,
                            VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,
                            impl_->pipeline_layout, 0, 1,
                            &impl_->descriptor_set, 0, nullptr);

    // Batch all sensors into a single command buffer/submit.
    for (const auto& push : pushes) {
        // Push constants (frequency, wavelength, beam params)
        vkCmdPushConstants(impl_->cmd_buffer, impl_->pipeline_layout,
                           VK_SHADER_STAGE_RAYGEN_BIT_KHR,
                           0, sizeof(TracePush), &push);

        impl_->kernel->trace(impl_->cmd_buffer,impl_->width,impl_->height);
    }

    if(vkEndCommandBuffer(impl_->cmd_buffer)!=VK_SUCCESS)throw std::runtime_error("end trace commands");

    VkSubmitInfo si{};
    si.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers    = &impl_->cmd_buffer;
    impl_->submission->enqueue(si);

    // CPU no longer stalls here; caller can overlap CPU work before calling
    // waitForScatterPoints() / readbackScatterPoints().
}

bool RayTracingPipelineWrap::waitForScatterPoints(uint64_t timeout_ns) {
    if(!impl_->submission)return false;
    try {impl_->submission->wait(timeout_ns);return true;}
    catch(const std::exception& e){spdlog::error("Layer2: {}",e.what());return false;}
}

std::vector<ScatterPoint> RayTracingPipelineWrap::readbackScatterPoints() {
    if (!impl_->device || !impl_->scatter_buf.buffer) return {};

    // Ensure the GPU has finished writing before we read back.
    if(!waitForScatterPoints())return {};

    std::vector<ScatterPoint> out(impl_->scatter_capacity);
    void* mapped = nullptr;
    if (vkMapMemory(impl_->device, impl_->scatter_buf.memory, 0,
                    impl_->scatter_buf.size, 0, &mapped) != VK_SUCCESS) {
        return {};
    }
    std::memcpy(out.data(), mapped,
                std::min(out.size() * sizeof(ScatterPoint),
                         static_cast<std::size_t>(impl_->scatter_buf.size)));
    vkUnmapMemory(impl_->device, impl_->scatter_buf.memory);
    return out;
}

void RayTracingPipelineWrap::writeScatterPoints(const std::vector<ScatterPoint>& sps) {
    if (!impl_->device || !impl_->scatter_buf.buffer) return;
    if (sps.empty()) return;

    if(!waitForScatterPoints())return;

    void* mapped = nullptr;
    if (vkMapMemory(impl_->device, impl_->scatter_buf.memory, 0,
                    impl_->scatter_buf.size, 0, &mapped) != VK_SUCCESS) {
        return;
    }
    std::memcpy(mapped, sps.data(),
                std::min(sps.size() * sizeof(ScatterPoint),
                         static_cast<std::size_t>(impl_->scatter_buf.size)));
    vkUnmapMemory(impl_->device, impl_->scatter_buf.memory);
}

int64_t RayTracingPipelineWrap::exportScatterSharedHandle() {
    if (!impl_->device || !impl_->scatter_buf.memory) return -1;

    if (!impl_->getMemoryFd) {
        spdlog::warn("Layer2: vkGetMemoryFdKHR unavailable - cannot export scatter buffer");
        return -1;
    }

    // Each call returns a fresh fd; ownership transfers to the importer
    // (CUDA).  Never cache: a consumed fd cannot be re-imported, and a
    // cached value would make a failed import unrecoverable.
    VkMemoryGetFdInfoKHR get_fd_info{};
    get_fd_info.sType      = VK_STRUCTURE_TYPE_MEMORY_GET_FD_INFO_KHR;
    get_fd_info.memory       = impl_->scatter_buf.memory;
    get_fd_info.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_OPAQUE_FD_BIT;

    int fd = -1;
    VkResult res = impl_->getMemoryFd(impl_->device, &get_fd_info, &fd);
    if (res != VK_SUCCESS || fd < 0) {
        spdlog::warn("Layer2: vkGetMemoryFdKHR failed (res={})", static_cast<int>(res));
        return -1;
    }
    return static_cast<int64_t>(fd);
}

std::size_t RayTracingPipelineWrap::scatterCapacity() const {
    return impl_->scatter_capacity;
}

bool RayTracingPipelineWrap::isRTAvailable() const {
    return impl_->device && bool(impl_->kernel);
}

} // namespace vsgraysim
