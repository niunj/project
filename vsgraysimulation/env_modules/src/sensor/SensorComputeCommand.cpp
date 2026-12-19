#include "SensorComputeCommand.h"
#include <rocky_env/SensorRecorderBridge.h>
#include <vsg/state/DescriptorBuffer.h>
#include <vsg/state/DescriptorImage.h>
#include <vsg/vk/Context.h>
#include <vsg/vk/RenderPass.h>
#include <vsg/vk/CommandBuffer.h>
#include <stdexcept>

namespace rockyenv::sensor {
SensorComputeCommand::SensorComputeCommand(const vsg::ref_ptr<vsg::ShaderStage>& stage,
        vsg::Descriptors resources,VkExtent3D groups,vsg::ref_ptr<vsg::Data> push,vsg::Descriptors cloud)
    :bindings_(std::move(resources)),cloud_(std::move(cloud)),groups_(groups),push_(std::move(push)) {
    if(!stage||stage->stage!=VK_SHADER_STAGE_COMPUTE_BIT||stage->entryPointName!="main"||
       !stage->module||stage->module->code.empty()||!stage->specializationConstants.empty())
        throw std::invalid_argument("expected a compiled, unspecialized sensor compute kernel");
    code_=stage->module->code;
}
SensorComputeCommand::SensorComputeCommand(const vsg::ShaderStages& stages,vsg::Descriptors resources,
        VkExtent3D groups,vsg::ref_ptr<vsg::Data> push,std::shared_ptr<vsgraysim::render::VulkanRayScene> scene)
    :bindings_(std::move(resources)),groups_(groups),push_(std::move(push)),scene_(std::move(scene)) {
    if(!scene_||stages.size()!=3)throw std::invalid_argument("invalid ray scene or stages");
    for(size_t i=0;i<3;++i)rayCode_[i]=stages[i]->module->code;
}
void SensorComputeCommand::traverse(vsg::ConstVisitor& visitor) const {
    for(auto& d:bindings_)d->accept(visitor);
    for(auto& d:cloud_)d->accept(visitor);
}
namespace {
void appendBindings(vsg::Context& context,std::vector<SensorDispatch::Binding>& inputs,
                    uint32_t set,const vsg::Descriptors& descriptors) {
    for(const auto& d:descriptors) {
        if(!d||d->dstArrayElement||d->getNumDescriptors()!=1)
            throw std::invalid_argument("expected a single sensor image or buffer");
        d->compile(context);
        SensorDispatch::Binding b{set,d->dstBinding,d->descriptorType};
        if(auto* buffer=d->cast<vsg::DescriptorBuffer>()) {
            auto& info=*buffer->bufferInfoList.front();
            b.buffer={info.buffer->vk(context.deviceID),info.offset,info.range};
        } else if(auto* image=d->cast<vsg::DescriptorImage>()) {
            auto& info=*image->imageInfoList.front();
            b.image={info.sampler?info.sampler->vk(context.deviceID):VK_NULL_HANDLE,
                     info.imageView->vk(context.deviceID),info.imageLayout};
        } else throw std::invalid_argument("unsupported sensor input");
        inputs.push_back(b);
    }
}
}
void SensorComputeCommand::compile(vsg::Context& context) {
    if(pass_) {
        if(deviceID_!=context.deviceID)throw std::logic_error("sensor kernel changed device");
        return;
    }
    std::vector<SensorDispatch::Binding> inputs;
    appendBindings(context,inputs,0,bindings_);
    appendBindings(context,inputs,2,cloud_);
    auto device=SensorRecorderBridge::share(context.device.get());
    const auto bytes=push_?push_->dataSize():0;
    if(scene_) {
        SensorDispatch::RayCode shaders{rayCode_[0],rayCode_[1],rayCode_[2]};
        pass_=std::make_unique<SensorDispatch>(device,shaders,inputs,bytes,scene_);
        rayCode_={};
    } else pass_=std::make_unique<SensorDispatch>(device,code_,inputs,bytes);
    deviceID_=context.deviceID;
    std::vector<uint32_t>().swap(code_);
}
void SensorComputeCommand::record(vsg::CommandBuffer& commands) const {
    if(!pass_||commands.deviceID!=deviceID_)throw std::logic_error("uncompiled sensor kernel");
    std::span<const std::byte> push;
    if(push_)push={static_cast<const std::byte*>(push_->dataPointer()),push_->dataSize()};
    pass_->record(commands.vk(),groups_,push);
}

SensorGraphicsCommand::SensorGraphicsCommand(const vsg::ShaderStages& stages,VkExtent2D extent,
        bool scene,bool additive,vsg::Descriptors resources,vsg::Descriptors view,vsg::Descriptors cloud)
    :Inherit(0),resources_{std::move(resources),std::move(view),std::move(cloud)},
     extent_(extent),scene_(scene),additive_(additive) {
    if(stages.size()!=2)throw std::invalid_argument("expected sensor vertex and fragment shaders");
    for(size_t i=0;i<2;++i)code_[i]=stages[i]->module->code;
}
void SensorGraphicsCommand::traverse(vsg::ConstVisitor& visitor) const {
    for(const auto& set:resources_)for(const auto& d:set)d->accept(visitor);
}
void SensorGraphicsCommand::compile(vsg::Context& context) {
    if(pass_) {
        if(deviceID_!=context.deviceID)throw std::logic_error("sensor graphics pass changed device");
        return;
    }
    if(!context.renderPass)throw std::logic_error("sensor graphics requires a render pass");
    std::vector<SensorDispatch::Binding> inputs;
    for(uint32_t set=0;set<resources_.size();++set)appendBindings(context,inputs,set,resources_[set]);
    const SensorDispatch::Graphics info{context.renderPass->vk(),context.renderPass->maxSamples,extent_,
                                        scene_,additive_,code_[0],code_[1]};
    pass_=std::make_unique<SensorDispatch>(SensorRecorderBridge::share(context.device.get()),info,inputs);
    deviceID_=context.deviceID;
    code_={};
}
void SensorGraphicsCommand::record(vsg::CommandBuffer& commands) const {
    if(!pass_||commands.deviceID!=deviceID_)throw std::logic_error("uncompiled sensor graphics pass");
    pass_->recordGraphics(commands.vk());
}
}
