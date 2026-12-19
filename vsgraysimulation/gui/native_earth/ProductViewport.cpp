#include "ProductViewport.h"
#include <QApplication>
#include <QWindow>
#include <QDir>
#include <QFileInfo>
#include <QMouseEvent>
#include <QMimeData>
#include <QScopedValueRollback>
#include <imgui.h>
#include <glm/gtc/matrix_transform.hpp>

namespace vsgraysim::gui {
bool ViewportInput::mouseRay(QPoint p,glm::dvec3& origin,glm::dvec3& direction) const {
    return static_cast<viewport3d::Viewport3DView*>(parentWidget())->mouseRay(p,origin,direction);
}
void ViewportInput::cancelPointerInteraction(){
    static_cast<viewport3d::Viewport3DView*>(parentWidget())->cancelDrag();
}
}
namespace vsgraysim::viewport3d {
namespace geo=simcore::geo::nativegeo;
rockyenv::sensor::SensorDevicePtr ViewportContext::sensorDevice(){
    if(!device_)device_=rockyenv::sensor::SensorDevice::create();
    return device_;
}
Viewport3DView::Viewport3DView(QWidget* parent):QWidget(parent),stack_(new QStackedLayout(this)){
    setAcceptDrops(true);
    stack_->setContentsMargins(0,0,0,0);
    ctx_.input=new gui::ViewportInput(this);
    widget()->installEventFilter(this);
    widget()->setFocusPolicy(Qt::StrongFocus);
    stack_->addWidget(widget());
    clock_.start();
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_,&QTimer::timeout,this,[this]{
        if(!isVisible()||!active_)return;
        auto* scene=featureAs<VoxelSceneFeature>("voxel_scene");
        if(idle_&&clock_.elapsed()-activity_>idle_&&!(output_&&output_->pendingWork())&&
           !(scene&&(scene->loading()||!scene->paused())))return;
        renderFrame();
    });
    QTimer::singleShot(0,this,[this]{ready_=true;emit viewportReady();markActivity();});
}
Viewport3DView::~Viewport3DView(){timer_.stop();output_.reset();}
void Viewport3DView::setAutoFrame(bool on,int fps){
    if(on)timer_.start(std::max(1,1000/std::max(1,fps)));else timer_.stop();
}
void Viewport3DView::setIdleSuspend(bool on,int ms){idle_=on?ms:0;markActivity();}
void Viewport3DView::markActivity(){activity_=clock_.elapsed();}
void Viewport3DView::applyConfig(const ViewportConfig& config){
    ++overlayRevision;
    config_=config;
    std::erase_if(features_,[&](const auto& item){
        return std::none_of(config.entries().begin(),config.entries().end(),[&](auto& e){return e.id==item.first;});
    });
    for(const auto& e:config.entries()){
        auto* f=feature(e.id);
        if(!f)addFeature(e.id,e.params);
        else if(f->settings!=e.params){f->settings=Json::object();f->configure(e.params);}
        feature(e.id)->setEnabled(e.enabled);
    }
    if(auto* map=feature("rocky_map")){
        auto& s=map->settings;
        ctx_.anchor={};
        ctx_.anchor.lat_deg=s.value("lat",ctx_.anchor.lat_deg);
        ctx_.anchor.lon_deg=s.value("lon",ctx_.anchor.lon_deg);
        ctx_.anchor.alt_m=s.value("alt",0.);
        ctx_.anchor.heading_deg=s.value("heading_deg",0.);
    }
    resetCamera();
    if(output_)output_->configure(config_);
    markActivity();
}
bool Viewport3DView::addFeature(const std::string& id,const Json& p){
    if(feature(id)){configureFeature(id,p);return true;}
    auto make=[&]<class... T>(){
        std::unique_ptr<ViewFeature> result;
        ((id==T::kId?(result=std::make_unique<T>(),true):false)||...);
        return result?std::move(result):std::make_unique<ViewFeature>();
    };
    auto f=make.operator()<EarthView,VoxelSceneFeature,AircraftCockpitFeature,TerrainLayerFeature,
        AnalysisOverlayFeature,BrushEditFeature,SceneAudioFeature,ScenePlatformMotion,SensorFovFeature,
        RelationshipVisualFeature,DetectionEffectFeature,EngagementVisualFeature>();
    f->owner=this;
    if(auto* layer=dynamic_cast<TerrainLayerFeature*>(f.get()))layer->clearTerrain();
    f->configure(p);
    features_[id]=std::move(f);
    config_.add(id,p);markActivity();return true;
}
ViewFeature* Viewport3DView::feature(const std::string& id)const{
    auto it=features_.find(id);return it==features_.end()?nullptr:it->second.get();
}
void Viewport3DView::removeFeature(const std::string& id){
    ++overlayRevision;features_.erase(id);config_.remove(id);if(output_)output_->configure(config_);markActivity();
}
void Viewport3DView::setFeatureEnabled(const std::string& id,bool on){
    if(auto* f=feature(id)){f->setEnabled(on);++overlayRevision;config_.setEnabled(id,on);if(output_)output_->configure(config_);markActivity();}
}
void Viewport3DView::configureFeature(const std::string& id,const Json& p){
    if(auto* f=feature(id)){f->configure(p);++scene.revision;config_.add(id,p);if(output_)output_->configure(config_);markActivity();}
}
void Viewport3DView::updateEnvironment(const Json& atmosphere,const Json& ocean){
    auto common=atmosphere;
    if(common.contains("cloud_cover"))common["cover"]=common.at("cloud_cover");
    if(common.contains("cloud_base"))common["cumulus_altitude"]=common.at("cloud_base");
    for(auto id:{"rocky_sky","rocky_cloud","rocky_ocean"})if(auto* f=feature(id)){
        auto p=common;
        if(std::string_view(id)=="rocky_ocean"&&ocean.is_object())p.update(ocean);
        config_.add(id,p);f->configure(p);
    }
    if(output_)output_->configure(config_);
    markActivity();
}
void Viewport3DView::setOutput(std::unique_ptr<Viewport3DOutput> next){
    if(next){
        if(output_)next->adoptResources(*output_);
        next->configure(config_);next->setEnabled(active_);next->selectMaterialView(mode_);
    }
    output_=std::move(next);markActivity();
}
void Viewport3DView::setOutputEnabled(bool on){active_=on;if(output_)output_->setEnabled(on);markActivity();}
void Viewport3DView::showOutputWidget(QWidget* w){
    if(!w)w=widget();
    if(stack_->indexOf(w)<0)stack_->addWidget(w);
    stack_->setCurrentWidget(w);
    if(w!=widget())widget()->setGeometry(rect());
}
void Viewport3DView::publishOutputStatus(const QString& backend,const QString& detail){
    setProperty("renderBackend",backend);setProperty("nativeRenderError",detail);
    emit outputStatusChanged(backend,detail);
}
bool Viewport3DView::setMaterialView(render::MaterialView mode){
    if(!output_||!output_->selectMaterialView(mode))return false;
    mode_=mode;markActivity();return true;
}
QImage Viewport3DView::frame(bool capture){
    if(!ready_||inFrame_||!active_)return {};
    QScopedValueRollback guard(inFrame_,true);
    const auto now=clock_.elapsed();
    try{
        emit beforeFrameTick();
        const FrameTick tick{last_?std::min(.25,(now-last_)*.001):0.,ctx_.seconds.value_or(now*.001),index_++,ctx_.seconds.has_value()};
        last_=now;
        if(auto* scene=featureAs<VoxelSceneFeature>("voxel_scene"))scene->prepareFrame(tick);
        if(auto* audio=featureAs<SceneAudioFeature>("scene_audio");audio&&audio->enabled())audio->onFrame(ctx_,tick);
        emit frameTick(tick);
        if(!output_)return {};
        output_->setFrameTime(tick.elapsed_sec);
        auto result=output_->render(capture);
        if(result.presented){
            widget()->setProperty("renderFrameSerial",qulonglong(index_));
            widget()->setProperty("renderFrameMs",double(clock_.elapsed()-now));
            ++fpsCount_;
        }
        if(now-fpsSince_>=1000){emit fpsUpdated(fpsCount_*1000./(now-fpsSince_));fpsCount_=0;fpsSince_=now;}
        return result.capture;
    }catch(const std::exception& e){
        publishOutputStatus("failed",QString::fromUtf8(e.what()));emit widget()->initializationFailed(QString::fromUtf8(e.what()));return {};
    }
}
void Viewport3DView::resetCamera(){
    const auto model=ctx_.contentModel();
    const auto* map=feature("rocky_map");
    const bool globe=map&&map->settings.value("orbital_preview",false);
    ctx_.pose={glm::dvec3(model*glm::dvec4(0,globe?16000000.:850.,globe?0.:990.,1)),glm::dvec3(model[3]),glm::dvec3(-model[2])};
    if(auto* scene=featureAs<VoxelSceneFeature>("voxel_scene");scene&&scene->snapshot()&&scene->settings.contains("camera_local"))
        scene->setExternalCamera(scene->settings.at("camera_local"),true);
    markActivity();
}
void Viewport3DView::focusViewOn(const glm::dvec3& target){
    auto& p=ctx_.pose;p.eye+=target-p.center;p.center=target;markActivity();
}
bool Viewport3DView::readPresentationCamera(earth::NativeEarthCamera& out){
    if(auto* cockpit=featureAs<AircraftCockpitFeature>("aircraft_cockpit");cockpit&&cockpit->readNativeCamera(out))return true;
    const auto& p=ctx_.pose;
    out.eye={p.eye.x,p.eye.y,p.eye.z};out.target={p.center.x,p.center.y,p.center.z};out.up={p.up.x,p.up.y,p.up.z};
    out.farM=std::max(3e7,glm::length(p.eye)+7e6);
    return glm::length(glm::cross(p.center-p.eye,p.up))>1e-7;
}
bool Viewport3DView::mouseRay(QPoint pt,glm::dvec3& origin,glm::dvec3& dir)const{
    auto extent=widget()->extent.isEmpty()?size():widget()->extent;
    if(extent.isEmpty())return false;
    const auto& p=ctx_.pose;
    origin=p.eye;
    auto forward=glm::normalize(p.center-p.eye),right=glm::normalize(glm::cross(forward,p.up));
    double x=(2.*pt.x()-extent.width())/extent.height(),y=1.-2.*pt.y()/extent.height();
    dir=glm::normalize(forward+std::tan(glm::radians(30.))*(x*right+y*glm::cross(right,forward)));
    return std::isfinite(dir.x);
}
bool Viewport3DView::eventFilter(QObject* obj,QEvent* event){
    if(obj!=widget())return QWidget::eventFilter(obj,event);
    auto& p=ctx_.pose;
    auto delta=p.eye-p.center;
    auto zoom=[&](double factor){p.eye=p.center+glm::normalize(delta)*std::clamp(glm::length(delta)*factor,.3,6e7);};
    switch(event->type()){
    case QEvent::Wheel:zoom(std::pow(.82,static_cast<QWheelEvent*>(event)->angleDelta().y()/120.));break;
    case QEvent::MouseButtonPress:{
        auto* e=static_cast<QMouseEvent*>(event);drag_=e->button();lastPoint_=start_=e->pos();
        editing_=drag_==Qt::LeftButton&&editTerrain(e->pos(),true);break;
    }
    case QEvent::MouseButtonRelease:{
        auto* e=static_cast<QMouseEvent*>(event);
        glm::dvec3 o,d;
        if(!editing_&&drag_==Qt::LeftButton&&(start_-e->pos()).manhattanLength()<4&&mouseRay(e->pos(),o,d))emit groundClick(o,d);
        cancelDrag();break;
    }
    case QEvent::MouseMove:{
        if(!drag_)return false;
        auto* e=static_cast<QMouseEvent*>(event);if(editing_){editTerrain(e->pos(),false);break;}
        auto step=e->pos()-lastPoint_;lastPoint_=e->pos();
        auto right=glm::normalize(glm::cross(-delta,p.up));
        if(drag_==Qt::MiddleButton||e->modifiers().testFlag(Qt::ShiftModifier)){
            focusViewOn(p.center+(-right*double(step.x())+glm::normalize(glm::cross(delta,right))*double(step.y()))*
                (glm::length(delta)*1.1547/std::max(1,height())));
        }else if(drag_==Qt::RightButton)zoom(std::exp(step.y()*.008));
        else{
            auto up=glm::normalize(glm::dvec3(ctx_.contentModel()[1]));
            auto rotate=[&](glm::dvec3 v){return glm::dmat3(glm::rotate(glm::rotate(glm::dmat4(1.),-step.x()*.005,up),-step.y()*.005,right))*v;};
            p.eye=p.center+rotate(delta);p.up=rotate(p.up);
        }
        break;
    }
    case QEvent::KeyPress:{
        auto key=static_cast<QKeyEvent*>(event)->key();
        if(shortcut_&&shortcut_(key))break;
        if(key==Qt::Key_Home)resetCamera();else if(key==Qt::Key_Plus)zoom(.8);else if(key==Qt::Key_Minus)zoom(1.25);else return false;
        break;
    }
    default:return false;
    }
    markActivity();return true;
}
void Viewport3DView::dragEnterEvent(QDragEnterEvent* event)
{
    if (event->mimeData() &&
        event->mimeData()->hasFormat("application/x-vsgray-model")) {
        setAcceptDrops(true);
        event->acceptProposedAction();
    } else {
        QWidget::dragEnterEvent(event);
    }
}

void Viewport3DView::dropEvent(QDropEvent* event)
{
    if (event->mimeData() &&
        event->mimeData()->hasFormat("application/x-vsgray-model")) {
        const QString path = QString::fromUtf8(
            event->mimeData()->data("application/x-vsgray-model"));
        if (!path.isEmpty())
            emit modelDrop(path, event->position().toPoint());
        event->acceptProposedAction();
    } else {
        QWidget::dropEvent(event);
    }
}

QRectF Viewport3DView::overlay(){
    for(const auto& draw:overlayCallbacks)draw();
    auto* toolbar=feature("imgui_toolbar");
    if(!toolbar||!toolbar->enabled())return {};
    const auto toggles=toolbar->settings.value("toggles",Json::array());
    ImGui::SetNextWindowPos(ImVec2(14,54),ImGuiCond_Once);
    ImGui::SetNextWindowBgAlpha(.90f);
    ImGui::Begin("##tools",nullptr,ImGuiWindowFlags_NoTitleBar|ImGuiWindowFlags_AlwaysAutoResize|ImGuiWindowFlags_NoSavedSettings);
    ImGui::TextUnformatted("三维图层");
    ImGui::Separator();
    for(const auto& toggle:toggles){
        const auto id=toggle.value("id",std::string{});
        auto* f=feature(id);
        if(!f)continue;
        auto label=toggle.value("label",id);
        bool on=f->enabled();
        if(ImGui::Checkbox(label.c_str(),&on)){
            f->setEnabled(on);
            ++scene.revision;
            QTimer::singleShot(0,this,[this,id,on]{setFeatureEnabled(id,on);});
        }
        if(id=="reference_grid"){
            auto a=ImGui::GetItemRectMin(),b=ImGui::GetItemRectMax();
            setProperty("nativeGridControl",QRectF(a.x,a.y,b.x-a.x,b.y-a.y));
        }
    }
    auto pos=ImGui::GetWindowPos(),size=ImGui::GetWindowSize();
    ImGui::End();return {pos.x,pos.y,size.x,size.y};
}
void installNativeVoxelOutput(Viewport3DView& view,bool globeOnly){
    if(qEnvironmentVariableIsSet("VSGRAYSIM_NO_VIEWPORT")||QGuiApplication::platformName()=="offscreen")return;
    view.setOutput(makeNativeViewportOutput({
        view,
        [&]{view.markActivity();},
        [&](int k){return view.shortcut_&&view.shortcut_(k);},
        [&](QEvent& e,QWindow&){return QCoreApplication::sendEvent(view.widget(),&e);},
        [&](bool reset){view.cancelDrag();if(reset)view.widget()->setInteractionExtent();},
        [&](QSize s){view.widget()->setInteractionExtent(s);},
        [&](QWidget* w){view.showOutputWidget(w);},
        [&](const QString& b,const QString& d){view.publishOutputStatus(b,d);},
        [&]{return view.isReady();},
        [&]{return view.isVisible();},
        [&]{return view.inputs();},
        [&](earth::NativeEarthCamera& c){return view.readPresentationCamera(c);},
        [&]{return view.widget()->overlay&&(view.feature("imgui_toolbar")||!view.overlayCallbacks.empty());},
        [&]{return view.overlay();},
        []{
            for(const auto& root:{QDir::currentPath(),QCoreApplication::applicationDirPath(),QCoreApplication::applicationDirPath()+"/.."}){
                QFileInfo font(root+"/fonts/NotoSansCJKSC.ttf");
                if(font.isFile())return font.absoluteFilePath().toStdString();
            }
            return std::string{};
        }(),
        [&](const Json& data){if(auto* f=view.featureAs<VoxelSceneFeature>("voxel_scene"))f->radio=data;}
    },globeOnly));
}
}
