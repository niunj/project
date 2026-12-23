#pragma once
#include "SensorAllocation.h"
#include "SensorReadback.h"
#include <rocky_env/GpuSensorRuntime.h>
#include <rocky_env/SensorAcceleration.h>
#include <rocky_env/SensorCloudSource.h>
#include <rocky_env/SensorSubmission.h>
#include <VulkanRayScene.h>
#include <tasks/GpuTaskRuntime.h>
#include <map>
#include <string_view>
#include <cstring>

namespace rockyenv::sensor::native {
using Binding=SensorDispatch::Binding;
using Inputs=std::vector<Binding>;
using Commands=std::function<void(VkCommandBuffer)>;
using Readback=SensorReadback::Source;
std::span<const uint32_t> kernel(std::string_view);
void synchronize(VkCommandBuffer);

struct Buffer {
    SensorAllocation allocation;
    VkDeviceSize bytes;
    Buffer(SensorDevicePtr,VkDeviceSize,bool host=true,bool uniform=false);
    Binding bind(uint32_t slot,bool uniform=false,uint32_t set=0) const;
    Readback read(void*,size_t) const;
    template<class T> T* mapped() const {return static_cast<T*>(allocation.mapped());}
};
struct Image {
    SensorAllocation allocation;
    VkExtent2D size;
    VkFormat format;
    uint32_t layers;
    Image(SensorDevicePtr,VkExtent2D,VkFormat=VK_FORMAT_R32G32B32A32_SFLOAT,uint32_t=1,bool array=false);
    Binding bind(uint32_t slot,VkSampler sampler={}) const;
    Readback read(void*,size_t) const;
};
struct Context {
    SensorDevicePtr host;
    std::unique_ptr<SensorSubmission> submit;
    SensorReadback staging;
    std::unique_ptr<vsgraysim::gpu_tasks::TaskRuntime> tasks;
    VkCommandPool pool{};
    VkCommandBuffer cmd{};
    VkSampler sampler{};
    std::string name;
    uint64_t serial=0;
    ~Context();
    void initialize(bool,SensorDevicePtr);
    const SensorDevicePtr& session()const{return host;}
    const std::string& deviceName()const{return name;}
    bool rayTracing()const{return host&&host->rayTracing();}
    bool radarSupported()const{return host&&host->sharedFloatAdd();}
    uint64_t executionSubmissions()const{return serial;}
    void executeBatch(std::span<const Commands>);
    void execute(const Commands& op){executeBatch({&op,1});}
    void readbackBatch(const std::vector<Readback>&);
    void initializeImage(Image&,const void* pixels=nullptr,size_t bytes=0);
};
struct Scene {
    Context& context;
    SensorDevicePtr owner;
    SceneResourceStats stats;
    std::unique_ptr<SensorAcceleration> acceleration;
    std::vector<GpuSceneInstance> packed;
    std::map<uint32_t,std::unique_ptr<Buffer>> geometry;
    std::unique_ptr<Buffer> spectral,radar,slots;
    std::shared_ptr<Image> atlas;
    SensorTextures textures;
    std::shared_ptr<SensorCloudSource> cloud;
    size_t count;
    Scene(Context&,const std::vector<SceneInstance>&,const std::vector<RadarMaterial>&,const SensorTextures*,const Scene*);
    void setTransforms(const std::vector<glm::dmat4>&,const std::vector<bool>&);
};
struct Trace {
    Scene& scene;
    VkExtent2D size;
    std::unique_ptr<Image> g[4];
    Buffer eye;
    std::array<glm::mat4,2> inverse;
    std::unique_ptr<SensorDispatch> pass;
    Trace(Scene&,VkExtent2D);
    void setSensorView(const glm::dmat4&,const glm::dmat4&);
    void record(VkCommandBuffer);
    void rows(VkCommandBuffer,vsgraysim::gpu_tasks::Strip) const;
};
struct Fullscreen {
    SensorDevicePtr host;
    VkRenderPass renderPass{};
    VkFramebuffer framebuffer{};
    VkExtent2D size;
    std::unique_ptr<SensorDispatch> pass;
    Fullscreen(Context&,Image&,std::string_view,const Inputs&,bool add=false,bool load=false);
    ~Fullscreen();
    void record(VkCommandBuffer) const;
};
struct Camera {
    Trace& trace;
    Buffer params,env,band,view;
    Image radiance,lut,sky,focal,raw,output;
    std::unique_ptr<Image> exposure,bounds,curve;
    std::unique_ptr<Buffer> bins;
    std::unique_ptr<SensorDispatch> shade,hist[3];
    std::unique_ptr<Fullscreen> optics,accumulate,detector,longDetector,agc,isp;
    Camera(Trace&,const GpuSensorSpec&,bool preview=false);
    void setEnv(const EnvAnswer&);
    void setFrameSeed(float seed){view.mapped<float>()[20]=seed;}
    void setSensorView(const glm::dmat4&,const glm::dmat4&,const glm::dvec3&,double,double,double,double);
    void record(VkCommandBuffer,ProductStage,bool next=false,bool readout=false,VkQueryPool timings={},bool traced=false);
    const Image& stage(ProductStage) const;
};
struct Radar {
    Trace& trace;
    RadarChainParams config;
    Buffer paramsBuffer;
    std::map<std::string,std::unique_ptr<Buffer>> buffers;
    std::vector<std::unique_ptr<SensorDispatch>> kernels;
    Commands clear,pulse,process,acquireOnly;
    glm::uvec4 reduce;
    uint32_t terrainCells=0;
    const RadarChainParams& params()const{return config;}
    Radar(Trace&,const RadarChainParams&);
    void selectPulse(int);
    void setPulseWeather(uint32_t,const PulseWeather&);
    void setPulses(const std::vector<glm::dvec3>&,bool,const std::vector<glm::dvec3>&,float,uint32_t);
    void queue(GpuMeasurementProduct&,std::vector<Readback>&);
};
}
