#include <vsgraysim/earth/TransparentSurfaceBinding.h>

#include <vsg/all.h>

namespace vsgraysim::earth {
namespace {

constexpr uint32_t transmissionSet=3;
constexpr auto sampled=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
constexpr auto fragment=VK_SHADER_STAGE_FRAGMENT_BIT;
constexpr char shaderDefine[]="VSG_VOXEL_BLEND";
constexpr char frameInputs[]="voxel.opaqueTransmission";
constexpr char opaqueColor[]="opaqueTransmissionColor";
constexpr char opaqueDepth[]="opaqueTransmissionDepth";
constexpr char projectionName[]="opaqueTransmissionProjection";
constexpr char pyramidName[]="opaqueTransmissionPyramid";

class BindOpaqueTransmission : public vsg::Inherit<vsg::BindDescriptorSet,BindOpaqueTransmission> {
public:
    explicit BindOpaqueTransmission(const vsg::BindDescriptorSet& bind):Inherit(bind) {}
    BindOpaqueTransmission(const BindOpaqueTransmission& bind,const vsg::CopyOp& copy)
        :Inherit(bind,copy) {}
    vsg::ref_ptr<vsg::Object> clone(const vsg::CopyOp& copy={}) const override {
        return BindOpaqueTransmission::create(*this,copy);
    }
    const vsg::DescriptorSet* resolve(const vsg::View* view) const {
        if(view)
            if(auto* inputs=view->getObject<vsg::DescriptorSet>(frameInputs))return inputs;
        return descriptorSet.get();
    }
    void record(vsg::CommandBuffer& command) const override {
        const auto* state=command.viewDependentState;
        const auto set=resolve(state?state->view:nullptr)->vk(command.deviceID);
        vkCmdBindDescriptorSets(command,pipelineBindPoint,layout->vk(command.deviceID),firstSet,1,&set,0,nullptr);
    }
};

}

void declareOpaqueTransmission(vsg::ShaderSet& shader) {
    shader.addDescriptorBinding(opaqueColor,shaderDefine,transmissionSet,0,sampled,1,fragment,{});
    shader.addDescriptorBinding(opaqueDepth,shaderDefine,transmissionSet,1,sampled,1,fragment,{});
    shader.addDescriptorBinding(projectionName,shaderDefine,transmissionSet,2,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,fragment,{});
    shader.addDescriptorBinding(pyramidName,shaderDefine,transmissionSet,3,sampled,1,fragment,{});
}

void assignOpaqueTransmission(vsg::GraphicsPipelineConfigurator& pipeline) {
    static const auto fallback=[] {
        auto texel=vsg::ubvec4Array2D::create(1,1,vsg::ubvec4(0,0,0,0));
        texel->properties.format=VK_FORMAT_R8G8B8A8_UNORM;
        return vsg::ImageInfo::create(vsg::Sampler::create(),vsg::ImageView::create(vsg::Image::create(texel)),
                                      VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    }();
    pipeline.assignTexture(opaqueColor,vsg::ImageInfoList{fallback});
    pipeline.assignTexture(opaqueDepth,vsg::ImageInfoList{fallback});
    pipeline.assignTexture(pyramidName,vsg::ImageInfoList{fallback});
    static const auto fallbackProjection=vsg::vec4Array::create(9,vsg::vec4{});
    pipeline.assignDescriptor(projectionName,fallbackProjection);
}

void bindOpaqueTransmission(vsg::StateGroup& group) {
    for(auto& command:group.stateCommands) {
        const auto* bind=command->cast<vsg::BindDescriptorSet>();
        if(!bind||bind->firstSet!=transmissionSet)continue;
        command=BindOpaqueTransmission::create(*bind);
        return;
    }
}

vsg::ref_ptr<vsg::DescriptorSet> publishOpaqueTransmission(vsg::View& view,vsg::ImageInfo& color,vsg::ImageInfo& depth,
                                                          vsg::ImageInfo& pyramid,vsg::Data& projection) {
    auto layout=vsg::DescriptorSetLayout::create(vsg::DescriptorSetLayoutBindings{
        {0,sampled,1,fragment,nullptr},{1,sampled,1,fragment,nullptr},
        {2,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,fragment,nullptr},{3,sampled,1,fragment,nullptr}});
    auto set=vsg::DescriptorSet::create(layout,vsg::Descriptors{
        vsg::DescriptorImage::create(vsg::ref_ptr<vsg::ImageInfo>(&color),0),
        vsg::DescriptorImage::create(vsg::ref_ptr<vsg::ImageInfo>(&depth),1),
        vsg::DescriptorBuffer::create(vsg::ref_ptr<vsg::Data>(&projection),2),
        vsg::DescriptorImage::create(vsg::ref_ptr<vsg::ImageInfo>(&pyramid),3)});
    view.setObject(frameInputs,set);
    return set;
}

const vsg::DescriptorSet* opaqueTransmissionDescriptor(const vsg::BindDescriptorSet& command,const vsg::View* view) {
    if(const auto* transmission=command.cast<BindOpaqueTransmission>())return transmission->resolve(view);
    return nullptr;
}

}
