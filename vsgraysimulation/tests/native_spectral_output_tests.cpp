#include "viewport3d/NativeSpectralOutput.h"
#include "viewport3d/NativeViewportOutput.h"
#include <QElapsedTimer>
#include <QThread>
#include "viewport3d/ViewportConfig.h"
#include <vsgraysim/broker/VoxelEquipmentSource.h>
#include <QApplication>
#include <QWidget>
#include <QVariant>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <set>

int main(int argc,char** argv) try {
    using namespace vsgraysim;
    using namespace viewport3d;
    namespace fs=std::filesystem;
    QApplication app(argc,argv);
    const bool viewportOnly=argc==4&&std::string_view(argv[3])=="--viewport";
    if(argc!=3&&!viewportOnly)throw std::runtime_error("expected Earth topic, output directory and optional --viewport");
    const auto topic=fs::absolute(argv[1]).string();
    const auto project=VoxelSceneProject::open(topic);
    const auto world=project.createScene();
    const auto snapshot=world->snapshot();
    const auto& anchor=snapshot->anchor;
    const auto chart=render::nativeEarthChart({anchor.lat_deg,anchor.lon_deg,anchor.alt_m,anchor.heading_deg});
    const auto& pose=project.document.at("camera");
    earth::NativeEarthCamera camera;
    camera.eye=chart.toEcef(pose.at("eye_m"));
    camera.target=chart.toEcef(pose.at("target_m"));
    camera.up=chart.up;
    camera.width=640;camera.height=400;
    const auto config=ViewportConfig::fromTopicFile(topic,"earth_display");
    fs::create_directories(argv[2]);
    QWidget owner;
    owner.setProperty("spectralCaptureProducts",true);
    QString status,detail;
    SpectralViewportHost host{owner,[](QEvent*){},[]{},[](QWidget*){},[&]{return snapshot;},
        [&](auto& out){out=camera;return true;},
        [&](const QString& backend,const QString& message){status=backend;detail=message;}};
    if(viewportOnly) {
        owner.resize(int(camera.width),int(camera.height));
        owner.show();
        bool grid=false;
        auto output=makeNativeViewportOutput({
            owner,[]{},[](int){return false;},[](QEvent&,QWindow&){return false;},[](bool){},[](QSize){},
            [&](QWidget* widget){if(widget){widget->setGeometry(owner.rect());widget->show();}},
            host.status,[]{return true;},[]{return true;},
            [&]{
                NativeViewportInputs inputs;
                inputs.snapshot=snapshot;
                inputs.anchor=anchor;
                inputs.overlays.referenceGrid=grid;
                return inputs;
            },
            host.camera,[]{return false;},[]{return QRectF{};},{}
        },false);
        output->configure(config);
        owner.setProperty("nativeMeasurePresent",true);
        QElapsedTimer timer;
        timer.start();
        for(int index=0;index<3;++index) {
            grid=index==1;
            const auto previous=owner.property("nativeMeasureSerial").toULongLong();
            for(;;) {
                app.processEvents();
                const auto frame=output->render(false);
                if(!frame.ownsPresentation||timer.elapsed()>90000)
                    throw std::runtime_error("native presentation failed: "+detail.toStdString());
                if(frame.presented&&!owner.property("nativeTerrainPending").toBool()&&
                   previous!=owner.property("nativeMeasureSerial").toULongLong())break;
                QThread::msleep(5);
            }
            const auto frame=output->render(true);
            if(status!="native_vulkan"||frame.capture.isNull()||
               owner.property("nativePresentedTick").toULongLong()!=snapshot->tick||
               owner.property("nativePresentedContentRevision").toULongLong()!=snapshot->contentRevision||
               owner.property("nativePresentedSolidFallbackCount").toUInt()!=0)
                throw std::runtime_error("native viewport readback or revision mismatch");
            if(index==2&&!frame.capture.save(QString::fromStdString((fs::path(argv[2])/"viewport.png").string())))
                throw std::runtime_error("native viewport capture save failed");
            std::cout<<"native view tick="<<snapshot->tick<<" grid="<<grid
                     <<" serial="<<owner.property("nativeMeasureSerial").toULongLong()<<std::endl;
        }
        return 0;
    }
    std::set<QByteArray> radiance;
    std::unique_ptr<Viewport3DOutput> previous;
    for(const std::string band:{"TV","SWIR","MWIR","LWIR"}) {
        auto output=makeNativeSpectralOutput(host,band);
        if(previous)output->adoptResources(*previous);
        previous.reset();
        output->configure(config);
        QByteArray first;
        for(int frame=0;frame<3;++frame) {
            const auto result=output->render(true);
            if(!result.presented||result.capture.isNull()||status!="spectral_vulkan")
                throw std::runtime_error("native "+band+" failure "+detail.toStdString());
            const auto bytes=result.capture.width()*result.capture.height()*16;
            const auto p0=owner.property("spectralP0").toByteArray();
            const auto raw=owner.property("spectralRaw").toByteArray();
            if(p0.size()!=bytes||raw.size()!=bytes||owner.property("spectralSceneTick").toULongLong()!=snapshot->tick||
               (frame&&first!=p0))throw std::runtime_error("invalid or unstable paused acquisition");
            if(!frame&&owner.property("spectralReusedGeometry").toBool()!=(band!="TV"))
                throw std::runtime_error("unexpected spectral geometry allocation");
            if(!frame)first=p0;
            if(frame==2) {
                radiance.insert(p0);
                if(!result.capture.save(QString::fromStdString((fs::path(argv[2])/(band+".png")).string())))
                    throw std::runtime_error("spectral capture save failed");
                std::cout<<band<<" tick="<<snapshot->tick<<" stages_ms="<<owner.property("spectralGpuStagesMs").toString().toStdString()
                         <<" submit_readback_convert_ms="<<owner.property("spectralHostStagesMs").toString().toStdString()<<std::endl;
            }
        }
        previous=std::move(output);
    }
    if(radiance.size()!=4)throw std::runtime_error("duplicate band products");
    return 0;
} catch(const std::exception& e) {
    std::cerr<<e.what()<<std::endl;
    return 1;
}
