#include "NativeComputeGrid.h"
#include "EarthShaderArchive.h"
#include <vsg/all.h>
#include <stdexcept>

namespace rockyenv {

void NativeComputeGrid::traverse(vsg::Visitor& visitor) {
    for(const auto& variant:resources)for(const auto& descriptor:variant)descriptor->accept(visitor);
}
void NativeComputeGrid::traverse(vsg::ConstVisitor& visitor) const {
    for(const auto& variant:resources)for(const auto& descriptor:variant)descriptor->accept(visitor);
}

void NativeComputeGrid::compile(vsg::Context& context) {
    if(compute_)return;
    if(shaders.empty()||resources.empty()||resources.front().empty())
        throw std::invalid_argument("native compute grid needs shader and resource variants");
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    for(const auto& descriptor:resources.front())
        bindings.push_back({descriptor->dstBinding,descriptor->descriptorType,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr});
    const auto first=vsgraysim::earth::earthShaderCode(shaders.front());
    auto compute=std::make_unique<vsgraysim::render::VulkanComputeDispatch>(
        *context.device,first.words,bindings,uint32_t(resources.size()),pushBytes);
    for(size_t kernel=1;kernel<shaders.size();++kernel)
        compute->addKernel(vsgraysim::earth::earthShaderCode(shaders[kernel]).words);
    for(uint32_t slot=0;slot<resources.size();++slot) {
        const auto& variant=resources[slot];
        if(variant.size()!=bindings.size())throw std::invalid_argument("compute grid variants differ in size");
        std::vector<VkDescriptorImageInfo> images;
        std::vector<VkDescriptorBufferInfo> buffers;
        for(size_t binding=0;binding<variant.size();++binding) {
            const auto& descriptor=variant[binding];
            if(descriptor->dstBinding!=bindings[binding].binding||
               descriptor->descriptorType!=bindings[binding].descriptorType||descriptor->getNumDescriptors()!=1)
                throw std::invalid_argument("compute grid variants differ in type");
            descriptor->compile(context);
            if(auto image=descriptor.cast<vsg::DescriptorImage>()) {
                const auto& info=*image->imageInfoList.front();
                images.push_back({info.sampler?info.sampler->vk(context.deviceID):VK_NULL_HANDLE,
                    info.imageView->vk(context.deviceID),info.imageLayout});
            } else if(auto buffer=descriptor.cast<vsg::DescriptorBuffer>()) {
                const auto& info=*buffer->bufferInfoList.front();
                buffers.push_back({info.buffer->vk(context.deviceID),info.offset,info.range});
            } else {
                throw std::invalid_argument("compute grid requires image or buffer descriptors");
            }
        }
        compute->update(slot,images,buffers);
    }
    device_=context.device;
    compute_=std::move(compute);
}

void NativeComputeGrid::record(VkCommandBuffer command,uint32_t kernel,uint32_t slot,VkExtent3D groups,
                               std::span<const std::byte> push) const {
    compute_->bind(command,kernel);
    compute_->dispatch(command,slot,groups,push);
}

NativeGridStep::NativeGridStep(vsg::ref_ptr<NativeComputeGrid> grid,uint32_t kernel,uint32_t slot,
                               VkExtent3D groups,vsg::ref_ptr<vsg::Data> push)
    :Inherit(groups.width,groups.height,groups.depth),grid_(std::move(grid)),push_(std::move(push)),
     kernel_(kernel),slot_(slot) {}
void NativeGridStep::traverse(vsg::Visitor& visitor) {grid_->accept(visitor);}
void NativeGridStep::traverse(vsg::ConstVisitor& visitor) const {grid_->accept(visitor);}
void NativeGridStep::compile(vsg::Context& context) {grid_->compile(context);}
void NativeGridStep::record(vsg::CommandBuffer& command) const {
    const std::span<const std::byte> push=push_?
        std::span(static_cast<const std::byte*>(push_->dataPointer()),push_->dataSize()):std::span<const std::byte>{};
    grid_->record(command,kernel_,slot_,{groupCountX,groupCountY,groupCountZ},push);
}

}
