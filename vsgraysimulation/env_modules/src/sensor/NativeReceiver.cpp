#include "NativeReceiver.h"
#include <algorithm>

namespace rockyenv::sensor::native {
namespace {
void check(VkResult r) {
    if(r!=VK_SUCCESS)throw std::runtime_error("Vulkan receiver error "+std::to_string(r));
}
}
Buffer::Buffer(SensorDevicePtr host,VkDeviceSize n,bool map,bool uniform):allocation(host),bytes(n) {
    if(!n)throw std::invalid_argument("zero sensor buffer");
    allocation.storage(n,map,uniform?VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT:0);
    if(map)std::memset(allocation.mapped(),0,n);
}
Binding Buffer::bind(uint32_t slot,bool uniform,uint32_t set)const {
    return {set,slot,uniform?VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,{allocation.buffer(),0,bytes}};
}
Readback Buffer::read(void* dst,size_t n)const {return {dst,n,bytes,allocation.buffer()};}
Image::Image(SensorDevicePtr host,VkExtent2D extent,VkFormat fmt,uint32_t count,bool array):
    allocation(host),size(extent),format(fmt),layers(count) {
    VkImageUsageFlags usage=VK_IMAGE_USAGE_SAMPLED_BIT|VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if(fmt==VK_FORMAT_R32G32B32A32_SFLOAT)
        usage|=VK_IMAGE_USAGE_STORAGE_BIT|VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT|VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    allocation.target(size,fmt,usage,VK_IMAGE_ASPECT_COLOR_BIT,layers,array);
}
Binding Image::bind(uint32_t slot,VkSampler sampler) const {
    return {0,slot,sampler?VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,{},
            {sampler,allocation.view(),VK_IMAGE_LAYOUT_GENERAL}};
}
Readback Image::read(void* dst,size_t n) const {
    return {dst,n,size_t(size.width)*size.height*16,{},allocation.image(),VK_IMAGE_LAYOUT_GENERAL,
        {VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,1},{size.width,size.height,1},format};
}
void synchronize(VkCommandBuffer cmd) {
    VkMemoryBarrier barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_MEMORY_WRITE_BIT,
                            VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0,1,&barrier,0,nullptr,0,nullptr);
}
Context::~Context() {
    submit.reset();
    if(pool)vkDestroyCommandPool(host->vk(),pool,nullptr);
    if(sampler)vkDestroySampler(host->vk(),sampler,nullptr);
}
void Context::initialize(bool validation,SensorDevicePtr device) {
    host=device?device:SensorDevice::create(validation);
    VkPhysicalDeviceProperties props;
    vkGetPhysicalDeviceProperties(host->physical(),&props);
    name=props.deviceName;
    submit=std::make_unique<SensorSubmission>(host);
    tasks=host->taskRuntime();
    VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,nullptr,
        VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,host->queueFamily()};
    check(vkCreateCommandPool(host->vk(),&ci,nullptr,&pool));
    VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,nullptr,pool,VK_COMMAND_BUFFER_LEVEL_PRIMARY,1};
    check(vkAllocateCommandBuffers(host->vk(),&ai,&cmd));
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.minFilter=si.magFilter=VK_FILTER_LINEAR;
    si.addressModeU=si.addressModeV=si.addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    check(vkCreateSampler(host->vk(),&si,nullptr,&sampler));
}
void Context::executeBatch(std::span<const Commands> ops) {
    if(ops.empty())return;
    check(vkResetCommandBuffer(cmd,0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,nullptr,VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    check(vkBeginCommandBuffer(cmd,&bi));
    for(auto& op:ops)op(cmd);
    check(vkEndCommandBuffer(cmd));
    submit->run(cmd);
    ++serial;
}
void Context::readbackBatch(const std::vector<Readback>& reads) {
    if(!reads.empty())staging.copy(*host,*submit,reads,60000000000ull);
}
void Context::initializeImage(Image& image,const void* pixels,size_t bytes) {
    std::unique_ptr<Buffer> stagingBuffer;
    if(pixels) {
        if(bytes!=size_t(image.size.width)*image.size.height*image.layers*(image.format==VK_FORMAT_R32G32B32A32_SFLOAT?16:4))
            throw std::invalid_argument("invalid receiver texture byte count");
        stagingBuffer=std::make_unique<Buffer>(host,bytes);
        std::memcpy(stagingBuffer->allocation.mapped(),pixels,bytes);
    }
    execute([&](VkCommandBuffer cb) {
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.srcQueueFamilyIndex=barrier.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED;
        barrier.image=image.allocation.image();
        barrier.subresourceRange={VK_IMAGE_ASPECT_COLOR_BIT,0,1,0,image.layers};
        auto transition=[&](VkImageLayout layout,VkAccessFlags access) {
            barrier.dstAccessMask=access;
            barrier.newLayout=layout;
            vkCmdPipelineBarrier(cb,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
                0,0,nullptr,0,nullptr,1,&barrier);
            barrier.oldLayout=layout;
            barrier.srcAccessMask=access;
        };
        if(pixels) {
            transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,VK_ACCESS_TRANSFER_WRITE_BIT);
            VkBufferImageCopy copy{};
            copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,image.layers};
            copy.imageExtent={image.size.width,image.size.height,1};
            vkCmdCopyBufferToImage(cb,stagingBuffer->allocation.buffer(),barrier.image,barrier.newLayout,1,&copy);
        }
        transition(VK_IMAGE_LAYOUT_GENERAL,VK_ACCESS_MEMORY_READ_BIT|VK_ACCESS_MEMORY_WRITE_BIT);
    });
}
Fullscreen::Fullscreen(Context& ctx,Image& target,std::string_view shader,const Inputs& inputs,bool add,bool load):
    host(ctx.host),size(target.size) {
    VkAttachmentDescription attachment{0,target.format,VK_SAMPLE_COUNT_1_BIT,
        load?VK_ATTACHMENT_LOAD_OP_LOAD:VK_ATTACHMENT_LOAD_OP_CLEAR,VK_ATTACHMENT_STORE_OP_STORE,
        VK_ATTACHMENT_LOAD_OP_DONT_CARE,VK_ATTACHMENT_STORE_OP_DONT_CARE,VK_IMAGE_LAYOUT_GENERAL,VK_IMAGE_LAYOUT_GENERAL};
    VkAttachmentReference color{0,VK_IMAGE_LAYOUT_GENERAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint=VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount=1;
    subpass.pColorAttachments=&color;
    VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO,nullptr,0,1,&attachment,1,&subpass};
    check(vkCreateRenderPass(host->vk(),&ci,nullptr,&renderPass));
    try {
        const auto view=target.allocation.view();
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO,nullptr,0,renderPass,1,&view,size.width,size.height,1};
        check(vkCreateFramebuffer(host->vk(),&fi,nullptr,&framebuffer));
        pass=std::make_unique<SensorDispatch>(host,SensorDispatch::Graphics{renderPass,VK_SAMPLE_COUNT_1_BIT,
            size,false,add,kernel("sensor_chain.vert"),kernel(shader)},inputs);
    } catch(...) {
        vkDestroyFramebuffer(host->vk(),framebuffer,nullptr);
        vkDestroyRenderPass(host->vk(),renderPass,nullptr);
        throw;
    }
}
Fullscreen::~Fullscreen() {
    pass.reset();
    vkDestroyFramebuffer(host->vk(),framebuffer,nullptr);
    vkDestroyRenderPass(host->vk(),renderPass,nullptr);
}
void Fullscreen::record(VkCommandBuffer cb)const {
    VkClearValue clear{};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,nullptr,renderPass,framebuffer,{{0,0},size},1,&clear};
    vkCmdBeginRenderPass(cb,&bi,VK_SUBPASS_CONTENTS_INLINE);
    pass->recordGraphics(cb);
    vkCmdEndRenderPass(cb);
    synchronize(cb);
}

Scene::Scene(Context& ctx,const std::vector<SceneInstance>& source,const std::vector<RadarMaterial>& material,
             const SensorTextures* texSpec,const Scene* previous):context(ctx),owner(ctx.host),count(source.size()) {
    std::vector<SceneInstance> empty;
    if(!count) {
        auto mesh=std::make_shared<SensorMesh>();
        mesh->positions={{0,0,0},{1,0,0},{0,1,0}};
        mesh->thermal.resize(3);mesh->material.resize(3);mesh->indices={0,1,2};
        empty.push_back({"",mesh,glm::dmat4(1),false});
    }
    const auto& instances=count?source:empty;
    size_t nv=0,ni=0;
    for(const auto& i:instances) {
        if(!i.geometry)throw std::invalid_argument("missing sensor geometry");
        i.geometry->validate();
        nv+=i.geometry->positions.size();ni+=i.geometry->indices.size();
        if(nv>UINT32_MAX||ni>UINT32_MAX)throw std::overflow_error("sensor scene too large");
    }
    auto alloc=[&](uint32_t slot,size_t bytes) {
        geometry[slot]=std::make_unique<Buffer>(ctx.host,bytes);
        return geometry[slot]->mapped<std::byte>();
    };
    static_assert(sizeof(glm::vec3)==12);
    auto pos=alloc(3,nv*12),thermal=alloc(5,nv*8),mat=alloc(6,nv*4),uv=alloc(10,nv*8),
         slot=alloc(11,nv*4),normals=alloc(16,nv*16);
    auto indices=reinterpret_cast<uint32_t*>(alloc(4,ni*4));
    size_t base=0;
    for(auto& i:instances) {
        const auto& m=*i.geometry;
        auto copy=[&](std::byte* dst,const auto& values) {
            const size_t stride=sizeof(values[0]);
            if(!values.empty())std::memcpy(dst+base*stride,values.data(),values.size()*stride);
        };
        copy(pos,m.positions);copy(thermal,m.thermal);copy(mat,m.material);copy(uv,m.uv);copy(slot,m.slot);copy(normals,m.normals);
        for(auto index:m.indices)*indices++=uint32_t(base)+index;
        base+=m.positions.size();
    }
    SensorAcceleration::Streams upload;
    acceleration=std::make_unique<SensorAcceleration>(ctx.host,instances,upload,stats,
        previous&&ctx.host==previous->owner?previous->acceleration.get():nullptr);
    if(!acceleration->rayScene()) {
        auto store=[&](uint32_t id,const auto& values) {
            const size_t bytes=sizeof(values[0])*values.size();
            std::memcpy(alloc(id,bytes),values.data(),bytes);
        };
        store(13,upload.nodes);store(14,upload.primitives);store(15,upload.instances);
        packed=std::move(upload.instances);
    }
    stats.geometryBuilds=1;
    const auto* materials=&material;
    const uint32_t nMats = materials ? std::max<uint32_t>(1, uint32_t(materials->size())) : 1;
    radar=std::make_unique<Buffer>(ctx.host,size_t(nMats)*12*sizeof(float));
    if (materials && !materials->empty()) {
        for (uint32_t m = 0; m < materials->size(); ++m) {
            const auto& r = (*materials)[m];
            float* d = radar->mapped<float>()+(uint32_t(m) * 12);
            d[0] = r.dielectric_real; d[1] = r.dielectric_imag;
            d[2] = r.sigma0_db;       d[3] = r.surface_rough;
            d[4] = float(r.rcs_lut_id);
            d[5] = float(r.dielectric_model);   // 批次4: 介电模型 0/1/2/3
            d[6] = r.terrain ? 1.f : 0.f;
        }
    } else {
        float* d = radar->mapped<float>()+(0);
        d[0] = 6.0f; d[1] = 0.0f; d[2] = -15.0f; d[3] = 0.3f;
        d[4] = -1.0f; d[5] = 0.0f;   // 模型 0 = 固定值
    }

    // 谱材质表 SSBO (批次1, 每材质 4 vec4, 与雷达材质表同序同数):
    //   a = (ρ_tv, ρ_swir, ε_mwir, ε_lwir)   b = (镜面强度, GGX 粗糙度, 水标记, 0); c/d = 热响应及热源
    // 推导规则 (0/负 = JSON 未指定):
    //   ε_band = eps_band > 0 ? eps_band : emissivity (单值镜像)
    //   ρ_band = rho_band > 0 ? rho_band : 1-ε_band (Kirchhoff, opaque 表面)
    //   水标记 (#4): dielectric_model==1 (海水 Debye 弛豫) → b.z=1, band_shade
    //   据此启用逐像素解析波法线/白沫 —— 非水材质恒 0 恒等退化。
    // 无表 → 单一缺省地形材质 (ε=0.92 → ρ_tv/swir=0.08, 朗伯)。
    {
        spectral=std::make_unique<Buffer>(ctx.host,size_t(nMats)*16*sizeof(float));
        const RadarMaterial defMat{};
        for (uint32_t m = 0; m < nMats; ++m) {
            const RadarMaterial& r = (materials && m < materials->size())
                                         ? (*materials)[m] : defMat;
            const float epsBase = r.emissivity > 0.0f ? r.emissivity : 0.90f;
            const float eMw = r.eps_mwir >= 0.0f ? r.eps_mwir : -1.0f;
            const float eLw = r.eps_lwir >= 0.0f ? r.eps_lwir : -1.0f;
            float* s = spectral->mapped<float>()+(uint32_t(m) * 16);
            s[0] = r.rho_tv >= 0.0f ? r.rho_tv : 1.0f - epsBase;
            s[1] = r.rho_swir >= 0.0f ? r.rho_swir : 1.0f - epsBase;
            s[2] = eMw;
            s[3] = eLw;
            s[4] = r.spec_strength;
            s[5] = r.spec_roughness;
            s[6] = (r.dielectric_model == 1) ? 1.0f : 0.0f;
            s[7] = 0.0f;
            std::copy(r.thermal_surface.begin(), r.thermal_surface.end(), s + 8);
            std::copy(r.thermal_source.begin(), r.thermal_source.end(), s + 12);
        }
    }
    if(texSpec)textures=*texSpec;
    if(textures.slotData.empty())textures.slotData.emplace_back(1,1,1,0);
    slots=std::make_unique<Buffer>(ctx.host,textures.slotData.size()*16);
    std::memcpy(slots->allocation.mapped(),textures.slotData.data(),slots->bytes);
    const auto& layers=textures.layers;
    if(!layers.empty()&&!layers.front())throw std::invalid_argument("missing sensor texture");
    VkExtent2D size=layers.empty()?VkExtent2D{1,1}:VkExtent2D{layers.front()->width,layers.front()->height};
    bool same=previous&&ctx.host==previous->owner&&previous->textures.layers.size()==layers.size();
    for(size_t i=0;i<layers.size();++i) {
        auto& l=layers[i];
        if(!l||!size.width||!size.height||l->width!=size.width||l->height!=size.height||
            l->pixels.size()!=size_t(size.width)*size.height)throw std::invalid_argument("invalid sensor texture size");
        if(same) {
            auto& old=previous->textures.layers[i];
            same=l==old||(old->width==size.width&&old->height==size.height&&old->pixels==l->pixels);
        }
    }
    if(same) {
        atlas=previous->atlas;stats.textureArrayReused=!layers.empty();
    } else {
        std::vector<glm::u8vec4> pixels;
        for(auto& l:layers)pixels.insert(pixels.end(),l->pixels.begin(),l->pixels.end());
        if(pixels.empty())pixels.emplace_back(255);
        atlas=std::make_shared<Image>(ctx.host,size,VK_FORMAT_R8G8B8A8_UNORM,std::max<size_t>(1,layers.size()),true);
        ctx.initializeImage(*atlas,pixels.data(),pixels.size()*4);
    }
}
void Scene::setTransforms(const std::vector<glm::dmat4>& poses,const std::vector<bool>& visible) {
    if(poses.size()!=count||visible.size()!=count)throw std::invalid_argument("scene transform count");
    if(!count)return;
    acceleration->setTransforms(poses,visible,packed);
    if(!packed.empty())std::memcpy(geometry.at(15)->allocation.mapped(),packed.data(),packed.size()*sizeof(packed[0]));
}
Trace::Trace(Scene& owner,VkExtent2D wh):scene(owner),size(wh),eye(owner.context.host,16,true,true) {
    auto& ctx=scene.context;
    Inputs inputs;
    constexpr uint32_t slots[]={1,2,7,12};
    for(int i=0;i<4;++i) {
        g[i]=std::make_unique<Image>(ctx.host,size);
        ctx.initializeImage(*g[i]);
        inputs.push_back(g[i]->bind(slots[i]));
    }
    for(auto& [slot,buf]:scene.geometry)inputs.push_back(buf->bind(slot));
    if(auto rt=scene.acceleration->rayScene())
        pass=std::make_unique<SensorDispatch>(ctx.host,SensorDispatch::RayCode{kernel("gbuffer.rgen"),kernel("gbuffer.rmiss"),kernel("gbuffer.rchit")},inputs,sizeof(inverse),rt);
    else pass=std::make_unique<SensorDispatch>(ctx.host,kernel("gbuffer_compute.comp"),inputs,sizeof(inverse));
}
void Trace::setSensorView(const glm::dmat4& projection,const glm::dmat4& view) {
    inverse={glm::mat4(glm::inverse(view)),glm::mat4(glm::inverse(projection))};
    *eye.mapped<glm::vec4>()=inverse[0][3];
}
void Trace::record(VkCommandBuffer cb) {
    synchronize(cb);
    if(auto rt=scene.acceleration->rayScene())rt->recordRefit(cb);
    rows(cb,{0,size.height});
    synchronize(cb);
}
void Trace::rows(VkCommandBuffer cb,vsgraysim::gpu_tasks::Strip strip) const {
    if(!strip.count||strip.first>=size.height||strip.count>size.height-strip.first||
       (strip.first%8)||((strip.count%8)&&strip.first+strip.count!=size.height))
        throw std::invalid_argument("invalid receiver strip");
    // Only xyz of the affine inverse view is consumed. Pack the row offset
    // and full film height in its unused bottom row within the 128-byte ABI.
    auto push=inverse;
    push[0][0].w=float(strip.first);
    push[0][1].w=float(size.height);
    VkExtent3D groups{(size.width+7)/8,(strip.count+7)/8,1};
    if(scene.acceleration->rayScene())groups={size.width,strip.count,1};
    pass->record(cb,groups,std::as_bytes(std::span(push)));
}
}
