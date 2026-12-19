#include <vsgraysim/render/LocalLightingResidency.h>
#include <vsgraysim/earth/LocalIrradiance.h>
#include <vsgraysim/earth/LocalReflection.h>
#include <vsgraysim/earth/LocalLightingSurfaceBinding.h>
#include <rocky_env/VoxelWeather.h>
#include <vsg/all.h>
#include <algorithm>

namespace vsgraysim::render {
namespace {
// VSG compiles descriptor sets through their bind commands. The active
// generation is bound by the surface adapter, so compile it explicitly here.
class CompileLightingSet : public vsg::Inherit<vsg::Compilable,CompileLightingSet> {
public:
    explicit CompileLightingSet(vsg::ref_ptr<vsg::DescriptorSet> set):set_(std::move(set)) {}
    void compile(vsg::Context& context) override {set_->compile(context);compiled=true;}
    void traverse(vsg::Visitor& visitor) override {set_->accept(visitor);}
    void traverse(vsg::ConstVisitor& visitor) const override {set_->accept(visitor);}
    bool compiled=false;
private:
    vsg::ref_ptr<vsg::DescriptorSet> set_;
};

struct Images {
    vsg::ImageInfoList allocated,descriptors;
};

Images createImages(const earth::LocalLightingSurfaceBinding& surface) {
    Images images{{},surface.fallbackImages()};
    if(auto irradiance=earth::makeLocalIrradianceResult()) {
        images.descriptors[0]=irradiance;
        images.allocated.push_back(irradiance);
    }
    if(auto reflections=earth::makeLocalReflectionResults();!reflections.empty()) {
        images.descriptors[1]=reflections[0];
        images.descriptors[2]=reflections[1];
        images.allocated.insert(images.allocated.end(),reflections.begin(),reflections.end());
    }
    return images;
}
}

LocalLightingResidency::LocalLightingResidency(vsg::Device& device,SceneFrameExecutor& viewer,vsg::View* view,
                  vsg::Group& preRender,rockyenv::CloudGpuResources& cloud,Retire retire)
    :device_(device),viewer_(viewer),view_(view),preRender_(preRender),cloud_(cloud),
     retire_(std::move(retire)),budget_(device) {
    auto surface=std::make_shared<earth::LocalLightingSurfaceBinding>(cloud);
    try {
        const auto images=createImages(*surface);
        bytes_=LocalLightingBudget::measure(device_,images.allocated);
        if(bytes_)cloud.localLightingSurface=std::move(surface);
    } catch(const vsg::Exception& error) {
        vsg::warn("Local lighting result image format preparation failed: ",error.message);
    }
}

LocalLightingResidency::~LocalLightingResidency() {withdraw();}

bool LocalLightingResidency::resident() const {return bool(clear_);}

void LocalLightingResidency::setImages(const vsg::ImageInfoList& images) {
    cloud_.localIrradiance=images[0];
    cloud_.localReflectionCapture=images[1];
    cloud_.localReflection=images[2];
}

void LocalLightingResidency::withdraw() {
    if(!clear_)return;
    std::erase(preRender_.children,clear_);
    clear_=nullptr;
    auto& surface=*cloud_.localLightingSurface;
    setImages(surface.fallbackImages());
    auto previous=surface.publish(nullptr);
    retire_(std::move(previous));
    ++revision_;
}

bool LocalLightingResidency::poll(bool visible,uint32_t priority,bool wanted) {
    const auto now=std::chrono::steady_clock::now();
    const auto action=budget_.poll(visible,priority,wanted&&now>=retryAfter_,bytes_,resident());
    if(action==LightingResidencyAction::Release) {
        withdraw();
        return true;
    }
    if(action!=LightingResidencyAction::Acquire||!viewer_.compileManager)return false;
    try {
        auto& surface=*cloud_.localLightingSurface;
        const auto images=createImages(surface);
        const auto bytes=LocalLightingBudget::measure(device_,images.allocated);
        auto clear=budget_.allocate(device_,images.allocated,bytes);
        if(!clear)return false;
        auto descriptors=surface.makeSet(images.descriptors);
        auto compiler=CompileLightingSet::create(descriptors);
        const auto compiled=viewer_.compileManager->compile(compiler,[view=view_](vsg::Context& ctx) {return ctx.view==view;});
        if(!compiled||!compiler->compiled)
            throw vsg::Exception{"compile local lighting result bindings: "+compiled.message,compiled.result};
        viewer_.publish(compiled);
        preRender_.children.insert(preRender_.children.begin(),clear);
        clear_=std::move(clear);
        setImages(images.descriptors);
        surface.publish(std::move(descriptors));
        ++revision_;
        return true;
    } catch(const vsg::Exception& error) {
        vsg::warn("Local lighting results could not be allocated: ",error.message);
        retryAfter_=now+std::chrono::seconds(2);
        return false;
    }
}
}
