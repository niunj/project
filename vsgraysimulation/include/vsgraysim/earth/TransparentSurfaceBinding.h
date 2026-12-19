#pragma once

#include <vsg/state/DescriptorSet.h>
#include <vsg/state/ImageInfo.h>
#include <vsg/core/Value.h>

namespace vsg { class BindDescriptorSet; class GraphicsPipelineConfigurator; class ShaderSet; class StateGroup; class View; }

namespace vsgraysim::earth {

void declareOpaqueTransmission(vsg::ShaderSet&);
void assignOpaqueTransmission(vsg::GraphicsPipelineConfigurator&);
void bindOpaqueTransmission(vsg::StateGroup&);
vsg::ref_ptr<vsg::DescriptorSet> publishOpaqueTransmission(vsg::View&,vsg::ImageInfo&,vsg::ImageInfo&,
                                                          vsg::ImageInfo& pyramid,vsg::Data& projection);
const vsg::DescriptorSet* opaqueTransmissionDescriptor(const vsg::BindDescriptorSet&,const vsg::View*);

}
