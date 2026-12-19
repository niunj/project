#include "SensorAllocation.h"
#include <rocky_env/SensorDispatch.h>
#include <rocky_env/SensorSky.h>
#include <fstream>
#include "SensorReadback.h"
#include <rocky_env/SensorSubmission.h>
#include <VulkanRayScene.h>
#include <vsgraysim/layer2_rt/RayTracingPipelineWrap.h>
#include <cstring>
#include <array>
#include <iostream>
#include <stdexcept>

using namespace rockyenv::sensor;
using vsgraysim::render::VulkanRayScene;
namespace {
void check(bool ok,const char* message) {
    if(!ok)throw std::runtime_error(message);
}
std::vector<uint32_t> loadShader(const char* path) {
    std::ifstream input(path,std::ios::binary|std::ios::ate);
    const auto bytes=input.tellg();
    check(bytes>0 && bytes%4==0,"invalid SPIR-V fixture");
    std::vector<uint32_t> shader(size_t(bytes)/4);
    input.seekg(0);
    check(bool(input.read(reinterpret_cast<char*>(shader.data()),bytes)),"read SPIR-V fixture");
    return shader;
}
struct RenderTarget {
    VkDevice device;
    VkRenderPass pass{};
    VkFramebuffer framebuffer{};
    ~RenderTarget() {
        if(framebuffer)vkDestroyFramebuffer(device,framebuffer,nullptr);
        if(pass)vkDestroyRenderPass(device,pass,nullptr);
    }
};
struct Pool {
    VkDevice device;
    VkCommandPool pool{};
    ~Pool(){if(pool)vkDestroyCommandPool(device,pool,nullptr);}
};
}
int main(int argc,char** argv) try {
    double day=0,night=0,sigma=0,sun=0;
    check(sampleSkyBand({45,1,30000},.38e-6,.50e-6,20,day,sigma,sun)&&day>0&&sigma>0&&sun>0,
          "missing visible sky without a viewer");
    check(sampleSkyBand({-20,0,30000},.38e-6,.50e-6,20,night,sigma,sun)&&night<day,
          "missing sky daylight response");
    auto host=SensorDevice::create();
    check(SensorDevice::create()->vk()==host->vk(),"compatible sensors should reuse the logical device");
    SensorSubmission queue(host);
    SensorReadback reader;
    SensorAllocation a(host),b(host),target(host);
    a.storage(16);
    b.storage(64);
    target.target({4,4},VK_FORMAT_R32_UINT,VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|
        VK_IMAGE_USAGE_TRANSFER_DST_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
    Pool pool{host->vk()};
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.queueFamilyIndex=host->queueFamily();
    check(vkCreateCommandPool(pool.device,&pi,nullptr,&pool.pool)==VK_SUCCESS,"create pool");
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,nullptr,
        pool.pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
    VkCommandBuffer cb{};
    check(vkAllocateCommandBuffers(pool.device,&alloc,&cb)==VK_SUCCESS,"allocate test commands");
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    check(vkBeginCommandBuffer(cb,&begin)==VK_SUCCESS,"begin test");
    vkCmdFillBuffer(cb,a.buffer(),0,16,17);
    vkCmdFillBuffer(cb,b.buffer(),0,64,42);
    VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    barrier.image=target.image();
    barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
    barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1};
    barrier.newLayout=VK_IMAGE_LAYOUT_GENERAL;
    barrier.dstAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_TRANSFER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
    VkClearColorValue color{};
    color.uint32[0]=91;
    vkCmdClearColorImage(cb,target.image(),VK_IMAGE_LAYOUT_GENERAL,&color,1,&barrier.subresourceRange);
    check(vkEndCommandBuffer(cb)==VK_SUCCESS,"end test");
    queue.run(cb);
    std::array<uint32_t,3> first{};
    std::array<uint32_t,16> second{},image{};
    std::array<SensorReadback::Source,3> reads{{
        {first.data(),sizeof(first),16,a.buffer()},
        {second.data(),sizeof(second),64,b.buffer()},
        {image.data(),sizeof(image),0,{},target.image(),VK_IMAGE_LAYOUT_GENERAL,
         barrier.subresourceRange,{4,4,1},VK_FORMAT_R32_UINT}}};
    for(int pass=0;pass<3;++pass) {
        first.fill(0);second.fill(0);image.fill(0);
        reader.copy(*host,queue,reads,30000000000ull);
        for(auto n:first)check(n==17,"unaligned batch member");
        for(auto n:second)check(n==42,"staging offset");
        for(auto n:image)check(n==91,"image layout and staging reuse");
    }
    reads[2].bytes-=4;
    bool rejected=false;
    try {reader.copy(*host,queue,reads,30000000000ull);}catch(const std::invalid_argument&){rejected=true;}
    check(rejected,"invalid image size not rejected");
    {
        const auto shader=loadShader(SENSOR_FIXTURE "comp.spv");
        SensorDispatch::Binding buffer{0,3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{b.buffer(),0,64}};
        SensorDispatch::Binding output{2,1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{},
                                      {VK_NULL_HANDLE,target.view(),VK_IMAGE_LAYOUT_GENERAL}};
        const std::array bindings{buffer,output};
        SensorDispatch pass(host,shader,bindings,4);
        bool duplicate=false;
        try {SensorDispatch invalid(host,shader,std::array{buffer,buffer},4);}
        catch(const std::invalid_argument&){duplicate=true;}
        check(duplicate,"duplicate descriptor binding accepted");
        reads[2].bytes=sizeof(image);
        for(uint32_t offset:{3u,41u}) {
            check(vkResetCommandPool(pool.device,pool.pool,0)==VK_SUCCESS,"reset native sensor commands");
            check(vkBeginCommandBuffer(cb,&begin)==VK_SUCCESS,"begin native dispatch");
            VkMemoryBarrier sync{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
            sync.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;
            sync.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT;
            vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                                 0,1,&sync,0,nullptr,0,nullptr);
            pass.record(cb,{1,1,1},std::as_bytes(std::span(&offset,1)));
            check(vkEndCommandBuffer(cb)==VK_SUCCESS,"end native dispatch");
            queue.run(cb);
            reader.copy(*host,queue,reads,30000000000ull);
            for(auto n:image)check(n==42+offset,"native set 2 image, buffer or push update diverged");
        }
    }
    {
        RenderTarget rt{host->vk()};
        VkAttachmentDescription color{};
        color.format=VK_FORMAT_R32_UINT;color.samples=VK_SAMPLE_COUNT_1_BIT;
        color.loadOp=VK_ATTACHMENT_LOAD_OP_DONT_CARE;color.storeOp=VK_ATTACHMENT_STORE_OP_STORE;
        color.initialLayout=color.finalLayout=VK_IMAGE_LAYOUT_GENERAL;
        const VkAttachmentReference ref{0,VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.colorAttachmentCount=1;sub.pColorAttachments=&ref;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount=1;rp.pAttachments=&color;rp.subpassCount=1;rp.pSubpasses=&sub;
        check(vkCreateRenderPass(rt.device,&rp,nullptr,&rt.pass)==VK_SUCCESS,"sensor render pass");
        const auto view=target.view();
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass=rt.pass;fb.attachmentCount=1;fb.pAttachments=&view;fb.width=fb.height=4;fb.layers=1;
        check(vkCreateFramebuffer(rt.device,&fb,nullptr,&rt.framebuffer)==VK_SUCCESS,"sensor framebuffer");
        const auto vs=loadShader(SENSOR_FIXTURE "vert.spv"),fs=loadShader(SENSOR_FIXTURE "frag.spv");
        SensorDispatch::Graphics info{rt.pass,VK_SAMPLE_COUNT_1_BIT,{4,4},false,false,vs,fs};
        SensorDispatch::Binding storage{0,3,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{b.buffer(),0,64}};
        SensorDispatch graphics(host,info,std::span(&storage,1));
        check(vkResetCommandPool(pool.device,pool.pool,0)==VK_SUCCESS,"reset sensor graphics commands");
        check(vkBeginCommandBuffer(cb,&begin)==VK_SUCCESS,"begin native graphics");
        VkMemoryBarrier sync{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        sync.srcAccessMask=VK_ACCESS_MEMORY_WRITE_BIT|VK_ACCESS_MEMORY_READ_BIT;
        sync.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT|VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
            0,1,&sync,0,nullptr,0,nullptr);
        VkRenderPassBeginInfo start{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        start.renderPass=rt.pass;start.framebuffer=rt.framebuffer;start.renderArea.extent={4,4};
        vkCmdBeginRenderPass(cb,&start,VK_SUBPASS_CONTENTS_INLINE);
        graphics.recordGraphics(cb);
        vkCmdEndRenderPass(cb);
        check(vkEndCommandBuffer(cb)==VK_SUCCESS,"end native graphics");
        queue.run(cb);
        reader.copy(*host,queue,reads,30000000000ull);
        for(uint32_t i=0;i<image.size();++i)check(image[i]==42+i,"sensor graphics binding mismatch");
    }
    if(host->rayTracing()) {
        const std::array<float,9> points{0,0,0,1,0,0,0,1,0};
        const std::array<uint32_t,3> indices{0,1,2};
        VulkanRayScene::Input mesh{std::as_bytes(std::span(points)),indices};
        for(int i=0;i<3;++i)mesh.instance.transform.matrix[i][i]=1;
        mesh.instance.mask=255;
        auto build=[&]{
            return std::make_unique<VulkanRayScene>(host->physical(),host->vk(),host,host->queueFamily(),
                [&](auto cmd){queue.run(cmd);},std::span(&mesh,1));
        };
        auto scene=build();
        mesh.reuse=scene->mesh(0);
        mesh.xyz={};mesh.indices={};
        scene.reset();
        std::shared_ptr<VulkanRayScene> next=build();
        check(next->mesh(0)==mesh.reuse,"BLAS lifetime across revisions");
        mesh.instance.transform.matrix[0][3]=3;
        next->setPose(0,mesh.instance.transform,false);
        check(vkResetCommandPool(pool.device,pool.pool,0)==VK_SUCCESS,"reset test");
        check(vkBeginCommandBuffer(cb,&begin)==VK_SUCCESS,"begin refit");
        next->recordRefit(cb);
        check(vkEndCommandBuffer(cb)==VK_SUCCESS,"end refit");
        queue.run(cb);
        // Exercise the second consumer of the exact same TLAS without any
        // scene-graph library. The masked triangle makes this a miss.
        check(argc==2,"expected compiled Vulkan shader directory");
        struct Bindings {
            SensorAllocation camera,ids,color;
            explicit Bindings(SensorDevicePtr d):camera(d),ids(d),color(d){}
        };
        auto bindings=std::make_shared<Bindings>(host);
        bindings->camera.storage(144,true);
        bindings->ids.storage(4,true);
        std::memset(bindings->camera.mapped(),0,144);
        const uint32_t size[3]={1,1,1};
        std::memcpy(static_cast<char*>(bindings->camera.mapped())+128,size,sizeof(size));
        *static_cast<uint32_t*>(bindings->ids.mapped())=71;
        bindings->color.target({1,1},VK_FORMAT_R32G32B32A32_SFLOAT,VK_IMAGE_USAGE_STORAGE_BIT,VK_IMAGE_ASPECT_COLOR_BIT);
        check(vkResetCommandPool(pool.device,pool.pool,0)==VK_SUCCESS,"reset for output");
        check(vkBeginCommandBuffer(cb,&begin)==VK_SUCCESS,"begin output");
        barrier.image=bindings->color.image();
        barrier.dstAccessMask=VK_ACCESS_SHADER_WRITE_BIT;
        vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,VK_PIPELINE_STAGE_RAY_TRACING_SHADER_BIT_KHR,
                             0,0,nullptr,0,nullptr,1,&barrier);
        check(vkEndCommandBuffer(cb)==VK_SUCCESS,"end output");
        queue.run(cb);
        vsgraysim::RayTracingPipelineWrap dispatch;
        vsgraysim::RTPipelineDescriptor desc{};
        desc.scene=next;
        desc.sensorDevice=host;
        desc.width=desc.height=1;
        desc.shader_dir=argv[1];
        check(!dispatch.initialise(desc),"missing bindings were accepted");
        desc.camera={bindings->camera.buffer(),0,144};
        desc.sensorIds={bindings->ids.buffer(),0,4};
        desc.output=bindings->color.view();
        desc.bindingLease=bindings;
        check(dispatch.initialise(desc)&&dispatch.isRTAvailable(),"native trace pipeline initialization");
        next.reset();bindings.reset();desc={};
        dispatch.uploadGeoPhys({{}});
        dispatch.uploadAtmosphere({{}});
        dispatch.uploadBandMap({{}});
        dispatch.uploadRoutes({{}});
        dispatch.uploadApertures({{}});
        vsgraysim::RayTracingPipelineWrap::TracePush push{};
        push.flags=3;
        push.direction[2]=1;
        push.wavelength=1;
        dispatch.trace(push);
        const auto results=dispatch.readbackScatterPoints();
        check(!results.empty()&&results.front().tx_sensor_id==71,"trace submission or scatter readback failed");
    }
    std::cout<<"PASS: standalone sensor submission and mixed readback, timeline="<<host->timeline()
             <<" hardwareRT="<<host->rayTracing()<<'\n';
} catch(const std::exception& e) {std::cerr<<e.what()<<'\n';return 1;}
