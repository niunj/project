#include "MaterialTextureBinding.h"
#include <vsg/all.h>
#include <algorithm>

namespace vsgraysim::render {
namespace {

bool sameImage(const vsg::ImageInfo& input,const vsg::ImageInfo& source) {
    const auto image=input.imageView?input.imageView->image:nullptr;
    const auto old=source.imageView?source.imageView->image:nullptr;
    return image&&old&&(image==old||(old->data&&image->data==old->data));
}

vsg::ref_ptr<vsg::StateCommand> bindTextures(vsg::ref_ptr<vsg::StateCommand> command,
                                            std::span<const MaterialImageBinding> replacements) {
    const auto bind=command.cast<vsg::BindDescriptorSet>();
    if(!bind||!bind->descriptorSet)return command;
    auto descriptors=bind->descriptorSet->descriptors;
    for(auto& descriptor:descriptors)if(auto image=descriptor.cast<vsg::DescriptorImage>()) {
        auto images=image->imageInfoList;
        for(auto& info:images)if(info) {
            const auto replacement=std::find_if(replacements.begin(),replacements.end(),[&](const auto& entry){
                return sameImage(*info,*entry.source);
            });
            if(replacement!=replacements.end()) {
                const auto& resident=*replacement->resident;
                info=vsg::ImageInfo::create(resident.sampler,resident.imageView,resident.imageLayout);
            }
        }
        if(images!=image->imageInfoList)
            descriptor=vsg::DescriptorImage::create(images,image->dstBinding,image->dstArrayElement,image->descriptorType);
    }
    if(descriptors==bind->descriptorSet->descriptors)return command;
    auto copy=vsg::BindDescriptorSet::create(*bind);
    copy->descriptorSet=vsg::DescriptorSet::create(bind->descriptorSet->setLayout,descriptors);
    return copy;
}

}

vsg::ref_ptr<vsg::Node> bindMaterialTextures(vsg::ref_ptr<vsg::Node> node,
                                            std::span<const MaterialImageBinding> replacements) {
    if(auto sorted=node.cast<vsg::DepthSorted>()) {
        auto child=bindMaterialTextures(sorted->child,replacements);
        if(child==sorted->child)return node;
        auto replacement=vsg::DepthSorted::create(*sorted);
        replacement->child=std::move(child);
        return replacement;
    }
    const auto group=node.cast<vsg::Group>();
    const auto state=node.cast<vsg::StateGroup>();
    if(!group||(!state&&typeid(*group)!=typeid(vsg::Group)))return node;
    auto children=group->children;
    for(auto& child:children)child=bindMaterialTextures(child,replacements);
    if(!state) {
        if(children==group->children)return node;
        auto replacement=vsg::Group::create(*group);
        replacement->children=std::move(children);
        return replacement;
    }
    auto commands=state->stateCommands;
    for(auto& command:commands)command=bindTextures(command,replacements);
    if(children==group->children&&commands==state->stateCommands)return node;
    auto replacement=vsg::StateGroup::create(*state);
    replacement->children=std::move(children);
    replacement->stateCommands=std::move(commands);
    return replacement;
}

vsg::ref_ptr<vsg::Node> bindMaterialTexture(vsg::ref_ptr<vsg::Node> node,const vsg::ImageInfo& source,
                                           const vsg::ImageInfo& resident) {
    const MaterialImageBinding binding{&source,&resident};
    return bindMaterialTextures(std::move(node),std::span(&binding,1));
}
}
