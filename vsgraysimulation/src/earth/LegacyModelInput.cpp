#ifndef VOXEL_READER_MODULE
#include "LegacyModelInput.h"
#endif
#include "ImportedVoxelMesh.h"
#include <vsg/all.h>
#include <vsg/io/VSG.h>
#include <filesystem>
#include <unordered_map>
#include <cstring>

namespace vsgraysim::earth {
namespace {
// Keep decoded pages alive while walking paged sources so pointer identities
// cannot be reused by a later node. Native imports bypass this adapter.
struct ImageCache {
    struct Entry {vsg::ref_ptr<const vsg::Data> source; assets::ImagePtr image;};
    std::unordered_map<const vsg::Data*,Entry> entries;
    assets::ImagePtr operator()(const vsg::Data* data) {
        if(!data)return {};
        auto [it,inserted]=entries.try_emplace(data);
        if(!inserted)return it->second.image;
        const auto* rgba=data->cast<vsg::ubvec4Array2D>();
        const auto* rgb=data->cast<vsg::ubvec3Array2D>();
        if(!rgba&&!rgb)throw std::runtime_error("model texture must use an RGB8 or RGBA8 image");
        const auto w=data->width(),h=data->height();
        if(!w||!h||w>16384||h>16384)throw std::runtime_error("invalid model texture extent");
        auto image=std::make_shared<assets::Image>(w,h,assets::TextureEncoding::Data);
        if(rgba)std::memcpy(image->rgba.data(),rgba->data(),image->rgba.size());
        else for(size_t i=0;i<size_t(w)*h;++i) {
            const auto c=rgb->data()[i];
            auto* dst=image->rgba.data()+4*i;
            dst[0]=c.r; dst[1]=c.g; dst[2]=c.b; dst[3]=255;
        }
        it->second=Entry{vsg::ref_ptr<const vsg::Data>(data),image};
        return image;
    }
};
/// Collect every triangle of a VSG subtree as world-space vertex triples.
struct MeshTriangleCollector : public vsg::Visitor {
    explicit MeshTriangleCollector(const glm::dmat4& transform,const assets::CornerSink& publish)
        : publish_(publish) {
        for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)conversion[i][j]=transform[i][j];
    }
    using vsg::Visitor::apply;

    void apply(vsg::Transform& t) override {
        vsg::dmat4 prev = stack_.empty() ? vsg::dmat4() : stack_.back();
        stack_.push_back(t.transform(prev));
        t.traverse(*this);
        stack_.pop_back();
    }
    void apply(vsg::Node& n) override { n.traverse(*this); }
    void apply(vsg::StateGroup& group) override {
        const auto oldImage=image_,oldNormal=normalImage_,oldMr=mrImage_;const float oldMetal=metallic_,oldRough=roughness_;const auto oldDiffuse=diffuse_;const auto oldEmission=emissive_;const bool oldAppearance=hasAppearance_;
        auto descriptors=[&](const vsg::DescriptorSet* set) {
            if(!set)return;
            for(const auto& d:set->descriptors) {
                if(const auto* tex=d->cast<vsg::DescriptorImage>();tex&&tex->dstBinding==0&&!tex->imageInfoList.empty()) {
                    const auto& info=tex->imageInfoList.front();
                    if(info&&info->imageView&&info->imageView->image){image_=info->imageView->image->data;hasAppearance_=true;}
                }
                if(const auto* tex=d->cast<vsg::DescriptorImage>();tex&&(tex->dstBinding==2||tex->dstBinding==6)&&!tex->imageInfoList.empty()) {
                    const auto& info=tex->imageInfoList.front();if(info&&info->imageView&&info->imageView->image)(tex->dstBinding==2?normalImage_:mrImage_)=info->imageView->image->data;
                }
                if(const auto* buffer=d->cast<vsg::DescriptorBuffer>())for(const auto& info:buffer->bufferInfoList)if(info&&info->data) {
                    if(const auto* mat=info->data->cast<vsg::PhongMaterialValue>()){diffuse_=mat->value().diffuse;emissive_=vsg::vec3(mat->value().emissive.x,mat->value().emissive.y,mat->value().emissive.z);roughness_=std::clamp(std::sqrt(2.f/(mat->value().shininess+2.f)),.08f,1.f);metallic_=0;hasAppearance_=true;}
                    if(const auto* mat=info->data->cast<vsg::PbrMaterialValue>()){diffuse_=mat->value().baseColorFactor;emissive_=vsg::vec3(mat->value().emissiveFactor.x,mat->value().emissiveFactor.y,mat->value().emissiveFactor.z);metallic_=mat->value().metallicFactor;roughness_=mat->value().roughnessFactor;hasAppearance_=true;}
                }
            }
        };
        for(const auto& command:group.stateCommands) {
            if(const auto* bind=command->cast<vsg::BindDescriptorSet>())descriptors(bind->descriptorSet);
            if(const auto* bind=command->cast<vsg::BindDescriptorSets>())for(const auto& set:bind->descriptorSets)descriptors(set);
        }
        const auto previous=topology_;
        for(const auto& command:group.stateCommands)if(const auto* bind=command->cast<vsg::BindGraphicsPipeline>())
            for(const auto& state:bind->pipeline->pipelineStates)if(const auto* input=state->cast<vsg::InputAssemblyState>())topology_=input->topology;
        group.traverse(*this);topology_=previous;image_=oldImage;normalImage_=oldNormal;mrImage_=oldMr;metallic_=oldMetal;roughness_=oldRough;diffuse_=oldDiffuse;emissive_=oldEmission;hasAppearance_=oldAppearance;
    }
    void apply(vsg::LOD& lod) override {
        if(lod.children.empty())return;
        const auto best=std::max_element(lod.children.begin(),lod.children.end(),[](const auto& a,const auto& b){return a.minimumScreenHeightRatio<b.minimumScreenHeightRatio;});
        if(best->node)best->node->accept(*this);
    }
    void apply(vsg::Switch& node) override {for(const auto& child:node.children)if(child.mask&&child.node)child.node->accept(*this);}
    void apply(vsg::PagedLOD& lod) override {
        if(lod.children[0].node){lod.children[0].node->accept(*this);return;}
        if(!lod.filename){if(lod.children[1].node)lod.children[1].node->accept(*this);return;}
        const auto options=lod.options?lod.options:vsg::Options::create();const auto filename=vsg::findFile(lod.filename,options);
        if(!filename)throw std::runtime_error("missing finest VSG PagedLOD asset: "+lod.filename.string());
        const auto canonical=std::filesystem::weakly_canonical(filename.string()).string();
        if(reading_.size()>=32||!reading_.insert(canonical).second)throw std::runtime_error("cyclic/excessively deep VSG paged asset");
        auto child=vsg::read_cast<vsg::Node>(filename,options);if(!child)throw std::runtime_error("cannot import finest VSG PagedLOD asset");
        child->accept(*this);reading_.erase(canonical);
    }
    void apply(vsg::VertexIndexDraw& vid) override {
        if (vid.arrays.empty()) return;
        auto* pos = dynamic_cast<vsg::vec3Array*>(vid.arrays[0]->data.get());
        auto* doubles = dynamic_cast<vsg::dvec3Array*>(vid.arrays[0]->data.get());
        if (!pos&&!doubles)throw std::invalid_argument("voxel importer requires vec3/dvec3 positions");
        const size_t size=pos?pos->size():doubles->size();
        const vsg::dmat4 m = stack_.empty() ? vsg::dmat4() : stack_.back();
        const auto* uv=vid.getObject<vsg::vec2Array>("voxel.import.uv");
        const auto* normals=vid.getObject<vsg::vec3Array>("voxel.import.normal");
        const auto* tangents=vid.getObject<vsg::vec4Array>("voxel.import.tangent");
        if(!normals&&vid.arrays.size()>1)normals=vid.arrays[1]->data->cast<vsg::vec3Array>();
        const auto normalMatrix=vsg::transpose(vsg::inverse(conversion*m));
        const auto* colors=vid.getObject<vsg::vec4Array>("voxel.import.color");
        if(!uv&&vid.arrays.size()>2)uv=vid.arrays[2]->data->cast<vsg::vec2Array>();
        if(!colors&&vid.arrays.size()>3)colors=vid.arrays[3]->data->cast<vsg::vec4Array>();
        vsg::ref_ptr<vsg::Data> texture(vid.getObject<vsg::Data>("voxel.import.image"));if(!texture)texture=image_;
        bool appearance=hasAppearance_||bool(colors)||bool(texture);vid.getValue("voxel.import.appearance",appearance);
        bool linearBase=false,linearEmission=false;
        vid.getValue("voxel.import.base_linear",linearBase);
        vid.getValue("voxel.import.emissive_linear",linearEmission);
        auto add = [&](uint32_t index) {
            const auto v=pos?vsg::dvec3((*pos)[index]):(*doubles)[index];
            const vsg::dvec3 w = conversion * (m * v);
            assets::Corner attr;
            auto emission=emissive_;
            auto tint=diffuse_;
            vid.getValue("voxel.import.emissive",emission);
            vid.getValue("voxel.import.diffuse",tint);
            attr.emissive={emission.x,emission.y,emission.z};
            attr.color={tint.r,tint.g,tint.b,tint.a};
            attr.metallic=metallic_;
            attr.roughness=roughness_;
            attr.present=appearance;
            vid.getValue("voxel.import.metallic",attr.metallic);
            vid.getValue("voxel.import.roughness",attr.roughness);
            vid.getValue("voxel.import.normal_scale",attr.normalScale);
            attr.image=images(texture.get());
            const auto normalMap=vid.getObject<vsg::Data>("voxel.import.normal_image");
            const auto mrMap=vid.getObject<vsg::Data>("voxel.import.mr_image");
            attr.normalImage=images(normalMap?normalMap:normalImage_.get());
            attr.mrImage=images(mrMap?mrMap:mrImage_.get());
            attr.baseEncoding=linearBase?assets::TextureEncoding::Data:assets::TextureEncoding::Srgb;
            attr.emissionEncoding=linearEmission?assets::TextureEncoding::Data:assets::TextureEncoding::Srgb;
            attr.emissionImage=images(vid.getObject<vsg::Data>("voxel.import.emissive_image"));
            attr.occlusionImage=images(vid.getObject<vsg::Data>("voxel.import.occlusion_image"));
            vid.getValue("voxel.import.occlusion_strength",attr.occlusionStrength);
            vid.getValue("voxel.import.blend",attr.blend);
            vid.getValue("voxel.import.transmission",attr.transmission);
            vid.getValue("voxel.import.alpha_cutoff",attr.alphaCutoff);
            if(colors&&!colors->empty()) {
                if(colors->size()!=1&&index>=colors->size())throw std::invalid_argument("short vertex color array");
                const auto& color=(*colors)[colors->size()==1?0:index];
                for(int j=0;j<4;++j)attr.color[j]*=color[j];
            }
            if(normals&&!normals->empty()) {
                if(normals->size()!=1&&index>=normals->size())throw std::invalid_argument("short vertex normal array");
                const auto n=normalMatrix*vsg::dvec4(vsg::dvec3((*normals)[normals->size()==1?0:index]),0.);
                const glm::vec3 direction(n.x,n.y,n.z);
                if(glm::length(direction)>0.f)attr.normal=glm::normalize(direction);
            }
            if(tangents&&index<tangents->size()){
                const auto t=(*tangents)[index];
                const auto axis=conversion*m*vsg::dvec4(t.x,t.y,t.z,0.);
                attr.tangent={float(axis.x),float(axis.y),float(axis.z),t.w};
            }
            if(uv&&index<uv->size())attr.uv={(*uv)[index].x,(*uv)[index].y};
            publish_({w.x,w.y,w.z},attr);
        };
        std::vector<uint32_t> sequence;
        if (vid.indices && vid.indices->data) {
            const auto* u16=vid.indices->data->cast<vsg::ushortArray>();const auto* u32=vid.indices->data->cast<vsg::uintArray>();const auto* u8=vid.indices->data->cast<vsg::ubyteArray>();
            const size_t n=u16?u16->size():u32?u32->size():u8?u8->size():0;const auto end=uint64_t(vid.firstIndex)+vid.indexCount;
            if(end>n)throw std::invalid_argument("voxeliser index buffer out of range");
            for(uint64_t i=vid.firstIndex;i<end;++i){const int64_t index=int64_t(u16?(*u16)[i]:u32?(*u32)[i]:(*u8)[i])+vid.vertexOffset;
                if(index<0||uint64_t(index)>=size)throw std::invalid_argument("invalid voxeliser mesh index");sequence.push_back(uint32_t(index));}
        } else {sequence.resize(size);for(size_t i=0;i<size;++i)sequence[i]=uint32_t(i);}
        if(topology_==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST) {
            if(sequence.size()%3)throw std::invalid_argument("voxelizer requires complete triangles");
            for(auto index:sequence)add(index);
        } else if(topology_==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP||topology_==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN) {
            for(size_t i=2;i<sequence.size();++i) {
                const uint32_t a=topology_==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_FAN?sequence[0]:sequence[i-2];
                if(topology_==VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP&&i%2){add(sequence[i-1]);add(a);}else{add(a);add(sequence[i-1]);}add(sequence[i]);
            }
        } else throw std::invalid_argument("voxelizer requires a triangle surface topology");
    }

    void apply(vsg::Geometry& geometry) override {
        for(const auto& command:geometry.commands) {
            auto draw=vsg::VertexIndexDraw::create();draw->arrays=geometry.arrays;draw->indices=geometry.indices;
            if(const auto* indexed=command->cast<vsg::DrawIndexed>()) {
                if(indexed->instanceCount!=1)throw std::invalid_argument("bake instancing before voxel import");
                draw->indexCount=indexed->indexCount;draw->firstIndex=indexed->firstIndex;draw->vertexOffset=indexed->vertexOffset;
            } else if(const auto* arrays=command->cast<vsg::Draw>()) {
                if(arrays->instanceCount!=1)throw std::invalid_argument("bake instancing before voxel import");
                auto indices=vsg::uintArray::create(arrays->vertexCount);
                for(uint32_t j=0;j<arrays->vertexCount;++j)(*indices)[j]=arrays->firstVertex+j;
                draw->assignIndices(indices);draw->indexCount=arrays->vertexCount;
            } else throw std::invalid_argument("unsupported VSG geometry draw command");
            apply(*draw);
        }
    }

private:
    vsg::dmat4 conversion;
    const assets::CornerSink& publish_;
    ImageCache images;
    std::vector<vsg::dmat4> stack_;
    std::set<std::string> reading_;
    vsg::ref_ptr<vsg::Data> image_,normalImage_,mrImage_;float metallic_=0,roughness_=.65;vsg::vec4 diffuse_{1,1,1,1};vsg::vec3 emissive_{};bool hasAppearance_=false;
    VkPrimitiveTopology topology_=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
};

}

#ifdef VOXEL_READER_MODULE
extern "C" __attribute__((visibility("default"))) void voxelDecodeLegacyMeshV1(const std::string& path,const glm::dmat4& transform,const assets::CornerSink& emit) {
    auto extension=std::filesystem::path(path).extension().string();
    std::transform(extension.begin(),extension.end(),extension.begin(),[](unsigned char c){return char(std::tolower(c));});
    auto opts = vsg::Options::create();
    opts->sharedObjects = vsg::SharedObjects::create();
    opts->paths.push_back(std::filesystem::absolute(path).parent_path().string());
    vsg::ref_ptr<vsg::Node> node;
    if(extension==".vsg") {
        opts->extensionHint=".vsgt";
        auto object=vsg::VSG::create()->read(path,opts);if(object)node=object.cast<vsg::Node>();
    } else node=vsg::read_cast<vsg::Node>(path,opts);
    if (!node) throw std::runtime_error("failed to load mesh: " + path);
    MeshTriangleCollector collector(transform,emit);
    node->accept(collector);
}

#else
VoxelModel voxelizeMesh(vsg::Node* mesh, const VoxelModelConfig& config) {
    if (!mesh) throw std::invalid_argument("voxelizeMesh: null mesh");
    if (config.displayGlass) throw std::invalid_argument("display glass mask requires a source-clipped OBJ file");
    detail::ImportedVoxelMesh data;
    const assets::CornerSink emit=[&](const auto& p,const auto& attr){data.add(p,attr);};
    MeshTriangleCollector collector(detail::voxelImportTransform(config),emit);
    mesh->accept(collector);
    return publishVoxelBake(detail::bakeMesh(data,config));
}
#endif
}
