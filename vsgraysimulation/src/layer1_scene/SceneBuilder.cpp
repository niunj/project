#include "vsgraysim/layer1_scene/SceneBuilder.h"
#include "vsgraysim/layer0_phys/ObjCollision.h"

#include "../earth/ImportedVoxelMesh.h"
#include "../earth/VoxelModelVoxelizer.h"
#include "../../lib/voxel_assets/AssetStream.h"
#include <spdlog/spdlog.h>

#include <filesystem>
#include <algorithm>
#include <cctype>

namespace vsgraysim {

namespace {
PhysicsEngine::CollisionMesh collisionInput(const std::string& path,double scale,const std::vector<ObjMeshPart>& obj) {
    PhysicsEngine::CollisionMesh corners;
    const auto transform=glm::scale(glm::dmat4(1.),glm::dvec3(scale));
    auto ext=std::filesystem::path(path).extension().string();
    std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return std::tolower(c);});
    if(ext==".obj") {
        return objCollisionMesh(obj,transform);
    }
    const auto source=earth::voxelMeshSourcePath(path);
    const auto stream=earth::detail::legacyMesh(source)?earth::detail::streamLegacyMesh:earth::detail::streamModel;
    stream(source,transform,[&](const auto& p,const auto&){corners.push_back(p);});
    return corners;
}
}
void SceneBuilder::updatePhysicsTransforms() {
    if(!physics_)return;
    for(auto& asset:assets_)
        if(asset.followsBody&&physics_->bodyExists(asset.object))
            *asset.pose=physics_->transform(asset.object);
}

SceneBuilder::SceneBuilder(PhysParamManagerPtr phys,PhysicsEnginePtr physics,
                           std::vector<std::filesystem::path> paths)
    :phys_(std::move(phys)),physics_(std::move(physics)),paths_(std::move(paths)) {
    if(paths_.empty())paths_={"models","config","../models","../config","../../models","../../config",
                             "../build/models","build/models","../../build/models"};
}

void SceneBuilder::build() {
    if(built_)return;
    auto resolveMeshPath = [&](const std::string& mesh_path) -> std::string {
        namespace fs = std::filesystem;
        // 1. Absolute or explicitly relative path that exists as-is.
        if (fs::exists(mesh_path)) return mesh_path;
        // 2. Try each option search path.
        for (const auto& p : paths_) {
            std::string sp = p.string();
            fs::path candidate = fs::path(sp) / mesh_path;
            if (fs::exists(candidate)) return candidate.string();
            // Also try with the path stripped of "models/" prefix since
            // the option path may already point at the models dir.
            if (mesh_path.find("models/") == 0) {
                fs::path c2 = fs::path(sp) / mesh_path.substr(7);
                if (fs::exists(c2)) return c2.string();
            }
        }
        // 3. Try a few hardcoded build-relative locations.
        static const char* build_roots[] = {
            "build/models", "../build/models", "../../build/models",
            "models", "../models", "../../models",
        };
        for (const auto* r : build_roots) {
            fs::path candidate = fs::path(r) / mesh_path;
            if (fs::exists(candidate)) return candidate.string();
            if (mesh_path.find("models/") == 0) {
                fs::path c2 = fs::path(r) / mesh_path.substr(7);
                if (fs::exists(c2)) return c2.string();
            }
        }
        return mesh_path;  // return original
    };

    for (const auto& cfg : phys_->objectConfigs()) {
        std::shared_ptr<MultiSpectralGeometryNode> node;
        if(cfg.temp_update_rate_hz>0) {
            auto dyn=std::make_shared<DynamicMultiSpectralNode>();
            dyn->setObjectId(cfg.object_id);
            dyn_nodes_.push_back(dyn);
            node=std::move(dyn);
        } else {
            node=std::make_shared<MultiSpectralGeometryNode>(cfg.object_id);
            ms_nodes_.push_back(node);
        }
        if(!cfg.mesh_path.empty()) {
            const auto resolved=resolveMeshPath(cfg.mesh_path);
            auto& asset=assets_.emplace_back();
            asset.object=cfg.object_id;
            asset.path=resolved;
            asset.scale=cfg.scale;
            if(!std::filesystem::exists(resolved)) {
                spdlog::error("Layer1: missing model '{}' for '{}'",resolved,cfg.object_id);
            } else if(physics_) {
                auto ext=std::filesystem::path(resolved).extension().string();
                std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return std::tolower(c);});
                std::vector<ObjMeshPart> obj;
                if(ext==".obj")obj=loadObjMesh(resolved);
                RigidBodyDef def;
                def.object_id            = cfg.object_id;
                def.start_position       = cfg.initial_position;
                def.start_rotation_deg   = cfg.initial_rotation_deg;
                def.initial_velocity     = cfg.initial_velocity;
                def.mass                 = cfg.mass;
                def.restitution          = cfg.restitution;
                def.friction             = cfg.friction;
                def.use_convex_hull_shape = cfg.use_convex_hull;
                // Keep source corner order, precision, scaling and Bullet shape selection.
                const auto input=collisionInput(resolved,cfg.scale,obj);
                if(!input.empty()&&physics_->createRigidBodyFromMesh(input,def)) {
                    asset.followsBody=true;
                    *asset.pose=physics_->transform(def.object_id);
                }
            }
        }
        // Bind face ranges from the Layer-0 config.
        for (const auto& g : cfg.face_groups) {
            const auto* material=phys_->findFace(cfg.object_id,g.face_start);
            if (!material) throw std::runtime_error("missing scene face material");
            const uint32_t object_id_hash=material->object_id;
            node->bindFaceRange(g.face_start, g.face_end,
                                material->geo_unit_id,
                                object_id_hash);
        }

    }
    built_=true;
    spdlog::info("Layer1: scene built ({} ms nodes, {} dynamic nodes, {} apertures)",
                 ms_nodes_.size(), dyn_nodes_.size(), apertures_.size());
}

void SceneBuilder::addSensorAperture(const SensorAperture& a) {
    apertures_.push_back(a);
}

} // namespace vsgraysim
