#include <rocky_env/SensorDispatch.h>
#include <VulkanComputeKernel.h>
#include <VulkanGraphicsPipeline.h>
#include <VulkanRayScene.h>
#include <vector>
#include <algorithm>
#include <map>
#include <stdexcept>
#include <string>

namespace rockyenv::sensor {
namespace {
void check(VkResult status,const char* step) {
    if(status!=VK_SUCCESS)throw std::runtime_error(std::string(step)+" failed: "+std::to_string(status));
}
}
struct SensorDispatch::State {
    SensorDevicePtr owner;
    std::vector<VkDescriptorSetLayout> layouts;
    std::vector<VkDescriptorSet> sets;
    VkDescriptorPool pool{};
    VkPipelineLayout layout{};
    VkPipeline pipeline{};
    bool graphicsPass=false,fullscreen=false;
    std::unique_ptr<vsgraysim::render::VulkanGraphicsPipeline> graphics;
    std::shared_ptr<vsgraysim::render::VulkanRayScene> scene;
    std::unique_ptr<vsgraysim::render::VulkanRayKernel> ray;
    VkShaderStageFlags pushStages{};
    VkExtent3D limit{};
    uint32_t pushBytes{};
    ~State() {
        if(!owner)return;
        const auto device=owner->vk();
        ray.reset();
        graphics.reset();
        if(pipeline)vkDestroyPipeline(device,pipeline,nullptr);
        if(pool)vkDestroyDescriptorPool(device,pool,nullptr);
        if(layout)vkDestroyPipelineLayout(device,layout,nullptr);
        for(auto set:layouts)if(set)vkDestroyDescriptorSetLayout(device,set,nullptr);
    }
};
SensorDispatch::~SensorDispatch()=default;
SensorDispatch::SensorDispatch(SensorDevicePtr owner,std::span<const uint32_t> spirv,
                                     std::span<const Binding> bindings,uint32_t pushBytes)
    :state_(std::make_unique<State>()) {
    if(spirv.empty()||spirv.front()!=0x07230203u)throw std::invalid_argument("expected compute SPIR-V");
    prepare(std::move(owner),bindings,pushBytes,{});
    state_->pipeline=vsgraysim::render::createComputeKernel(state_->owner->vk(),state_->layout,spirv);
}
SensorDispatch::SensorDispatch(SensorDevicePtr owner,const RayCode& code,
        std::span<const Binding> bindings,uint32_t pushBytes,std::shared_ptr<vsgraysim::render::VulkanRayScene> scene)
    :state_(std::make_unique<State>()) {
    if(!owner||!owner->rayTracing()||!scene||scene->device()!=owner->vk())
        throw std::invalid_argument("expected a sensor TLAS on the session device");
    for(auto shader:code)if(shader.empty()||shader.front()!=0x07230203u)
        throw std::invalid_argument("expected ray tracing SPIR-V");
    prepare(std::move(owner),bindings,pushBytes,std::move(scene));
    state_->ray=std::make_unique<vsgraysim::render::VulkanRayKernel>(
        state_->owner->physical(),state_->owner->vk(),state_->layout,code);
}
SensorDispatch::SensorDispatch(SensorDevicePtr owner,const Graphics& info,std::span<const Binding> inputs)
    :state_(std::make_unique<State>()) {
    if(!info.pass||!info.extent.width||!info.extent.height||!info.samples)
        throw std::invalid_argument("invalid sensor graphics target");
    auto& s=*state_;
    s.graphicsPass=true;
    s.fullscreen=!info.scene;
    prepare(std::move(owner),inputs,0,{});
    struct Modules {
        VkDevice device;
        VkShaderModule handles[2]{};
        ~Modules() {for(auto m:handles)if(m)vkDestroyShaderModule(device,m,nullptr);}
    } modules{s.owner->vk()};
    VkPipelineShaderStageCreateInfo stages[2]{};
    for(unsigned i=0;i<2;++i) {
        const auto code=i?info.fragment:info.vertex;
        if(code.empty()||code.front()!=0x07230203u)throw std::invalid_argument("expected graphics SPIR-V");
        VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        module.codeSize=code.size_bytes();module.pCode=code.data();
        check(vkCreateShaderModule(modules.device,&module,nullptr,&modules.handles[i]),"sensor shader");
        stages[i].sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[i].stage=i?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT;
        stages[i].module=modules.handles[i];stages[i].pName="main";
    }
    // Five independent streams from the existing physical scene publication.
    constexpr VkVertexInputBindingDescription streams[]={
        {0,12,VK_VERTEX_INPUT_RATE_VERTEX},{1,8,VK_VERTEX_INPUT_RATE_VERTEX},{2,4,VK_VERTEX_INPUT_RATE_VERTEX},
        {3,8,VK_VERTEX_INPUT_RATE_VERTEX},{4,4,VK_VERTEX_INPUT_RATE_VERTEX}};
    constexpr VkVertexInputAttributeDescription attributes[]={
        {0,0,VK_FORMAT_R32G32B32_SFLOAT,0},{3,1,VK_FORMAT_R32G32_SFLOAT,0},{4,3,VK_FORMAT_R32G32_SFLOAT,0},
        {5,4,VK_FORMAT_R32_UINT,0},{6,2,VK_FORMAT_R32_UINT,0}};
    VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    if(info.scene) {
        input.vertexBindingDescriptionCount=std::size(streams);input.pVertexBindingDescriptions=streams;
        input.vertexAttributeDescriptionCount=std::size(attributes);input.pVertexAttributeDescriptions=attributes;
    }
    VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    const VkViewport viewport{0,0,float(info.extent.width),float(info.extent.height),0,1};
    const VkRect2D scissor{{0,0},info.extent};
    VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    view.viewportCount=view.scissorCount=1;view.pViewports=&viewport;view.pScissors=&scissor;
    VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    raster.lineWidth=1.f;raster.frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE;
    VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    samples.rasterizationSamples=info.samples;
    VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    depth.depthTestEnable=depth.depthWriteEnable=info.scene;depth.depthCompareOp=VK_COMPARE_OP_GREATER;
    VkPipelineColorBlendAttachmentState color{};
    color.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
    color.blendEnable=info.additive;
    color.srcColorBlendFactor=color.dstColorBlendFactor=color.srcAlphaBlendFactor=color.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
    VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    blend.attachmentCount=1;blend.pAttachments=&color;
    VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pipeline.stageCount=2;pipeline.pStages=stages;pipeline.layout=s.layout;pipeline.renderPass=info.pass;
    pipeline.pVertexInputState=&input;pipeline.pInputAssemblyState=&assembly;pipeline.pViewportState=&view;
    pipeline.pRasterizationState=&raster;pipeline.pMultisampleState=&samples;
    pipeline.pDepthStencilState=&depth;pipeline.pColorBlendState=&blend;
    s.graphics=std::make_unique<vsgraysim::render::VulkanGraphicsPipeline>(modules.device,pipeline);
}
void SensorDispatch::recordGraphics(VkCommandBuffer cmd) const {
    const auto& s=*state_;
    if(!cmd||!s.graphics)throw std::logic_error("expected a sensor graphics pass");
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,s.graphics->handle());
    if(!s.sets.empty())vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,s.layout,0,
                                              uint32_t(s.sets.size()),s.sets.data(),0,nullptr);
    if(s.fullscreen)vkCmdDraw(cmd,3,1,0,0);
}

void SensorDispatch::prepare(SensorDevicePtr owner,std::span<const Binding> bindings,uint32_t pushBytes,
        std::shared_ptr<vsgraysim::render::VulkanRayScene> scene) {
    if(!owner||(bindings.empty()&&!state_->graphicsPass))throw std::invalid_argument("expected sensor device and bindings");
    auto& s=*state_;
    s.owner=std::move(owner);
    s.scene=std::move(scene);
    s.pushStages=s.scene?VK_SHADER_STAGE_RAYGEN_BIT_KHR:VK_SHADER_STAGE_COMPUTE_BIT;
    const auto device=s.owner->vk();
    VkPhysicalDeviceProperties props{};
    vkGetPhysicalDeviceProperties(s.owner->physical(),&props);
    const auto& limits=props.limits;
    const auto* maxGroups=limits.maxComputeWorkGroupCount;
    s.limit={maxGroups[0],maxGroups[1],maxGroups[2]};
    if(pushBytes%4||pushBytes>limits.maxPushConstantsSize)
        throw std::invalid_argument("invalid sensor push range");
    s.pushBytes=pushBytes;
    std::vector<std::vector<VkDescriptorSetLayoutBinding>> groups;
    std::map<VkDescriptorType,uint32_t> counts;
    std::vector<VkWriteDescriptorSet> writes;
    VkWriteDescriptorSetAccelerationStructureKHR acceleration{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    VkAccelerationStructureKHR handle{};
    if(s.scene) {
        handle=s.scene->handle();
        acceleration.accelerationStructureCount=1;
        acceleration.pAccelerationStructures=&handle;
        groups.resize(1);
        groups[0].push_back({0,VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR,1,VK_SHADER_STAGE_RAYGEN_BIT_KHR,nullptr});
        ++counts[VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR];
    }
    writes.reserve(bindings.size()+1);
    for(const auto& b:bindings) {
        if(b.set>=limits.maxBoundDescriptorSets)throw std::invalid_argument("sensor set out of range");
        if(groups.size()<=b.set)groups.resize(b.set+1);
        auto& group=groups[b.set];
        if(std::any_of(group.begin(),group.end(),[&](auto& x){return x.binding==b.slot;}))
            throw std::invalid_argument("duplicate sensor binding");
        VkShaderStageFlags stages=VK_SHADER_STAGE_COMPUTE_BIT;
        if(s.graphicsPass) {
            stages=VK_SHADER_STAGE_FRAGMENT_BIT;
            if(b.set==1)stages|=VK_SHADER_STAGE_VERTEX_BIT;
        } else if(s.scene) {
            stages=VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
            if(b.type==VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)stages|=VK_SHADER_STAGE_MISS_BIT_KHR;
        }
        group.push_back({b.slot,b.type,1,stages,nullptr});
        ++counts[b.type];
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstBinding=b.slot;w.descriptorType=b.type;w.descriptorCount=1;
        switch(b.type) {
        case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
        case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
            if(!b.buffer.buffer||!b.buffer.range)throw std::invalid_argument("empty sensor buffer");
            w.pBufferInfo=&b.buffer;
            break;
        case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
        case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
            if(!b.image.imageView||(b.type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER&&!b.image.sampler)||
               (b.image.imageLayout!=VK_IMAGE_LAYOUT_GENERAL&&
                !(b.type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER&&b.image.imageLayout==VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)))
                throw std::invalid_argument("invalid sensor image");
            w.pImageInfo=&b.image;
            break;
        default:throw std::invalid_argument("unsupported sensor binding");
        }
        writes.push_back(w);
    }
    // The cloud field uses set 2. Keep an empty layout at set 1.
    s.layouts.resize(groups.size());
    for(size_t i=0;i<groups.size();++i) {
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        ci.bindingCount=uint32_t(groups[i].size());ci.pBindings=groups[i].data();
        check(vkCreateDescriptorSetLayout(device,&ci,nullptr,&s.layouts[i]),"sensor set layout");
    }
    if(groups.empty()) {
        VkPipelineLayoutCreateInfo empty{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        check(vkCreatePipelineLayout(device,&empty,nullptr,&s.layout),"empty graphics layout");
        return;
    }
    std::vector<VkDescriptorPoolSize> sizes;
    for(auto [type,count]:counts)sizes.push_back({type,count});
    VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pool.maxSets=uint32_t(groups.size());pool.poolSizeCount=uint32_t(sizes.size());pool.pPoolSizes=sizes.data();
    check(vkCreateDescriptorPool(device,&pool,nullptr,&s.pool),"sensor pool");
    s.sets.resize(groups.size());
    VkDescriptorSetAllocateInfo alloc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    alloc.descriptorPool=s.pool;alloc.descriptorSetCount=pool.maxSets;alloc.pSetLayouts=s.layouts.data();
    check(vkAllocateDescriptorSets(device,&alloc,s.sets.data()),"sensor sets");
    for(size_t i=0;i<bindings.size();++i)writes[i].dstSet=s.sets[bindings[i].set];
    if(s.scene) {
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.pNext=&acceleration;w.dstSet=s.sets.front();w.descriptorCount=1;
        w.descriptorType=VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
        writes.push_back(w);
    }
    vkUpdateDescriptorSets(device,uint32_t(writes.size()),writes.data(),0,nullptr);
    VkPushConstantRange range{s.pushStages,0,pushBytes};
    VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layout.setLayoutCount=pool.maxSets;layout.pSetLayouts=s.layouts.data();
    if(pushBytes){layout.pushConstantRangeCount=1;layout.pPushConstantRanges=&range;}
    check(vkCreatePipelineLayout(device,&layout,nullptr,&s.layout),"sensor pipeline layout");

}
void SensorDispatch::record(VkCommandBuffer cmd,VkExtent3D groups,std::span<const std::byte> push) const {
    const auto& s=*state_;
    const bool invalid=s.ray?groups.depth!=1:
        (groups.width>s.limit.width||groups.height>s.limit.height||groups.depth>s.limit.depth);
    if(s.graphicsPass||!cmd||!groups.width||!groups.height||!groups.depth||invalid||push.size()!=s.pushBytes)
        throw std::invalid_argument("invalid sensor dispatch or push data");
    const auto point=s.ray?VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR:VK_PIPELINE_BIND_POINT_COMPUTE;
    if(!s.ray)vkCmdBindPipeline(cmd,point,s.pipeline);
    vkCmdBindDescriptorSets(cmd,point,s.layout,0,uint32_t(s.sets.size()),s.sets.data(),0,nullptr);
    if(s.pushBytes)vkCmdPushConstants(cmd,s.layout,s.pushStages,0,s.pushBytes,push.data());
    if(s.ray)s.ray->trace(cmd,groups.width,groups.height);
    else vkCmdDispatch(cmd,groups.width,groups.height,groups.depth);
}
}
