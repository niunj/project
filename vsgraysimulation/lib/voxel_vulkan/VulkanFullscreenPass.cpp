#include "VulkanFullscreenPass.h"
#include <array>
#include <stdexcept>
#include <string>
#include <vector>

namespace vsgraysim::render {
namespace {
void check(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)throw std::runtime_error(std::string(operation)+" (VkResult "+std::to_string(result)+")");
}
}

VulkanFullscreenPass::VulkanFullscreenPass(VkDevice device,VkRenderPass target,VkSampleCountFlagBits samples,
    uint32_t attachments,std::span<const uint32_t> vertex,std::span<const uint32_t> fragment,
    std::span<const VkDescriptorImageInfo> images,VkDescriptorBufferInfo uniform)
    :device_(device) {
    if(!device||!target||!attachments||vertex.empty()||fragment.empty()||images.empty()||!uniform.buffer)
        throw std::invalid_argument("fullscreen graphics pass requires shaders, target and input bindings");
    std::array<VkShaderModule,2> modules{};
    try {
        std::vector<VkDescriptorSetLayoutBinding> bindings;
        for(uint32_t i=0;i<images.size();++i)
            bindings.push_back({i,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
        bindings.push_back({uint32_t(images.size()),VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
        VkDescriptorSetLayoutCreateInfo setLayout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setLayout.bindingCount=uint32_t(bindings.size());
        setLayout.pBindings=bindings.data();
        check(vkCreateDescriptorSetLayout(device_,&setLayout,nullptr,&bindings_),"create graphics descriptors layout");
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount=1;
        layout.pSetLayouts=&bindings_;
        check(vkCreatePipelineLayout(device_,&layout,nullptr,&layout_),"create fullscreen graphics layout");

        const VkDescriptorPoolSize counts[]{
            {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,uint32_t(images.size())},
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1}};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets=1;
        pool.poolSizeCount=uint32_t(std::size(counts));
        pool.pPoolSizes=counts;
        check(vkCreateDescriptorPool(device_,&pool,nullptr,&pool_),"create fullscreen descriptors pool");
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool=pool_;
        allocate.descriptorSetCount=1;
        allocate.pSetLayouts=&bindings_;
        check(vkAllocateDescriptorSets(device_,&allocate,&resources_),"allocate fullscreen descriptors");
        std::vector<VkWriteDescriptorSet> writes;
        for(const auto& binding:bindings) {
            VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            write.dstSet=resources_;
            write.dstBinding=binding.binding;
            write.descriptorCount=1;
            write.descriptorType=binding.descriptorType;
            if(binding.binding<images.size())write.pImageInfo=&images[binding.binding];
            else write.pBufferInfo=&uniform;
            writes.push_back(write);
        }
        vkUpdateDescriptorSets(device_,uint32_t(writes.size()),writes.data(),0,nullptr);

        const std::array shaderWords{vertex,fragment};
        std::array<VkPipelineShaderStageCreateInfo,2> stages{};
        for(size_t i=0;i<stages.size();++i) {
            VkShaderModuleCreateInfo code{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            code.codeSize=shaderWords[i].size_bytes();
            code.pCode=shaderWords[i].data();
            check(vkCreateShaderModule(device_,&code,nullptr,&modules[i]),"create fullscreen shader");
            stages[i]={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            stages[i].stage=i?VK_SHADER_STAGE_FRAGMENT_BIT:VK_SHADER_STAGE_VERTEX_BIT;
            stages[i].module=modules[i];
            stages[i].pName="main";
        }
        const VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount=viewport.scissorCount=1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode=VK_POLYGON_MODE_FILL;
        raster.cullMode=VK_CULL_MODE_NONE;
        raster.lineWidth=1.f;
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples=samples;
        const VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendAttachmentState replace{};
        replace.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT;
        const std::vector<VkPipelineColorBlendAttachmentState> colors(attachments,replace);
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount=attachments;
        blend.pAttachments=colors.data();
        constexpr VkDynamicState dynamicStates[]{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount=uint32_t(std::size(dynamicStates));
        dynamic.pDynamicStates=dynamicStates;
        VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipeline.stageCount=uint32_t(stages.size());
        pipeline.pStages=stages.data();
        pipeline.pVertexInputState=&vertexInput;
        pipeline.pInputAssemblyState=&assembly;
        pipeline.pViewportState=&viewport;
        pipeline.pRasterizationState=&raster;
        pipeline.pMultisampleState=&multisample;
        pipeline.pDepthStencilState=&depth;
        pipeline.pColorBlendState=&blend;
        pipeline.pDynamicState=&dynamic;
        pipeline.layout=layout_;
        pipeline.renderPass=target;
        pipeline_=std::make_unique<VulkanGraphicsPipeline>(device_,pipeline);
    } catch(...) {
        for(auto module:modules)vkDestroyShaderModule(device_,module,nullptr);
        release();
        throw;
    }
    for(auto module:modules)vkDestroyShaderModule(device_,module,nullptr);
}

VulkanFullscreenPass::~VulkanFullscreenPass(){release();}
void VulkanFullscreenPass::release() noexcept {
    pipeline_.reset();
    vkDestroyPipelineLayout(device_,layout_,nullptr);
    vkDestroyDescriptorPool(device_,pool_,nullptr);
    vkDestroyDescriptorSetLayout(device_,bindings_,nullptr);
}
void VulkanFullscreenPass::draw(VkCommandBuffer command,VkExtent2D extent) const {
    const VkViewport viewport{0.f,0.f,float(extent.width),float(extent.height),0.f,1.f};
    const VkRect2D scissor{{0,0},extent};
    vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_->handle());
    vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,0,1,&resources_,0,nullptr);
    vkCmdSetViewport(command,0,1,&viewport);
    vkCmdSetScissor(command,0,1,&scissor);
    vkCmdDraw(command,3,1,0,0);
}
}
