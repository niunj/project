#pragma once
#include <vsgraysim/render/SceneFrameExecutor.h>

#include <vsgraysim/render/LocalLightingBudget.h>
#include <chrono>
#include <functional>

namespace vsg { class Group; class Object;  class View; }
namespace rockyenv { struct CloudGpuResources; }

namespace vsgraysim::render {

class LocalLightingResidency {
public:
    using Retire=std::function<void(vsg::ref_ptr<vsg::Object>)>;
    LocalLightingResidency(vsg::Device&,SceneFrameExecutor&,vsg::View*,vsg::Group&,rockyenv::CloudGpuResources&,Retire);
    ~LocalLightingResidency();
    bool poll(bool visible,uint32_t priority,bool wanted);
    bool refresh(bool visible,uint32_t priority,bool needed){return budget_.refresh(visible,priority,needed);}
    bool resident() const;
    uint64_t revision() const {return revision_;}
    LightingResultUsage usage() const {return budget_.usage();}

private:
    void setImages(const vsg::ImageInfoList&);
    void withdraw();

    vsg::Device& device_;
    SceneFrameExecutor& viewer_;
    vsg::View* view_;
    vsg::Group& preRender_;
    rockyenv::CloudGpuResources& cloud_;
    Retire retire_;
    LocalLightingBudget budget_;
    vsg::ref_ptr<vsg::Command> clear_;
    uint64_t bytes_=0,revision_=0;
    std::chrono::steady_clock::time_point retryAfter_{};
};

}
