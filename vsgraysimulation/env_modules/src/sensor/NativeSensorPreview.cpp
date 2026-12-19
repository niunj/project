#include "NativeReceiver.h"
#include <rocky_env/NativeSensorPreview.h>
#include <algorithm>
#include <cmath>

namespace rockyenv::sensor {
struct NativeSensorPreview::State {
    native::Context context;
    std::unique_ptr<native::Scene> scene;
    std::unique_ptr<native::Trace> trace;
    std::unique_ptr<native::Camera> camera;
    VkQueryPool timings{};
    double period=0.;
    std::vector<float> skyCache;
    float pixelAngle=0;
    ~State(){if(timings)vkDestroyQueryPool(context.host->vk(),timings,nullptr);}
    float* uniforms() {
        if(!camera)throw std::logic_error("configure sensor preview before use");
        return camera->band.mapped<float>();
    }
    void read(const native::Image& image,std::vector<float>& out) {
        out.resize(size_t(image.size.width)*image.size.height*4);
        context.readbackBatch({image.read(out.data(),out.size()*sizeof(float))});
    }
};
NativeSensorPreview::NativeSensorPreview(SensorDevicePtr device):state_(std::make_unique<State>()) {
    state_->context.initialize(false,std::move(device));
    const auto& host=state_->context.host;
    uint32_t n=0;
    vkGetPhysicalDeviceQueueFamilyProperties(host->physical(),&n,nullptr);
    std::vector<VkQueueFamilyProperties> families(n);
    vkGetPhysicalDeviceQueueFamilyProperties(host->physical(),&n,families.data());
    if(families.at(host->queueFamily()).timestampValidBits==64) {
        VkPhysicalDeviceProperties props;
        vkGetPhysicalDeviceProperties(host->physical(),&props);
        state_->period=props.limits.timestampPeriod*1e-6;
        VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,nullptr,0,VK_QUERY_TYPE_TIMESTAMP,10};
        if(vkCreateQueryPool(host->vk(),&ci,nullptr,&state_->timings)!=VK_SUCCESS)
            throw std::runtime_error("sensor preview timestamp pool");
    }
}
NativeSensorPreview::~NativeSensorPreview()=default;
void NativeSensorPreview::rebuild(const SensorProfile& profile,const std::vector<SceneInstance>& instances,
        const std::vector<RadarMaterial>& materials,const SensorTextures& textures) {
    auto& s=*state_;
    auto scene=std::make_unique<native::Scene>(s.context,instances,materials,&textures,s.scene.get());
    auto trace=std::make_unique<native::Trace>(*scene,VkExtent2D{profile.width,profile.height});
    GpuSensorSpec spec;
    spec.profile=profile;
    auto camera=std::make_unique<native::Camera>(*trace,spec,true);
    s.camera=std::move(camera);
    s.trace=std::move(trace);
    s.scene=std::move(scene);
    s.skyCache.clear();
    s.pixelAngle=glm::radians(profile.fov_deg)/std::max(profile.width,1u);
}
bool NativeSensorPreview::rebindCamera(const SensorProfile& profile) {
    auto& s=*state_;
    if(!s.trace||s.trace->size.width!=profile.width||s.trace->size.height!=profile.height)return false;
    GpuSensorSpec spec;
    spec.profile=profile;
    // Preview submissions have completed before render() returns. Build the
    // replacement first so an exception leaves the old camera valid.
    s.camera=std::make_unique<native::Camera>(*s.trace,spec,true);
    s.skyCache.clear();
    s.pixelAngle=glm::radians(profile.fov_deg)/std::max(profile.width,1u);
    return true;
}
void NativeSensorPreview::setTransforms(const std::vector<glm::dmat4>& poses,const std::vector<bool>& visible) {
    state_->scene->setTransforms(poses,visible);
}
void NativeSensorPreview::setSensorView(const glm::dmat4& projection,const glm::dmat4& matrix,const glm::dvec3& eye,
        double nearZ,double farZ,double fov,double aspect) {
    state_->trace->setSensorView(projection,matrix);
    state_->camera->setSensorView(projection,matrix,eye,nearZ,farZ,fov,aspect);
}
void NativeSensorPreview::setEnv(const EnvAnswer& env){state_->camera->setEnv(env);}
void NativeSensorPreview::updateSkyMap(std::span<const float> data) {
    auto& s=*state_;
    if(!std::equal(data.begin(),data.end(),s.skyCache.begin(),s.skyCache.end())) {
        s.context.initializeImage(s.camera->sky,data.data(),data.size_bytes());
        s.skyCache.assign(data.begin(),data.end());
    }
    s.camera->env.mapped<float>()[3]=1.f;
}
void NativeSensorPreview::render(float seed) {
    auto& s=*state_;
    s.camera->setFrameSeed(seed);
    s.context.execute([&](auto cb){s.camera->record(cb,ProductStage::Image,false,false,s.timings);});
}
std::vector<double> NativeSensorPreview::gpuStageMilliseconds()const {
    auto& s=*state_;
    if(!s.timings)return {};
    uint64_t ticks[10]{};
    if(vkGetQueryPoolResults(s.context.host->vk(),s.timings,0,10,sizeof(ticks),ticks,sizeof(uint64_t),VK_QUERY_RESULT_64_BIT)!=VK_SUCCESS)return {};
    std::vector<double> times;
    for(int i=0;i<10;i+=2)times.push_back((ticks[i+1]-ticks[i])*s.period);
    return times;
}
void NativeSensorPreview::read(ProductStage stage,std::vector<float>& out){state_->read(state_->camera->stage(stage),out);}
bool NativeSensorPreview::readWindow(std::array<float,4>& out) {
    if(!state_->camera->bounds)return false;
    state_->context.readbackBatch({state_->camera->bounds->read(out.data(),sizeof(out))});
    return true;
}
bool NativeSensorPreview::readLongRaw(std::vector<float>& out) {
    if(!state_->camera->exposure)return false;
    state_->read(*state_->camera->exposure,out);
    return true;
}
void NativeSensorPreview::setOceanFoam(const float* deposits,uint32_t count,float seconds,float currentX,float currentZ) {
    float* data=state_->uniforms();
    if(count>192||(!deposits&&count))throw std::invalid_argument("invalid ocean foam table");
    data[1400]=float(count);data[1401]=seconds;
    data[1402]=currentX;data[1403]=currentZ;
    if(count)std::copy_n(deposits,count*12,data+1404);
}
void NativeSensorPreview::setExhaustMedia(const float* media,uint32_t count) {
    float* data=state_->uniforms();
    if(count>16||(!media&&count))throw std::invalid_argument("invalid exhaust medium table");
    data[1140]=float(count);
    if(count)std::copy_n(media,count*16,data+1144);
}
void NativeSensorPreview::setNativeCloudField(const float* transform,const float* objects,uint32_t count) {
    float* data=state_->uniforms();
    if(count>64)throw std::invalid_argument("too many native cloud objects");
    if(!transform||(count&&!objects))throw std::invalid_argument("missing native cloud data");
    std::copy_n(transform,16,data+96);
    data[112]=float(count);data[115]=1;
    if(count)std::copy_n(objects,count*16,data+116);
}
void NativeSensorPreview::setCloudVolume(float baseM, float topM, float coverage, float density,
                            float windX, float windZ, float windSpeed, float timeSec,
                            float cloudEmitL, float strength, float cloudType) {
    float* data=state_->uniforms();
    data[6] = baseM;
    data[7] = strength;
    data[8] = topM;
    data[9] = coverage;
    data[10] = density;
    data[11] = windSpeed;
    data[12] = windX;
    data[13] = windZ;
    data[14] = timeSec;
    data[15] = cloudEmitL;
    data[88] = cloudType;   // r10: shader 云型参数表索引 (band5.x)
}
void NativeSensorPreview::setSceneOceanSpectrum(const float* harmonics,uint32_t count,float seconds,float windSpeed) {
    float* data=state_->uniforms();
    if(count>16 || (count&&!harmonics))throw std::invalid_argument("invalid scene ocean spectrum");
    for(uint32_t i=0;i<16;++i) {
        const float* h=i<count?harmonics+6*i:nullptr;
        for(int j=0;j<4;++j)data[16+4*i+j]=h?h[j]:0;
        data[3716+4*i]=h?h[4]:0;
        data[3717+4*i]=h?h[5]:0;
    }
    data[3780]=float(count);data[3781]=seconds;
    data[3782]=std::max(0.f,windSpeed);data[3783]=1;
    data[82]=state_->pixelAngle;
}
void NativeSensorPreview::setSceneOceanWakes(const float* packets,uint32_t count) {
    float* data=state_->uniforms();
    if(count>24 || (count&&!packets))throw std::invalid_argument("invalid scene ocean wakes");
    data[3718]=float(count);
    if(count)std::memcpy(&data[3792],packets,count*8*sizeof(float));
}
void NativeSensorPreview::setSpectralCloudReference(bool enabled) {
    float* data=state_->uniforms();
    data[3790]=enabled?1.f:0.f;
}
void NativeSensorPreview::setSpectralEnvironment(float airK,float lapseKPerM,float extinctionPerM,float scaleHeightM,float albedo) {
    float* data=state_->uniforms();
    if(!std::isfinite(airK)||airK<210||airK>330||!std::isfinite(lapseKPerM)||lapseKPerM<0||lapseKPerM>.02||
       !std::isfinite(extinctionPerM)||extinctionPerM<0||!std::isfinite(scaleHeightM)||scaleHeightM<=0||
       !std::isfinite(albedo)||albedo<0||albedo>1)throw std::invalid_argument("invalid spectral environment");
    const float values[8]={airK,lapseKPerM,extinctionPerM,scaleHeightM,1,albedo,data[3790],0};
    if(std::memcmp(&data[3784],values,sizeof(values))==0)return;
    std::memcpy(&data[3784],values,sizeof(values));
}
}
