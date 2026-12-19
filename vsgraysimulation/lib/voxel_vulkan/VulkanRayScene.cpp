#include "VulkanRayScene.h"
#include "VoxelGpuAllocator.h"
#include "VulkanPipelineCache.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace vsgraysim::render {
namespace {
void check(VkResult r,const char* what) {
    if(r!=VK_SUCCESS)throw std::runtime_error(std::string(what)+" failed: "+std::to_string(r));
}
template<class T> T load(VkDevice d,const char* name) {
    auto fn=reinterpret_cast<T>(vkGetDeviceProcAddr(d,name));
    if(!fn)throw std::runtime_error(std::string("missing ")+name);
    return fn;
}
VkDeviceSize alignUp(VkDeviceSize n,VkDeviceSize a){return (n+a-1)&~(a-1);}
struct Buffer {
    VkDevice device{};
    VkBuffer handle{};
    VkDeviceAddress address{};
    VoxelGpuAllocator::Slice memory;
    Buffer()=default;
    Buffer(const Buffer&)=delete;
    ~Buffer(){if(handle)vkDestroyBuffer(device,handle,nullptr);}
    void init(VkPhysicalDevice gpu,VkDevice d,VkDeviceSize size,VkBufferUsageFlags usage,bool host=false) {
        device=d;
        VkBufferCreateInfo ci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        ci.size=size;
        ci.usage=usage|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
        check(vkCreateBuffer(d,&ci,nullptr,&handle),"create ray buffer");
        VkMemoryRequirements req{};
        vkGetBufferMemoryRequirements(d,handle,&req);
        VkPhysicalDeviceMemoryProperties types{};
        vkGetPhysicalDeviceMemoryProperties(gpu,&types);
        const VkMemoryPropertyFlags flags=host ?
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT:VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
        for(uint32_t i=0;i<types.memoryTypeCount;++i) {
            if((req.memoryTypeBits&(1u<<i))&&(types.memoryTypes[i].propertyFlags&flags)==flags) {
                memory=VoxelGpuAllocator::bindAddressBuffer(d,handle,i,host);
                break;
            }
        }
        if(!memory.memory)throw std::runtime_error("no compatible ray buffer memory");
        VkBufferDeviceAddressInfo info{VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,nullptr,handle};
        address=load<PFN_vkGetBufferDeviceAddressKHR>(d,"vkGetBufferDeviceAddressKHR")(d,&info);
        if(!address)throw std::runtime_error("null ray buffer address");
    }
};
struct Functions {
    VkDevice d;
    PFN_vkCreateAccelerationStructureKHR create=load<PFN_vkCreateAccelerationStructureKHR>(d,"vkCreateAccelerationStructureKHR");
    PFN_vkDestroyAccelerationStructureKHR destroy=load<PFN_vkDestroyAccelerationStructureKHR>(d,"vkDestroyAccelerationStructureKHR");
    PFN_vkGetAccelerationStructureBuildSizesKHR sizes=load<PFN_vkGetAccelerationStructureBuildSizesKHR>(d,"vkGetAccelerationStructureBuildSizesKHR");
    PFN_vkGetAccelerationStructureDeviceAddressKHR address=load<PFN_vkGetAccelerationStructureDeviceAddressKHR>(d,"vkGetAccelerationStructureDeviceAddressKHR");
    PFN_vkCmdBuildAccelerationStructuresKHR build=load<PFN_vkCmdBuildAccelerationStructuresKHR>(d,"vkCmdBuildAccelerationStructuresKHR");
};
struct Structure {
    Buffer storage;
    VkAccelerationStructureKHR handle{};
    PFN_vkDestroyAccelerationStructureKHR destroy{};
    VkDeviceAddress address{};
    ~Structure(){if(handle)destroy(storage.device,handle,nullptr);}
};
struct Build {
    VkAccelerationStructureGeometryKHR geom{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
    VkAccelerationStructureBuildRangeInfoKHR range{};
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    VkAccelerationStructureBuildSizesInfoKHR prepare(const Functions& f,VkPhysicalDevice gpu,Structure& dst) {
        const bool top=geom.geometryType==VK_GEOMETRY_TYPE_INSTANCES_KHR;
        info.type=top?VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR:VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
        info.flags=VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
        if(top)info.flags|=VK_BUILD_ACCELERATION_STRUCTURE_ALLOW_UPDATE_BIT_KHR;
        info.geometryCount=1;
        info.pGeometries=&geom;
        VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
        f.sizes(f.d,VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR,&info,&range.primitiveCount,&sizes);
        dst.storage.init(gpu,f.d,sizes.accelerationStructureSize,VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR);
        VkAccelerationStructureCreateInfoKHR ci{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
        ci.type=info.type;
        ci.buffer=dst.storage.handle;
        ci.size=sizes.accelerationStructureSize;
        dst.destroy=f.destroy;
        check(f.create(f.d,&ci,nullptr,&dst.handle),"create ray structure");
        VkAccelerationStructureDeviceAddressInfoKHR ai{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
        ai.accelerationStructure=dst.handle;
        dst.address=f.address(f.d,&ai);
        if(!dst.address)throw std::runtime_error("null ray structure address");
        info.dstAccelerationStructure=dst.handle;
        return sizes;
    }
    void record(const Functions& f,VkCommandBuffer cmd,VkDeviceAddress scratch,bool refit=false) const {
        auto args=info;
        args.pGeometries=&geom;
        args.mode=refit?VK_BUILD_ACCELERATION_STRUCTURE_MODE_UPDATE_KHR:VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
        args.srcAccelerationStructure=refit?info.dstAccelerationStructure:VK_NULL_HANDLE;
        args.scratchData.deviceAddress=scratch;
        const auto* ranges=&range;
        f.build(cmd,1,&args,&ranges);
    }
};
void barrier(VkCommandBuffer cb) {
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT|VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR|
        VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR;
    b.dstAccessMask=VK_ACCESS_ACCELERATION_STRUCTURE_READ_BIT_KHR|VK_ACCESS_ACCELERATION_STRUCTURE_WRITE_BIT_KHR;
    constexpr auto stages=VK_PIPELINE_STAGE_ACCELERATION_STRUCTURE_BUILD_BIT_KHR|VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR;
    vkCmdPipelineBarrier(cb,stages|VK_PIPELINE_STAGE_HOST_BIT,stages,0,1,&b,0,nullptr,0,nullptr);
}
struct BuildCommands {
    VkDevice device;
    VkCommandPool pool{};

    ~BuildCommands(){
        if(pool)vkDestroyCommandPool(device,pool,nullptr);

    }
    VkCommandBuffer begin(uint32_t family) {
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,nullptr,VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,family};
        check(vkCreateCommandPool(device,&poolInfo,nullptr,&pool),"create build pool");
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,nullptr,pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
        VkCommandBuffer cb{};
        check(vkAllocateCommandBuffers(device,&alloc,&cb),"allocate build commands");
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,nullptr,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
        check(vkBeginCommandBuffer(cb,&begin),"begin ray build");
        return cb;
    }
};
}
struct VulkanRayScene::Mesh {
    std::shared_ptr<const void> owner;
    Structure bottom;
};
struct VulkanRayScene::State {
    std::shared_ptr<const void> owner;
    Functions f;
    std::vector<std::shared_ptr<const Mesh>> meshes;
    Buffer instances,scratch;
    Structure top;
    Build build;
    VkDeviceAddress refitAddress{};
    State(VkDevice d,std::shared_ptr<const void> lease):owner(std::move(lease)),f{d}{}
};
VulkanRayScene::~VulkanRayScene()=default;
VulkanRayScene::VulkanRayScene(VkPhysicalDevice gpu,VkDevice device,std::shared_ptr<const void> lease,
                             uint32_t family,const std::function<void(VkCommandBuffer)>& submitAndWait,std::span<const Input> inputs)
    :s(std::make_unique<State>(device,std::move(lease))) {
    if(!s->owner||!submitAndWait||inputs.empty()||inputs.size()>UINT32_MAX)throw std::invalid_argument("invalid ray scene");
    VkPhysicalDeviceAccelerationStructurePropertiesKHR props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ACCELERATION_STRUCTURE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&props};
    vkGetPhysicalDeviceProperties2(gpu,&properties);
    const auto alignment=props.minAccelerationStructureScratchOffsetAlignment;
    if(inputs.size()>props.maxInstanceCount)throw std::length_error("too many ray instances");
    VkDeviceSize bytes=0;
    for(const auto& input:inputs) {
        if(input.reuse) {
            if(input.reuse->bottom.storage.device!=device)throw std::invalid_argument("BLAS from another device");
            continue;
        }
        if(input.xyz.empty()||input.xyz.size()%12||input.xyz.size()/12>UINT32_MAX||
           input.indices.empty()||input.indices.size()%3||input.indices.size()/3>std::min<uint64_t>(UINT32_MAX,props.maxPrimitiveCount))
            throw std::invalid_argument("invalid ray mesh layout");
        const auto vertices=input.xyz.size()/12;
        if(std::any_of(input.indices.begin(),input.indices.end(),[vertices](uint32_t i){return i>=vertices;}))
            throw std::out_of_range("ray mesh vertex index");
        bytes+=input.xyz.size()+input.indices.size_bytes();
    }
    constexpr auto usage=VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR;
    Buffer host;
    if(bytes)host.init(gpu,device,bytes,usage,true);
    s->instances.init(gpu,device,inputs.size()*sizeof(VkAccelerationStructureInstanceKHR),usage,true);
    std::vector<Build> builds;
    builds.reserve(inputs.size());
    VkDeviceSize cursor=0,scratchSize=0;
    for(const auto& input:inputs) {
        if(input.reuse)s->meshes.push_back(input.reuse);
        else {
            auto mesh=std::make_shared<Mesh>();
            mesh->owner=s->owner;
            auto& b=builds.emplace_back();
            b.geom.geometryType=VK_GEOMETRY_TYPE_TRIANGLES_KHR;
            b.geom.flags=VK_GEOMETRY_OPAQUE_BIT_KHR;
            auto& t=b.geom.geometry.triangles;
            t.sType=VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR;
            t.vertexFormat=VK_FORMAT_R32G32B32_SFLOAT;
            t.vertexStride=12;
            t.maxVertex=uint32_t(input.xyz.size()/12-1);
            t.vertexData.deviceAddress=host.address+cursor;
            t.indexType=VK_INDEX_TYPE_UINT32;
            t.indexData.deviceAddress=t.vertexData.deviceAddress+input.xyz.size();
            auto* dst=static_cast<std::byte*>(host.memory.mapped)+cursor;
            std::memcpy(dst,input.xyz.data(),input.xyz.size());
            std::memcpy(dst+input.xyz.size(),input.indices.data(),input.indices.size_bytes());
            cursor+=input.xyz.size()+input.indices.size_bytes();
            b.range.primitiveCount=uint32_t(input.indices.size()/3);
            scratchSize=std::max(scratchSize,b.prepare(s->f,gpu,mesh->bottom).buildScratchSize);
            s->meshes.push_back(std::move(mesh));
        }
        auto entry=input.instance;
        entry.accelerationStructureReference=s->meshes.back()->bottom.address;
        static_cast<VkAccelerationStructureInstanceKHR*>(s->instances.memory.mapped)[s->meshes.size()-1]=entry;
    }
    auto& top=s->build;
    top.geom.geometryType=VK_GEOMETRY_TYPE_INSTANCES_KHR;
    top.geom.geometry.instances.sType=VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR;
    top.geom.geometry.instances.data.deviceAddress=s->instances.address;
    top.range.primitiveCount=uint32_t(inputs.size());
    auto sizes=top.prepare(s->f,gpu,s->top);
    s->scratch.init(gpu,device,std::max(sizes.updateScratchSize,sizes.buildScratchSize)+alignment,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
    s->refitAddress=alignUp(s->scratch.address,alignment);
    Buffer temporary;
    auto scratch=s->refitAddress;
    if(scratchSize>std::max(sizes.updateScratchSize,sizes.buildScratchSize)) {
        temporary.init(gpu,device,scratchSize+alignment,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        scratch=alignUp(temporary.address,alignment);
    }
    BuildCommands commands{device};
    auto cb=commands.begin(family);
    // Serial reuse bounds peak scratch memory to the largest changed BLAS.
    for(const auto& b:builds){barrier(cb);b.record(s->f,cb,scratch);}
    barrier(cb);
    top.record(s->f,cb,s->refitAddress);
    barrier(cb);
    check(vkEndCommandBuffer(cb),"end ray build");
    submitAndWait(cb);
}
std::shared_ptr<const VulkanRayScene::Mesh> VulkanRayScene::mesh(size_t index) const {return s->meshes.at(index);}
VkDevice VulkanRayScene::device() const {return s->f.d;}
VkAccelerationStructureKHR VulkanRayScene::handle() const {return s->top.handle;}
void VulkanRayScene::setPose(size_t index,const VkTransformMatrixKHR& transform,bool visible) {
    if(index>=s->meshes.size())throw std::out_of_range("ray instance");
    auto& entry=static_cast<VkAccelerationStructureInstanceKHR*>(s->instances.memory.mapped)[index];
    entry.transform=transform;
    entry.mask=visible?255:0;
}
void VulkanRayScene::recordRefit(VkCommandBuffer cb) const {
    barrier(cb);
    s->build.record(s->f,cb,s->refitAddress,true);
    barrier(cb);
}
struct VulkanRayKernel::State {
    VkDevice device{};
    Buffer table;
    VkPipeline pipeline{};
    VkStridedDeviceAddressRegionKHR regions[4]{};
    PFN_vkCmdTraceRaysKHR trace{};
    ~State(){if(pipeline)vkDestroyPipeline(device,pipeline,nullptr);}
};
VulkanRayKernel::~VulkanRayKernel()=default;
VulkanRayKernel::VulkanRayKernel(VkPhysicalDevice gpu,VkDevice device,VkPipelineLayout layout,
                               const std::array<std::span<const uint32_t>,3>& shaders)
    :s(std::make_unique<State>()) {
    s->device=device;
    s->trace=load<PFN_vkCmdTraceRaysKHR>(device,"vkCmdTraceRaysKHR");
    auto create=load<PFN_vkCreateRayTracingPipelinesKHR>(device,"vkCreateRayTracingPipelinesKHR");
    auto handles=load<PFN_vkGetRayTracingShaderGroupHandlesKHR>(device,"vkGetRayTracingShaderGroupHandlesKHR");
    VkPhysicalDeviceRayTracingPipelinePropertiesKHR props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RAY_TRACING_PIPELINE_PROPERTIES_KHR};
    VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&props};
    vkGetPhysicalDeviceProperties2(gpu,&properties);
    constexpr VkShaderStageFlagBits bits[]={VK_SHADER_STAGE_RAYGEN_BIT_KHR,VK_SHADER_STAGE_MISS_BIT_KHR,VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR};
    struct Modules {
        VkDevice device;
        VkPipelineShaderStageCreateInfo stages[3]{};
        ~Modules(){for(auto& stage:stages)if(stage.module)vkDestroyShaderModule(device,stage.module,nullptr);}
    } modules{device};
    VkRayTracingShaderGroupCreateInfoKHR groups[3]{};
    for(unsigned i=0;i<3;++i) {
        if(shaders[i].empty())throw std::invalid_argument("empty ray shader");
        auto& stage=modules.stages[i];
        stage.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.stage=bits[i];
        stage.pName="main";
        VkShaderModuleCreateInfo code{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        code.codeSize=shaders[i].size_bytes();
        code.pCode=shaders[i].data();
        check(vkCreateShaderModule(device,&code,nullptr,&stage.module),"create ray shader");
        auto& g=groups[i];
        g.sType=VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR;
        g.type=i==2?VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR:VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
        g.generalShader=i==2?VK_SHADER_UNUSED_KHR:i;
        g.closestHitShader=i==2?i:VK_SHADER_UNUSED_KHR;
        g.anyHitShader=g.intersectionShader=VK_SHADER_UNUSED_KHR;
    }
    VkRayTracingPipelineCreateInfoKHR ci{VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR};
    ci.layout=layout;
    ci.stageCount=ci.groupCount=3;
    ci.pStages=modules.stages;
    ci.pGroups=groups;
    ci.maxPipelineRayRecursionDepth=1;
    check(create(device,VK_NULL_HANDLE,detail::pipelineCache(device),1,&ci,nullptr,&s->pipeline),"create ray pipeline");
    const auto bytes=props.shaderGroupHandleSize;
    const auto stride=alignUp(bytes,props.shaderGroupHandleAlignment);
    const auto base=props.shaderGroupBaseAlignment;
    const auto separation=alignUp(stride,base);
    if(stride>props.maxShaderGroupStride)throw std::length_error("shader record stride exceeds device limit");
    std::vector<std::byte> raw(3*bytes);
    check(handles(device,s->pipeline,0,3,raw.size(),raw.data()),"read ray shader handles");
    s->table.init(gpu,device,base+3*separation,VK_BUFFER_USAGE_SHADER_BINDING_TABLE_BIT_KHR,true);
    for(unsigned i=0;i<3;++i) {
        auto addr=alignUp(s->table.address,base)+i*separation;
        std::memcpy(static_cast<std::byte*>(s->table.memory.mapped)+(addr-s->table.address),raw.data()+i*bytes,bytes);
        s->regions[i]={addr,stride,stride};
    }
}
void VulkanRayKernel::trace(VkCommandBuffer cmd,uint32_t w,uint32_t h) const {
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_RAY_TRACING_KHR,s->pipeline);
    const auto* r=s->regions;
    s->trace(cmd,r,r+1,r+2,r+3,w,h,1);
}
}
