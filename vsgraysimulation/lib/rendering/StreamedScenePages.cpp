#include <vsgraysim/render/StreamedScenePages.h>
#include <vsgraysim/render/VulkanGeometryPagePool.h>
#include <vsgraysim/render/VoxelOpaqueDraw.h>
#include "VoxelViewPlan.h"
#include "VsgGraphicsPipelineBinding.h"
#include <vsg/all.h>
#include <meshoptimizer.h>
#include <algorithm>
#include <array>
#include <optional>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <tuple>
#include <unordered_map>

namespace vsgraysim::render {
namespace {

double projectedBounds(const vsg::dmat4& clip,const vsg::dvec3& eye,const vsg::dbox& bounds) {
    std::array<double,16> matrix;
    std::copy_n(clip.data(),matrix.size(),matrix.data());
    return voxelPageCoverage(matrix,{eye.x,eye.y,eye.z},{bounds.min.x,bounds.min.y,bounds.min.z},
                             {bounds.max.x,bounds.max.y,bounds.max.z});
}
}

double projectedSceneCoverage(const vsg::Camera& camera,const vsg::dmat4& model,const vsg::dbox& bounds) {
    if(camera.getViewport().height<=0.)return 0.;
    const auto view=camera.viewMatrix->transform()*model;
    return projectedBounds(camera.projectionMatrix->transform()*view,vsg::inverse(view)*vsg::dvec3{},bounds);
}

uint64_t prepareStreamImage(vsg::Device& device,vsg::ImageInfo& info) {
    info.computeNumMipMapLevels();
    auto& image=*info.imageView->image;
    if(image.compile(&device)!=VK_SUCCESS)return 0;
    return image.getMemoryRequirements(device.deviceID).size;
}

namespace {
class StageStreamImage : public vsg::Inherit<vsg::Compilable,StageStreamImage> {
public:
    explicit StageStreamImage(vsg::ImageInfo& image):image_(&image) {}
    void compile(vsg::Context& context) override {
        if(staged)return;
        const auto& image=*image_->imageView->image;
        context.copy(image.data,image_,image.mipLevels);
        staged=true;
    }
    bool staged=false;
private:
    vsg::ref_ptr<vsg::ImageInfo> image_;
};
}

bool uploadStreamImage(vsg::Device& device,SceneFrameExecutor& viewer,vsg::ImageInfo& info,
                       DevicePageBudget& budget,const DevicePageRequest& request) {
    auto charge=budget.reserve(request);
    if(!charge)return false;
    auto& image=*info.imageView->image;
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.image=image.vk(device.deviceID);
    if(image.allocateAndBindMemory(&device,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&dedicated)!=VK_SUCCESS)return false;
    image.getDeviceMemory(device.deviceID)->setObject("vsgraysim.devicePageCharge",charge);
    auto transfer=StageStreamImage::create(info);
    auto result=viewer.compileManager->compile(transfer,[&device](vsg::Context& context){return context.device.get()==&device;});
    if(!result||!transfer->staged)throw vsg::Exception{"streamed texture upload: "+result.message,result.result};
    // DescriptorImage registers source-backed images with the viewer's next
    // frame transfer task. Keep an uploaded page out of that queue so an
    // idle or hidden viewport can release it without recording another frame.
    image.data=nullptr;
    return true;
}

namespace {
struct Geometry {
    vsg::DataList attributes;
    vsg::ref_ptr<vsg::Data> indices;
};

template<class Array>
vsg::ref_ptr<vsg::Data> selectVertices(const Array& source,const std::vector<uint32_t>& vertices) {
    auto target=Array::create(vertices.size());
    target->properties=source.properties;
    for(size_t i=0;i<vertices.size();++i)(*target)[i]=source[vertices[i]];
    return target;
}

Geometry compact(const vsg::DataList& source,std::span<const uint32_t> indices,std::vector<uint32_t>& slots,
                 std::vector<uint32_t>& vertices) {
    vertices.clear();
    auto output=vsg::uintArray::create(indices.size());
    for(size_t i=0;i<indices.size();++i) {
        const auto index=indices[i];
        if(slots[index]==UINT32_MAX){slots[index]=uint32_t(vertices.size());vertices.push_back(index);}
        (*output)[i]=slots[index];
    }
    for(const auto index:vertices)slots[index]=UINT32_MAX;
    return {{selectVertices(*source[0].cast<vsg::vec3Array>(),vertices),
        selectVertices(*source[1].cast<vsg::vec3Array>(),vertices),
        selectVertices(*source[2].cast<vsg::vec2Array>(),vertices),source[3]},output};
}

void packPageIndices(Geometry& geometry) {
    if(geometry.attributes.front()->valueCount()>UINT16_MAX+1u)return;
    const auto indices=geometry.indices.cast<vsg::uintArray>();
    auto packed=vsg::ushortArray::create(indices->size());
    std::copy(indices->begin(),indices->end(),packed->begin());
    geometry.indices=packed;
}

uint64_t bufferSize(const Geometry& geometry) {
    uint64_t size=(geometry.indices->dataSize()+15)&~uint64_t(15);
    for(const auto& attribute:geometry.attributes)size+=(attribute->dataSize()+15)&~uint64_t(15);
    return size;
}

vsg::ref_ptr<vsg::Buffer> makeBuffer(vsg::Device& device,const Geometry& geometry) {
    auto buffer=vsg::Buffer::create(bufferSize(geometry),
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
        VK_SHARING_MODE_EXCLUSIVE);
    if(!buffer->compile(&device))return {};
    return buffer;
}

void bindGeometryStorage(vsg::Device& device,vsg::Buffer& buffer,const VkMemoryRequirements& requirements,
                         vsg::ref_ptr<vsg::Object> charge={}) {
    VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
    dedicated.buffer=buffer.vk(device.deviceID);
    auto memory=vsg::DeviceMemory::create(&device,requirements,VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,&dedicated);
    if(!memory->reserve(buffer.size,requirements.alignment).first||!buffer.reserve(buffer.size,4).first)
        throw std::logic_error("target geometry device memory range unavailable");
    if(const auto result=buffer.bind(memory,0);result!=VK_SUCCESS)
        throw vsg::Exception{"bind target geometry",result};
    if(charge)memory->setObject("vsgraysim.devicePageCharge",charge);
}

vsg::ref_ptr<vsg::VertexIndexDraw> makeDraw(const vsg::VertexIndexDraw& source,const Geometry& geometry) {
    auto draw=vsg::VertexIndexDraw::create();
    draw->firstBinding=source.firstBinding;
    draw->firstInstance=source.firstInstance;
    draw->instanceCount=source.instanceCount;
    draw->indexCount=uint32_t(geometry.indices->valueCount());
    draw->assignArrays(geometry.attributes);
    draw->assignIndices(geometry.indices);
    return draw;
}

// A streamed draw binds explicitly owned ranges. The compile visitor uses
// the same ranges for the color, shadow and motion passes.
class StageTargetPage : public vsg::Inherit<vsg::Compilable,StageTargetPage> {
public:
    StageTargetPage(const vsg::VertexIndexDraw& source,Geometry geometry,vsg::ref_ptr<vsg::Buffer> buffer)
        :geometry_(std::move(geometry)),parent_(vsg::BufferInfo::create(buffer,0,buffer->size)),
         draw(makeDraw(source,geometry_)) {
        uint64_t offset=0;
        const auto bind=[&](vsg::BufferInfo& info) {
            info.buffer=buffer;
            info.parent=parent_;
            info.offset=offset;
            info.range=info.data->dataSize();
            info.data=nullptr;
            offset+=(info.range+3)&~uint64_t(3);
        };
        for(auto& info:draw->arrays)bind(*info);
        draw->setValue("voxelOpaqueIndexType",uint32_t(vsg::computeIndexType(draw->indices->data.get())));
        bind(*draw->indices);
    }

    void compile(vsg::Context& context) override {
        if(!staged) {
            auto upload=context.stagingMemoryBufferPools->reserveBuffer(parent_->range,4,
                VK_BUFFER_USAGE_TRANSFER_SRC_BIT,VK_SHARING_MODE_EXCLUSIVE,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            if(!upload)throw vsg::Exception{"stage target geometry page",VK_ERROR_OUT_OF_HOST_MEMORY};
            const auto& buffer=upload->buffer;
            auto* memory=buffer->getDeviceMemory(context.deviceID);
            void* mapped=nullptr;
            if(const auto result=memory->map(buffer->getMemoryOffset(context.deviceID)+upload->offset,upload->range,0,&mapped);
                result!=VK_SUCCESS)throw vsg::Exception{"map target geometry staging memory",result};
            for(size_t i=0;i<geometry_.attributes.size();++i)
                std::memcpy(static_cast<char*>(mapped)+draw->arrays[i]->offset,
                    geometry_.attributes[i]->dataPointer(),draw->arrays[i]->range);
            std::memcpy(static_cast<char*>(mapped)+draw->indices->offset,geometry_.indices->dataPointer(),draw->indices->range);
            memory->unmap();
            context.copy(upload,parent_);
            geometry_={};
            staged=true;
        }
        draw->compile(context);
    }

private:
    Geometry geometry_;
    vsg::ref_ptr<vsg::BufferInfo> parent_;
public:
    vsg::ref_ptr<vsg::VertexIndexDraw> draw;
    bool staged=false;
};

class FinishTargetPageTransfers : public vsg::Inherit<vsg::Compilable,FinishTargetPageTransfers> {
public:
    void compile(vsg::Context& context) override {
        context.commands.push_back(vsg::PipelineBarrier::create(VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,0,vsg::MemoryBarrier::create(VK_ACCESS_TRANSFER_WRITE_BIT,
                VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT|VK_ACCESS_INDEX_READ_BIT)));
    }
};

struct TargetPage {
    vsg::ref_ptr<const vsg::VertexIndexDraw> source;
    Geometry fine;
    vsg::ref_ptr<vsg::VertexIndexDraw> coarse,resident;
    vsg::ref_ptr<vsg::Switch> slot;
    DevicePageRequest demand;
    vsg::dbox bounds;
    bool sharedBase=false,packedOnly=false;
};

// Split draws still share one material. Keep the base level in one buffer
// allocation and issue one indexed draw for each contiguous visible run.
class TargetMaterialBatch : public vsg::Inherit<vsg::Group,TargetMaterialBatch>,
                            public OpaqueIndexedSource {
public:
    struct Page {
        vsg::dsphere bounds;
        vsg::ref_ptr<vsg::VertexIndexDraw> base;
        vsg::ref_ptr<vsg::Switch> fine;
    };
    TargetMaterialBatch(vsg::ref_ptr<StageTargetPage> upload,uint32_t mainView)
        :storage_(upload->draw),mainView_(mainView) {
        addChild(upload);
        addChild(FinishTargetPageTransfers::create());
        addChild(storage_);
    }

    using vsg::Group::traverse;
    void traverse(vsg::RecordTraversal& traversal) const override {
        auto& command=*traversal.getCommandBuffer();
        auto& state=*traversal.getState();
        const bool primary=command.viewID==mainView_;
        uint32_t draws=0;
        const auto visible=forVisibleRanges([&](const auto& bounds){return state.intersect(bounds);},
            [&](uint32_t first,uint32_t count) {
            if(!draws) {
                state.record();
                std::array<VkBuffer,4> buffers;
                std::array<VkDeviceSize,4> offsets;
                for(size_t i=0;i<buffers.size();++i) {
                    buffers[i]=storage_->arrays[i]->buffer->vk(command.deviceID);
                    offsets[i]=storage_->arrays[i]->offset;
                }
                vkCmdBindVertexBuffers(command,storage_->firstBinding,uint32_t(buffers.size()),buffers.data(),offsets.data());
                vkCmdBindIndexBuffer(command,storage_->indices->buffer->vk(command.deviceID),storage_->indices->offset,VK_INDEX_TYPE_UINT32);
            }
            vkCmdDrawIndexed(command,count,1,first,0,storage_->firstInstance);
            ++draws;
        });
        if(primary){drawCalls=draws;visiblePages=visible;}
    }
    bool opaqueGeometry(uint32_t deviceId,const vsg::dmat4& localToClip,
                        std::vector<OpaqueIndexedDraw>& output) const override {
        OpaqueIndexedDraw geometry;
        if(!compiledVertexBindings(geometry,*storage_,deviceId))return false;
        geometry.indices=compiledBuffer(storage_->indices->buffer.get(),deviceId);
        if(!geometry.indices)return false;
        geometry.indexOffset=storage_->indices->offset;
        const vsg::Frustum frustum(vsg::Frustum{},localToClip);
        return appendGeometry(geometry,frustum,output,true);
    }
    bool shadowGeometry(uint32_t deviceId,const vsg::dmat4& localToClip,
                        std::vector<OpaqueIndexedDraw>& output) const override {
        OpaqueIndexedDraw geometry;
        if(!compiledVertexBindings(geometry,*storage_,deviceId))return false;
        geometry.indices=compiledBuffer(storage_->indices->buffer.get(),deviceId);
        if(!geometry.indices)return false;
        geometry.indexOffset=storage_->indices->offset;
        return appendGeometry(geometry,vsg::Frustum(vsg::Frustum{},localToClip),output,false);
    }
    std::vector<Page> pages;
    mutable uint32_t drawCalls=0,visiblePages=0;
private:
    bool appendGeometry(OpaqueIndexedDraw geometry,const vsg::Frustum& frustum,
                        std::vector<OpaqueIndexedDraw>& output,bool primary) const {
        const auto start=output.size();
        const auto visible=forVisibleRanges([&](const auto& bounds){return frustum.intersect(bounds);},
            [&](uint32_t first,uint32_t count) {
                geometry.range={count,1,first,0,storage_->firstInstance};
                output.push_back(geometry);
            });
        if(primary){visiblePages=visible;drawCalls=uint32_t(output.size()-start);}
        return true;
    }
    template<class Visible,class Submit>
    uint32_t forVisibleRanges(Visible&& inView,Submit&& submit) const {
        uint32_t first=0,count=0,visible=0;
        const auto flush=[&] {
            if(count)submit(first,count);
            count=0;
        };
        for(const auto& page:pages) {
            if(!inView(page.bounds)||(page.fine&&!page.fine->children.empty())) {
                flush();
                continue;
            }
            ++visible;
            if(!count)first=page.base->firstIndex;
            count+=page.base->indexCount;
        }
        flush();
        return visible;
    }
    vsg::ref_ptr<vsg::VertexIndexDraw> storage_;
    uint32_t mainView_;
};

vsg::ref_ptr<vsg::BindGraphicsPipeline> packedNormalPipeline(vsg::Device& device,const vsg::BindGraphicsPipeline* bind,
                                                            uint32_t firstBinding) {
    if(!bind||!bind->pipeline)return {};
    constexpr auto format=VK_FORMAT_A2B10G10R10_SNORM_PACK32;
    VkFormatProperties properties{};
    vkGetPhysicalDeviceFormatProperties(*device.getPhysicalDevice(),format,&properties);
    if(!(properties.bufferFeatures&VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT))return {};
    const auto& original=*bind->pipeline;
    auto states=original.pipelineStates;
    for(auto& state:states)if(auto input=state.cast<vsg::VertexInputState>()) {
        const auto normalBinding=firstBinding+1;
        auto vertex=vsg::VertexInputState::create(*input);
        auto binding=std::find_if(vertex->vertexBindingDescriptions.begin(),vertex->vertexBindingDescriptions.end(),
            [normalBinding](const auto& a){return a.binding==normalBinding&&a.stride==12&&a.inputRate==VK_VERTEX_INPUT_RATE_VERTEX;});
        auto attribute=std::find_if(vertex->vertexAttributeDescriptions.begin(),vertex->vertexAttributeDescriptions.end(),
            [normalBinding](const auto& a){return a.binding==normalBinding&&a.offset==0&&a.format==VK_FORMAT_R32G32B32_SFLOAT;});
        if(binding==vertex->vertexBindingDescriptions.end()||attribute==vertex->vertexAttributeDescriptions.end()||
           std::count_if(vertex->vertexAttributeDescriptions.begin(),vertex->vertexAttributeDescriptions.end(),
               [normalBinding](const auto& a){return a.binding==normalBinding;})!=1)return {};
        binding->stride=4;
        attribute->format=format;
        state=vertex;
        return VsgGraphicsPipelineBinding::create(vsg::GraphicsPipeline::create(original.layout,original.stages,states,original.subpass));
    }
    return {};
}

uint32_t packNormal(const vsg::vec3& normal) {
    const auto channel=[](float v) -> uint32_t {
        return uint32_t(std::lround(std::isfinite(v)?std::clamp(v,-1.f,1.f)*511.f:0.f))&1023u;
    };
    return channel(normal.x)|(channel(normal.y)<<10)|(channel(normal.z)<<20);
}

struct MaterialBasePage {
    Geometry geometry;
    vsg::dsphere bounds;
    vsg::ref_ptr<vsg::Switch> fine;
};

struct TargetMotionPage {
    vsg::ref_ptr<vsg::VertexIndexDraw> base;
    vsg::ref_ptr<vsg::Switch> slot;
};

struct TargetBuild {
    TargetPageStats stats;
    std::vector<TargetPage> pages;
    std::vector<TargetMotionPage> motion;
    std::vector<vsg::ref_ptr<TargetMaterialBatch>> batches;
    uint32_t mainView;
};

vsg::ref_ptr<TargetMaterialBatch> assembleMaterialBase(vsg::Device& device,const vsg::VertexIndexDraw& source,
    const std::vector<MaterialBasePage>& parts,bool packed,TargetBuild& target) {
    size_t vertexCount=0,indexCount=0;
    for(const auto& part:parts) {
        vertexCount+=part.geometry.attributes[0]->valueCount();
        indexCount+=part.geometry.indices->valueCount();
    }
    auto positions=vsg::vec3Array::create(vertexCount);
    auto normals=packed?nullptr:vsg::vec3Array::create(vertexCount);
    auto packedNormals=packed?vsg::uintArray::create(vertexCount):nullptr;
    auto uv=vsg::vec2Array::create(vertexCount);
    auto indices=vsg::uintArray::create(indexCount);
    const Geometry arena{{positions,packed?vsg::ref_ptr<vsg::Data>(packedNormals):vsg::ref_ptr<vsg::Data>(normals),
                         uv,source.arrays[3]->data},indices};
    auto buffer=makeBuffer(device,arena);
    if(!buffer)throw vsg::Exception{"create shared target geometry buffer",VK_ERROR_OUT_OF_DEVICE_MEMORY};
    bindGeometryStorage(device,*buffer,buffer->getMemoryRequirements(device.deviceID));
    auto upload=StageTargetPage::create(source,arena,buffer);
    auto batch=TargetMaterialBatch::create(upload,target.mainView);
    const auto& master=upload->draw;
    uint32_t vertex=0,index=0;
    for(const auto& part:parts) {
        const auto& data=part.geometry;
        const auto& p=*data.attributes[0].cast<vsg::vec3Array>();
        const auto& n=*data.attributes[1].cast<vsg::vec3Array>();
        const auto& tex=*data.attributes[2].cast<vsg::vec2Array>();
        std::copy(p.begin(),p.end(),positions->data()+vertex);
        std::copy(tex.begin(),tex.end(),uv->data()+vertex);
        if(packed)std::transform(n.begin(),n.end(),packedNormals->data()+vertex,packNormal);
        else std::copy(n.begin(),n.end(),normals->data()+vertex);
        const auto& elements=*data.indices.cast<vsg::uintArray>();
        std::transform(elements.begin(),elements.end(),indices->data()+index,[vertex](auto i){return vertex+i;});
        // Views of the same immutable vertex/index storage for object motion.
        auto alias=vsg::VertexIndexDraw::create();
        alias->assignIndices(indices);
        alias->indices=master->indices;
        alias->arrays=master->arrays;
        alias->firstBinding=source.firstBinding;
        alias->firstInstance=source.firstInstance;
        alias->instanceCount=1;
        alias->firstIndex=index;
        alias->indexCount=uint32_t(elements.size());
        batch->pages.push_back({part.bounds,alias,part.fine});
        target.motion.push_back({alias,part.fine});
        vertex+=uint32_t(p.size());
        index+=alias->indexCount;
    }
    ++target.stats.sharedMaterialBuffers;
    target.stats.sharedBaseBytes+=bufferSize(arena);
    target.batches.push_back(batch);
    return batch;
}

size_t simplifyUniformTriangles(std::vector<uint32_t>& output,std::span<const uint32_t> source,
                                const vsg::vec3Array& positions,const vsg::vec2Array& uv,
                                const unsigned char* pageSeams) {
    // The source atlas already assigns a single UV to uniform material patches.
    // Simplify only within those patches and separate opposite sides of thin shells.
    // Every triangle sampling a varying texture chart keeps its exact indices.
    std::map<std::tuple<float,float,int>,std::vector<uint32_t>> groups;
    size_t count=0;
    for(size_t i=0;i<source.size();i+=3) {
        const auto a=source[i],b=source[i+1],c=source[i+2];
        const auto& point=uv[a];
        if(point!=uv[b]||point!=uv[c]||!std::isfinite(point.x)||!std::isfinite(point.y)) {
            std::copy_n(source.data()+i,3,output.data()+count);
            count+=3;
            continue;
        }
        const auto normal=vsg::cross(positions[b]-positions[a],positions[c]-positions[a]);
        int axis=0;
        for(int d=1;d<3;++d)if(std::abs(normal[d])>std::abs(normal[axis]))axis=d;
        auto& group=groups[{point.x,point.y,2*axis+int(normal[axis]<0.f)}];
        group.insert(group.end(),source.begin()+i,source.begin()+i+3);
    }
    for(const auto& [key,indices]:groups) {
        auto* destination=output.data()+count;
        const auto reduced=indices.size()<192?0:meshopt_simplifySloppy(destination,indices.data(),indices.size(),
            positions.data()->data(),positions.size(),sizeof(vsg::vec3),pageSeams,3*(indices.size()/3*35/100),.0125f,nullptr);
        if(reduced)count+=reduced;
        else {std::copy(indices.begin(),indices.end(),destination);count+=indices.size();}
    }
    return count;
}

std::optional<Geometry> makeFallback(const Geometry& fine,const unsigned char* pageSeams) {
    const auto positions=fine.attributes[0].cast<vsg::vec3Array>();
    const auto normals=fine.attributes[1].cast<vsg::vec3Array>();
    const auto uv=fine.attributes[2].cast<vsg::vec2Array>();
    const auto indices=fine.indices.cast<vsg::uintArray>();
    const std::span<const uint32_t> range(indices->data(),indices->size());
    if(range.size()<192)return {};
    const auto limit=range.size()*(pageSeams?92:75)/100;
    std::vector<uint32_t> coarse(range.size());
    const size_t goal=(range.size()/3*35/100)*3;
    std::vector<std::array<float,5>> attributes(positions->size());
    for(size_t i=0;i<positions->size();++i) {
        const auto& normal=(*normals)[i];
        const auto& texcoord=(*uv)[i];
        attributes[i]={normal.x,normal.y,normal.z,texcoord.x,texcoord.y};
    }
    constexpr std::array<float,5> weights={.2f,.2f,.2f,4.f,4.f};
    float error=0.f;
    auto count=meshopt_simplifyWithAttributes(coarse.data(),range.data(),range.size(),positions->data()->data(),
        positions->size(),sizeof(vsg::vec3),attributes.front().data(),sizeof(attributes.front()),weights.data(),
        weights.size(),pageSeams,goal,.025f,pageSeams?0:meshopt_SimplifyLockBorder,&error);
    if(count>limit)count=simplifyUniformTriangles(coarse,range,*positions,*uv,pageSeams);
    // Keep the original draw when its material boundaries and silhouette
    // cannot survive a smaller fallback.
    if(!count||count>limit)return {};
    std::vector<uint32_t> slots(positions->size(),UINT32_MAX),vertices;
    return compact(fine.attributes,std::span(coarse.data(),count),slots,vertices);
}

// A page with 8192 triangles has at most 24576 vertices. With the target
// vertex format and 16-bit indices it fits in a single sub-MiB upload.
constexpr size_t targetPageIndices=8192*3;

struct PositionHash {
    size_t operator()(const vsg::vec3& point) const noexcept {
        const std::hash<float> hash;
        return hash(point.x)^(hash(point.y)*0x9e3779b1u)^(hash(point.z)*0x85ebca77u);
    }
};

vsg::ref_ptr<vsg::Node> partitionDraw(vsg::VertexIndexDraw& source,vsg::Device& device,DevicePageBudget& budget,
                                     TargetBuild& target,bool spatial,const vsg::BindGraphicsPipeline* material) {
    const auto unchanged=[&] {
        auto draw=vsg::ref_ptr<vsg::VertexIndexDraw>(&source);
        target.motion.push_back({draw,{}});
        return vsg::ref_ptr<vsg::Node>(draw);
    };
    if(source.arrays.size()!=4||source.instanceCount!=1||source.vertexOffset||source.indexCount<192||source.indexCount%3)
        return unchanged();
    const auto positions=source.arrays[0]->data.cast<vsg::vec3Array>();
    const auto normals=source.arrays[1]->data.cast<vsg::vec3Array>();
    const auto uv=source.arrays[2]->data.cast<vsg::vec2Array>();
    const auto indices=source.indices?source.indices->data.cast<vsg::uintArray>():nullptr;
    if(!positions||!normals||!uv||normals->size()!=positions->size()||uv->size()!=positions->size()||!indices||
       !source.arrays[3]->data||source.firstIndex+uint64_t(source.indexCount)>indices->size())return unchanged();
    const std::span<const uint32_t> input(indices->data()+source.firstIndex,source.indexCount);
    if(std::any_of(input.begin(),input.end(),[&](auto i){return i>=positions->size();}))return unchanged();

    const bool split=spatial&&input.size()>targetPageIndices;
    const auto packed=split?packedNormalPipeline(device,material,source.firstBinding):nullptr;
    const size_t pageSize=split?targetPageIndices:input.size();
    std::vector<uint32_t> sorted(split?input.size():0),positionRemap,owner;
    std::vector<unsigned char> shared;
    std::span<const uint32_t> range=input;
    if(split) {
        meshopt_spatialSortTriangles(sorted.data(),input.data(),input.size(),positions->data()->data(),positions->size(),sizeof(vsg::vec3));
        range=sorted;
        // A texture seam can duplicate the same position under several vertex
        // indices. Lock the position in every page that touches it.
        positionRemap.resize(positions->size());
        std::unordered_map<vsg::vec3,uint32_t,PositionHash> canonical;
        canonical.reserve(positions->size());
        for(uint32_t vertex=0;vertex<positionRemap.size();++vertex)
            positionRemap[vertex]=canonical.try_emplace((*positions)[vertex],vertex).first->second;
        owner.assign(positions->size(),UINT32_MAX);
        shared.resize(positions->size());
        for(size_t i=0;i<range.size();++i) {
            const auto vertex=positionRemap[range[i]];
            const auto page=uint32_t(i/pageSize);
            if(owner[vertex]==UINT32_MAX)owner[vertex]=page;
            else if(owner[vertex]!=page)shared[vertex]=meshopt_SimplifyVertex_Lock;
        }
    }

    auto group=vsg::Group::create();
    std::vector<MaterialBasePage> baseParts;
    auto& stats=target.stats;
    std::vector<uint32_t> slots(positions->size(),UINT32_MAX),vertices;
    std::vector<unsigned char> locks;
    const vsg::DataList attributes={positions,normals,uv,source.arrays[3]->data};
    for(size_t offset=0;offset<range.size();offset+=pageSize) {
        auto fine=compact(attributes,range.subspan(offset,std::min(pageSize,range.size()-offset)),slots,vertices);
        vsg::dbox bounds;
        for(auto i:vertices)bounds.add(vsg::dvec3((*positions)[i]));
        if(split) {
            locks.resize(vertices.size());
            for(size_t i=0;i<vertices.size();++i)locks[i]=shared[positionRemap[vertices[i]]];
        }
        auto fallback=makeFallback(fine,split?locks.data():nullptr);
        auto exactBase=fine;
        packPageIndices(fine);
        if(fallback&&!split)packPageIndices(*fallback);
        vsg::ref_ptr<vsg::Node> visibleDraw;
        uint64_t requested=0;
        const auto fineBytes=bufferSize(fine);
        const auto baseBytes=[&](const Geometry& variant) {
            return bufferSize(variant)-(packed?8*variant.attributes[1]->valueCount():0);
        };
        const bool reduced=fallback&&baseBytes(*fallback)*100<fineBytes*(split?92:75);
        const bool packedOnly=!reduced&&packed&&baseBytes(exactBase)*100<fineBytes*95;
        if((reduced||packedOnly)&&fineBytes<=TargetPageUploadAllowance{}.bytes) {
            if(const auto buffer=makeBuffer(device,fine))requested=buffer->getMemoryRequirements(device.deviceID).size;
            if(requested>TargetPageUploadAllowance{}.bytes)requested=0;
        }
        if(!requested&&!split)return unchanged();

        auto geometry=requested&&reduced?std::move(*fallback):std::move(exactBase);
        stats.sourceTriangles+=fine.indices->valueCount()/3;
        stats.fallbackTriangles+=geometry.indices->valueCount()/3;
        stats.fallbackBytes+=baseBytes(geometry);
        ++stats.pages;
        const auto centre=(bounds.min+bounds.max)*.5;
        const auto sphere=vsg::dsphere(centre,vsg::length(bounds.max-centre)+.002);
        auto base=split?nullptr:makeDraw(source,geometry);
        vsg::ref_ptr<vsg::Switch> slot;
        if(requested) {
            slot=vsg::Switch::create();
            if(!split)slot->addChild(true,base);
            stats.largestPageBytes=std::max(stats.largestPageBytes,requested);
            ++stats.streamable;
            if(packedOnly)++stats.packedOnlyPages;
            target.pages.push_back({vsg::ref_ptr<const vsg::VertexIndexDraw>(&source),std::move(fine),base,{},slot,
                {budget.newKey(),requested,0.,DevicePageKind::TargetGeometry},bounds,split,packedOnly});
            visibleDraw=slot;
        } else {
            ++stats.exact;
            visibleDraw=base;
        }
        if(!split) {
            target.motion.push_back({base,slot});
            return visibleDraw;
        }
        baseParts.push_back({std::move(geometry),sphere,slot});
        if(slot)group->addChild(vsg::CullNode::create(sphere,slot));
    }
    auto batch=assembleMaterialBase(device,source,baseParts,bool(packed),target);
    if(packed) {
        auto state=vsg::StateGroup::create();
        state->add(packed);
        state->addChild(batch);
        group->addChild(state);
    } else group->addChild(batch);
    return group;
}

vsg::ref_ptr<vsg::Node> transformDraw(vsg::ref_ptr<vsg::Node> node,vsg::Device& device,DevicePageBudget& budget,
                                     TargetBuild& target,bool spatial=true,const vsg::BindGraphicsPipeline* material=nullptr) {
    if(auto draw=node.cast<vsg::VertexIndexDraw>()) {
        return partitionDraw(*draw,device,budget,target,spatial,material);
    } else if(auto group=node.cast<vsg::StateGroup>()) {
        auto copy=vsg::StateGroup::create(*group);
        for(const auto& command:group->stateCommands)
            if(const auto* pipeline=command->cast<vsg::BindGraphicsPipeline>())material=pipeline;
        for(auto& child:copy->children)child=transformDraw(child,device,budget,target,spatial,material);
        return copy;
    } else if(auto sorted=node.cast<vsg::DepthSorted>()) {
        auto copy=vsg::DepthSorted::create(*sorted);
        // Keep the transparent range as one VSG depth-sort unit.
        copy->child=transformDraw(copy->child,device,budget,target,false,material);
        return copy;
    }
    return node;
}

bool sameGeometryData(const vsg::ref_ptr<vsg::BufferInfo>& a,const vsg::ref_ptr<vsg::BufferInfo>& b) {
    if(a==b)return true;
    if(!a||!b)return false;
    const auto& left=a->data;
    const auto& right=b->data;
    return left==right||(left&&right&&!left->dynamic()&&!right->dynamic()&&
        left->dataSize()==right->dataSize()&&left->valueSize()==right->valueSize()&&
        left->properties.format==right->properties.format&&
        std::memcmp(left->dataPointer(),right->dataPointer(),left->dataSize())==0);
}

const vsg::GraphicsPipeline* targetPipeline(const vsg::StateGroup& group) {
    for(const auto& command:group.stateCommands)
        if(const auto* pipeline=command->cast<vsg::BindGraphicsPipeline>())return pipeline->pipeline.get();
    return nullptr;
}

vsg::ref_ptr<vsg::Node> rebindTargetMaterial(const vsg::Node& source,const vsg::Node& old,
                                             const vsg::ref_ptr<vsg::Node>& mounted) {
    if(&source==&old)return mounted;
    if(const auto* draw=source.cast<vsg::VertexIndexDraw>()) {
        const auto* previous=old.cast<vsg::VertexIndexDraw>();
        if(!previous||draw->indexCount!=previous->indexCount||draw->firstIndex!=previous->firstIndex||
           draw->vertexOffset!=previous->vertexOffset||draw->firstBinding!=previous->firstBinding||
           draw->instanceCount!=previous->instanceCount||draw->firstInstance!=previous->firstInstance||
           !sameGeometryData(draw->indices,previous->indices)||
           !std::equal(draw->arrays.begin(),draw->arrays.end(),previous->arrays.begin(),previous->arrays.end(),sameGeometryData))
            return {};
        return mounted;
    }
    if(const auto* material=source.cast<vsg::StateGroup>()) {
        const auto* previous=old.cast<vsg::StateGroup>();
        const auto bound=mounted.cast<vsg::StateGroup>();
        if(!previous||!bound||material->children.size()!=previous->children.size()||
           material->children.size()!=bound->children.size())return {};
        const auto* currentPipeline=targetPipeline(*material);
        const auto* previousPipeline=targetPipeline(*previous);
        if(currentPipeline!=previousPipeline&&
            (!currentPipeline||!previousPipeline||currentPipeline->compare(*previousPipeline)!=0))return {};
        auto next=vsg::StateGroup::create(*material);
        for(size_t i=0;i<material->children.size();++i) {
            auto child=rebindTargetMaterial(*material->children[i],*previous->children[i],bound->children[i]);
            if(!child)return {};
            next->children[i]=std::move(child);
        }
        return next;
    }
    if(const auto* blend=source.cast<vsg::DepthSorted>()) {
        const auto* previous=old.cast<vsg::DepthSorted>();
        const auto bound=mounted.cast<vsg::DepthSorted>();
        if(!previous||!bound)return {};
        auto child=rebindTargetMaterial(*blend->child,*previous->child,bound->child);
        if(!child)return {};
        auto next=vsg::DepthSorted::create(*blend);
        next->child=std::move(child);
        return next;
    }
    return {};
}
}

struct TargetGeometryPages::Impl {
    vsg::ref_ptr<vsg::Node> source,mounted;
    std::shared_ptr<TargetBuild> target;
    std::shared_ptr<VulkanGeometryPagePool> geometryPool;
    std::string scene,object;
};

TargetGeometryPages::TargetGeometryPages(std::unique_ptr<Impl> impl):impl_(std::move(impl)) {}
TargetGeometryPages::~TargetGeometryPages()=default;
std::shared_ptr<TargetGeometryPages> TargetGeometryPages::create(vsg::ref_ptr<vsg::Node> source,
    vsg::Device& device,DevicePageBudget& budget,uint32_t mainView,std::shared_ptr<VulkanGeometryPagePool> geometryPool,
    std::string scene,std::string object,const TargetGeometryPages* previous) {
    auto impl=std::make_unique<Impl>();
    impl->source=source;
    impl->geometryPool=std::move(geometryPool);
    impl->scene=std::move(scene);
    impl->object=std::move(object);
    if(previous) {
        const auto& old=*previous->impl_;
        impl->mounted=rebindTargetMaterial(*source,*old.source,old.mounted);
        if(impl->mounted)impl->target=old.target;
    }
    if(!impl->target) {
        impl->target=std::make_shared<TargetBuild>();
        impl->target->mainView=mainView;
        impl->mounted=transformDraw(source,device,budget,*impl->target);
    }
    if(!impl->target->stats.pages)return {};
    return std::shared_ptr<TargetGeometryPages>(new TargetGeometryPages(std::move(impl)));
}

vsg::ref_ptr<vsg::Node> TargetGeometryPages::node() const {return impl_->mounted;}
vsg::Node* TargetGeometryPages::source() const {return impl_->source;}
double TargetGeometryPages::request(const vsg::Camera& camera,const vsg::dmat4& model,bool visible,
                                    std::vector<DevicePageRequest>& requests) {
    auto& target=*impl_->target;
    target.stats.visible=0;
    double maximum=0.;
    visible=visible&&camera.getViewport().height>0.&&!target.pages.empty();
    const auto view=visible?camera.viewMatrix->transform()*model:vsg::dmat4{};
    const auto clip=visible?camera.projectionMatrix->transform()*view:vsg::dmat4{};
    const auto eye=visible?vsg::inverse(view)*vsg::dvec3{}:vsg::dvec3{};
    for(const auto& page:target.pages) {
        auto request=page.demand;
        const double coverage=visible?projectedBounds(clip,eye,page.bounds):0.;
        const double threshold=page.packedOnly?(page.resident?.0025:.004):(page.resident?.0003:.0005);
        request.coverage=coverage>threshold?coverage:0.;
        if(request.coverage>0.)++target.stats.visible;
        requests.push_back(request);
        maximum=std::max(maximum,request.coverage);
    }
    return maximum;
}

bool TargetGeometryPages::switchPages(vsg::Device& device,SceneFrameExecutor& viewer,DevicePageBudget& budget,
    std::span<const DevicePageRequest> requests,TargetPageUploadAllowance& remaining,const Retire& retire) {
    bool changed=false;
    auto& target=*impl_->target;
    std::vector<size_t> pending;
    for(size_t i=0;i<requests.size();++i) {
        auto& page=target.pages[i];
        if(page.resident&&!requests[i].selected) {
            if(std::getenv("VSGRAYSIM_TRACE_DEVICE_PAGES"))vsg::warn("device geometry retired ",page.demand.key);
            page.slot->children.clear();
            if(!page.sharedBase)page.slot->addChild(true,page.coarse);
            retire(std::move(page.resident));
            --target.stats.resident;
            changed=true;
        }
        if(requests[i].selected&&!page.resident&&remaining.pages&&requests[i].bytes<=remaining.bytes)pending.push_back(i);
    }
    std::stable_sort(pending.begin(),pending.end(),[&](auto a,auto b){return requests[a].coverage>requests[b].coverage;});
    auto batch=vsg::Group::create();
    struct Staged {
        TargetPage* page;
        vsg::ref_ptr<vsg::VertexIndexDraw> draw;
        vsg::ref_ptr<StageTargetPage> legacy;
    };
    std::vector<Staged> staged;
    std::vector<GeometryPageInput> native;
    uint64_t batchBytes=0;
    for(const auto i:pending) {
        auto& page=target.pages[i];
        const auto& request=requests[i];
        if(staged.size()==remaining.pages)break;
        if(request.bytes>remaining.bytes-batchBytes)continue;
        auto charge=budget.reserve(request);
        if(std::getenv("VSGRAYSIM_TRACE_DEVICE_PAGES"))
            vsg::warn("device geometry request ",request.key," bytes=",request.bytes," reserved=",bool(charge));
        if(!charge)continue;
        if(impl_->geometryPool) {
            auto draw=makeDraw(*page.source,page.fine);
            draw->setObject("vsgraysim.devicePageCharge",charge);
            native.push_back({{impl_->scene,impl_->object,GeometryPageKind::TargetStream,uint32_t(i)},draw});
            batch->addChild(draw);
            staged.push_back({&page,std::move(draw),{}});
        } else {
            auto buffer=makeBuffer(device,page.fine);
            if(!buffer)continue;
            const auto requirements=buffer->getMemoryRequirements(device.deviceID);
            if(requirements.size!=request.bytes)throw std::logic_error("target geometry memory requirements changed");
            bindGeometryStorage(device,*buffer,requirements,std::move(charge));
            auto upload=StageTargetPage::create(*page.source,page.fine,buffer);
            batch->addChild(upload);
            staged.push_back({&page,upload->draw,std::move(upload)});
        }
        batchBytes+=request.bytes;
    }
    if(staged.empty())return changed;
    if(impl_->geometryPool)impl_->geometryPool->upload(native);
    else batch->addChild(FinishTargetPageTransfers::create());
    auto result=viewer.compileManager->compile(batch,[&device](vsg::Context& context){return context.device.get()==&device;});
    if(!result||std::any_of(staged.begin(),staged.end(),[](const auto& page){return page.legacy&&!page.legacy->staged;}))
        throw vsg::Exception{"target geometry page upload: "+result.message,result.result};
    viewer.publish(result);
    for(auto& entry:staged) {
        auto& page=*entry.page;
        page.resident=std::move(entry.draw);
        if(std::getenv("VSGRAYSIM_TRACE_DEVICE_PAGES"))vsg::warn("device geometry installed ",page.demand.key);
        page.slot->children={{vsg::MASK_ALL,page.resident}};
    }
    remaining.pages-=uint32_t(staged.size());
    remaining.bytes-=batchBytes;
    target.stats.resident+=staged.size();
    target.stats.uploadedPages+=staged.size();
    target.stats.uploadedBytes+=batchBytes;
    target.stats.largestBatchBytes=std::max(target.stats.largestBatchBytes,batchBytes);
    return true;
}

std::vector<std::pair<vsg::ref_ptr<vsg::VertexIndexDraw>,bool>> TargetGeometryPages::motionDraws() const {
    std::vector<std::pair<vsg::ref_ptr<vsg::VertexIndexDraw>,bool>> result;
    result.reserve(impl_->target->motion.size());
    for(const auto& page:impl_->target->motion) {
        auto draw=page.slot&&!page.slot->children.empty()?page.slot->children.front().node.cast<vsg::VertexIndexDraw>():page.base;
        const bool detail=!page.slot||draw!=page.base;
        result.emplace_back(std::move(draw),detail);
    }
    return result;
}

TargetPageStats TargetGeometryPages::stats() const {
    auto result=impl_->target->stats;
    for(const auto& batch:impl_->target->batches) {
        result.baseDrawCalls+=batch->drawCalls;
        result.visibleBasePages+=batch->visiblePages;
    }
    return result;
}
}
