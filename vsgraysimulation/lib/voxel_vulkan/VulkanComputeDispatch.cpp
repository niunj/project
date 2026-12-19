#include "VulkanComputeKernel.h"
#include "VoxelFrameContext.h"
#include "VulkanPipelineCache.h"
#include "VulkanComputeDispatch.h"
#include <algorithm>
#include <stdexcept>
#include <string>

namespace vsgraysim::render {
namespace {
void check(VkResult result,const char* operation) {
    if(result!=VK_SUCCESS)
        throw std::runtime_error(std::string(operation)+" (VkResult "+std::to_string(result)+")");
}

bool isBuffer(VkDescriptorType type) {
    return type==VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER||type==VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
}
}

VulkanComputeDispatch::VulkanComputeDispatch(VkDevice device,std::span<const uint32_t> shader,
    std::span<const VkDescriptorSetLayoutBinding> bindings,uint32_t variants,uint32_t pushBytes)
    :device_(device),sets_(variants*VoxelFrameContext::count),active_(variants),bindings_(bindings.begin(),bindings.end()),pushBytes_(pushBytes) {
    if(!device||shader.empty()||bindings.empty()||!variants||pushBytes%4)
        throw std::invalid_argument("compute dispatch requires pipeline inputs and aligned push constants");
    variants*=VoxelFrameContext::count;
    std::vector<VkDescriptorPoolSize> sizes;
    for(const auto& binding:bindings) {
        const auto type=binding.descriptorType;
        if(binding.descriptorCount!=1||binding.stageFlags!=VK_SHADER_STAGE_COMPUTE_BIT||
           !(isBuffer(type)||type==VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER||type==VK_DESCRIPTOR_TYPE_STORAGE_IMAGE))
            throw std::invalid_argument("unsupported compute descriptor binding");
        auto found=std::find_if(sizes.begin(),sizes.end(),[type](const auto& size){return size.type==type;});
        if(found==sizes.end())sizes.push_back({type,variants});
        else found->descriptorCount+=variants;
    }
    try {
        VkDescriptorSetLayoutCreateInfo setLayout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setLayout.bindingCount=uint32_t(bindings.size());
        setLayout.pBindings=bindings.data();
        check(vkCreateDescriptorSetLayout(device_,&setLayout,nullptr,&setLayout_),"create compute descriptor layout");
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount=1;
        layout.pSetLayouts=&setLayout_;
        const VkPushConstantRange push{VK_SHADER_STAGE_COMPUTE_BIT,0,pushBytes_};
        layout.pushConstantRangeCount=pushBytes_?1:0;
        layout.pPushConstantRanges=&push;
        check(vkCreatePipelineLayout(device_,&layout,nullptr,&layout_),"create compute pipeline layout");
        addKernel(shader);

        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets=variants;
        pool.poolSizeCount=uint32_t(sizes.size());
        pool.pPoolSizes=sizes.data();
        check(vkCreateDescriptorPool(device_,&pool,nullptr,&pool_),"create compute descriptor pool");
        const std::vector<VkDescriptorSetLayout> layouts(variants,setLayout_);
        VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocate.descriptorPool=pool_;
        allocate.descriptorSetCount=variants;
        allocate.pSetLayouts=layouts.data();
        check(vkAllocateDescriptorSets(device_,&allocate,sets_.data()),"allocate compute descriptors");
    } catch(...) {
        release();
        throw;
    }
}

VulkanComputeDispatch::~VulkanComputeDispatch() { release(); }

void VulkanComputeDispatch::release() noexcept {
    vkDestroyDescriptorPool(device_,pool_,nullptr);
    for(const auto pipeline:pipelines_)vkDestroyPipeline(device_,pipeline,nullptr);
    vkDestroyPipelineLayout(device_,layout_,nullptr);
    vkDestroyDescriptorSetLayout(device_,setLayout_,nullptr);
}

VkPipeline createComputeKernel(VkDevice device_,VkPipelineLayout layout_,std::span<const uint32_t> shader) {
    if(shader.empty())throw std::invalid_argument("compute kernel requires SPIR-V");
    VkPipeline kernel{};
    VkShaderModuleCreateInfo code{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    code.codeSize=shader.size_bytes();
    code.pCode=shader.data();
    VkShaderModule module=VK_NULL_HANDLE;
    check(vkCreateShaderModule(device_,&code,nullptr,&module),"create compute module");
    VkComputePipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
    pipeline.layout=layout_;
    pipeline.stage={VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
    pipeline.stage.stage=VK_SHADER_STAGE_COMPUTE_BIT;
    pipeline.stage.module=module;
    pipeline.stage.pName="main";
    const auto result=vkCreateComputePipelines(device_,detail::pipelineCache(device_),1,&pipeline,nullptr,&kernel);
    vkDestroyShaderModule(device_,module,nullptr);
    check(result,"create compute pipeline");
    return kernel;
}

uint32_t VulkanComputeDispatch::addKernel(std::span<const uint32_t> shader) {
    pipelines_.reserve(pipelines_.size()+1);
    pipelines_.push_back(createComputeKernel(device_,layout_,shader));
    return uint32_t(pipelines_.size()-1);
}

void VulkanComputeDispatch::update(uint32_t slot,std::span<const VkDescriptorImageInfo> images,
                                   std::span<const VkDescriptorBufferInfo> buffers) const {
    const auto bufferCount=size_t(std::count_if(bindings_.begin(),bindings_.end(),
        [](const auto& binding){return isBuffer(binding.descriptorType);}));
    if(buffers.size()!=bufferCount||images.size()+bufferCount!=bindings_.size())
        throw std::invalid_argument("compute descriptors do not match their layout");
    std::vector<VkWriteDescriptorSet> writes;
    writes.reserve(bindings_.size());
    active_.at(slot)=VoxelFrameContext::slot();
    const auto set=sets_.at(slot+active_.at(slot)*active_.size());
    size_t image=0,buffer=0;
    for(const auto& binding:bindings_) {
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet=set;
        write.dstBinding=binding.binding;
        write.descriptorCount=1;
        write.descriptorType=binding.descriptorType;
        if(isBuffer(binding.descriptorType))write.pBufferInfo=&buffers[buffer++];
        else write.pImageInfo=&images[image++];
        writes.push_back(write);
    }
    vkUpdateDescriptorSets(device_,uint32_t(writes.size()),writes.data(),0,nullptr);
}

void VulkanComputeDispatch::bind(VkCommandBuffer command,uint32_t kernel) const {
    vkCmdBindPipeline(command,VK_PIPELINE_BIND_POINT_COMPUTE,pipelines_.at(kernel));
}

void VulkanComputeDispatch::dispatchIndirect(VkCommandBuffer command,uint32_t slot,VkBuffer commands,VkDeviceSize offset,
                                             std::span<const std::byte> push) const {
    if(!push.empty()) {
        if(push.size()!=pushBytes_)throw std::invalid_argument("wrong indirect push constant size");
        vkCmdPushConstants(command,layout_,VK_SHADER_STAGE_COMPUTE_BIT,0,pushBytes_,push.data());
    }
    const auto set=sets_.at(slot+active_.at(slot)*active_.size());
    vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,layout_,0,1,&set,0,nullptr);
    vkCmdDispatchIndirect(command,commands,offset);
}

void VulkanComputeDispatch::dispatch(VkCommandBuffer command,uint32_t slot,VkExtent3D groups,
                                     std::span<const std::byte> push) const {
    const auto set=sets_.at(slot+active_.at(slot)*active_.size());
    vkCmdBindDescriptorSets(command,VK_PIPELINE_BIND_POINT_COMPUTE,layout_,0,1,&set,0,nullptr);
    if(!push.empty()) {
        if(push.size()!=pushBytes_)throw std::invalid_argument("wrong compute push constant size");
        vkCmdPushConstants(command,layout_,VK_SHADER_STAGE_COMPUTE_BIT,0,pushBytes_,push.data());
    }
    vkCmdDispatch(command,groups.width,groups.height,groups.depth);
}

}
