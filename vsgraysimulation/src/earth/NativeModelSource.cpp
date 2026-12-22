#include <vsgraysim/asset_runtime/File.h>
#include <sstream>
#include "ImportedVoxelMesh.h"
#include "NativeModelBake.h"
#include "../../lib/usd_bridge/UsdVoxelImport.h"
#include <vsgraysim/core/ObjMesh.h>
#include <spdlog/spdlog.h>
#include <filesystem>
#include <fstream>
#include <cctype>
#include <map>

namespace vsgraysim::earth {
namespace {
std::string meshExtension(const std::filesystem::path& path) {
    auto extension=path.extension().string();
    std::transform(extension.begin(),extension.end(),extension.begin(),
        [](unsigned char c){return char(std::tolower(c));});
    return extension;
}

// A previous OBJ import wrote <source>.obj.vsgb and a manifest. Recover
// the actual model only when the source and recorded material files match.
// Never substitute an arbitrary same-stem model for a standalone asset.
bool verifiedObjCache(const std::filesystem::path& cache,const std::filesystem::path& obj) {
    std::ifstream meta(cache.string()+".meta");
    bool found=false;
    std::string line;
    while(std::getline(meta,line)) {
        auto delimiter=line.find('|');
        if(delimiter==std::string::npos)return false;
        const std::filesystem::path name=line.substr(0,delimiter);
        if(name.empty()||name!=name.filename()||(name!=obj.filename()&&meshExtension(name)!=".mtl"))return false;
        const auto file=obj.parent_path()/name;
        if(!std::filesystem::is_regular_file(file))return false;
        std::ifstream stream(file,std::ios::binary);
        if(!stream)return false;
        uint64_t stamp=1469598103934665603ull,bytes=0; // original cache writer's seed
        char buffer[65536];
        while(stream) {
            stream.read(buffer,sizeof(buffer));
            const auto n=stream.gcount();
            bytes+=n;
            for(std::streamsize i=0;i<n;++i)
                stamp=(stamp^static_cast<unsigned char>(buffer[i]))*1099511628211ull;
        }
        if(!stream.eof()||line.substr(delimiter+1)!=std::to_string(stamp)+"|"+std::to_string(bytes))return false;
        found|=name==obj.filename();
    }
    return found&&meta.eof();
}

using Parts=std::vector<ObjMeshPart>;
using Names=std::vector<std::string>;

// Cache dependency discovery by the OBJ generation. Material sidecars may
// change independently. Texture contents are versioned by readImage().
std::shared_ptr<const Names> dependencies(const asset::File& file,bool material=false) {
    return asset::Cache::shared().load<Names>(
        file.key(asset::Kind::Model,material?"mtl/map_Kd":"obj/mtllib"),[&] {
            auto files=std::make_shared<Names>();
            std::ifstream stream(file.path);
            std::string line;
            while(std::getline(stream,line)) {
                const auto pos=line.find_first_not_of(" \t");
                if(pos==std::string::npos||line.compare(pos,6,material?"map_Kd":"mtllib"))continue;
                std::istringstream tokens(line);
                std::string tag,name;
                tokens>>tag;
                if(!material&&tag=="mtllib"&&tokens>>name)files->push_back(name);
                if(material&&tag=="map_Kd"&&std::getline(tokens,name)) {
                    const auto start=name.find_first_not_of(" \t\r");
                    if(start!=std::string::npos)
                        files->push_back(name.substr(start,name.find_last_not_of(" \t\r")-start+1));
                }
            }
            if(!stream.eof())throw std::runtime_error("cannot read model dependencies");
            file.verify();
            return files;
        },[](const Names& names){
            size_t bytes=sizeof(names)+names.capacity()*sizeof(std::string);
            for(const auto& name:names)bytes+=name.capacity();
            return bytes;
        });
}
asset::Key objKey(const asset::File& file,const Names& materials,bool includeTextures=false,Names* sidecars=nullptr) {
    auto key=file.key(asset::Kind::Model,"obj/parts");
    for(const auto& name:materials) {
        const auto path=file.path.parent_path()/name;
        if(!std::filesystem::is_regular_file(path)){key.version+="|missing";continue;}
        const asset::File mtl(path);
        if(sidecars)sidecars->push_back(mtl.path.string());
        key.version+="|"+mtl.version;
        if(!includeTextures)continue;
        // Match streamObj's base directory. Do not parse the complete mesh
        // just to check whether a previously baked volume can be reused.
        const auto maps=dependencies(mtl,true);
        for(const auto& map:*maps) {
            const auto texture=file.path.parent_path()/map;
            if(std::filesystem::is_regular_file(texture)){
                const asset::File image(texture);
                if(sidecars)sidecars->push_back(image.path.string());
                key.version+="|"+image.version;
            }else key.version+="|missing";
        }
    }
    return key;
}
std::shared_ptr<const Parts> parsedObj(const asset::File& file) {
    const auto names=dependencies(file);
    const auto key=objKey(file,*names);
    return asset::Cache::shared().load<Parts>(key,[&]{
        auto result=std::make_shared<Parts>(loadObjMesh(file.path.string()));
        if(result->empty())throw std::runtime_error("failed to load OBJ geometry: "+file.path.string());
        file.verify();
        if(!(objKey(file,*names)==key))throw std::runtime_error("OBJ materials changed during loading");
        return result;
    },[](const Parts& parts){
        size_t bytes=sizeof(parts)+parts.capacity()*sizeof(ObjMeshPart);
        for(const auto& p:parts)bytes+=(p.positions.capacity()+p.normals.capacity())*sizeof(glm::vec3)+
            p.indices.capacity()*sizeof(uint32_t)+p.uvs.capacity()*sizeof(glm::vec2)+
            p.material.name.capacity()+p.material.map_kd.capacity();
        return bytes;
    });
}

void streamObj(const std::string& path,const glm::dmat4& conversion,const assets::CornerSink& emit) {
    const auto parts=parsedObj(asset::File(path));
    size_t corners=0;
    std::map<std::filesystem::path,assets::ImagePtr> textures;
    const auto normalMatrix=glm::transpose(glm::inverse(conversion));
    for (const auto& part : *parts) {
        detail::VoxelSourceVertex material;
        material.present=true;
        const auto& color=part.material.diffuse;
        material.color=glm::vec4(color.r,color.g,color.b,color.a);
        material.roughness=part.roughness.value_or(std::sqrt(2.f/102.f));
        material.metallic=part.metallic;
        material.specularStrength=part.specularStrength;
        if (!part.material.map_kd.empty()) {
            const auto file=(std::filesystem::path(path).parent_path()/part.material.map_kd).lexically_normal();
            auto [entry,inserted]=textures.try_emplace(file);
            if (inserted) {
                entry->second=assets::readImage(file.string(),assets::TextureEncoding::Srgb);
                if (!entry->second) spdlog::warn("voxel OBJ uses diffuse colour because it could not read {}",file.string());
            }
            material.image=entry->second;
        }
        for (auto index : part.indices) {
            auto vertex=material;
            const auto& normal=part.normals.at(index);
            const auto n=normalMatrix*glm::dvec4(normal.x,normal.y,normal.z,0.);
            if(glm::length(glm::vec3(n))>0.f)vertex.normal=glm::normalize(glm::vec3(n));
            const auto& uv=part.uvs.at(index);
            vertex.uv=glm::vec2(uv.x,uv.y);
            const auto& p=part.positions.at(index);
            if(++corners>assets::maxCorners)throw std::runtime_error("OBJ exceeds triangle budget");
            emit(glm::dvec3(conversion*glm::dvec4(p.x,p.y,p.z,1.)),vertex);
        }
    }

}

}
std::string modelSourceVersion(const std::string& path,std::vector<std::string>* sidecars) {
    const asset::File file(path);
    if(meshExtension(path)!=".obj")return file.version;
    return objKey(file,*dependencies(file),true,sidecars).version;
}

std::string voxelMeshSourcePath(const std::string& path) {
    const auto extension=meshExtension(path);
    const bool osg=extension==".osg" || extension==".osgb" || extension==".ive" || extension==".osgt";
    const bool vsg=extension==".vsg" || extension==".vsgt" || extension==".vsgb";
    if (!osg && !vsg) return path;
    // Use only explicitly associated replacements. A same-stem OBJ or GLB
    // may be a different LOD or have a different coordinate convention.
    for (const char* suffix : {".native.glb",".native.gltf",".native.obj"}) {
        const auto candidate=path+suffix;
        if (std::filesystem::is_regular_file(candidate)) return candidate;
    }
    if(extension==".vsgb"){
        const auto original=std::filesystem::path(path).replace_extension();
        if(meshExtension(original)==".obj"&&verifiedObjCache(path,original))return original.string();
    }
    if (osg) {
        const auto converted=std::filesystem::path(path).replace_extension(".vsgb");
        if (std::filesystem::is_regular_file(converted)) return voxelMeshSourcePath(converted.string());
        throw std::runtime_error("Convert legacy OSG/IVE to a .native.glb, .native.gltf or .native.obj sidecar: "+path);
    }
    return path;
}


bool detail::legacyMesh(const std::string& path) {
    const auto ext=meshExtension(path);
    return ext==".vsg"||ext==".vsgb"||ext==".vsgt";
}

void detail::streamModel(const std::string& path,const glm::dmat4& transform,const assets::CornerSink& emit) {
    if(!emit)throw std::invalid_argument("missing model sink");
    const auto ext=meshExtension(path);
    if(ext==".obj")return streamObj(path,transform,emit);
    if(ext==".usd"||ext==".usda"||ext==".usdc") {
#if VSGRAYSIM_HAVE_USD
        return streamUsdVoxelMesh(path,transform,emit);
#else
        throw std::runtime_error("Enable OpenUSD (VSGRAYSIM_ENABLE_USD) to import "+path);
#endif
    }
    assets::streamMesh(path,transform,emit);
}
}
