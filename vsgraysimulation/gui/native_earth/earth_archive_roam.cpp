#include <vsgraysim/render/SharedViewport.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdio>
#include <vsgraysim/render/NativeMountedLight.h>
#include "earth_archive_roam.h"
#include "../../tools/native_voxel_view.h"
#include "../../tools/earth/coastal_edge_profile.h"
#include "../../tools/native_voxel_view_assets.h"
#include <vsgraysim/terrain/TerrainImageryStream.h>
#include <vsgraysim/adapters/WaterAppearance.h>
#include <vsgraysim/adapters/NatureProfile.h>
#include "../viewport3d/QtVoxelSurface.h"

#include <vsgraysim/earth/NativeEarthTileSource.h>
#include <vsgraysim/render/NativeEnvironment.h>
#include <vsgraysim/render/NativeEarthLayerQueue.h>
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <vsgraysim/render/NativeVoxelQuery.h>

#include <QCoreApplication>
#include <QDateTime>
#include <QDebug>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QSet>
#include <QSocketNotifier>
#include <QTimer>
#include <QVector3D>
#include <QWindow>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <numbers>
#include <utility>

namespace {
using namespace vsgraysim::render;
using Json = nlohmann::json;

constexpr float degreesToRadians = std::numbers::pi_v<float> / 180.f;

NativeVec3 nativeVector(QVector3D vector) {
    return {vector.x(), vector.y(), vector.z()};
}

QVector3D cameraVector(const Json& value) {
    const auto p = value.get<NativeVec3>();
    return {p[0], p[1], p[2]};
}

struct Viewpoint {
    QString name;
    QVector3D eye, direction;
    float fov;
};

struct TerrainImageTier {
    uint32_t texture;
    std::shared_ptr<const NativeTexturePage> overview;
    QVector3D lower, upper;
};

struct RoamPlan {
    NativeVoxelScene scene;
    std::unique_ptr<NativeEarthTileSource> earthSource;
    NativeEarthSettings earthSettings;
    std::vector<TerrainImageTier> terrainImageTiers;
    std::unique_ptr<vsgraysim::terrain::TerrainImageryStream> streamedImagery;
    std::shared_ptr<const NativeWaterAppearance> waterAppearance;
    vsgraysim::nature::Profile nature;
    vsgraysim::capture::FoliageBindings foliage;
    std::vector<Viewpoint> viewpoints;
    std::optional<NativeVoxelSection> inspection;
    bool cutting=false;
    std::vector<NativeMountedLight> lamps;
    bool lightsOn=true;
    uint64_t solidBudgetBytes=0;
    QString title;
    unsigned frameLimit=0;
    float exposure;
    float estimatedShoreFloorCutoffM;
    float minimumOceanRenderHalfExtentM;
    float minimumSolidCellPixels;
};

std::vector<TerrainImageTier> terrainImageTiers(const NativeVoxelScene& scene,const NativeVoxelScene& proxy) {
    if(scene.anchor!=proxy.anchor||scene.draws.size()!=proxy.draws.size()||scene.geometry.size()!=proxy.geometry.size())
        throw std::invalid_argument("Earth roam terrain imagery archives do not share a scene");
    std::map<uint32_t,TerrainImageTier> entries;
    for(size_t i=0;i<scene.draws.size();++i) {
        const auto& draw=scene.draws[i];
        const auto& low=proxy.draws[i];
        if(draw.object!=low.object||draw.geometry!=low.geometry||draw.pose!=low.pose||draw.terrain!=low.terrain)
            throw std::invalid_argument("Earth roam imagery archives have different draw records");
        if(!draw.terrain||draw.texture==UINT32_MAX||low.texture==UINT32_MAX)continue;
        const auto& detail=scene.textures.at(draw.texture);
        const auto& overview=proxy.textures.at(low.texture);
        if(detail->width<=overview->width&&detail->height<=overview->height)continue;
        const auto [x,y,z,radius]=scene.geometry.at(draw.geometry)->sphere;
        const QVector3D centre(draw.pose[0]*x+draw.pose[4]*y+draw.pose[8]*z+draw.pose[12],
                               draw.pose[1]*x+draw.pose[5]*y+draw.pose[9]*z+draw.pose[13],
                               draw.pose[2]*x+draw.pose[6]*y+draw.pose[10]*z+draw.pose[14]);
        const QVector3D span(radius,radius,radius);
        const auto [entry,inserted]=entries.try_emplace(draw.texture,TerrainImageTier{draw.texture,overview,centre-span,centre+span});
        if(entry->second.overview!=overview)throw std::invalid_argument("Earth roam detail texture has conflicting overview pages");
        if(!inserted)for(int axis=0;axis<3;++axis) {
            entry->second.lower[axis]=std::min(entry->second.lower[axis],centre[axis]-radius);
            entry->second.upper[axis]=std::max(entry->second.upper[axis],centre[axis]+radius);
        }
    }
    std::vector<TerrainImageTier> tiers;
    for(auto& [id,entry]:entries) {
        (void)id;
        tiers.push_back(std::move(entry));
    }
    return tiers;
}

RoamPlan readPlan(const QString& path, unsigned frameLimit) {
    const std::filesystem::path planPath(path.toStdString());
    std::ifstream file(planPath);
    if (!file) throw std::runtime_error("cannot open Earth roam plan: " + planPath.string());
    const auto json = Json::parse(file);
    RoamPlan plan;
    plan.title = QString::fromStdString(json.value("title", "体素地球漫游"));
    plan.exposure = json.value("exposure", 1.f);
    plan.frameLimit=frameLimit?frameLimit:json.value("test_frame_limit",0u);
    plan.estimatedShoreFloorCutoffM = json.value("estimated_shore_floor_cutoff_m", 0.f);
    if(!std::isfinite(plan.estimatedShoreFloorCutoffM)||plan.estimatedShoreFloorCutoffM<0.f)
        throw std::invalid_argument("invalid estimated shore floor cutoff");
    const auto terrainBlend = json.value("earth_patch_blend_m", plan.estimatedShoreFloorCutoffM>0.f?100.:0.);
    if(!std::isfinite(terrainBlend)||terrainBlend<0.)
        throw std::invalid_argument("invalid Earth patch blend distance");
    plan.minimumOceanRenderHalfExtentM = json.value("ocean_render_half_extent_m", 0.f);
    plan.minimumSolidCellPixels = json.value("solid_lod_pixels", 0.f);
    if(!(plan.minimumSolidCellPixels>=0.f&&plan.minimumSolidCellPixels<=128.f))
        throw std::invalid_argument("invalid solid LOD threshold");
    if(!std::isfinite(plan.minimumOceanRenderHalfExtentM)||plan.minimumOceanRenderHalfExtentM<0.f)
        throw std::invalid_argument("invalid ocean render extent");
    plan.scene = readNativeVoxelScene(planPath.parent_path() / json.at("voxel").get<std::string>());
    if(json.contains("nature"))plan.nature=vsgraysim::adapters::natureProfile(json.at("nature"));
    if(json.contains("water_appearance")) {
        plan.waterAppearance=vsgraysim::adapters::readWaterAppearance(
            planPath.parent_path()/json.at("water_appearance").get<std::string>());
        if(plan.waterAppearance->anchor!=plan.scene.anchor)
            throw std::invalid_argument("water appearance and roam anchors differ");
    }
    if(json.contains("proxy_voxel"))
        plan.terrainImageTiers=terrainImageTiers(plan.scene,readNativeVoxelScene(
            planPath.parent_path()/json.at("proxy_voxel").get<std::string>()));
    if(json.contains("object_overlay"))
        vsgraysim::capture::appendObjectOverlay(plan.scene,readNativeVoxelScene(
            planPath.parent_path()/json.at("object_overlay").get<std::string>()));
    plan.solidBudgetBytes=uint64_t(json.value("solid_budget_mib",0u))<<20;
    if(json.contains("point_lights")) {
        const auto& lamps=json.at("point_lights");
        if(!lamps.is_array())throw std::invalid_argument("point_lights must be an array");
        for(const auto& item:lamps)
            plan.lamps.push_back({item.value("object",std::string{}),
                {item.at("position_m").get<NativeVec3>(),item.at("intensity_linear_rgb").get<NativeVec3>(),
                 item.value("radius_m",.08f),item.value("range_m",25.f)}});
        NativeVoxelView check;
        appendNativeLights(check,plan.scene,plan.lamps);
        if(check.pointLights.size()!=plan.lamps.size())throw std::invalid_argument("unknown lamp owner");
        plan.lightsOn=json.value("lights_on",true);
    }
    if(json.contains("inspection")) {
        const auto& settings=json.at("inspection");
        NativeVoxelSection cut{settings.at("object").get<std::string>(),settings.value("axis",0u),
            settings.value("position",.5f),settings.value("reverse",false),settings.value("occupancy",false)};
        const auto* solid=nativeSectionTarget(plan.scene,cut);
        if(cut.object.empty()||!solid||solid->terrain)throw std::invalid_argument("invalid inspection target");
        nativeSectionPlane(*solid,cut);
        plan.inspection=cut;
        plan.cutting=settings.value("enabled",false);
    }
    if(json.contains("foliage_bindings")) {
        plan.foliage=vsgraysim::capture::readFoliageBindings(
            planPath.parent_path()/json.at("foliage_bindings").get<std::string>());
        vsgraysim::capture::validateFoliageBindings(plan.scene,plan.foliage);
    }
    if(json.contains("terrain_imagery_tiers")) {
        if(!plan.terrainImageTiers.empty())
            throw std::invalid_argument("choose either archive texture tiers or streamed terrain imagery");
        plan.streamedImagery=std::make_unique<vsgraysim::terrain::TerrainImageryStream>(plan.scene,
            planPath.parent_path()/json.at("terrain_imagery_tiers").get<std::string>());
    }
    if (json.contains("earth_map")) {
        plan.earthSource = vsgraysim::earth::openNativeEarthTileSource(
            planPath.parent_path() / json.at("earth_map").get<std::string>());
        plan.earthSettings.maxVisibleTiles=json.value("earth_visible_tiles",plan.earthSettings.maxVisibleTiles);
        if (json.contains("bounds_xz_m")) {
            const auto bounds = json.at("bounds_xz_m").get<std::array<double, 4>>();
            const auto [west, north, east, south] = bounds;
            if (west >= east || north >= south || (plan.scene.solids.empty() && plan.scene.draws.empty()))
                throw std::invalid_argument("invalid Earth replacement bounds or empty replacement surface");
            const auto edges=terrainBlend>0.?
                vsgraysim::capture::coastalEdgeProfiles(plan.scene,bounds):nullptr;
            plan.earthSettings.localTerrain.push_back({nativeEarthChart(plan.scene.anchor), west, east,
                north, south, -20000., edges?terrainBlend:0., plan.scene.contentRevision, edges});
        }
    }
    if(plan.streamedImagery)plan.streamedImagery->configureBackdrop(plan.earthSettings);
    if (json.contains("utc")) {
        const auto utc = QDateTime::fromString(QString::fromStdString(json.at("utc").get<std::string>()),
            Qt::ISODate).toUTC();
        if (!utc.isValid()) throw std::invalid_argument("invalid Earth roam UTC date and time");
        const auto date = utc.date();
        plan.scene.weather.utcDate = {date.year(), date.month(), date.day()};
        plan.scene.weather.utcHours = utc.time().msecsSinceStartOfDay() / 3600000.;
    }
    if (json.contains("weather")) configureNativeCaptureWeather(plan.scene.weather, json.at("weather").get<std::string>());
    for (const auto& entry : json.at("viewpoints")) {
        const auto eye = cameraVector(entry.at("eye_m"));
        const auto direction = cameraVector(entry.at("target_m")) - eye;
        const auto fov = entry.at("fov_y").get<float>();
        if (direction.isNull() || !(fov > 0 && fov < 180)) throw std::invalid_argument("invalid Earth roam viewpoint");
        plan.viewpoints.push_back({QString::fromStdString(entry.value("name", "漫游")), eye, direction.normalized(),
            fov * degreesToRadians});
    }
    if (plan.viewpoints.empty() || plan.viewpoints.size() > 9)
        throw std::invalid_argument("Earth roam requires one to nine viewpoints");
    return plan;
}

class ArchiveWindow final : public vsgraysim::viewport3d::QtVoxelSurface {
public:
    explicit ArchiveWindow(RoamPlan plan,int socket=-1) : plan_(std::move(plan)), chart_(nativeEarthChart(plan_.scene.anchor)) {
        if(plan_.earthSource)earth_.emplace(std::move(plan_.earthSource));
        animateEnvironment_=plan_.scene.ocean.has_value()||!plan_.foliage.empty();
        if(socket>=0){
            sender_.emplace(socket);
            auto* commands=new QSocketNotifier(STDIN_FILENO,QSocketNotifier::Read,this);
            auto* returned=new QSocketNotifier(socket,QSocketNotifier::Read,this);
            connect(commands,&QSocketNotifier::activated,this,[this]{
                try{controls();wakeCamera();}
                catch(const std::exception& e){qCritical()<<e.what();QCoreApplication::exit(1);}
            });
            connect(returned,&QSocketNotifier::activated,this,[this]{
                try{if(sender_->writable()&&inputPending_)wakeCamera();}
                catch(const std::exception& e){qCritical()<<e.what();QCoreApplication::exit(1);}
            });
            if(::fcntl(STDIN_FILENO,F_SETFL,O_NONBLOCK)<0)throw std::runtime_error("cannot open viewport controls");
            connect(this,&QWindow::windowTitleChanged,this,[](const QString& title){
                std::puts(title.toUtf8().constData());std::fflush(stdout);
            });
            refresh();
        }
        resize(1120, 630);
        selectViewpoint(0);
        connect(&timer_, &QTimer::timeout, this, [this] {
            try {
                updateFrame();
            } catch (const std::exception& error) {
                qCritical() << "Earth roam:" << error.what();
                timer_.stop();
                QCoreApplication::exit(1);
            }
        });
        connect(&cameraWake_,&QTimer::timeout,this,[this]{
            try{if(inputPending_)updateFrame();}
            catch(const std::exception& e){qCritical()<<e.what();QCoreApplication::exit(1);}
        });
        cameraWake_.setSingleShot(true);
        elapsed_.start();
        timer_.start(25);
    }

protected:
    bool event(QEvent* event) override {
        if (event->type() == QEvent::FocusOut) {
            keys_.clear();
            backwardKey_.invalidate();
        }
        if (event->type() == QEvent::Expose || event->type() == QEvent::Resize) refresh();
        return QtVoxelSurface::event(event);
    }

    void keyPressEvent(QKeyEvent* event) override {
        if (event->isAutoRepeat()) return;
        const auto key = event->key();
        if(key==Qt::Key_L&&!plan_.lamps.empty()) {
            plan_.lightsOn=!plan_.lightsOn;
            setTitle(plan_.title+(plan_.lightsOn?QStringLiteral(" · 内灯开"):QStringLiteral(" · 内灯关"))+
                     QStringLiteral(" | L 切换照明 · C 剖切 · [ ] 移动 · 右键测占用跨度"));
            resetHistory();
            refresh();
        } else if(plan_.inspection&&(key==Qt::Key_C||key==Qt::Key_BracketLeft||key==Qt::Key_BracketRight||
                              key==Qt::Key_X||key==Qt::Key_R)) {
            auto& cut=*plan_.inspection;
            if(key==Qt::Key_C)plan_.cutting=!plan_.cutting;
            else {
                plan_.cutting=true;
                if(key==Qt::Key_R)cut.reverse=!cut.reverse;
                else if(key==Qt::Key_X)cut.axis=(cut.axis+1)%3;
                else {
                    const auto* solid=nativeSectionTarget(plan_.scene,cut);
                    const float delta=(event->modifiers()&Qt::ShiftModifier)?10.f:1.f;
                    const float step=delta/float(solid->dimensions[cut.axis]);
                    cut.position=std::clamp(cut.position+(key==Qt::Key_BracketRight?step:-step),0.f,1.f);
                }
            }
            setTitle(plan_.title+QStringLiteral(" | C 剖切 · [ ] 移动 · X 换轴 · R 翻转 · 右键测占用跨度"));
            resetHistory();
            refresh();
        } else if(key==Qt::Key_S) {
            backwardKey_.start();
        } else if(key==Qt::Key_Space&&(plan_.scene.ocean||!plan_.foliage.empty())) {
            animateEnvironment_=!animateEnvironment_;
            refresh();
        } else if (key == Qt::Key_Home) selectViewpoint(0);
        else if (key >= Qt::Key_1 && key < Qt::Key_1 + int(plan_.viewpoints.size())) selectViewpoint(key - Qt::Key_1);
        else keys_.insert(key);
    }

    void keyReleaseEvent(QKeyEvent* event) override {
        if(event->isAutoRepeat())return;
        if(event->key()==Qt::Key_S&&backwardKey_.isValid()) {
            if(backwardKey_.elapsed()<backwardHoldMs) {
                togglePerformance();
            }
            backwardKey_.invalidate();
        }
        keys_.remove(event->key());
    }

    void mousePressEvent(QMouseEvent* event) override {
        mousePosition_ = event->position();
        if(plan_.inspection&&plan_.cutting&&event->button()==Qt::RightButton) {
            inspectPixel_=mousePosition_;
            refresh();
        }
    }

    void mouseMoveEvent(QMouseEvent* event) override {
        if (!event->buttons().testFlag(Qt::LeftButton)) return;
        const auto delta = event->position() - mousePosition_;
        mousePosition_ = event->position();
        yaw_ += float(delta.x()) * .0035f;
        pitch_ = std::clamp(pitch_ - float(delta.y()) * .0035f, -1.53f, 1.53f);
        refresh();
        wakeCamera();
    }

    void wheelEvent(QWheelEvent* event) override {
        const auto delta = float(event->angleDelta().y());
        eye_ += direction() * (movementSpeed() * delta / 360.f);
        refresh();
        wakeCamera();
    }

private:
    void wakeCamera(){
        inputPending_=true;
        if(!cameraWake_.isActive())cameraWake_.start(0);
    }
    void refresh() { framesLeft_ = 30; }

    void inspectCut(const NativeVoxelView& view,const NativeVoxelScene& scene,
                    std::span<const std::string> fallback) {
        const auto pixel=*inspectPixel_;
        inspectPixel_.reset();
        if(!view.section)return;
        const auto* solid=nativeSectionTarget(scene,*view.section);
        if(!solid)return;
        const auto plane=nativeSectionPlane(*solid,*view.section);
        const auto& m=view.viewProjection;
        const QVector3D right(m[0],m[4],m[8]),down(m[1],m[5],m[9]),forward(m[3],m[7],m[11]);
        const float u=float(2.*pixel.x()/width()-1.),v=float(2.*pixel.y()/height()-1.);
        const auto ray=(forward+right*(u/right.lengthSquared())+down*(v/down.lengthSquared())).normalized();
        const float cosine=QVector3D::dotProduct(forward,ray);
        const auto hit=nativeQuerySolid(scene,{view.eye,nativeVector(ray),.1f/cosine,5.e7f/cosine},
            NativeVoxelQuerySection{solid->object,{plane[0],plane[1],plane[2]},plane[3],view.section->occupancy},
            fallback);
        const auto span=hit && hit->cap && &scene.solids[hit->instance]==solid ?
            nativeOccupiedSpan(*solid,hit->coordinate):std::nullopt;
        const auto text=span?QStringLiteral("连续占用跨度 (局部 XYZ)  %1 / %2 / %3 m    格距 %4 cm")
            .arg((*span)[0],0,'f',3).arg((*span)[1],0,'f',3).arg((*span)[2],0,'f',3)
            .arg(solid->cellSize*100.f,0,'f',2):QStringLiteral("未命中切面");
        qInfo().noquote()<<text;
        setTitle(plan_.title+" · "+text+QStringLiteral(" | C 剖切 · [ ] 移动 · X 换轴 · R 翻转"));
    }

    void selectViewpoint(size_t index) {
        const auto& preset = plan_.viewpoints.at(index);
        eye_ = preset.eye;
        yaw_ = std::atan2(preset.direction.x(), -preset.direction.z());
        pitch_ = std::asin(std::clamp(preset.direction.y(), -1.f, 1.f));
        fov_ = preset.fov;
        resetHistory();
        qInfo().noquote() << "Earth roam viewpoint" << index + 1 << preset.name;
        setTitle(plan_.title + " · " + preset.name + " | 左键拖动 · WASD 移动 · Q/E 升降 · S 轻按切换帧率详情 · 数字键切换机位" +
            (plan_.lamps.empty()?QString():QStringLiteral(" · L 内灯")) +
            (plan_.inspection?QStringLiteral(" · C 剖切 · [ ] 移动 · X 换轴 · R 翻转 · 右键测占用跨度"):QString()) +
            (plan_.scene.ocean?QStringLiteral(" · 空格暂停海浪"):QString()));
        refresh();
    }

    QVector3D direction() const {
        return {std::sin(yaw_) * std::cos(pitch_), std::sin(pitch_), -std::cos(yaw_) * std::cos(pitch_)};
    }

    float movementSpeed() const { return std::clamp((eye_.y() - 10.f) * .18f, 6.f, 800.f); }

    void advanceCamera(float seconds) {
        const auto axis = [this](int positive, int negative) { return float(keys_.contains(positive)) - float(keys_.contains(negative)); };
        const QVector3D forward(std::sin(yaw_), 0.f, -std::cos(yaw_));
        const QVector3D right(std::cos(yaw_), 0.f, std::sin(yaw_));
        const bool backward=backwardKey_.isValid()&&backwardKey_.elapsed()>=backwardHoldMs;
        const auto velocity = forward * (float(keys_.contains(Qt::Key_W))-float(backward)) + right * axis(Qt::Key_D, Qt::Key_A) +
            QVector3D(0.f, axis(Qt::Key_E, Qt::Key_Q), 0.f);
        if (velocity.isNull()) return;
        eye_ += velocity.normalized() * (seconds * movementSpeed() * (keys_.contains(Qt::Key_Shift) ? 4.f : 1.f));
        refresh();
    }

    void controls(){
        char bytes[4096];
        for(;;){
            auto n=::read(STDIN_FILENO,bytes,sizeof(bytes));
            if(!n){QCoreApplication::quit();return;}
            if(n<0)break;
            input_.append(bytes,n);
            if(input_.size()>65536)throw std::runtime_error("invalid viewport controls");
            while(input_.contains('\n')){
                const auto end=input_.indexOf('\n');
                auto row=input_.left(end).split(' ');
                input_.remove(0,end+1);
                if(row.size()!=3||row[0].size()!=1)continue;
                int a=row[1].toInt(),b=row[2].toInt();
                switch(row[0][0]){
                case 'f':keys_.clear();backwardKey_.invalidate();break;
                case 'k':{
                    QKeyEvent key(b?QEvent::KeyPress:QEvent::KeyRelease,a,Qt::NoModifier);
                    if(b)keyPressEvent(&key);else keyReleaseEvent(&key);
                    break;
                }
                case 'd':yaw_+=a*.0035f;pitch_=std::clamp(pitch_-b*.0035f,-1.53f,1.53f);refresh();break;
                case 'w':eye_+=direction()*(movementSpeed()*a/360.f);refresh();break;
                case 'p':if(plan_.cutting){inspectPixel_=QPointF(a,b);refresh();}break;
                }
            }
        }
    }
    void updateFrame() {
        if(sender_){
            controls();
            if(!sender_->writable())return;
        }else if (!isExposed() || width() <= 0 || height() <= 0) return;
        const auto elapsed = double(elapsed_.restart()) * .001;
        if(std::exchange(inputPending_,false)||!keys_.empty())motionClock_.start();
        const bool navigating=motionClock_.isValid()&&motionClock_.elapsed()<140&&!inspectPixel_&&!plan_.cutting;
        if(navigating)framesLeft_=std::max(framesLeft_,2u);
        advanceCamera(float(std::min(elapsed,.20)));
        if(animateEnvironment_)environmentElapsed_+=elapsed;
        if(!framesLeft_&&!animateEnvironment_)return;
        const VkExtent2D extent{uint32_t(qRound(width() * devicePixelRatio())),
            uint32_t(qRound(height() * devicePixelRatio()))};
        if(sender_&&!producer_)producer_=std::make_unique<NativeVoxelRenderer>(extent,NativeVoxelRenderer::DisplayWorker{});
        auto& output=sender_?*producer_:renderer(extent);
        const auto eye = nativeVector(eye_);
        auto view = nativePerspectiveView(eye, nativeVector(eye_ + direction()), fov_,
            float(extent.width) / float(extent.height), .1f, 5.e7f);
        view.estimatedShoreFloorCutoffM=plan_.estimatedShoreFloorCutoffM;
        view.waterAppearance=plan_.waterAppearance;
        view.nature=plan_.nature;
        view.minimumOceanRenderHalfExtentM=plan_.minimumOceanRenderHalfExtentM;
        view.minimumSolidCellPixels=plan_.minimumSolidCellPixels;
        if(plan_.cutting)view.section=plan_.inspection;
        view.solidPageBudgetBytes=plan_.solidBudgetBytes;
        // Pace interactive views against the 30 Hz target, independent of
        // whether the statistics overlay is currently displayed.
        view.frameBudgetMs=1000.f/30.f;
        // Keep append capacity across frames. Restore the immutable base before
        // applying wind, imagery bindings and the selected Earth layer.
        auto& scene=frameScene_;
        scene=plan_.scene;
        scene.timeSeconds+=environmentElapsed_;
        if(earth_)earth_->begin(scene,{view.viewProjection,eye,extent.height,fov_},plan_.earthSettings);
        vsgraysim::capture::animateFoliage(scene,plan_.foliage);
        auto environment = nativeEnvironmentInput(scene, plan_.exposure);
        environment.observerHeightM = eye[1] + float(plan_.scene.anchor[2]);
        environment.planetaryContext = bool(earth_);
        if (earth_) {
            const auto [x, y, z] = chart_.toEcef({eye[0], eye[1], eye[2]});
            environment.observerHeightM = float(std::sqrt(x*x + y*y + 1.00673949674*z*z) - 6378137.);
        }
        applyNativeEnvironment(view, evaluateNativeEnvironment(environment));
        if(plan_.lightsOn)appendNativeLights(view,scene,plan_.lamps);

        NativeEarthStats earthStats;
        vsgraysim::terrain::TerrainImageryStream::Stats imageryStats;
        if(plan_.streamedImagery)imageryStats=plan_.streamedImagery->apply(scene,view,extent.width,extent.height,true,output.terrainImageryBudgetBytes());
        const auto detailed=plan_.streamedImagery?size_t(imageryStats.highPages):selectTerrainImagery(scene,extent.height);
        if(earth_)earthStats=earth_->publish(scene);
        if(sender_){
            if(!surface_)surface_=output.createExternalDisplay();
            if(!output.trySetInteraction(view,navigating))return;
            output.enqueueExternal(scene,view,surface_);
            const auto frame=output.collect();
            if(!frame.externalDisplay||!frame.displayRgba.empty())throw std::runtime_error("unexpected CPU display output");
            sender_->publish(frame.externalDisplay,extent,frame.tick);
            if(inspectPixel_)inspectCut(view,scene,frame.solidFallbackObjects);
            if(framesLeft_)--framesLeft_;
            return;
        }
        const bool samplePerformance=gpuTimingRequested();
        const auto result = output.present(scene, view, extent, 4'000'000u,samplePerformance,navigating);
        recordPerformance(result);
        if (result.status == VK_SUCCESS || result.status == VK_SUBOPTIMAL_KHR) {
            if(inspectPixel_)inspectCut(view,scene,result.solidFallbackObjects);
            if (!presented_) {
                presented_ = true;
                qInfo() << "Earth roam presented on" << QString::fromStdString(output.deviceName())
                        << "solid instances" << result.solidInstances << "solid fallbacks" << result.solidFallbackObjects.size();
            }
            if(detailed!=detailCount_) {
                detailCount_=detailed;
                qInfo() << "Earth roam high terrain images" << detailed;
            }
            if (!earthStats.requests && !earthStats.residentFallbacks && !imageryStats.pendingPages && !result.pendingGeometryPromotions &&
                !result.pendingLightingProbes && framesLeft_ > 4) framesLeft_ = 4;
            if(framesLeft_)--framesLeft_;
            if(plan_.frameLimit) {
                if(++testFrames_==plan_.frameLimit) {
                    qInfo()<<"Earth roam completed"<<testFrames_<<"presentations";
                    QCoreApplication::quit();
                } else {
                    if(testFrames_==plan_.frameLimit/2)resize(width()+16,height()+8);
                    refresh();
                }
            }
        } else if (result.status != VK_NOT_READY && result.status != VK_TIMEOUT && result.status != VK_ERROR_OUT_OF_DATE_KHR) {
            throw std::runtime_error("Vulkan presentation failed: " + std::to_string(result.status));
        }
    }

    size_t selectTerrainImagery(NativeVoxelScene& scene,uint32_t height) const {
        // Load the full ortho only when its overview pixels would be visible.
        // This caps upgrade residency without changing any terrain geometry.
        constexpr size_t detailBudget=304ULL*1024*1024;
        const auto focal=height/(2.f*std::tan(.5f*fov_));
        const auto forward=direction();
        std::vector<std::pair<float,const TerrainImageTier*>> candidates;
        for(const auto& tier:plan_.terrainImageTiers) {
            scene.textures[tier.texture]=tier.overview;
            const auto centre=(tier.lower+tier.upper)*.5f;
            const auto half=(tier.upper-tier.lower)*.5f;
            if(QVector3D::dotProduct(centre-eye_,forward)+half.length()<=0.f)continue;
            QVector3D nearest;
            for(int axis=0;axis<3;++axis)nearest[axis]=std::clamp(eye_[axis],tier.lower[axis],tier.upper[axis]);
            const auto footprint=std::max(half.x(),half.z())*2.f*focal/std::max(1.f,(nearest-eye_).length());
            if(footprint>.8f*tier.overview->width)candidates.emplace_back(footprint,&tier);
        }
        std::stable_sort(candidates.begin(),candidates.end(),[](const auto& a,const auto& b){return a.first>b.first;});
        size_t bytes=0,used=0;
        for(const auto& [coverage,tier]:candidates) {
            (void)coverage;
            const auto& detail=plan_.scene.textures[tier->texture];
            const auto cost=detail->rgba.size()*4/3;
            if(cost>detailBudget-bytes)continue;
            scene.textures[tier->texture]=detail;
            bytes+=cost;
            ++used;
        }
        return used;
    }

    QByteArray input_;
    std::unique_ptr<NativeVoxelRenderer> producer_;
    std::shared_ptr<ExternalDisplayBuffer> surface_;
    std::optional<SharedViewportSender> sender_;
    RoamPlan plan_;
    NativeVoxelScene frameScene_;
    NativeEarthChart chart_;
    std::optional<NativeEarthLayerQueue> earth_;
    bool inputPending_=false;
    QTimer timer_,cameraWake_;
    QElapsedTimer elapsed_;
    static constexpr qint64 backwardHoldMs=180;
    QElapsedTimer backwardKey_,motionClock_;
    QSet<int> keys_;
    QPointF mousePosition_;
    std::optional<QPointF> inspectPixel_;
    QVector3D eye_;
    float yaw_ = 0.f, pitch_ = 0.f, fov_ = 0.f;
    unsigned framesLeft_ = 0, testFrames_=0;
    size_t detailCount_ = 0;
    double environmentElapsed_=0.;
    bool animateEnvironment_=false;
    bool presented_ = false;
};
}

int roamNativeEarthArchive(const QString& planPath, unsigned frameLimit) {
    ArchiveWindow window(readPlan(planPath,frameLimit));
    window.show();
    window.requestActivate();
    return QCoreApplication::exec();
}

int produceSharedEarth(const QString& planPath,int socket){
    if(socket<3)throw std::invalid_argument("invalid viewport socket");
    ArchiveWindow worker(readPlan(planPath,0),socket);
    return QCoreApplication::exec();
}
