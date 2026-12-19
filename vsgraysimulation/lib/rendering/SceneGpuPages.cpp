#include <vsgraysim/render/SceneGpuPages.h>
#include <vsg/all.h>
#include <cstdlib>
#include <set>
#include <string_view>

namespace vsgraysim::render {

bool useSceneGpuPages() {
    const auto* setting=std::getenv("VSGRAYSIM_VOXEL_GPU_PAGES");
    return setting&&std::string_view(setting)=="1";
}

namespace {
class Usage final : public vsg::ConstVisitor {
public:
    explicit Usage(uint32_t device):device_(device) {
        // A compute switch disables dispatch once selection is current.
        // Its buffers stay resident even while its children are inactive.
        overrideMask=vsg::MASK_ALL;
    }
    SceneGpuUsage totals;
    void apply(const vsg::Object& object) override {
        if(visited_.insert(&object).second)object.traverse(*this);
    }
    void apply(const vsg::VertexIndexDraw& draw) override {
        for(const auto& array:draw.arrays)count(array.get());
        count(draw.indices.get());
    }
    void apply(const vsg::DescriptorBuffer& descriptors) override {
        if(descriptors.descriptorType!=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER) return;
        for(const auto& info:descriptors.bufferInfoList)count(info.get(),true);
    }
    void apply(const vsg::DescriptorImage& descriptors) override {
        for(const auto& info:descriptors.imageInfoList) {
            if(!info||!info->imageView)continue;
            const auto* image=info->imageView->image.get();
            if(!image||!visited_.insert(image).second)continue;
            if(image->data) {
                if(image->data->dynamic())continue;
                if(image->requiresCopy(device_))totals.textureUpload+=image->data->dataSize();
            } else {
                bool pooled=false;
                if(!image->getValue("vsgraysim.pooledTexture",pooled)||!pooled)continue;
            }
            if(image->vk(device_)) {
                totals.residentTextures+=image->getMemoryRequirements(device_).size;
                count(image->getDeviceMemory(device_));
            }
        }
    }
private:
    void count(const vsg::BufferInfo* buffer,bool storage=false) {
        if(!buffer||!visited_.insert(buffer).second)return;
        if(buffer->data&&buffer->requiresCopy(device_))
            (storage?totals.clusterUpload:totals.geometryUpload)+=buffer->data->dataSize();
        if(buffer->buffer&&buffer->buffer->vk(device_)) {
            (storage?totals.residentClusterBuffers:totals.residentGeometry)+=buffer->range;
            count(buffer->buffer->getDeviceMemory(device_));
        }
    }
    void count(const vsg::DeviceMemory* memory) {
        if(memory&&visited_.insert(memory).second)totals.allocatorBytes+=memory->totalMemorySize();
    }
    uint32_t device_;
    std::set<const vsg::Object*> visited_;
};
}

SceneGpuUsage sceneGpuUsage(const vsg::Object& root,const vsg::Device& device) {
    Usage visitor(device.deviceID);
    root.accept(visitor);
    return visitor.totals;
}
}
