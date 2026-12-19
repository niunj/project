#include <vsgraysim/earth/LocalLightingSurfaceBinding.h>
#include <rocky_env/VoxelWeather.h>
#include <vsg/all.h>
#include <array>

namespace vsgraysim::earth {
namespace {
constexpr uint32_t lightingSet=2;
constexpr VkDescriptorType image=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr VkDescriptorType uniform=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
constexpr std::array<std::pair<const char*,VkDescriptorType>,5> bindings{{
    {"localIrradiance",image},{"localIrradianceState",uniform},
    {"localReflectionCapture",image},{"localReflection",image},{"localReflectionState",uniform}
}};

class BindLightingSurface : public vsg::Inherit<vsg::BindDescriptorSet,BindLightingSurface> {
public:
    BindLightingSurface(vsg::PipelineLayout* layout,std::shared_ptr<LocalLightingSurfaceBinding> binding)
        :Inherit(VK_PIPELINE_BIND_POINT_GRAPHICS,layout,lightingSet,binding->fallback()),binding_(std::move(binding)) {}
    BindLightingSurface(const BindLightingSurface& rhs,const vsg::CopyOp& copy)
        :Inherit(rhs,copy),binding_(rhs.binding_) {}
    vsg::ref_ptr<vsg::Object> clone(const vsg::CopyOp& copy={}) const override {
        return BindLightingSurface::create(*this,copy);
    }
    int compare(const vsg::Object& rhs) const override {
        if(const int result=vsg::BindDescriptorSet::compare(rhs))return result;
        return vsg::compare_value(binding_.get(),static_cast<const BindLightingSurface&>(rhs).binding_.get());
    }
    void record(vsg::CommandBuffer& commands) const override {
        const auto set=current()->vk(commands.deviceID);
        vkCmdBindDescriptorSets(commands,pipelineBindPoint,layout->vk(commands.deviceID),firstSet,1,&set,0,nullptr);
    }
    const vsg::DescriptorSet* current() const { return binding_->current(); }
private:
    std::shared_ptr<LocalLightingSurfaceBinding> binding_;
};
}

const vsg::DescriptorSet* surfaceFrameDescriptor(const vsg::BindDescriptorSet& command) {
    if(const auto* lighting=command.cast<BindLightingSurface>())return lighting->current();
    if(typeid(command)==typeid(vsg::BindDescriptorSet))return command.descriptorSet.get();
    return nullptr;
}

LocalLightingSurfaceBinding::LocalLightingSurfaceBinding(const rockyenv::CloudGpuResources& cloud)
    :fallbackImages_{cloud.localIrradiance,cloud.localReflectionCapture,cloud.localReflection},
     uniforms_{vsg::DescriptorBuffer::create(cloud.localIrradianceState,1),
               vsg::DescriptorBuffer::create(cloud.localReflectionState,4)} {
    vsg::DescriptorSetLayoutBindings layout;
    for(uint32_t slot=0;slot<bindings.size();++slot)
        layout.push_back({slot,bindings[slot].second,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr});
    layout_=vsg::DescriptorSetLayout::create(layout);
    fallback_=makeSet(fallbackImages_);
    current_.store(fallback_.get(),std::memory_order_release);
}

vsg::ref_ptr<vsg::DescriptorSet> LocalLightingSurfaceBinding::makeSet(const vsg::ImageInfoList& images) const {
    return vsg::DescriptorSet::create(layout_,vsg::Descriptors{
        vsg::DescriptorImage::create(images.at(0),0),uniforms_[0],
        vsg::DescriptorImage::create(images.at(1),2),vsg::DescriptorImage::create(images.at(2),3),uniforms_[1]});
}

vsg::ref_ptr<vsg::DescriptorSet> LocalLightingSurfaceBinding::publish(vsg::ref_ptr<vsg::DescriptorSet> next) {
    auto previous=std::move(active_);
    active_=std::move(next);
    current_.store(active_?active_.get():fallback_.get(),std::memory_order_release);
    return previous;
}

void declareLocalLightingSurface(vsg::ShaderSet& shader) {
    for(uint32_t slot=0;slot<bindings.size();++slot) {
        const auto& [name,type]=bindings[slot];
        shader.addDescriptorBinding(name,"",lightingSet,slot,type,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    }
}

void assignLocalLightingSurface(vsg::GraphicsPipelineConfigurator& pipeline,const rockyenv::CloudGpuResources& cloud) {
    const auto fallback=cloud.localLightingSurface?cloud.localLightingSurface->fallbackImages():
        vsg::ImageInfoList{cloud.localIrradiance,cloud.localReflectionCapture,cloud.localReflection};
    pipeline.assignTexture(bindings[0].first,vsg::ImageInfoList{fallback[0]});
    pipeline.assignDescriptor(bindings[1].first,cloud.localIrradianceState);
    pipeline.assignTexture(bindings[2].first,vsg::ImageInfoList{fallback[1]});
    pipeline.assignTexture(bindings[3].first,vsg::ImageInfoList{fallback[2]});
    pipeline.assignDescriptor(bindings[4].first,cloud.localReflectionState);
}

void bindLocalLightingSurface(vsg::StateGroup& node,const rockyenv::CloudGpuResources& cloud) {
    if(!cloud.localLightingSurface)return;
    for(auto& command:node.stateCommands) {
        auto* bind=command->cast<vsg::BindDescriptorSet>();
        if(bind&&bind->firstSet==lightingSet) {
            command=BindLightingSurface::create(bind->layout,cloud.localLightingSurface);
            return;
        }
    }
}
}
