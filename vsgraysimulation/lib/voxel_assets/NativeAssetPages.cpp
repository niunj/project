#include "../../src/earth/ImportedVoxelMesh.h"
#include "../../src/earth/NativeModelBake.h"
#include "NativeAssetPages.h"
#include <glm/gtc/matrix_transform.hpp>
#include <vsgraysim/earth/EmissionPack.h>

#include <algorithm>
#include <map>
#include <tuple>

namespace vsgraysim::earth {
namespace {
using namespace render;
using assets::TextureEncoding;
using assets::Corner;

struct TextureInput {
    const assets::Image* image;
    uint32_t width() const {return image?image->width:1;}
    uint32_t height() const {return image?image->height:1;}
    std::array<uint8_t,4> pixel(uint32_t x,uint32_t y,uint32_t w,uint32_t h) const {
        if (!image) return {255,255,255,255};
        const uint32_t tx=uint64_t(x)*width()/w,ty=uint64_t(y)*height()/h;
        const auto* p=image->rgba.data()+4ull*(ty*width()+tx);
        return {p[0],p[1],p[2],p[3]};
    }
};

uint8_t unormByte(double value) {
    return uint8_t(std::lround(255*std::clamp(value,0.,1.)));
}

float linearByte(uint8_t encoded, TextureEncoding encoding) {
    const float u=encoded/255.f;
    return encoding==TextureEncoding::Data?u:u<=.04045f?u/12.92f:std::pow((u+.055f)/1.055f,2.4f);
}

template<class Paint> uint32_t addTexture(NativeVoxelScene& scene,uint32_t width,uint32_t height,
                                          NativeTextureEncoding encoding,bool mask,Paint paint) {
    if(!width||!height||width>16384||height>16384)throw std::runtime_error("invalid native model texture extent");
    auto page=std::make_shared<NativeTexturePage>();
    page->width=width;page->height=height;page->encoding=encoding;
    page->maximumMipLevels=mask?1:0;
    page->rgba.resize(4ULL*width*height);
    for(uint32_t y=0;y<height;++y)for(uint32_t x=0;x<width;++x)
        paint(page->rgba.data()+4ULL*(y*uint64_t(width)+x),x,y);
    const auto index=uint32_t(scene.textures.size());
    scene.textures.push_back(std::move(page));
    return index;
}

NativeSurfaceDraw materialDraw(NativeVoxelScene& scene,const Corner& m) {
    NativeSurfaceDraw draw;
    draw.object="preview";
    draw.tint={m.color.r,m.color.g,m.color.b,m.color.a};
    draw.transparent=m.blend||m.transmission>0.f||m.color.a<1.f;
    draw.surface={1.f,m.roughness,m.metallic,std::clamp(m.alphaCutoff,0.f,1.f)};
    if(m.image) {
        const auto encoding=m.baseEncoding==TextureEncoding::Srgb?NativeTextureEncoding::Srgb:NativeTextureEncoding::Linear;
        auto page=std::make_shared<NativeTexturePage>();
        page->width=m.image->width;
        page->height=m.image->height;
        page->rgba=m.image->rgba;
        page->encoding=encoding;
        page->maximumMipLevels=m.alphaCutoff>=0.f?1:0;
        draw.texture=uint32_t(scene.textures.size());
        scene.textures.push_back(std::move(page));
    }
    if(m.normalImage||m.specularImage||m.specularStrength!=1.f) {
        const TextureInput input(m.normalImage.get()),specular(m.specularImage.get());
        const auto& layout=uint64_t(input.width())*input.height()>=uint64_t(specular.width())*specular.height()?
            input:specular;
        const auto width=layout.width(),height=layout.height();
        draw.normalTexture=addTexture(scene,width,height,NativeTextureEncoding::Linear,false,
            [&](auto* bytes,uint32_t x,uint32_t y){
                const auto p=input.pixel(x,y,width,height);
                glm::vec3 normal((p[0]/127.5f-1.f)*m.normalScale,(p[1]/127.5f-1.f)*m.normalScale,p[2]/127.5f-1.f);
                normal=m.normalImage&&glm::length(normal)>1.e-5f?normal*(1.f/glm::length(normal)):glm::vec3{0,0,1};
                for(int c=0;c<3;++c)bytes[c]=unormByte(normal[c]*.5f+.5f);
                bytes[3]=unormByte(m.specularStrength*specular.pixel(x,y,width,height)[3]/255.f);
            });
    }
    if(m.mrImage||m.occlusionImage||draw.transparent) {
        const TextureInput material(m.mrImage.get()),occlusion(m.occlusionImage.get());
        const auto w=std::max(material.width(),occlusion.width()),h=std::max(material.height(),occlusion.height());
        draw.surfaceTexture=addTexture(scene,w,h,NativeTextureEncoding::Linear,draw.transparent,
            [&](auto* bytes,uint32_t x,uint32_t y){
                const auto mr=material.pixel(x,y,w,h),ao=occlusion.pixel(x,y,w,h);
                bytes[0]=unormByte(1.f-m.occlusionStrength*(1.f-ao[0]/255.f));
                bytes[1]=mr[1];bytes[2]=mr[2];
                bytes[3]=m.transmission>0.f?uint8_t(254-std::lround(253.f*std::clamp(m.transmission,0.f,1.f))):
                    draw.transparent?0:255;
            });
    }
    if(m.emissionImage||m.emissive.x>0.f||m.emissive.y>0.f||m.emissive.z>0.f) {
        const TextureInput input(m.emissionImage.get());
        draw.emissiveTexture=addTexture(scene,input.width(),input.height(),NativeTextureEncoding::Rgb9e5,false,
            [&](auto* bytes,uint32_t x,uint32_t y){
                const auto p=input.pixel(x,y,input.width(),input.height());
                writeEmissionRgb(bytes,{m.emissive.x*linearByte(p[0],m.emissionEncoding),
                    m.emissive.y*linearByte(p[1],m.emissionEncoding),m.emissive.z*linearByte(p[2],m.emissionEncoding)});
            });
    }
    return draw;
}

auto materialKey(const Corner& m) {
    return std::tuple(m.image.get(),m.normalImage.get(),m.mrImage.get(),m.emissionImage.get(),m.occlusionImage.get(),
        m.specularImage.get(),m.metallic,m.roughness,m.alphaCutoff,m.occlusionStrength,m.normalScale,m.transmission,
        m.specularStrength,m.baseEncoding,
        m.emissionEncoding,m.blend,m.color.r,m.color.g,m.color.b,m.color.a,m.emissive.r,m.emissive.g,m.emissive.b);
}

}

render::NativeVoxelScene publishAssetPages(const std::function<void(const assets::CornerSink&)>& stream) {
    using MaterialKey=decltype(materialKey(Corner{}));
    using VertexKey=std::array<float,8>;
    struct Part {NativeSurfaceDraw draw;NativeGeometryPage page;std::map<VertexKey,uint32_t> vertices;};
    struct Binding {NativeSurfaceDraw draw;std::array<assets::ImagePtr,6> sourceTextures;};
    std::map<MaterialKey,Part> parts;
    // Texture addresses are useful for lookup only. Never use pointer order
    // to determine archive page IDs or transparent draw order.
    std::vector<Part*> orderedParts;
    std::map<MaterialKey,Binding> bindings;
    NativeVoxelScene scene;
    scene.revision=scene.contentRevision=1;
    // Unplaced assets use a zero-longitude preview frame. Real scenes supply
    // their own anchor and UTC when composing the object into the world.
    scene.weather.utcHours=10.;
    const auto publish=[&](Part& part) {
        if(part.page.indices.empty())return;
        part.page.sphere=nativePageSphere(part.page);
        part.draw.geometry=uint32_t(scene.geometry.size());
        scene.geometry.push_back(std::make_shared<const NativeGeometryPage>(std::move(part.page)));
        scene.draws.push_back(part.draw);
        part.page={};
        part.vertices.clear();
    };
    std::array<glm::dvec3,3> points;
    std::array<Corner,3> attributes;
    size_t corners=0;
    stream([&](const glm::dvec3& point,const Corner& attribute){
        constexpr size_t cornerLimit=24'000'000;
        if(corners>=cornerLimit)throw std::runtime_error("native model preview exceeds eight million triangles");
        const size_t corner=corners++%3;
        points[corner]=point;attributes[corner]=attribute;
        if(corner!=2)return;
        auto material=attributes[0];
        material.color=(material.color+attributes[1].color+attributes[2].color)*(1.f/3.f);
        // A graded vertex colour must not create an unlimited number of materials.
        for(size_t c=0;c<4;++c)if(attributes[0].color[c]!=attributes[1].color[c]||attributes[0].color[c]!=attributes[2].color[c])
            material.color[c]=std::round(material.color[c]*31.f)/31.f;
        const auto [entry,inserted]=parts.try_emplace(materialKey(material));
        auto& part=entry->second;
        if(inserted) {
            orderedParts.push_back(&part);
            auto untinted=material;
            untinted.blend|=material.color.a<1.f;
            untinted.color=glm::vec4{1,1,1,1};
            const auto [binding,allocate]=bindings.try_emplace(materialKey(untinted));
            if(allocate) {
                binding->second.draw=materialDraw(scene,untinted);
                // Paged legacy sources can release their graph as we walk it.
                // Hold textures until the pointer-based material cache is gone.
                binding->second.sourceTextures={material.image,material.normalImage,material.mrImage,
                    material.emissionImage,material.occlusionImage,material.specularImage};
            }
            part.draw=binding->second.draw;
            part.draw.tint={material.color.r,material.color.g,material.color.b,material.color.a};
        }
        if(part.page.indices.size()>=12288)publish(part);
        const auto& [a,b,c]=points;
        const auto face=glm::cross(b-a,c-a);
        const auto normal=glm::length(face)>1.e-10?glm::vec3(face*(1./glm::length(face))):glm::vec3{0,1,0};
        for(size_t i=0;i<3;++i) {
            const auto p=glm::vec3(points[i]);
            const auto& attr=attributes[i];
            const auto n=glm::length(attr.normal)>1.e-5f?attr.normal:normal;
            const VertexKey key{p.x,p.y,p.z,n.x,n.y,n.z,attr.uv.x,attr.uv.y};
            if(!std::all_of(key.begin(),key.end(),[](float value){return std::isfinite(value);}))
                throw std::runtime_error("native model surface corner is not finite");
            const auto [vertex,add]=part.vertices.try_emplace(key,uint32_t(part.page.vertices.size()));
            if(add)part.page.vertices.push_back({{p.x,p.y,p.z},{n.x,n.y,n.z},{attr.uv.x,attr.uv.y}});
            part.page.indices.push_back(vertex->second);
        }
    });
    if(!corners||corners%3)throw std::runtime_error("native model has no complete surface");
    for(auto* part:orderedParts)publish(*part);
    validateNativeVoxelScene(scene);
    return scene;
}

render::NativeVoxelScene publishStreamedModel(const std::filesystem::path& path,std::string_view upAxis) {
    if(upAxis!="y" && upAxis!="z")throw std::invalid_argument("model up axis must be y or z");
    glm::dmat4 conversion(1.);
    if(upAxis=="z")conversion=glm::rotate(conversion,-glm::half_pi<double>(),glm::dvec3(1,0,0));
    return publishAssetPages([&](const assets::CornerSink& emit){
        detail::streamModel(voxelMeshSourcePath(path.string()),conversion,emit);
    });
}
}
