#include <simcore/NativeSensorCamera.h>
#include "QtEarthFrameExecutor.h"
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QThread>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <stdexcept>

namespace {
using namespace vsgraysim;
using viewport3d::QtEarthFrameExecutor;
using Json=nlohmann::json;

void require(bool condition,const char* message) {
    if(!condition)throw std::runtime_error(message);
}

earth::NativeEarthViewRequest requestFor(earth::VoxelSceneSnapshotPtr snapshot,
                                        render::NativeEarthVector eye,render::NativeEarthVector target) {
    earth::NativeEarthViewRequest request;
    request.snapshot=std::move(snapshot);
    request.includeGlobalContext=false;
    const auto& anchor=request.snapshot->anchor;
    const auto chart=render::nativeEarthChart({anchor.lat_deg,anchor.lon_deg,anchor.alt_m,anchor.heading_deg});
    request.camera.eye=chart.toEcef(eye);
    request.camera.target=chart.toEcef(target);
    request.camera.up=chart.up;
    request.camera.width=640;
    request.camera.height=360;
    return request;
}

void environment() {
    const auto sensor=simcore::sensorCamera({3,2,1},{0,0,-1},{0,1,0},std::numbers::pi/2,2,.1,100.);
    const auto clip=[&](glm::dvec4 p) {
        const auto projected=sensor.projection*sensor.view*p;
        return glm::dvec3(projected)/projected.w;
    };
    require(std::abs(clip({3,2,.9,1}).z-1.)<1.e-10&&std::abs(clip({3,2,-99,1}).z)<1.e-10,
            "sensor near/far depth convention");
    require(std::abs(clip({5,3,0,1}).y+1.)<1.e-10&&std::abs(clip({5,3,0,1}).x-1.)<1.e-10,
            "sensor viewport aspect or vertical axis");
    QtEarthFrameExecutor executor;
    auto snapshot=std::make_shared<earth::VoxelSceneSnapshot>();
    snapshot->utcOrigin={{"year",2026},{"month",12},{"day",31},{"hours_utc",23.5}};
    snapshot->tick=180000;
    snapshot->scenePresentation["radio_validation"]={
        {"version",1},{"tick",std::to_string(snapshot->tick)},{"state_revision",std::to_string(snapshot->revision)},
        {"content_revision",std::to_string(snapshot->contentRevision)},{"beam_hpbw_deg",5.},
        {"from_m",{0,20,0}},{"to_m",{0,20,-100}},
        {"overlay",nlohmann::json::array({{{"kind","reference"},{"from",{0,20,0}},{"to",{0,20,-100}}}})}};

    auto request=requestFor(snapshot,{0,40,30},{0,0,0});
    request.simulationSeconds=99.;
    executor.session.configure({},{{"overcast",true},{"visibility",1530}},
        {{"cloud_cover",.8},{"wind_speed",15},{"rain",.5},{"cloud_base_m",480},{"enabled",false}});
    const auto preview=executor.session.prepare(request);
    const auto& weather=preview.scene.weather;
    require(preview.drawable&&preview.view.skyParametersValid&&!preview.view.clouds,"preview sky/cloud state");
    require(weather.rainMmHour==20&&weather.cloudCover==.8f&&weather.cloudBaseM==480&&weather.visibilityM==1530&&
            weather.windSpeedMps==15&&weather.overcast==1,"inconsistent preview weather");
    require(weather.utcDate==std::array{2027,1,1}&&weather.utcHours==.5,"UTC rollover");
    const auto paused=executor.session.prepare(request);
    require(paused.view.sunDirection==preview.view.sunDirection&&paused.scene.timeSeconds==3600.,"paused frame drift");
    require(paused.radioValidation.at("tick")=="180000"&&!paused.radioValidation.contains("overlay")&&
            paused.view.overlayLines.size()>28&&paused.view.overlayLines.size()==preview.view.overlayLines.size(),
            "radio envelope and metadata must survive paused redraw");
    auto next=std::make_shared<earth::VoxelSceneSnapshot>(*snapshot);
    next->weather.enabled=true;
    next->weather.initial.rain=2.;
    next->weather.initial.visibility=5300.;
    ++next->revision;
    request.snapshot=next;
    const auto authored=executor.session.prepare(request);
    require(authored.radioValidation.is_null()&&authored.view.overlayLines.size()<paused.view.overlayLines.size(),
            "radio overlay from a different revision leaked into the frame");
    require(authored.scene.weather.rainMmHour==2&&authored.scene.weather.visibilityM==5300,
            "preview overrides simulation weather");
    // No catalog is needed to check the inertial camera's UTC.
    request.globeOnly=true;
    request.snapshot.reset();
    request.camera.frame=earth::NativeEarthCameraFrame::MeanEquatorialOfDate;
    request.simulationSeconds=1800.;
    executor.session.configure({},{{"year",2024},{"month",2},{"day",28},{"hours_utc",23.5},{"time_scale",2.}});
    const auto orbital=executor.session.prepare(request);
    require(orbital.scene.weather.utcDate==std::array{2024,2,29}&&orbital.scene.weather.utcHours==.5,
            "preview clock ignored elapsed time");
}

void windowTest(const std::filesystem::path& scenePath,const QString& output,const QString& coastOutput) {
    auto world=earth::VoxelScene::load(Json::parse(std::ifstream(scenePath)),scenePath.string());
    const auto roam=Json::parse(std::ifstream(scenePath.parent_path()/"roam.json"));
    const auto& camera=roam.at("viewpoints").at(0);
    auto request=requestFor(world->snapshot(),camera.at("eye_m"),camera.at("target_m"));
    request.camera.verticalFovRadians=camera.at("fov_y").get<float>()*std::numbers::pi_v<float>/180.f;
    if(qEnvironmentVariableIsSet("KAIKOURA_DYNAMIC_CHECK")){
        request.camera.width=1440;
        request.camera.height=900;
    }
    QtEarthFrameExecutor executor;
    viewport3d::QtVoxelSurface window;
    const VkExtent2D extent{request.camera.width,request.camera.height};
    window.resize(int(extent.width),int(extent.height));
    window.show();
    QElapsedTimer timer;
    timer.start();
    while(!window.isExposed()&&timer.elapsed()<5000) {
        QGuiApplication::processEvents();
        QThread::msleep(5);
    }
    require(window.isExposed(),"Qt surface not exposed");
    const Json sky={{"exposure",roam.value("exposure",1.f)}};
    executor.session.configure({},sky,{},{{"enabled",false}});
    auto hidden=executor.session.prepare(request);
    require(request.snapshot->ocean&&!hidden.scene.ocean,"local sea switch modified physical ocean");
    executor.session.configure({},sky,{},{{"enabled",true}});
    auto frame=executor.session.prepare(request);
    require(frame.drawable&&frame.scene.ocean&&frame.groundRevision,"missing terrain or water");
    unsigned presented=0;
    for(int attempt=0;attempt<60&&presented<6;++attempt) {
        QGuiApplication::processEvents();
        const auto delivery=executor.execute(window,frame,extent,false,true);
        if(!delivery.presented) {
            require(delivery.pending,"native presentation did not request retry");
            continue;
        }
        const auto& result=delivery.presentation;
        ++presented;
        std::cout<<"serial="<<result.submissionSerial<<" previous_gpu_ms="<<result.previousGpuMs.value_or(-1.)
                 <<" ground_revision="<<frame.groundRevision<<std::endl;
    }
    require(presented==6,"native presentation stalled");
    if(qEnvironmentVariableIsSet("KAIKOURA_DYNAMIC_CHECK")){
        // Run the very same trajectory with VSGRAYSIM_NATIVE_FIXED_RESOLUTION
        // for a full-resolution timing control. Match the final camera exactly.
        const auto original=request.camera;
        request.navigating=true;
        for(unsigned i=0;i<26;++i){
            request.camera=original;
            request.camera.eye[1]+=i<=13?i*.35:(26-i)*.35;
            timer.restart();
            auto moving=executor.session.prepare(request);
            const auto prepareMs=timer.restart();
            unsigned retries=0;
            qint64 executeMs=0;
            QElapsedTimer submit;
            submit.start();
            while(true){
                QGuiApplication::processEvents();
                submit.restart();
                const auto delivery=executor.execute(window,moving,extent,false,true);
                executeMs+=submit.elapsed();
                if(delivery.presented){
                    if(i>1)std::cout<<"motion_gpu_ms="<<delivery.presentation.previousGpuMs.value_or(-1.)
                        <<" prepare_ms="<<prepareMs<<" submit_ms="<<executeMs<<" wall_ms="<<timer.elapsed()
                        <<" retries="<<retries<<" serial="<<delivery.presentation.submissionSerial<<std::endl;
                    break;
                }
                ++retries;
                require(delivery.pending&&timer.elapsed()<5000,"moving Qt viewport stalled");
                QThread::msleep(1);
            }
        }
        request.camera=original;
        request.navigating=false;
        frame=executor.session.prepare(request);
    }
    const auto capture=executor.execute(window,frame,extent,true).capture;
    require(capture.size()==window.size()&&capture.save(output),"capture failed");
    if(!coastOutput.isEmpty()) {
        const auto& shore=roam.at("viewpoints").at(1);
        request=requestFor(world->snapshot(),shore.at("eye_m"),shore.at("target_m"));
        request.camera.verticalFovRadians=shore.at("fov_y").get<float>()*std::numbers::pi_v<float>/180.f;
        window.resetHistory();
        auto coast=executor.session.prepare(request);
        const auto clear=executor.execute(window,coast,extent,true).capture;
        require(!clear.isNull()&&clear.save(coastOutput),"coast capture failed");
        executor.session.configure({},sky,{{"enabled",true},{"cover",.98},{"overcast",true},
            {"rain_mm_h",24.},{"visibility_m",2000.}},{{"enabled",true}});
        window.resetHistory();
        auto rain=executor.session.prepare(request);
        require(rain.scene.tick==coast.scene.tick&&rain.scene.weather.rainMmHour==24&&
                rain.groundRevision==coast.groundRevision&&rain.scene.ocean,"preview changed simulation state");
        const auto wet=executor.execute(window,rain,extent,true).capture;
        require(!wet.isNull()&&wet!=clear&&wet.save(coastOutput+".rain.png"),"weather edit not visible");
    }
    window.releaseDevice();
    require(!window.hasDevice(),"surface did not release device");
}
}

int main(int argc,char** argv) {
    try {
        environment();
        if(argc==3||argc==4) {
            QGuiApplication application(argc,argv);
            windowTest(std::filesystem::absolute(argv[1]),QString::fromLocal8Bit(argv[2]),
                       argc==4?QString::fromLocal8Bit(argv[3]):QString{});
        }
        return 0;
    } catch(const std::exception& error) {
        std::cerr<<error.what()<<'\n';
        return 1;
    }
}
