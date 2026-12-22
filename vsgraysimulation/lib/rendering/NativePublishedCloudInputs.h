#pragma once

#include <vsgraysim/render/NativeFrameGraph.h>

namespace vsgraysim::render {

struct PublishedCloudBindings {
    VkDescriptorBufferInfo field;
    VkDescriptorImageInfo density,optics;
    VkDescriptorBufferInfo columns,scattering;
};

struct PublishedCloudResources {
    NativeGraphBufferId field;
    NativeGraphImageId density,optics;

    void read(NativeGraphPass& pass,VkPipelineStageFlags stages,bool useOptics) const {
        pass.buffers.push_back({field,0,VK_WHOLE_SIZE,stages,VK_ACCESS_SHADER_READ_BIT,NativeGraphAccess::Read});
        const auto sample=[&](NativeGraphImageId id) {
            pass.images.push_back({id,{},stages,VK_ACCESS_SHADER_READ_BIT,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                NativeGraphAccess::Read});
        };
        sample(density);
        if(useOptics && optics.value!=density.value)sample(optics);
    }
};

}
