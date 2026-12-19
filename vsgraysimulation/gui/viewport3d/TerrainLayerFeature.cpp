/// @file TerrainLayerFeature.cpp
/// @brief 地形层特性实现 (见 TerrainLayerFeature.h)。
#include "TerrainLayerFeature.h"

#include "FeatureRegistry.h"
#include "ViewportContext.h"

#include "vsgraysim/layer1_scene/TerrainSystem.h"

#include <vsg/maths/transform.h>
#include <vsg/nodes/MatrixTransform.h>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cstring>
#include <vsg/utils/Builder.h>
#include <vsg/nodes/VertexIndexDraw.h>
#include <vsg/nodes/StateGroup.h>

namespace vsgraysim { namespace viewport3d {

// ---------------------------------------------------------------------------
// ITerrainQuery 实现: 世界坐标 (居中后) → 地形局部坐标转换在本类内部完成。
// ---------------------------------------------------------------------------
class TerrainLayerFeature::Query : public ITerrainQuery {
public:
    explicit Query(TerrainLayerFeature* owner) : owner_(owner) {}

    bool hasTerrain() const override
    {
        return owner_ && owner_->terrain_ && owner_->loaded_;
    }
    double heightAtWorld(double x, double z) const override
    {
        auto* t = owner_ ? owner_->terrain_.get() : nullptr;
        if (!t) return 0.0;
        return t->heightAtWorld(x + owner_->offset_, z + owner_->offset_);
    }
    double cellSize() const override
    {
        return (owner_ && owner_->terrain_) ? owner_->terrain_->cellSize() : 0.0;
    }
    double extent() const override
    {
        return (owner_ && owner_->terrain_) ? owner_->terrain_->extent() : 0.0;
    }
    uint32_t grid() const override
    {
        return (owner_ && owner_->terrain_) ? owner_->terrain_->grid() : 0;
    }
    uint64_t nodeGeneration() const override
    {
        return (owner_ && owner_->terrain_) ? owner_->terrain_->nodeGeneration() : 0;
    }
    uint64_t heightsVersion() const override
    {
        return owner_ ? owner_->edit_version_ : 0;
    }

private:
    TerrainLayerFeature* owner_;
};

// ---------------------------------------------------------------------------
// 生命周期
// ---------------------------------------------------------------------------
// The compatibility window owns its upload mirrors. The editable height field
// and headless simulation can be constructed without a device or a window.
struct TerrainLayerFeature::Presentation {
    struct Layer {
        vsg::ref_ptr<vsg::VertexIndexDraw> draw;
        vsg::ref_ptr<vsg::vec3Array> positions,normals;
        vsg::ref_ptr<vsg::vec2Array> uv;
        vsg::ref_ptr<vsg::uintArray> indices;
        vsg::ref_ptr<vsg::ubvec4Array2D> texture;
        uint64_t geometry=0, color=0;

        void attach(vsg::MatrixTransform& parent, const TerrainSystem::Surface& src, bool water) {
            positions=vsg::vec3Array::create(src.positions.size());
            normals=vsg::vec3Array::create(src.normals.size());
            uv=vsg::vec2Array::create(src.uv.size());
            indices=vsg::uintArray::create(src.indices.size());
            texture=vsg::ubvec4Array2D::create(TerrainSystem::textureSize,TerrainSystem::textureSize,
                vsg::Data::Properties{VK_FORMAT_R8G8B8A8_UNORM});
            positions->properties.dataVariance=normals->properties.dataVariance=vsg::DYNAMIC_DATA;
            texture->properties.dataVariance=vsg::DYNAMIC_DATA;
            if(water) uv->properties.dataVariance=indices->properties.dataVariance=vsg::DYNAMIC_DATA;
            draw=vsg::VertexIndexDraw::create();
            draw->assignArrays({positions,normals,uv});
            draw->assignIndices(indices);
            draw->instanceCount=1;
            vsg::StateInfo state;
            state.lighting=state.two_sided=true;
            state.blending=water;
            state.image=texture;
            auto builder=vsg::Builder::create();
            builder->options=vsg::Options::create();
            auto group=builder->createStateGroup(state);
            group->addChild(draw);
            parent.addChild(group);
            sync(src,true);
        }

        void sync(const TerrainSystem::Surface& src, bool initial=false) {
            if(initial || geometry!=src.geometryRevision) {
                const bool topology=initial || indices->properties.dataVariance==vsg::DYNAMIC_DATA;
                for(uint32_t i=0;i<src.vertexCount;++i) {
                    const auto& p=src.positions[i]; const auto& n=src.normals[i];
                    (*positions)[i].set(p.x,p.y,p.z);
                    (*normals)[i].set(n.x,n.y,n.z);
                    if(topology) (*uv)[i].set(src.uv[i].x,src.uv[i].y);
                }
                if(topology) {
                    std::copy_n(src.indices.begin(),src.indexCount,indices->begin());
                    indices->dirty(); uv->dirty();
                }
                positions->dirty(); normals->dirty();
                draw->indexCount=src.indexCount;
                geometry=src.geometryRevision;
            }
            if(initial || color!=src.textureRevision) {
                static_assert(sizeof(glm::u8vec4)==4 && sizeof(vsg::ubvec4)==4);
                std::memcpy(texture->dataPointer(),src.rgba.data(),src.rgba.size()*4);
                texture->dirty();
                color=src.textureRevision;
            }
        }
    } land,water;
};

void TerrainLayerFeature::publishTerrain() {
    terrain_mt_->children.clear();
    presentation_=std::make_shared<Presentation>();
    presentation_->land.attach(*terrain_mt_,terrain_->terrainSurface(),false);
    presentation_->water.attach(*terrain_mt_,terrain_->waterSurface(),true);
    gen_seen_=terrain_->nodeGeneration();
}

TerrainLayerFeature::~TerrainLayerFeature() = default;

void TerrainLayerFeature::onAttach(ViewportContext& ctx)
{
    ctx_ = &ctx;
    terrain_mt_ = vsg::MatrixTransform::create();

    query_ = std::make_shared<Query>(this);
    ctx.setTerrainQuery(query_);

    if (!auto_generate_) {
        // 场景设计/仿真预览: 初始无地形, 等 loadHeightmapFile 或配置生成。
        spdlog::info("TerrainLayerFeature: attached idle (awaiting heightmap)");
        return;
    }

    if (!terrain_) terrain_ = std::make_unique<TerrainSystem>();
    applyParams();

    terrain_mt_->matrix = vsg::translate(-offset_, 0.0, -offset_);
    publishTerrain();
    // geo 模式挂到锚点 ENU 内容根 (精细编辑区落到地球表面); 否则挂世界根。
    if (auto root = ctx.contentRoot()) root->addChild(terrain_mt_);
    loaded_ = true;

    gen_seen_ = terrain_->nodeGeneration();
    ctx.requestCompile();
    spdlog::info("TerrainLayerFeature: terrain attached ({}x{}, {} m, offset {})",
                 terrain_->grid(), terrain_->grid(), terrain_->extent(), offset_);
}

void TerrainLayerFeature::onDetach(ViewportContext& ctx)
{
    ctx.setTerrainQuery(nullptr);
    query_.reset();
    if (loaded_ && terrain_mt_) ctx.removeFromWorld(terrain_mt_);
    loaded_ = false;
    terrain_mt_ = {};
    presentation_.reset();
    terrain_.reset();
    ctx_ = nullptr;
}

void TerrainLayerFeature::onFrame(ViewportContext& ctx, const FrameTick& tick)
{
    (void)tick;
    if (!terrain_) return;
    terrain_->flushPending();
    // 网格分辨率等改变 → 新顶点数组 → 需要增量编译。
    if (!presentation_ || gen_seen_ != terrain_->nodeGeneration()) {
        publishTerrain();
        ctx.requestCompile();
    } else {
        presentation_->land.sync(terrain_->terrainSurface());
        presentation_->water.sync(terrain_->waterSurface());
    }
}

void TerrainLayerFeature::configure(const nlohmann::json& params)
{
    if (!params.is_object()) return;
    if (params.contains("auto_generate"))
        auto_generate_ = params.value("auto_generate", true);
    if (params.contains("centered"))
        centered_ = params.value("centered", true);
    params_.update(params);
    if (attached() && terrain_) {
        applyParams();
        if (terrain_mt_)
            terrain_mt_->matrix = vsg::translate(-offset_, 0.0, -offset_);
    }
}

// ---------------------------------------------------------------------------
// 参数应用
// ---------------------------------------------------------------------------
void TerrainLayerFeature::applyParams()
{
    if (!terrain_) return;
    if (params_.contains("grid"))
        terrain_->setGrid(params_.value("grid", uint32_t(256)));
    if (params_.contains("extent"))
        terrain_->setExtent(params_.value("extent", 1000.0));
    if (params_.contains("height_scale"))
        terrain_->setHeightScale(params_.value("height_scale", 60.0));
    if (params_.contains("seed"))
        terrain_->setSeed(params_.value("seed", uint32_t(0)));

    const auto tt = TerrainType(params_.value("template", int(TerrainType::Plains)));
    terrain_->generate(tt);
    const auto wt = WaterType(params_.value("water", int(WaterType::Lake)));
    terrain_->applyWater(wt);
    if (params_.contains("water_level"))
        terrain_->setWaterLevel(params_.value("water_level", terrain_->waterLevel()));

    recenter();
    ++edit_version_;   // 高度场已重建
}

void TerrainLayerFeature::recenter()
{
    // 地形居中: 局部 [0, extent] → 世界 [-extent/2, +extent/2]。
    // 场景设计/仿真预览 (centered=false) 保持局部坐标, 与实体位置同系。
    offset_ = (centered_ && terrain_) ? terrain_->extent() * 0.5 : 0.0;
    if (terrain_mt_)
        terrain_mt_->matrix = vsg::translate(-offset_, 0.0, -offset_);
}

// ---------------------------------------------------------------------------
// 高度图装载 (场景模板地形)
// ---------------------------------------------------------------------------
bool TerrainLayerFeature::loadHeightmapFile(const std::string& ter_path)
{
    auto t = std::make_unique<TerrainSystem>();
    if (!t->loadHeightmap(ter_path)) {
        spdlog::warn("TerrainLayerFeature: heightmap load failed '{}'", ter_path);
        return false;
    }
    terrain_ = std::move(t);
    if (!terrain_mt_) terrain_mt_ = vsg::MatrixTransform::create();
    terrain_mt_->children.clear();
    publishTerrain();
    recenter();

    if (ctx_) {
        if (auto root = ctx_->contentRoot()) {
            auto& kids = root->children;
            if (std::find(kids.begin(), kids.end(),
                          vsg::ref_ptr<vsg::Node>(terrain_mt_)) == kids.end())
                root->addChild(terrain_mt_);
        }
        ctx_->requestCompile();
    }
    loaded_ = true;
    gen_seen_ = terrain_->nodeGeneration();
    ++edit_version_;
    spdlog::info("TerrainLayerFeature: heightmap loaded '{}' ({}x{}, offset {})",
                 ter_path, terrain_->grid(), terrain_->grid(), offset_);
    return true;
}

void TerrainLayerFeature::clearTerrain()
{
    if (!loaded_) { terrain_.reset(); return; }
    if (ctx_) ctx_->removeFromWorld(terrain_mt_);
    if (terrain_mt_) terrain_mt_->children.clear();
    presentation_.reset();
    terrain_.reset();
    loaded_ = false;
    ++edit_version_;
}

VSGVP_REGISTER_FEATURE(TerrainLayerFeature);

}} // namespace vsgraysim::viewport3d
