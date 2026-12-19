#pragma once
#include "viewport3d/ViewportConfig.h"
#include "viewport3d/CockpitSpatial.h"
#include "viewport3d/CockpitPhotoPanel.h"
#include "viewport3d/NativeViewportOutput.h"
#include "viewport3d/QtNativeVoxelOutput.h"
#include "viewport3d/SceneSpectralOutput.h"
#include "viewport3d/SceneEntities.h"
#include "viewport3d/TerrainEditFacade.h"
#include "platform_animation/CockpitModel.h"
#include "visual_effects/ExhaustAppearance.h"
#include <vsgraysim/earth/EarthSurface.h>
#include <vsgraysim/engine/World.h>
#include <vsgraysim/layer1_scene/TerrainSystem.h>
#include <simcore/NativeGeodesy.h>
#include <simcore/Orientation.h>
#include <rocky_env/SensorDevice.h>
#include <QPointer>
#include <QTimer>
#include <QElapsedTimer>
#include <QWidget>
#include <QStackedLayout>
#include <map>
#include <deque>

namespace vsgraysim::gui {
class ViewportInput final : public QWidget {
    Q_OBJECT
public:
    using QWidget::QWidget;
    QSize extent;
    QSize interactionExtent()const{return extent.isEmpty()?size():extent;}
    bool overlay=true;
    void setImGuiEnabled(bool value){overlay=value;}
    void setInteractionExtent(QSize s={}){extent=s;}
    void cancelPointerInteraction();
    bool mouseRay(QPoint,glm::dvec3&,glm::dvec3&) const;
signals:
    void initializationFailed(QString);
};
namespace ViewportKit { QColor sensorTypeColor(const std::string&); }
}

namespace vsgraysim::viewport3d {
using GeoAnchor=simcore::geo::GeoAnchor;
using Json=nlohmann::json;
using platform_animation::CabinAction;
struct FrameTick {
    double dt_sec=0.,elapsed_sec=0.;
    uint64_t frame_index=0;
    bool simulation_clock=false;
};
struct ViewPose {glm::dvec3 eye{},center{},up{0,1,0};};
class ViewportContext {
public:
    gui::ViewportInput* input{};
    ViewPose pose;
    simcore::geo::GeoAnchor anchor;
    std::optional<double> seconds;
    double shadowRange=2000.,shadowBias=.0005;
    void setShadowRange(double range,double bias){shadowRange=range;shadowBias=bias;}
    void setSimulationTime(double t){seconds=t;}
    gui::ViewportInput* widget()const{return input;}
    ViewPose* camera(){return &pose;}
    glm::dmat4 contentModel()const{return simcore::geo::nativegeo::makeEnuToWorldMatrix(anchor);}
    rockyenv::sensor::SensorDevicePtr sensorDevice();
private:
    rockyenv::sensor::SensorDevicePtr device_;
};
class Viewport3DView;
struct ViewFeature {
    virtual ~ViewFeature()=default;
    void overlayChanged();
    Viewport3DView* owner{};
    bool active=true;
    Json settings=Json::object();
    virtual void configure(const Json& params){if(params.is_object())settings.update(params);}
    bool enabled()const{return active;}
    void setEnabled(bool value){active=value;}
    Json saveState()const{return settings;}
};
struct EarthView: ViewFeature {
    static constexpr auto kId="rocky_map";
    earth::EarthSurfaceSnapshotPtr surface;
    const simcore::geo::GeoAnchor& anchor() const;
    bool loadEarthScenario(const Json&,const std::string&,std::string&);
    earth::PrepareSurfaceView captureViewPreparation();
    bool streamSurface(const std::string&,std::function<earth::EarthSurfaceSnapshotPtr()>);
    void bindSurface(earth::EarthSurfaceSnapshotPtr,bool);
    earth::EarthSurfaceSnapshotPtr surfaceSnapshot()const{return surface;}
    Json earthConfiguration()const{return settings;}
    std::string pendingKey;
    std::future<earth::EarthSurfaceSnapshotPtr> loading;
};
using EarthViewFeature=EarthView;
struct VoxelSceneFeature: ViewFeature {
    static constexpr auto kId="voxel_scene";
    void configure(const Json&) override;
    void prepareFrame(const FrameTick&);
    void bindSnapshot(earth::VoxelSceneSnapshotPtr,Json presentation=Json::array(),Json equipment=Json::object());
    void setExternalCamera(const Json&,bool initial=false);
    earth::VoxelScene* runtime()const{return world->localScene();}
    engine::IWorldEditor* editor()const{return runtime()?world.get():nullptr;}
    auto snapshot()const{return world->snapshot();}
    bool loading()const{return world->loading();}
    bool paused()const{return world->paused();}
    const Json& presentation()const{return samples;}
    const Json& radioValidation()const{return radio;}
    const std::string& lastError()const{return error;}
    Json terrainDisplayPageStats()const;
    Json samples,radio,visuals;
    std::string error;
private:
    std::unique_ptr<engine::IWorldSession> world=engine::createWorld();
};
struct TerrainLayerFeature: ViewFeature {
    static constexpr auto kId="terrain_layer";
    std::unique_ptr<TerrainSystem> data;
    uint64_t version=0;
    double offset=0;
    TerrainSystem* terrain()const{return data.get();}
    void recenter();
    bool loaded=false;
    void notifyHeightsEdited();
    void publish(earth::VoxelSceneSnapshot&,int);
    void clearTerrain();
};
struct BrushEditFeature: ViewFeature {
    static constexpr auto kId="brush_edit";
    std::function<void()> stroke;
    void setStrokeStartedCallback(std::function<void()> f){stroke=std::move(f);}
};
struct AnalysisOverlayFeature: ViewFeature {
    static constexpr auto kId="analysis_overlay";
    std::optional<glm::dvec3> start;
    void configure(const Json& p)override{ViewFeature::configure(p);start.reset();}
    std::function<void(const Json&)> result;
    std::function<void(const std::vector<double>&,const std::vector<double>&,double)> profile;
    void setResultCallback(decltype(result) f){result=std::move(f);}
    void setProfileCallback(decltype(profile) f){profile=std::move(f);}
};
struct SceneAudioFeature: ViewFeature {
    static constexpr auto kId="scene_audio";
    SceneAudioFeature();
    ~SceneAudioFeature() override;
    void configure(const Json&) override;
    void onDetach(ViewportContext&);
    void onFrame(ViewportContext&,const FrameTick&);
    void publishLocalBrokerState(Json);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
struct ScenePlatformMotion: ViewFeature {
    static constexpr auto kId="scene_platform_motion";
    struct Pose {double turretYaw{},barrelElevation{},trackDistance{},wheelAngle{};unsigned animatedWheels{};};
    struct Rig;
    std::map<std::string,std::shared_ptr<const Rig>> rigs;
    std::map<std::string,Pose> poses;
    void append(render::NativeVoxelScene&,const earth::VoxelSceneSnapshot&,const Json&);
    const Pose* state(const std::string& id)const{auto i=poses.find(id);return i==poses.end()?nullptr:&i->second;}
};
struct AircraftCockpitFeature: ViewFeature {
    static constexpr auto kId="aircraft_cockpit";
    void configure(const Json&) override;
    static bool validTelemetry(const Json&);
    void setAircraft(const Json&,bool);
    void synchronizeCamera(ViewportContext&);
    bool readNativeCamera(earth::NativeEarthCamera&)const;
    void appendNativePresentation(render::NativeVoxelScene&,render::NativeVoxelView&,unsigned,unsigned);
    void appendNativeCabin(render::NativeVoxelScene&,render::NativeVoxelView&,const GeoAnchor&,unsigned,unsigned);
    platform_animation::CabinPose cabinPose() const;
    CabinAction cabinPick(double,double,double,double)const;
    void setCabinHover(CabinAction v){if(hover_!=v){hover_=v;++nativeRevision_;}}
    void selectCabinPage(CabinAction);
    void cycleCabinLight();
    Json aircraft_=Json::object();
    bool fresh_=false,hudEnabled_=true;
    double lookYaw_=0,lookPitch_=0,fov_=65.,chaseDistance_=65.;
    std::string mode_="pilot",cockpitCategory_,animationId_;
    const platform_animation::CockpitModel* cabinModel_=nullptr;
    CockpitPhotoPanel photoPanel_;
    CabinAction hover_=CabinAction::None;
    std::array<std::string,2> pages_;
    unsigned lightStep_=1;
    CockpitInterior interior_;
    NativeCabinInterior nativeCabin_;
    NativeFighterCabin nativeFighterCabin_;
    bool nativePhotoActive_=false,nativeSpatialActive_=false,nativeInteriorVisible_=false;
    uint64_t nativeRevision_=0;
    bool exteriorReady()const;
    bool exteriorAssetMissing()const;
    bool usesSharedSceneView()const{return settings.value("scene_exterior",false);}
};
enum class ExhaustStyle { Jet, WarmExhaust, Soot, BurningDebris, LaunchExhaust, Condensation };
struct RelationshipVisualFeature : ViewFeature {
    static constexpr char kId[] = "relationship_visual";
    struct Marker {
        std::string  id;
        glm::vec3    pos;
        int          faction = 0;   ///< 0=中立,1=蓝,2=红 (与 display 一致)
        std::string  label;         ///< 平台标注文字 (如 "红方导弹"), 空则不显示公告牌
    };
    std::vector<Marker> graph;
    void setGraph(std::vector<Marker> v){graph=std::move(v);overlayChanged();}
    struct Link {
        std::string relation;       ///< "guides"/"communicates"/... (关系词表)
        glm::vec3   from, to;       ///< 世界坐标 (平台顶部)
        bool active = true;          ///< 通信是否活跃 (影响数据流动画速度)
        bool connected = true;       ///< 通断状态 (断开时管道变暗/闪烁)
        double data_rate = 1.0;      ///< 数据流速度因子
    };
    std::vector<Link> links;
    void setLinks(std::vector<Link> v){links=std::move(v);overlayChanged();}
};
struct DetectionEffectFeature : ViewFeature {
    static constexpr const char* kId = "detection_effect";
    struct Effect {
        std::string entity_id;     ///< 关联实体 id (与场景树一致)
        int         sensor_idx = 0;///< 实体内传感器序号
        glm::dvec3  pos{0.0, 0.0, 0.0};  ///< 孔径世界位置
        double yaw      = 0.0;  ///< 平台航向 (deg, 世界系绕 +Y)
        double az       = 0.0;  ///< 传感器方位安装角 (deg, 平台系)
        double el       = 0.0;  ///< 传感器俯仰安装角 (deg, 正值向上)
        double fov_h    = 60.0; ///< 搜索角度/水平视场 (deg)
        double fov_v    = 30.0; ///< 垂直视场 (deg)
        double range    = 500.0;///< 探测范围/作用距离 (m)
        QColor color    = QColor(0x9e,0x9e,0x9e);
        bool show_sector = true; ///< 地面搜索扇扫
        // ---- 业务化表现 ----
        bool fill       = true; ///< 半透明填充 (范围盘/扇区)
        // ---- 3D 体积参数 ----
        enum class VolumeShape { Hemisphere, SectorHemisphere, FullSphere };
        VolumeShape volume_shape = VolumeShape::SectorHemisphere;
        bool rt_occlusion = true;       ///< 是否启用遮挡查询
        bool scan_animation = true;    ///< 扫描波束旋转动画
        double scan_speed = 30.0;      ///< 扫描转速 (deg/s)
        double current_scan_az = 0.0;  ///< 当前扫描方位 (onFrame 推进)
        // ---- 锁定状态梯度 (搜索 → 跟踪 → 锁定) ----
        enum class LockState { Search, Track, Lock };
        LockState lock_state = LockState::Search;
        double track_az = 0.0;         ///< 锁定时波束指向 (世界方位角, deg)
    };
    std::vector<Effect> effects;
    void setEffects(std::vector<Effect> v){effects=std::move(v);overlayChanged();}
};
struct SensorFovFeature : ViewFeature {
    static constexpr const char* kId = "sensor_fov";
    struct WorldFov {
        glm::dvec3 origin{0.0, 0.0, 0.0};   ///< 孔径位置 (已含安装偏移)
        glm::dvec3 fwd{0.0, 0.0, 1.0};      ///< 视线方向 (单位化)
        double fov_h = 60.0;                ///< deg
        double fov_v = 30.0;                ///< deg
        double range = 15.0;                ///< 视锥长度 (m)
        QColor color = QColor(0x9e, 0x9e, 0x9e);
        // B7 §7.2 扫描机构可视化 (scan.mode 非 fixed 时: 扫描扇形 + 摆动扫描线)
        std::string scan_mode;              ///< 空/fixed = 无扫描效果
        double scan_az_center = 0.0;        ///< 扫描中心方位 (°, 相对标称视轴)
        double scan_az_extent = 0.0;        ///< 方位扫描范围 (°)
        double scan_az_rate = 0.0;          ///< 方位速率 (°/s; circular 为 rpm)
    };
    std::vector<WorldFov> worldfovs;
    void setWorldFovs(std::vector<WorldFov> v){worldfovs=std::move(v);overlayChanged();}
};
struct EngagementVisualFeature : ViewFeature {
    static constexpr const char* kId = "engagement_visual";
    struct Engagement {       ///< 在飞交战
        std::string interceptor_id;
        std::string target_id;
        glm::vec3   interceptor_pos;
        glm::vec3   target_pos;
        int         faction = 2;   ///< 拦截弹阵营 0=中立,1=蓝,2=红 (与关系图一致)
    };
    std::vector<Engagement> engagements;
    void setEngagements(std::vector<Engagement> v){engagements=std::move(v);}
    struct Plume {            ///< 在飞导弹发动机尾焰 (全量刷新, 随弹体位置)
        std::string id;
        glm::vec3   pos;
        glm::vec3   dir{0.0f, 0.0f, 1.0f};  ///< 飞行方向 (尾焰向后)
        int         faction = 2;
        bool jet = false;
        float strength = 1.f;
        float radius = .45f;
        std::optional<ExhaustStyle> visualStyle;
        visual_effects::ExhaustAppearance exhaust{};
    };
    std::vector<Plume> plumes;
    void setPlumes(std::vector<Plume> v){plumes=std::move(v);}
    struct DamageSmoke {      ///< 损伤冒烟 (受损未摧毁平台, 全量刷新)
        std::string id;
        glm::vec3 pos;
        float severity = 1.0f;   ///< 损伤程度 0..1 (决定烟柱大小)
    };
    std::vector<DamageSmoke> damagesmokes;
    void setDamageSmokes(std::vector<DamageSmoke> v){damagesmokes=std::move(v);}
};
struct ProductScene {
    std::map<QString,earth::VoxelSceneObject> entities;
    std::map<QString,Faction> factions;
    std::map<QString,std::vector<Waypoint>> tracks;
    std::map<std::string,std::deque<glm::dvec3>> trails;
    struct Event {glm::vec3 position;int faction;double start;float size;bool persistent;};
    std::deque<Event> events;
    earth::VoxelSceneSnapshotPtr published;
    uint64_t revision=1,presented=0;
};
class Viewport3DView final : public QWidget {
    Q_OBJECT
public:
    explicit Viewport3DView(QWidget* parent=nullptr);
    ~Viewport3DView() override;
    void applyConfig(const ViewportConfig&);
    bool addFeature(const std::string&,const Json& params=Json::object());
    void removeFeature(const std::string&);
    void setFeatureEnabled(const std::string&,bool);
    void configureFeature(const std::string&,const Json&);
    void updateEnvironment(const Json&,const Json&);
    ViewFeature* feature(const std::string&)const;
    template<class T> T* featureAs(const std::string& id)const{return dynamic_cast<T*>(feature(id));}
    ViewportContext& context(){return ctx_;}
    gui::ViewportInput* widget()const{return ctx_.input;}
    void setAutoFrame(bool,int fps=60);
    bool autoFrame()const{return timer_.isActive();}
    void setIdleSuspend(bool,int ms=3000);
    void markActivity();
    uint64_t overlayRevision=0;
    void focusInteraction(){stack_->currentWidget()->setFocus();}
    void setOutput(std::unique_ptr<Viewport3DOutput>);
    bool hasOutput()const{return bool(output_);}
    void setOutputEnabled(bool);
    void showOutputWidget(QWidget*);
    void publishOutputStatus(const QString&,const QString& detail={});
    bool readPresentationCamera(earth::NativeEarthCamera&);
    void setNavigationShortcut(std::function<bool(int)> f){shortcut_=std::move(f);}
    bool isReady()const{return ready_;}
    bool setMaterialView(render::MaterialView);
    auto materialView() const{return mode_;}
    void resetCamera();
    void focusViewOn(const glm::dvec3&);
    void setMarkers(std::map<uint32_t,glm::dvec3> m){markers_=std::move(m);++scene.revision;markActivity();}
    void renderFrame(){frame(false);}
    QImage grabFrame(){return frame(true);}
    bool mouseRay(QPoint,glm::dvec3&,glm::dvec3&)const;
    bool eventFilter(QObject*,QEvent*)override;
    void cancelDrag(){drag_=Qt::NoButton;editing_=false;}
    ProductScene scene;
    NativeViewportInputs inputs();
    std::vector<std::function<void()>> overlayCallbacks;
    QRectF overlay();
    friend void installNativeVoxelOutput(Viewport3DView&,bool);
signals:
    void viewportReady();
    void beforeFrameTick();
    void frameTick(const vsgraysim::viewport3d::FrameTick&);
    void fpsUpdated(double);
    void outputStatusChanged(const QString&,const QString&);
    void modelDrop(const QString&,const QPoint&);
    void groundClick(glm::dvec3,glm::dvec3);
private:
    void dragEnterEvent(QDragEnterEvent*)override;
    void dropEvent(QDropEvent*)override;
    QImage frame(bool);
    ViewportContext ctx_;
    ViewportConfig config_;
    std::map<std::string,std::unique_ptr<ViewFeature>> features_;
    std::unique_ptr<Viewport3DOutput> output_;
    QStackedLayout* stack_;
    QElapsedTimer clock_;
    QTimer timer_;
    int64_t last_=0,activity_=0,fpsSince_=0;
    int idle_=0,fpsCount_=0;
    uint64_t index_=0;
    bool ready_=false,active_=true,inFrame_=false;
    render::MaterialView mode_=render::MaterialView::Shaded;
    std::function<bool(int)> shortcut_;
    std::map<uint32_t,glm::dvec3> markers_;
    Qt::MouseButton drag_=Qt::NoButton;
    QPoint start_,lastPoint_;
    bool editing_=false;
    bool editTerrain(QPoint,bool);
};
class SceneDesignFacade : public QObject {
    Q_OBJECT
public:
    explicit SceneDesignFacade(Viewport3DView* view, QObject* parent = nullptr);
    bool loadTerrainTemplate(const std::string& project_path);
    const std::string& terrainRef() const { return terrain_ref_; }
    void setTerrainRef(const std::string& ref) { terrain_ref_ = ref; }
    void resetTerrain();
    bool loadEarthPackage(const std::string& map_json_path);
    bool loadRockyTerrainPackage(const std::string& path) { return loadEarthPackage(path); }
    vsgraysim::TerrainSystem* terrain() const;
    bool addEntity(const QString& id, const QString& mesh_path,
                   const double pos[3], double yaw_deg, double scale,
                   Faction faction = Faction::Neutral);
    void removeEntity(const QString& id);
    void clearEntities();
    void setEntityTransform(const QString& id, const double pos[3],
                            double yaw_deg, double scale);
    void setFaction(const QString& id, Faction faction);
    void setWaypoints(const QString& id, const std::vector<Waypoint>& wps);
    void focusOnEntity(const QString& id);
    double terrainSurfaceHeight(const QString& terrain_entity_id,
                                double x, double z,
                                double from_y = 50000.0, double to_y = -50000.0);
    void setPlacementEnabled(bool on);
    bool placementEnabled() const { return placement_enabled_; }
    uint32_t entityTriangleCount(const QString& id) const;

signals:
    void groundPickClicked(double x, double z);
    void entityPicked(const QString& id);
    void entityTransformChanged(const QString& id);
    void triangleCountChanged(uint32_t count);

private:
    Viewport3DView* view_;
    std::string terrain_ref_;
    bool placement_enabled_=false;
};
class SimulationDisplayFacade : public QObject {
    Q_OBJECT
public:
    explicit SimulationDisplayFacade(Viewport3DView* view,
                                     QObject* parent = nullptr);
    bool loadScenarioFile(const QString& path, const QString& workspace_root);
    void updateEntityPose(const QString& id, double x, double y, double z,
                          double yaw_deg);
    void updateEntityPose(const QString& id, const glm::dvec3& position,
                          const glm::dquat& orientation);
    void focusOnEntity(const QString& id);
    void setFollowEntity(const QString& id);
    QString followedEntityId() const { return follow_id_; }
    void setEngagements(const std::vector<EngagementVisualFeature::Engagement>& engs);
    void setPlumes(const std::vector<EngagementVisualFeature::Plume>& plumes);
    void addLaunch(const glm::vec3& pos, int faction);
    void addImpact(const glm::vec3& pos, int faction);
    void addMiss(const glm::vec3& pos, int faction);
    void setDamageSmokes(const std::vector<EngagementVisualFeature::DamageSmoke>& smokes);
    void addWreck(const std::string& id, const glm::vec3& pos, int faction);
    void clearEngagements();
    void addTrailPoint(const std::string& id, const glm::dvec3& pos, int faction,
                       double time, std::optional<glm::dvec3> velocity);
    void clearTrails();

signals:
    void entityUpdated(const QString& id);
    void playbackFinished();
    void fps(double fps);

private:
    Viewport3DView* view_;
    QString follow_id_;
};
}
