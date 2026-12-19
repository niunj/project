#pragma once
#include <vsgraysim/earth/VoxelScene.h>
#include <filesystem>

namespace vsgraysim::engine {
using Snapshot=earth::VoxelSceneSnapshotPtr;
using Json=nlohmann::json;

class IWorldReader {
public:
    virtual ~IWorldReader()=default;
    virtual Snapshot snapshot() const=0;
    static std::optional<earth::VoxelSceneHit> raycast(const earth::VoxelSceneSnapshot&,
        glm::dvec3 origin,glm::dvec3 direction,double range,bool terrainOnly,bool surfacePreview=false);
};
class IWorldEditor : public IWorldReader {
public:
    virtual void edit(const Json& commands,uint64_t expectedRevision,Snapshot prepared={})=0;
    virtual void restoreAuthored(Snapshot before,uint64_t expectedRevision)=0;
    virtual void importPrepared(Snapshot candidate,uint64_t expectedRevision)=0;
    virtual Json checkpoint() const=0;
    virtual void applyUsd(const std::string& path)=0;
    virtual void saveUsd(const std::string& path) const=0;
    virtual void setPaused(bool)=0;
    virtual bool paused() const=0;
};

// One owner thread. A pending load keeps the last committed world alive.
// Only local previews advance here. A subscriber can only install snapshots.
class IWorldSession : public IWorldEditor {
public:
    virtual bool open(const Json& settings)=0;
    virtual bool loading() const=0;
    virtual bool poll(bool paused)=0;
    virtual void follow()=0;
    virtual bool bind(Snapshot)=0;
    virtual void advancePreview(double seconds)=0;
    // Borrowed until replacement. Only for legacy authoring and USD adapters.
    virtual earth::VoxelScene* localScene() const=0;
};
std::unique_ptr<IWorldSession> createWorld();

class IAssetService {
public:
    virtual ~IAssetService()=default;
    virtual earth::VoxelScene::ImportPreparation prepare(const Json& document) const=0;
    virtual earth::VoxelSceneObject model(const std::string& id,const std::filesystem::path& path,
        const simcore::geo::GeoAnchor& anchor,uint32_t maxDimension=256) const=0;
};
const IAssetService& assets();

// Extension point for terrain, foliage and water authoring. Providers prepare
// a preview against one snapshot. Only existing VoxelScene transactions can
// change occupancy. No rendering provider can mutate a published snapshot.
enum class LandscapeLayer { Terrain, Vegetation, Water };
struct LandscapePlan {
    LandscapeLayer layer;
    Snapshot base;
    Json commands;
    Snapshot prepared;
};
class ILandscapeTool {
public:
    virtual ~ILandscapeTool()=default;
    virtual LandscapePlan preview(Snapshot,const Json& options) const=0;
};
void commitLandscape(IWorldEditor&,const LandscapePlan&);
}
