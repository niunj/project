/// @file SensorFovFeature.cpp
/// @brief 传感器视锥特性实现 (见 SensorFovFeature.h)。
#include "SensorFovFeature.h"

#include "FeatureRegistry.h"
#include "ViewportContext.h"
#include "ViewportKit.h"
#include "VoxelSceneFeature.h"
#include <vsgraysim/model_packages/equipment/VisualRegistry.h>

#pragma push_macro("slots")
#undef slots
#include <vsgraysim/earth/VoxelEquipmentRuntime.h>
#pragma pop_macro("slots")
#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsg/maths/transform.h>
#include <vsg/nodes/Group.h>
#include <vsg/nodes/Layer.h>
#include <vsg/nodes/StateGroup.h>
#include <vsg/commands/Draw.h>
#include <vsg/utils/GraphicsPipelineConfigurator.h>
#include <vsg/utils/Builder.h>
#include <vsg/utils/ShaderCompiler.h>
#include <vsg/text/Font.h>
#include <vsg/text/GpuLayoutTechnique.h>
#include <vsg/text/StandardLayout.h>
#include <vsg/text/Text.h>
#include <spdlog/spdlog.h>

#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QRawFont>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <set>
#include <vector>

namespace vsgraysim { namespace viewport3d {

namespace {
/// 航迹线/视锥统一样式: 线宽 2, 负深度偏移避免被地形/模型遮挡。
const gui::ViewportKit::LineStyle kFovLineStyle{2.0f, true};

// Keep this angular grid and its std140 packing in sync with radar_lobe.frag.
constexpr unsigned terrainGridSize=9;
constexpr unsigned terrainGridVectors=(terrainGridSize*terrainGridSize+3)/4;

struct RadarSlopes {
    double power, horizontal, vertical;
};

RadarSlopes radarSlopes(const model_sdk::EquipmentVisualStyle& style,double exponent)
{
    const double power=std::tan(std::acos(std::exp(std::log(.5)/exponent)));
    return {power,std::min(power,std::tan(vsg::radians(style.horizontalDegrees*.5))),
        std::min(power,std::tan(vsg::radians(style.verticalDegrees*.5)))};
}

// Measure distance to the nearest pixel in one class, in units of one third
// of a texel. Diagonal steps approximate the Euclidean distance.
std::vector<int> glyphDistance(const QImage& mask, bool toInk)
{
    const int width = mask.width();
    const int height = mask.height();
    std::vector<int> distance(width * height, 3 * (width + height));
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            if ((mask.constScanLine(y)[x] >= 128) == toInk)
                distance[y * width + x] = 0;

    const auto sweep = [&](int startX, int startY, int step) {
        for (int y = startY; y >= 0 && y < height; y += step) {
            for (int x = startX; x >= 0 && x < width; x += step) {
                auto& value = distance[y * width + x];
                const int previousX = x - step;
                const int previousY = y - step;
                if (previousX >= 0 && previousX < width)
                    value = std::min(value, distance[y * width + previousX] + 3);
                if (previousY < 0 || previousY >= height) continue;
                for (int dx = -1; dx <= 1; ++dx)
                    if (x + dx >= 0 && x + dx < width)
                        value = std::min(value, distance[previousY * width + x + dx] + (dx == 0 ? 3 : 4));
            }
        }
    };
    sweep(0, 0, 1);
    sweep(width - 1, height - 1, -1);
    return distance;
}

vsg::ref_ptr<vsg::Font> overlayFont()
{
    static const auto font = []() -> vsg::ref_ptr<vsg::Font> {
        constexpr float fontPixels = 48.0f;
        constexpr int padding = 5;
        constexpr int cell = 80;
        constexpr int columns = 16;
        constexpr int rows = 6;
        constexpr int atlasWidth = cell * columns;
        constexpr int atlasHeight = cell * rows;
        QRawFont typeface(QString::fromStdString(gui::ViewportKit::resolveAssetPath("fonts/NotoSansCJKSC.ttf")),
                          fontPixels, QFont::PreferNoHinting);
        if (!typeface.isValid()) return {};
        auto result = vsg::Font::create();
        auto atlas = vsg::byteArray2D::create(atlasWidth, atlasHeight, vsg::Data::Properties{VK_FORMAT_R8_SNORM});
        std::fill(atlas->begin(), atlas->end(), static_cast<int8_t>(-127));
        result->atlas = atlas;
        result->charmap = vsg::uintArray::create(128);
        std::fill(result->charmap->begin(), result->charmap->end(), 0u);
        result->glyphMetrics = vsg::GlyphMetricsArray::create(96);
        std::fill(result->glyphMetrics->begin(), result->glyphMetrics->end(), vsg::GlyphMetrics{});
        result->ascender = typeface.ascent() / fontPixels;
        result->descender = -typeface.descent() / fontPixels;
        result->height = (typeface.ascent() + typeface.descent() + typeface.leading()) / fontPixels;

        // These diagnostic captions use printable ASCII. Keep glyph zero as
        // the fallback entry in both the CPU and the GPU text layouts.
        for (int code = 32; code <= 126; ++code) {
            const auto glyphs = typeface.glyphIndexesForString(QString(QChar(code)));
            if (glyphs.isEmpty() || glyphs.front() == 0) continue;
            const auto path = typeface.pathForGlyph(glyphs.front());
            const auto advance = typeface.advancesForGlyphIndexes(glyphs);
            if (advance.isEmpty()) continue;
            const int index = code - 31;
            result->charmap->at(code) = index;
            auto& metrics = result->glyphMetrics->at(index);
            metrics.horiAdvance = advance.front().x() / fontPixels;
            metrics.vertAdvance = result->height;
            if (path.isEmpty()) continue;
            const QRect bounds = path.boundingRect().toAlignedRect().adjusted(-padding, -padding, padding, padding);
            if (bounds.width() > cell || bounds.height() > cell) continue;

            QImage mask(bounds.size(), QImage::Format_Grayscale8);
            mask.fill(0);
            {
                QPainter painter(&mask);
                painter.setRenderHint(QPainter::Antialiasing);
                painter.translate(-bounds.x(), -bounds.y());
                painter.fillPath(path, Qt::white);
            }
            const auto ink = glyphDistance(mask, true);
            const auto background = glyphDistance(mask, false);
            const int x0 = ((index - 1) % columns) * cell;
            const int y0 = ((index - 1) / columns) * cell;
            for (int y = 0; y < mask.height(); ++y) {
                for (int x = 0; x < mask.width(); ++x) {
                    const int pixel = y * mask.width() + x;
                    const int distance = background[pixel] - ink[pixel];
                    const int value = std::clamp(distance * 127 / (3 * padding), -127, 127);
                    atlas->at(x0 + x, y0 + y) = static_cast<int8_t>(value);
                }
            }
            metrics.width = bounds.width() / fontPixels;
            metrics.height = bounds.height() / fontPixels;
            metrics.horiBearingX = bounds.x() / fontPixels;
            metrics.horiBearingY = -bounds.y() / fontPixels;
            metrics.uvrect = vsg::vec4(
                x0 / float(atlasWidth), (y0 + bounds.height()) / float(atlasHeight),
                (x0 + bounds.width()) / float(atlasWidth), y0 / float(atlasHeight));
        }
        return result;
    }();
    return font;
}

vsg::ref_ptr<vsg::Node> makeRadarLobe(const QColor& color,double range,double exponent,
    double hSlope,double vSlope,vsg::ref_ptr<vsg::vec4Array> terrainRanges)
{
    static const auto stages=[] {
        const auto path=gui::ViewportKit::resolveAssetPath("shaders/viewport");
        vsg::ShaderStages result{
            vsg::ShaderStage::read(VK_SHADER_STAGE_VERTEX_BIT,"main",path+"/radar_lobe.vert"),
            vsg::ShaderStage::read(VK_SHADER_STAGE_FRAGMENT_BIT,"main",path+"/radar_lobe.frag")};
        auto compiler=vsg::ShaderCompiler::create();
        if (!result[0] || !result[1] || !compiler || !compiler->supported() || !compiler->compile(result)) {
            spdlog::warn("SensorFovFeature: radar lobe shaders could not be compiled");
            result.clear();
        }
        return result;
    }();
    if (stages.empty()) return {};
    auto shader=vsg::ShaderSet::create(stages);
    shader->addPushConstantRange("camera","",VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,128);
    shader->addDescriptorBinding("tint","",0,0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shader->addDescriptorBinding("beam","",0,1,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    shader->addDescriptorBinding("terrain","",0,2,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,{});
    auto pipeline=vsg::GraphicsPipelineConfigurator::create(shader);
    pipeline->assignDescriptor("tint",vsg::vec4Value::create(
        vsg::vec4(color.redF(),color.greenF(),color.blueF(),1.f)));
    pipeline->assignDescriptor("beam",vsg::vec4Value::create(
        vsg::vec4(float(hSlope),float(vSlope),.86f,float(exponent))));
    pipeline->assignDescriptor("terrain",terrainRanges);
    for (const auto& state:pipeline->pipelineStates) {
        if (auto depth=state.cast<vsg::DepthStencilState>()) {
            depth->depthWriteEnable=VK_FALSE;
            depth->depthCompareOp=VK_COMPARE_OP_GREATER_OR_EQUAL;
        }
        if (auto raster=state.cast<vsg::RasterizationState>()) raster->cullMode=VK_CULL_MODE_NONE;
        if (auto blend=state.cast<vsg::ColorBlendState>()) for (auto& attachment:blend->attachments) {
            attachment.blendEnable=VK_TRUE;
            attachment.srcColorBlendFactor=VK_BLEND_FACTOR_ONE;
            attachment.dstColorBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            attachment.srcAlphaBlendFactor=VK_BLEND_FACTOR_ONE;
            attachment.dstAlphaBlendFactor=VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        }
    }
    shader->variants.emplace(pipeline->shaderHints,shader->stages);
    pipeline->init();
    auto group=vsg::StateGroup::create();
    pipeline->copyTo(group);
    group->addChild(vsg::Draw::create(36,1,0,0));
    auto proxy=vsg::MatrixTransform::create(vsg::scale(range*hSlope,range*vSlope,range));
    proxy->addChild(group);
    return proxy;
}

vsg::ref_ptr<vsg::Node> makeRadarGate(const model_sdk::EquipmentVisualStyle& style,const QColor& color,
    double nearRange,double exponent,vsg::ref_ptr<vsg::vec4Array> terrainRanges,ViewportContext& ctx)
{
    const double halfPower=std::acos(std::exp(std::log(.5)/exponent));
    const auto [powerSlope,hSlope,vSlope]=radarSlopes(style,exponent);
    const double range=style.rangeMetres;
    auto group=vsg::Group::create();
    const auto gateDirection=[&](double angle) {
        const double x=std::cos(angle),y=std::sin(angle);
        const double slope=std::min({powerSlope,hSlope/std::max(std::abs(x),1e-10),
            vSlope/std::max(std::abs(y),1e-10)});
        return vsg::normalize(vsg::dvec3(x*slope,y*slope,1.));
    };
    constexpr int segments=96;
    constexpr gui::ViewportKit::LineStyle lineStyle{1.f,false,true};
    std::vector<vsg::vec3> boundary;
    for(int i=0;i<segments;i+=2){
        const auto a=gateDirection(2.*vsg::PI*i/segments);
        const auto b=gateDirection(2.*vsg::PI*(i+1)/segments);
        for(const double radius:{nearRange,range}){
            if(radius==0.)continue;
            boundary.emplace_back(a*radius);
            boundary.emplace_back(b*radius);
        }
    }
    for(int i=0;i<4;++i){
        const auto d=gateDirection(i*vsg::PI*.5);
        for(int dash=0;dash<12;++dash){
            const double interval=(range-nearRange)/12.;
            boundary.emplace_back(d*(nearRange+dash*interval));
            boundary.emplace_back(d*(nearRange+(dash+.46)*interval));
        }
    }
    if(auto lines=gui::ViewportKit::makeLineSegments(boundary,QColor("#a99edf"),lineStyle)) group->addChild(lines);
    if(auto lobe=makeRadarLobe(color,range,exponent,powerSlope,powerSlope,terrainRanges))group->addChild(lobe);

    const auto font=overlayFont();
    if(font){
        const bool clipped=powerSlope>hSlope || powerSlope>vSlope;
        const auto length=[](double metres) {
            return metres>=1000.?QString::number(metres/1000.,'f',2)+" km":QString::number(metres,'f',1)+" m";
        };
        const auto caption=QStringLiteral("SLANT GATE  %1 - %2\nHPBW  %3 deg%4\nSIDELOBES UNMODELLED").arg(
            length(nearRange),length(range),QString::number(2.*vsg::degrees(halfPower),'f',2),
            clipped?QStringLiteral("  /  GATE FOV LIMITED"):QString());
        const float size=float(std::clamp(range*.017,.8,250.));
        auto layout=vsg::StandardLayout::create();
        layout->billboard=true;
        layout->horizontalAlignment=vsg::StandardLayout::CENTER_ALIGNMENT;
        layout->horizontal={size,0.f,0.f};
        layout->vertical={0.f,size,0.f};
        layout->position=vsg::vec3(0.f,float(range*vSlope)+size*2.f,float(range/std::hypot(1.,vSlope)));
        layout->color=vsg::vec4(.69f,.98f,.82f,1.f);
        layout->outlineColor=vsg::vec4(.025f,.06f,.06f,1.f);
        layout->outlineWidth=.13f;
        auto text=vsg::Text::create();
        text->layout=layout;text->font=font;text->text=vsg::stringValue::create(caption.toStdString());
        text->setup(96,ctx.options());
        group->addChild(text);
    }
    return group;
}

vsg::ref_ptr<vsg::Node> equipmentVolume(const model_sdk::EquipmentVisualStyle& style,const QColor& color,
    double nearRange,double exponent,vsg::ref_ptr<vsg::vec4Array> terrainRanges,ViewportContext& ctx)
{
    constexpr gui::ViewportKit::LineStyle translucent{1.f,false,true};
    vsg::ref_ptr<vsg::Node> mesh;
    const double range=style.rangeMetres;
    if (style.volume==model_sdk::EquipmentVolume::ImagingFrustum) {
        mesh=gui::ViewportKit::makeFrustumWalls({}, {0,0,1}, {1,0,0}, {0,1,0},
            range,style.horizontalDegrees,style.verticalDegrees,color,.28f,.10f,translucent);
    } else mesh=makeRadarGate(style,color,nearRange,exponent,terrainRanges,ctx);
    if(!mesh)return {};
    auto layer=vsg::Layer::create();
    layer->binNumber=1;
    layer->child=mesh;
    return layer;
}

std::optional<double> updateRadarTerrain(vsg::vec4Array& ranges,const earth::VoxelSceneSnapshot& snapshot,
    const vsg::dmat4& aperture,double range,double powerSlope,std::optional<double> referenceSeaLevel={})
{
    const auto origin=aperture*vsg::dvec3{};
    std::optional<double> onAxis;
    bool changed=false;
    float hasObstruction=0.f;
    const bool hasTerrain=std::any_of(snapshot.objects.begin(),snapshot.objects.end(),
        [](const auto& entry){return entry.second.role=="terrain";});
    for (unsigned y=0;y<terrainGridSize;++y) {
        for (unsigned x=0;x<terrainGridSize;++x) {
            const unsigned index=y*terrainGridSize+x;
            const double h=(2.*x/(terrainGridSize-1)-1.)*powerSlope;
            const double v=(2.*y/(terrainGridSize-1)-1.)*powerSlope;
            const auto axis=aperture*vsg::dvec4(h,v,1.,0.);
            const auto direction=vsg::normalize(vsg::dvec3(axis.x,axis.y,axis.z));
            float cutoff=1.f;
            if (hasTerrain) {
                if (const auto hit=earth::raycastVoxelScene(snapshot,simcore::toBody(origin),simcore::toBody(direction),range,true)) {
                    cutoff=float(std::clamp(hit->distance/range,0.,1.));
                    hasObstruction=1.f;
                    if (x==terrainGridSize/2 && y==terrainGridSize/2) onAxis=hit->distance;
                }
            }
            if (referenceSeaLevel&&direction.y<0.&&origin.y>*referenceSeaLevel) {
                const double fraction=(*referenceSeaLevel-origin.y)/(direction.y*range);
                cutoff=std::min(cutoff,float(std::clamp(fraction,0.,1.)));
                if (cutoff<1.f) hasObstruction=1.f;
            }
            auto& previous=ranges[index/4][index%4];
            changed|=previous!=cutoff;
            previous=cutoff;
        }
    }
    auto& maskEnabled=ranges[terrainGridVectors-1].w;
    changed|=maskEnabled!=hasObstruction;
    maskEnabled=hasObstruction;
    if (changed) ranges.dirty();
    return onAxis;
}

vsg::ref_ptr<vsg::Node> makeAntenna(double span)
{
    auto builder=vsg::Builder::create();
    auto root=vsg::Group::create();
    vsg::GeometryInfo bar;
    bar.dx={float(span),0,0};bar.dy={0,float(span*.11),0};bar.dz={0,0,float(span*.12)};
    bar.color=vsg::vec4(.57f,.64f,.67f,1.f);
    root->addChild(builder->createBox(bar));
    bar.position.z=float(span*.062);
    bar.dx.x*=.86f;bar.dy.y*=.54f;bar.dz.z*=.14f;
    bar.color=vsg::vec4(.18f,.44f,.39f,1.f);
    root->addChild(builder->createBox(bar));
    return root;
}

/// 视锥列表是否一致 (快照周期重复喂入时免重建+免编译)。
bool sameWorldFovs(const std::vector<SensorFovFeature::WorldFov>& a,
                   const std::vector<SensorFovFeature::WorldFov>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const auto& x = a[i]; const auto& y = b[i];
        if (x.origin != y.origin || x.fwd != y.fwd ||
            x.fov_h != y.fov_h || x.fov_v != y.fov_v ||
            x.range != y.range || x.color != y.color ||
            x.scan_mode != y.scan_mode || x.scan_az_center != y.scan_az_center ||
            x.scan_az_extent != y.scan_az_extent || x.scan_az_rate != y.scan_az_rate)
            return false;
    }
    return true;
}
} // anonymous namespace

vsg::ref_ptr<vsg::Node> makeRadioStudyBeam(const earth::VoxelSceneSnapshot& snapshot,
    const vsg::dvec3& origin,const vsg::dvec3& end,double halfPowerWidthDegrees,
    std::optional<double> referenceSeaLevel)
{
    const auto axis=end-origin;
    const double range=vsg::length(axis);
    if (range<=0.||!std::isfinite(range)||!(halfPowerWidthDegrees>0.&&halfPowerWidthDegrees<180.)) return {};
    const auto forward=axis/range;
    vsg::dvec3 right,up;
    gui::ViewportKit::frustumBasis(forward,right,up);
    const vsg::dmat4 basis(right.x,right.y,right.z,0.,up.x,up.y,up.z,0.,
        forward.x,forward.y,forward.z,0.,origin.x,origin.y,origin.z,1.);
    const double halfPower=vsg::radians(halfPowerWidthDegrees*.5);
    const double slope=std::tan(halfPower);
    const double exponent=std::log(.5)/std::log(std::cos(halfPower));
    auto terrain=vsg::vec4Array::create(terrainGridVectors,vsg::vec4(1.f,1.f,1.f,1.f));
    updateRadarTerrain(*terrain,snapshot,basis,range,slope,referenceSeaLevel);
    auto lobe=makeRadarLobe(QColor("#50e7ce"),range,exponent,slope,slope,terrain);
    if (!lobe) return {};
    auto mount=vsg::MatrixTransform::create(basis);
    mount->addChild(lobe);
    auto layer=vsg::Layer::create();
    layer->binNumber=1;
    layer->child=mount;
    return layer;
}

void SensorFovFeature::onAttach(ViewportContext& ctx)
{
    ctx_ = &ctx;
    holder_ = vsg::Switch::create();
    world_root_ = vsg::Group::create();
    equipment_root_ = vsg::Group::create();
    holder_->addChild(enabled_, world_root_);
    holder_->addChild(enabled_, equipment_root_);
    attached_root_ = ctx.contentRoot();
    if (attached_root_) attached_root_->addChild(holder_);
}

void SensorFovFeature::onDetach(ViewportContext&)
{
    if (attached_root_) {
        auto& children=attached_root_->children;
        children.erase(std::remove(children.begin(),children.end(),holder_),children.end());
    }
    attached_root_ = {};
    holder_ = {};
    world_root_ = {};
    equipment_root_ = {};
    equipment_.clear();
    last_equipment_source_ = nullptr;
    last_fovs_.clear();
    sweeps_.clear();
    ctx_ = nullptr;
}

void SensorFovFeature::setEnabled(bool on)
{
    IViewportFeature::setEnabled(on);
    if (holder_) holder_->setAllChildren(on);
    if (on && ctx_) ctx_->requestCompile();
}

void SensorFovFeature::configure(const nlohmann::json& params)
{
    if (const auto it = params.find("preview_equipment"); it != params.end())
        preview_equipment_ = std::make_shared<const earth::VoxelEquipmentConfig>(
            earth::VoxelEquipmentConfig::parse(*it));
    else
        preview_equipment_.reset();
    last_equipment_source_ = nullptr;
}

std::optional<SensorFovFeature::EquipmentPose> SensorFovFeature::displayedEquipmentPose(uint32_t id) const
{
    const auto it = equipment_.find(id);
    if (!enabled_ || it == equipment_.end()) return {};
    return it->second.pose;
}

void SensorFovFeature::syncEquipment(ViewportContext& ctx)
{
    const auto* source = ctx.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
    if (source && !source->enabled()) source = nullptr;
    const auto generation = source ? source->equipmentVisualGeneration() : 0;
    const auto snapshot = source ? source->snapshot() : nullptr;
    const auto tick = snapshot ? snapshot->tick : 0;
    const auto revision = snapshot ? snapshot->revision : 0;
    const auto contentModel = ctx.contentModel();
    if (!equipment_root_ || (source == last_equipment_source_ &&
        generation == equipment_generation_ && tick == equipment_tick_ &&
        revision == equipment_revision_ && contentModel == equipment_content_model_)) return;
    last_equipment_source_ = source;
    equipment_generation_ = generation;
    equipment_tick_ = tick;
    equipment_revision_ = revision;
    equipment_content_model_ = contentModel;

    const auto* data = snapshot ? &source->equipmentVisuals() : nullptr;
    nlohmann::json preview;
    if (snapshot && source->runtime() && preview_equipment_) {
        preview = earth::voxelEquipmentVisualTelemetry(*preview_equipment_,*snapshot);
        data = &preview;
    }
    std::set<uint32_t> seen;
    bool needsCompile = false;
    if (data && data->is_object() && data->contains("items") && (*data)["items"].is_array() &&
        (*data)["items"].size() <= 16 && data->value("version",0) == 2 &&
        data->contains("tick") && (*data)["tick"] == snapshot->tick &&
        data->value("state_revision",uint64_t(-1)) == snapshot->revision &&
        data->value("sim_time",-1.) == snapshot->timeSeconds() &&
        data->contains("content_revision") && (*data)["content_revision"] == snapshot->contentRevision) {
        const auto fromScene = vsg::inverse(contentModel) * simcore::geo::makeEnuToWorldMatrix(snapshot->anchor);
        const double seconds = snapshot->timeSeconds();
        const auto readVector = [](const nlohmann::json& item, const char* key) {
            const auto v = item.at(key).get<std::array<double,3>>();
            return vsg::dvec3(v[0],v[1],v[2]);
        };
        const auto finite = [](const vsg::dvec3& v) {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        };
        for (const auto& item : (*data)["items"]) {
            try {
                const auto id = item.at("id").get<uint32_t>();
                const auto* model = model_packages::equipmentVisual(item.at("model_id").get<std::string>());
                if (!model || seen.count(id)) continue;
                const model_sdk::ApertureDisplay aperture{
                    item.at("horizontal_deg").get<double>(), item.at("vertical_deg").get<double>(),
                    item.at("range_m").get<double>()};
                const auto style = model->style(aperture);
                if (!(style.horizontalDegrees > 0 && style.horizontalDegrees < 180 &&
                    style.verticalDegrees > 0 && style.verticalDegrees < 180 &&
                    style.rangeMetres > 0 && style.rangeMetres <= 1000000)) continue;
                double radarNear=0.,radarExponent=0.;
                if(style.volume==model_sdk::EquipmentVolume::RadarLobe){
                    const auto pattern=item.find("radar_pattern");
                    if(pattern==item.end()||pattern->value("model",std::string())!="cosine_power")continue;
                    radarNear=pattern->at("range_min_m").get<double>();
                    radarExponent=pattern->at("exponent").get<double>();
                    if(!(radarNear>=0.&&radarNear<style.rangeMetres&&radarExponent>0.&&std::isfinite(radarExponent)))continue;
                }
                const auto origin = readVector(item,"origin");
                const auto rawForward = readVector(item,"forward");
                const auto rawUp = readVector(item,"up");
                const auto cross = vsg::cross(rawUp,rawForward);
                if (!finite(origin) || !finite(rawForward) || !finite(cross) ||
                    vsg::length(rawForward) < 1e-8 || vsg::length(cross) < 1e-8) continue;
                const auto forward = vsg::normalize(rawForward);
                const auto right = vsg::normalize(cross);
                const auto up = vsg::cross(forward,right);
                const vsg::dmat4 basis(right.x,right.y,right.z,0., up.x,up.y,up.z,0.,
                    forward.x,forward.y,forward.z,0., origin.x,origin.y,origin.z,1.);
                const double azimuth=item.at("scan_angle_deg").get<double>();
                const double span=item.value("antenna_span_m",0.);
                if (!std::isfinite(azimuth) || !std::isfinite(span) || span<0. || span>30.) continue;
                auto& overlay = equipment_[id];
                const auto& old = overlay.style;
                if (!overlay.mount || old.rgb != style.rgb || old.volume != style.volume || overlay.antennaSpan != span ||
                    overlay.radarNearRange != radarNear || overlay.radarExponent != radarExponent ||
                    old.rangeMetres != style.rangeMetres || old.horizontalDegrees != style.horizontalDegrees ||
                    old.verticalDegrees != style.verticalDegrees) {
                    if (overlay.mount) {
                        auto& children = equipment_root_->children;
                        children.erase(std::remove(children.begin(),children.end(),overlay.mount),children.end());
                        children.erase(std::remove(children.begin(),children.end(),overlay.observation),children.end());
                    }
                    overlay={};
                    overlay.style = style;
                    overlay.antennaSpan = span;
                    overlay.radarNearRange = radarNear;
                    overlay.radarExponent = radarExponent;
                    overlay.mount = vsg::MatrixTransform::create();
                    const QColor color(style.rgb[0],style.rgb[1],style.rgb[2]);
                    if (style.volume==model_sdk::EquipmentVolume::RadarLobe) {
                        overlay.terrainRanges=vsg::vec4Array::create(terrainGridVectors,vsg::vec4(1.f,1.f,1.f,1.f));
                        (*overlay.terrainRanges)[terrainGridVectors-1].w=0.f;
                        overlay.terrainRanges->properties.dataVariance=vsg::DYNAMIC_DATA;
                        if (span>0.) overlay.mount->addChild(makeAntenna(span));
                    }
                    if (auto volume=equipmentVolume(style,color,radarNear,radarExponent,overlay.terrainRanges,ctx))
                        overlay.mount->addChild(volume);
                    equipment_root_->addChild(overlay.mount);
                    ++equipment_geometry_builds_;
                    needsCompile = true;
                }
                overlay.mount->matrix = fromScene*basis;
                overlay.pose = {origin,forward,azimuth,seconds,{},{}};
                seen.insert(id);
                if (!overlay.terrainRanges) continue;
                overlay.pose.terrainOnAxisMetres=updateRadarTerrain(*overlay.terrainRanges,*snapshot,basis,
                    style.rangeMetres,radarSlopes(style,radarExponent).power);
                if (overlay.observation) overlay.observation->children.front().mask=vsg::MASK_OFF;
                const auto observation=item.find("radar_observation");
                if (observation==item.end()) continue;
                const auto sampleOrigin=readVector(*observation,"origin");
                const auto sampleDirection=readVector(*observation,"forward");
                const double range=observation->at("slant_range_m").get<double>();
                if (!finite(sampleOrigin) || !finite(sampleDirection) || vsg::length(sampleDirection)<1e-8 ||
                    !(range>0. && range>=radarNear && range<=style.rangeMetres+1.e-3)) continue;
                if (!overlay.observation) {
                    const float size=float(std::clamp(style.rangeMetres*.013,.8,150.));
                    auto marker=vsg::Group::create();
                    if (auto lines=gui::ViewportKit::makeLineSegments(
                        {{-size,0,0},{size,0,0},{0,-size,0},{0,size,0},{0,0,-size},{0,0,size}},
                        QColor(0xff,0xcf,0x76),{2.f,false,true})) marker->addChild(lines);
                    if (const auto font=overlayFont()) {
                        auto layout=vsg::StandardLayout::create();
                        layout->billboard=true;
                        layout->horizontalAlignment=vsg::StandardLayout::CENTER_ALIGNMENT;
                        layout->horizontal={size,0,0};layout->vertical={0,size,0};
                        layout->position={0,1.5f*size,0};
                        layout->color=vsg::vec4(1.f,.82f,.46f,1.f);
                        layout->outlineColor=vsg::vec4(.04f,.04f,.04f,1.f);
                        layout->outlineWidth=.13f;
                        overlay.observationText=vsg::Text::create();
                        overlay.observationText->layout=layout;overlay.observationText->font=font;
                        overlay.observationText->technique=vsg::GpuLayoutTechnique::create();
                        overlay.observationText->text=vsg::stringValue::create();
                        marker->addChild(overlay.observationText);
                    }
                    overlay.observationPosition=vsg::MatrixTransform::create();
                    overlay.observationPosition->addChild(marker);
                    overlay.observation=vsg::Switch::create();
                    overlay.observation->addChild(true,overlay.observationPosition);
                    equipment_root_->addChild(overlay.observation);
                    needsCompile=true;
                }
                if (auto label=overlay.observationText) {
                    const auto caption=QStringLiteral("ECHO RANGE REF  %1 m").arg(range,0,'f',1).toStdString();
                    auto& value=label->text.cast<vsg::stringValue>()->value();
                    if (caption!=value) {
                        value=caption;
                        label->setup(64,ctx.options());
                    }
                }
                // The frame supplies bearing and slant range, but no elevation.
                // The cross is a range reference on the historical axis, not a geolocated hit.
                overlay.observationPosition->matrix=fromScene*vsg::translate(
                    sampleOrigin+vsg::normalize(sampleDirection)*range);
                overlay.observation->children.front().mask=vsg::MASK_ALL;
                overlay.pose.observedGroundRangeMetres=range;
            } catch (const nlohmann::json::exception&) {
                continue;
            }
        }
    }
    auto& children = equipment_root_->children;
    for (auto it = equipment_.begin(); it != equipment_.end();) {
        if (seen.count(it->first)) {
            ++it;
        } else {
            children.erase(std::remove(children.begin(),children.end(),it->second.mount),children.end());
            children.erase(std::remove(children.begin(),children.end(),it->second.observation),children.end());
            it = equipment_.erase(it);
        }
    }
    if (needsCompile) ctx.requestCompile();
}

// ---------------------------------------------------------------------------
// 局部空间视锥 (实体坐标系, 依据方位角/俯仰角/水平/垂直视场角/安装高度)
// ---------------------------------------------------------------------------
vsg::ref_ptr<vsg::Node> SensorFovFeature::makeLocalConeNode(const FovSensor& s,
                                                            const QColor& color,
                                                            bool mid_plane,
                                                            bool axis_line)
{
    const float az = vsg::radians(float(s.az_deg));
    const float el = vsg::radians(float(s.el_deg));
    // North is local -Z; azimuth increases clockwise toward +X (east).
    const vsg::vec3 fwd = vsg::normalize(vsg::vec3(
        std::sin(az) * std::cos(el), std::sin(el), -std::cos(az) * std::cos(el)));
    const vsg::vec3 right(std::cos(az), 0.0f, std::sin(az));
    const vsg::vec3 up = vsg::cross(right, fwd);
    const double r = std::max(1.0, s.range_m);
    const auto pts = gui::ViewportKit::frustumSegments(
        vsg::dvec3(0.0, s.offset_y, 0.0),
        vsg::dvec3(fwd.x, fwd.y, fwd.z),
        vsg::dvec3(right.x, right.y, right.z),
        vsg::dvec3(up.x, up.y, up.z),
        s.fov_h, s.fov_v, r, mid_plane, axis_line);
    auto group = vsg::Group::create();
    if (auto lines = gui::ViewportKit::makeLineSegments(pts, color, kFovLineStyle))
        group->addChild(lines);
    // 半透明视锥侧壁填充 (沿深度渐隐)。
    if (auto walls = gui::ViewportKit::makeFrustumWalls(
            vsg::dvec3(0.0, s.offset_y, 0.0),
            vsg::dvec3(fwd.x, fwd.y, fwd.z),
            vsg::dvec3(right.x, right.y, right.z),
            vsg::dvec3(up.x, up.y, up.z),
            r, s.fov_h, s.fov_v, color, 0.26f, 0.04f))
        group->addChild(walls);
    return group;
}

// ---------------------------------------------------------------------------
// 世界空间视锥组 (仿真预览)
// ---------------------------------------------------------------------------
void SensorFovFeature::setWorldFovs(const std::vector<WorldFov>& fovs)
{
    if (!world_root_) return;
    if (sameWorldFovs(last_fovs_, fovs)) return;   // 快照无变化: 跳过重建
    last_fovs_ = fovs;
    sweeps_.clear();
    const bool had = !world_root_->children.empty();
    world_root_->children.clear();
    bool changed = false;
    for (const auto& f : fovs) {
        vsg::dvec3 fwd = f.fwd;
        if (vsg::length(fwd) < 1e-9) fwd = vsg::dvec3(0.0, 0.0, 1.0);
        else fwd = vsg::normalize(fwd);
        vsg::dvec3 right, up;
        gui::ViewportKit::frustumBasis(fwd, right, up);
        if (auto lines = gui::ViewportKit::makeLineSegments(
                gui::ViewportKit::frustumSegments(f.origin, fwd, right, up,
                                                  f.fov_h, f.fov_v, f.range),
                f.color)) {
            world_root_->addChild(lines);
            changed = true;
        }
        // 半透明视锥侧壁填充 (沿深度渐隐)。
        if (auto walls = gui::ViewportKit::makeFrustumWalls(
                f.origin, fwd, right, up, f.range, f.fov_h, f.fov_v,
                f.color, 0.22f, 0.03f)) {
            world_root_->addChild(walls);
            changed = true;
        }
        // B7 §7.2 扫描机构: 扫描范围扇形 (贴地投影, 半透明) + 摆动扫描线。
        if (!f.scan_mode.empty() && f.scan_mode != "fixed" && f.scan_az_extent > 0.0) {
            // 世界方位约定 (makeFilledSector 同款): az=0 → -Z，北起顺时针。
            const double baseAz =
                (std::abs(fwd.x) > 1e-9 || std::abs(fwd.z) > 1e-9)
                    ? std::atan2(fwd.x, -fwd.z) * 180.0 / M_PI : 0.0;
            const vsg::vec3 center(float(f.origin.x), 0.0f, float(f.origin.z));
            const double azC = baseAz + f.scan_az_center;
            // 扇形填充 (半透明, 径向渐隐 —— 表现扫描覆盖范围)
            if (auto fan = gui::ViewportKit::makeFilledSector(
                    center, f.range, azC, f.scan_az_extent, f.color,
                    0.16f, 0.02f)) {
                world_root_->addChild(fan);
                changed = true;
            }
            // 扇形两直边 (界线)
            const double a0 = vsg::radians(azC - f.scan_az_extent / 2.0);
            const double a1 = vsg::radians(azC + f.scan_az_extent / 2.0);
            const auto edge = [&](double a, double r) {
                return vsg::vec3(center.x + float(std::sin(a) * r),
                                 center.y, center.z + float(std::cos(a) * r));
            };
            std::vector<vsg::vec3> edges{edge(a0, 0.0f), edge(a0, float(f.range)),
                                         edge(a1, 0.0f), edge(a1, float(f.range))};
            if (auto el = gui::ViewportKit::makeLineSegments(edges, f.color, kFovLineStyle)) {
                world_root_->addChild(el);
                changed = true;
            }
            // 摆动扫描线 (onFrame 逐帧改写端点)
            auto verts = vsg::vec3Array::create(2);
            verts->set(0, center);
            verts->set(1, edge(a0, float(f.range)));
            if (auto sw = gui::ViewportKit::makeLineSegments(verts, f.color, kFovLineStyle)) {
                world_root_->addChild(sw);
                SweepLine sl;
                sl.verts = verts;
                sl.center = center;
                sl.radius = f.range;
                sl.base_az = baseAz;
                sl.az_center = f.scan_az_center;
                sl.az_extent = f.scan_az_extent;
                sl.az_rate = f.scan_az_rate;
                sl.circular = (f.scan_mode == "circular");
                sweeps_.push_back(std::move(sl));
                changed = true;
            }
        }
    }
    if ((changed || had) && ctx_) ctx_->requestCompile();
}

void SensorFovFeature::clearWorldFovs()
{
    last_fovs_.clear();
    sweeps_.clear();
    if (world_root_ && !world_root_->children.empty()) {
        world_root_->children.clear();
        if (ctx_) ctx_->requestCompile();
    }
}

void SensorFovFeature::onFrame(ViewportContext& ctx, const FrameTick& tick)
{
    if (attached_root_!=ctx.contentRoot()) {
        if (attached_root_) {
            auto& children=attached_root_->children;
            children.erase(std::remove(children.begin(),children.end(),holder_),children.end());
        }
        attached_root_=ctx.contentRoot();
        if (attached_root_) attached_root_->addChild(holder_);
        ctx.requestCompile();
    }
    syncEquipment(ctx);
    if (sweeps_.empty()) return;
    // §7.2 指向时间函数 (表现层简化: sector 三角波 / circular 匀速周扫,
    // 其余模式按同速率往复近似; 精确 8 模式指向在仿真端 GimbalModel)。
    const double t = tick.elapsed_sec;
    for (auto& sw : sweeps_) {
        if (!sw.verts) continue;
        double az;
        if (sw.circular) {
            az = sw.base_az + sw.az_center + sw.az_rate * 6.0 * t;   // rpm→°/s
        } else {
            const double e = std::max(sw.az_extent, 1e-6);
            const double span = 2.0 * e;
            double x = std::fmod(std::abs(sw.az_rate) * t, span);
            if (x < 0.0) x += span;
            const double off = (x <= e) ? x : span - x;
            az = sw.base_az + sw.az_center - e / 2.0 + off;
        }
        const double a = vsg::radians(az);
        sw.verts->set(0, sw.center);
        sw.verts->set(1, vsg::vec3(sw.center.x + float(std::sin(a) * sw.radius),
                                   sw.center.y,
                                   sw.center.z + float(std::cos(a) * sw.radius)));
        sw.verts->dirty();
    }
}

VSGVP_REGISTER_FEATURE(SensorFovFeature);

}} // namespace vsgraysim::viewport3d
