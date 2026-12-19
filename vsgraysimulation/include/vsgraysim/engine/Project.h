#pragma once
#include <vsgraysim/engine/World.h>
#include <vsgraysim/earth/VoxelScenePackage.h>
namespace vsgraysim {
namespace earth {struct VoxelEquipmentConfig;}
// The existing Earth topic is the handoff document. References are normalized
// before a Save As; an optional checkpoint preserves authored voxel state.
struct VoxelSceneProject {
    std::string path, scenePath, mapPath;
    nlohmann::json document, equipmentDocument, packageManifest;
    static VoxelSceneProject open(const std::string&);
    earth::VoxelEquipmentConfig equipmentConfig() const;
    std::unique_ptr<earth::VoxelScene> createScene() const;
    nlohmann::json saved(const nlohmann::json& checkpoint) const;
};


namespace engine {
class IProjectService {
public:
    virtual ~IProjectService()=default;
    virtual VoxelSceneProject open(const std::string& topic) const=0;
    virtual Json publish(const std::string& path,const Json& topic) const=0;
    // Bootstrap a paused, host-owned scene using the same transforms and
    // sensor material rules as a simulation worker.
    virtual void applyLayout(earth::VoxelScene&,const Json& positions,const Json& bindings) const=0;
    virtual Json inspect(const std::string& path) const=0;
};
const IProjectService& projects();
}
}
