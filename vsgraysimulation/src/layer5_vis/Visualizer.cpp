#include <vsgraysim/layer5_vis/Visualizer.h>
#include <vsgraysim/layer1_scene/SceneBuilder.h>
#include "native_earth/ProductViewport.h"
#include <QApplication>
#include <QLabel>
#include <QShortcut>
#include <QThread>
#include <glm/gtc/matrix_transform.hpp>

namespace vsgraysim {
namespace vp=viewport3d;
struct Visualizer::Impl {
    int argc=1;
    char name[20]="voxel-preview";
    char* argv[2]={name,nullptr};
    std::unique_ptr<QApplication> application;
    std::unique_ptr<vp::Viewport3DView> view;
    std::vector<SceneBuilder::Asset> assets;
    std::map<uint32_t,QLabel*> panels;
    std::optional<std::pair<double,double>> atmosphere;
};
Visualizer::Visualizer():impl_(std::make_unique<Impl>()){}
Visualizer::~Visualizer()=default;

bool Visualizer::init(int width,int height){
    if(width<=0||height<=0||!QThread::isMainThread())return false;
    if(!QCoreApplication::instance())
        impl_->application=std::make_unique<QApplication>(impl_->argc,impl_->argv);
    if(!qobject_cast<QApplication*>(QCoreApplication::instance()))return false;
    close();
    auto view=std::make_unique<vp::Viewport3DView>();
    view->setWindowTitle("Voxel");
    view->resize(width,height);
    vp::ViewportConfig config;
    config.add("terrain_layer");
    config.add("relationship_visual");
    config.add("rocky_sky");
    config.add("imgui_toolbar");
    config.setEnabled("imgui_toolbar",false);
    view->applyConfig(config);
    vp::installNativeVoxelOutput(*view);
    if(!view->hasOutput())return false;
    new QShortcut(QKeySequence(Qt::Key_Escape),view.get(),[window=view.get()]{window->close();});
    view->show();
    impl_->view=std::move(view);
    return true;
}
void Visualizer::bindScene(SceneBuilder& scene){
    scene.build();
    auto& view=*impl_->view;
    vp::SceneDesignFacade editor(&view);
    editor.clearEntities();
    impl_->assets.clear();
    for(const auto& asset:scene.assets()){
        const auto id=QString::fromStdString(asset.object);
        const double origin[3]{};
        if(!editor.addEntity(id,QString::fromStdString(asset.path),origin,0.,asset.scale))continue;
        view.scene.entities.at(id).basePose=glm::scale(*asset.pose,glm::dvec3(asset.scale));
        if(asset.followsBody)impl_->assets.push_back(asset);
    }
}
void Visualizer::setCrossInductionPaths(const std::vector<CrossInductionPath>& paths){
    if(!impl_->view)return;
    using Relations=vp::RelationshipVisualFeature;
    std::vector<Relations::Link> links;
    for(const auto& p:paths)links.push_back({"interference",glm::vec3(p.tx_pos),glm::vec3(p.rx_pos)});
    impl_->view->featureAs<Relations>(Relations::kId)->setLinks(std::move(links));
}
void Visualizer::updateAtmosphereOverlay(const AtmosphereModel& atmosphere){
    if(!impl_->view||!atmosphere.layerCount())return;
    const auto air=atmosphere.sampleAtAltitude(0.f);
    // Visual range at two percent contrast using the visible extinction coefficient.
    const double visibility=std::clamp(-std::log(.02)/std::max(1.e-8,double(air.ext_coeff[0])),50.,200000.);
    const double humidity=std::clamp(double(air.humidity),0.,1.);
    if(!std::isfinite(humidity)||impl_->atmosphere==std::pair{visibility,humidity})return;
    impl_->atmosphere={{visibility,humidity}};
    impl_->view->updateEnvironment({{"visibility_m",visibility},{"relative_humidity",humidity}},vp::Json::object());
}
void Visualizer::updateSensorImage(uint32_t channel,uint32_t w,uint32_t h,const std::vector<float>& rgba){
    if(!impl_->view||!w||!h||w>16384||h>16384||rgba.size()!=size_t(w)*h*4)return;
    auto& label=impl_->panels[channel];
    if(!label){
        label=new QLabel(impl_->view.get(),Qt::Tool);
        label->setWindowTitle(QStringLiteral("Sensor %1").arg(channel));
        label->resize(std::min(w,640u),std::min(h,480u));
        label->show();
    }
    const QImage image(reinterpret_cast<const uchar*>(rgba.data()),int(w),int(h),QImage::Format_RGBA32FPx4);
    label->setPixmap(QPixmap::fromImage(image.scaled(label->size(),Qt::KeepAspectRatio)));
}
bool Visualizer::frame(){
    if(!impl_->view)return false;
    QApplication::processEvents();
    if(!impl_->view||!impl_->view->isVisible())return false;
    auto& scene=impl_->view->scene;
    for(const auto& asset:impl_->assets){
        auto& body=scene.entities.at(QString::fromStdString(asset.object));
        const auto pose=glm::scale(*asset.pose,glm::dvec3(asset.scale));
        if(body.basePose!=pose){body.basePose=pose;++scene.revision;}
    }
    impl_->view->renderFrame();
    return impl_->view->property("nativeRenderError").toString().isEmpty();
}
void Visualizer::close(){
    impl_->panels.clear();impl_->assets.clear();impl_->atmosphere.reset();
    impl_->view.reset();
}
bool Visualizer::addImGui(std::function<void()> draw){
    if(!draw||!imguiAvailable())return false;
    impl_->view->overlayCallbacks.push_back(std::move(draw));
    return true;
}
bool Visualizer::imguiAvailable()const{return impl_->view&&impl_->view->hasOutput();}
rockyenv::sensor::SensorDevicePtr Visualizer::sensorDevice()const{
    return impl_->view?impl_->view->context().sensorDevice():nullptr;
}
}
