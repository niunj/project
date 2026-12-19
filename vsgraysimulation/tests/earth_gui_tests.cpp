#include <vsgraysim/scene_adapter/GeoFrame.h>
#include "viewport3d/SceneSpectralOutput.h"
#include "../src/earth/VoxelTerrain.h"
#include "display/VoxelEquipmentWorkbench.h"
#include "display/EarthPanel.h"
#include "display/AircraftCockpitPanel.h"
#include "display/CockpitProfile.h"
#include "display/FlightPanel.h"
#include "PlatformManager.h"
#include "SceneDesignerWindow.h"
#include <set>
#include "terrain_stream_benchmark.h"
#include "earth_unified_capture.h"
#include "earth_detail_capture.h"
#include "earth_ocean_capture.h"
#include "earth_aviation_capture.h"
#include <vsgraysim/earth/VoxelOcean.h>
#include "../tools/native_voxel_view.h"
#include "earth_archive_roam.h"
#include "viewport3d/GeoTerrainExporter.h"
#include <vsg/app/Viewer.h>
#include <vsg/app/View.h>
#include <vsg/state/GraphicsPipeline.h>
#include <vsg/state/ViewDependentState.h>
#include <vsg/app/Window.h>
#include <vsg/lighting/DirectionalLight.h>
#include "viewport3d/RockyMapFeature.h"
#include "viewport3d/EnvFeatures.h"
#include "viewport3d/Viewport3DView.h"
#include "viewport3d/QtNativeVoxelOutput.h"
#include <vsgraysim/render/PublishedCloudVolume.h>
#include <vsgraysim/broker/VoxelEquipmentSource.h>
#include "viewport3d/VsgQtWidget.h"
#include "viewport3d/VoxelSceneFeature.h"
#include "viewport3d/AircraftCockpitFeature.h"
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QLabel>
#include <QWindow>
#include <vsgraysim/scene_adapter/GeoNavigation.h>
#include <vsgraysim/scene_adapter/Orientation.h>
#include <vsg/maths/transform.h>
#include <vsgraysim/earth/EarthDataService.h>
#include <vsgraysim/earth/NativeEarthViewSession.h>
#include <vsgraysim/earth/TerrainDisplay.h>
#include <vsgraysim/broker/BrokerNet.h>
#include <vsgraysim/layer0_phys/PhysicsEngine.h>
#include <vsgraysim/render/VulkanSceneRenderer.h>
#include <vsg/utils/LineSegmentIntersector.h>
#include <vsgraysim/layer1_scene/TerrainSystem.h>
#include <vsgraysim/terrain/TerrainSubsystem.h>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QPainter>
#include <QPushButton>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QWindow>
#include <gdal.h>
#include <algorithm>
#include <cmath>
#include <tuple>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <vector>
using vsgraysim::earth::operator*;
namespace {
void require(bool value,const char* text){if(!value)throw std::runtime_error(text);}
void pump(int milliseconds) {
    QElapsedTimer elapsed;elapsed.start();
    do{QApplication::processEvents(QEventLoop::AllEvents,10);QThread::msleep(2);}while(elapsed.elapsed()<milliseconds);
}

void captureSpectralProject(const QString& topic,const QString& directory,bool recordMotion=false,bool recordSequence=false) {
    using namespace vsgraysim::viewport3d;
    using Json=nlohmann::json;
    Json document;
    std::ifstream(topic.toStdString())>>document;
    auto config=ViewportConfig::fromTopicFile(topic.toStdString());
    const auto entries=config.entries();
    for(const auto& entry:entries)if(entry.id==VoxelSceneFeature::kId) {
        auto params=entry.params;
        params["paused"]=true;
        config.add(entry.id,params);
    }
    for(const auto* layer:{"reference_grid","trajectory","trail","sensor_fov","engagement_visual"})
        config.setEnabled(layer,false);
    const auto camera=document.at("camera");
    const auto local=[&](const char* key) {
        const auto point=camera.at(key).get<std::array<double,3>>();
        return vsg::dvec3(point[0],point[1],point[2]);
    };

    Viewport3DView view;
    view.resize(1440,900);
    installNativeVoxelOutput(view);
    view.applyConfig(config);
    QElapsedTimer elapsed;
    elapsed.start();
    std::optional<simcore::geo::CameraPose> matchedPose;
    vsg::dvec3 motionEye{},motionTarget{},followOrigin{};
    std::string followObject;
    bool motionCamera=false;
    QObject::connect(&view,&Viewport3DView::beforeFrameTick,&view,[&] {
        const auto* feature=view.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
        const auto scene=feature?feature->snapshot():nullptr;
        if(!scene||!view.camera())return;
        auto target=motionCamera?motionTarget:local("target_m");
        auto eye=motionCamera?motionEye:local("eye_m");
        if(!followObject.empty()) {
            const auto delta=simcore::toScene(scene->objects.at(followObject).pose(scene->tick,scene->fixedStep)*glm::dvec3{})-followOrigin;
            target+=delta;eye+=delta;
        }
        matchedPose=simcore::geo::workspaceEarthCamera(scene->anchor,false,{},target,eye-target);
        if(auto look=view.camera()->viewMatrix.cast<vsg::LookAt>()) {
            look->eye=matchedPose->eye;
            look->center=matchedPose->center;
            look->up=matchedPose->up;
        }
        if(auto projection=view.camera()->projectionMatrix.cast<vsg::Perspective>()) {
            const auto clip=simcore::geo::cameraClip(*matchedPose);
            projection->fieldOfViewY=60.;
            projection->nearDistance=clip.first;
            projection->farDistance=clip.second;
        }
    });
    view.show();
    view.setAutoFrame(true,30);
    while(elapsed.elapsed()<55000) {
        pump(20);
        const auto* feature=view.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
        if(feature&&!feature->lastError().empty())throw std::runtime_error(feature->lastError());
        if(matchedPose&&view.property("renderBackend").toString()==QStringLiteral("native_vulkan")&&
           view.property("nativePresentedRevision").toULongLong()>0) break;
    }
    require(matchedPose&&view.property("renderBackend").toString()==QStringLiteral("native_vulkan"),
        "Qt did not present the project through native Vulkan");
    const auto firstFrameMs=elapsed.elapsed();
    view.setAutoFrame(false);
    for(int i=0;i<12;++i) {view.renderFrame();pump(35);}
    QElapsedTimer terrainDeadline;
    terrainDeadline.start();
    while(view.property("nativeTerrainPending").toBool()&&terrainDeadline.elapsed()<20000) {
        view.renderFrame();
        pump(75);
    }
    const auto image=view.renderAndGrabFrame();
    require(!image.isNull()&&QDir().mkpath(directory)&&image.save(QDir(directory).filePath("qt-taipei.png")),
        "cannot save Qt project native Vulkan output");
    const auto* voxel=view.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
    require(voxel->snapshot()->tick==0,"Qt authoring scene advanced during the matched-camera capture");
    vsgraysim::earth::NativeEarthCamera rendered;
    require(view.readPresentationCamera(rendered),"cannot read back Qt presentation camera");
    const int benchmarkFrames=std::clamp(qEnvironmentVariableIntValue("VSGRAYSIM_SPECTRAL_BENCH_FRAMES"),12,120);
    Json report={{"backend","native_vulkan"},{"sensor_backend","spectral_vulkan"},{"utc_origin",voxel->snapshot()->utcOrigin},
        {"stable_samples_per_band",benchmarkFrames-2},{"first_frame_ms",firstFrameMs},{"tick",voxel->snapshot()->tick},
        {"eye",rendered.eye},{"target",rendered.target},{"up",rendered.up},{"fov_rad",rendered.verticalFovRadians},
        {"size",{image.width(),image.height()}},{"scene_revision",voxel->snapshot()->revision},
        {"ground_revision",view.property("nativeGroundRevision").toULongLong()},
        {"terrain_pending",view.property("nativeTerrainPending").toBool()},
        {"terrain_tiles",view.property("nativeTerrainTiles").toUInt()}};
    std::ofstream(QDir(directory).filePath("qt-taipei.json").toStdString())<<report.dump(2)<<'\n';
    std::cout<<"PASS: Qt project native Vulkan first frame in "<<firstFrameMs<<" ms\n";

    for(const auto* band:{"TV","SWIR","MWIR","LWIR"}) {
        installSceneSpectralOutput(view,band);
        std::vector<double> samples,totals,frames;
        std::vector<std::vector<double>> gpuStages,hostStages;
        double firstSensorMs=0,firstViewportMs=0;
        QImage spectral;
        for(int sample=0;sample<benchmarkFrames;++sample) {
            QElapsedTimer frameTimer;frameTimer.start();
            spectral=view.renderAndGrabFrame();
            const double viewportMs=frameTimer.nsecsElapsed()*1e-6;
            if(spectral.isNull()||view.property("renderBackend").toString()!="spectral_vulkan")
                throw std::runtime_error("scene spectral capture failed: "+view.property("nativeRenderError").toString().toStdString());
            vsgraysim::earth::NativeEarthCamera sensorCamera;
            require(view.readPresentationCamera(sensorCamera)&&sensorCamera.eye==rendered.eye&&
                sensorCamera.target==rendered.target&&sensorCamera.up==rendered.up&&
                sensorCamera.verticalFovRadians==rendered.verticalFovRadians&&
                view.property("spectralSceneTick").toULongLong()==0,"spectral camera or scene time drifted");
            if(sample==0){firstSensorMs=view.property("spectralTotalMs").toDouble();firstViewportMs=viewportMs;}
            if(sample>=2) {samples.push_back(view.property("spectralFrameMs").toDouble());totals.push_back(view.property("spectralTotalMs").toDouble());frames.push_back(viewportMs);
                const auto gpu=view.property("spectralGpuStagesMs").toString();
                if(!gpu.isEmpty())gpuStages.push_back(Json::parse(gpu.toStdString()).get<std::vector<double>>());
                const auto host=view.property("spectralHostStagesMs").toString();
                if(!host.isEmpty())hostStages.push_back(Json::parse(host.toStdString()).get<std::vector<double>>());
            }
        }
        view.setProperty("spectralCaptureProducts",true);
        spectral=view.renderAndGrabFrame();
        view.setProperty("spectralCaptureProducts",false);
        for(const auto& [key,suffix]:{std::pair{"spectralP0","-p0-rgba32f.bin"},std::pair{"spectralRaw","-raw-rgba32f.bin"}}) {
            const auto values=view.property(key).toByteArray();
            require(values.size()==spectral.width()*spectral.height()*16,"invalid spectral product size");
            std::ofstream file(QDir(directory).filePath(QString::fromLatin1(band)+suffix).toStdString(),std::ios::binary);
            file.write(values.data(),values.size());require(bool(file),"cannot save spectral diagnostic product");
        }
        const auto longRaw=view.property("spectralLongRaw").toByteArray();
        if(!longRaw.isEmpty()) {
            require(longRaw.size()==spectral.width()*spectral.height()*16,"long RAW size");
            std::ofstream file(QDir(directory).filePath(QString::fromLatin1(band)+"-long-raw-rgba32f.bin").toStdString(),std::ios::binary);
            file.write(longRaw.data(),longRaw.size());require(bool(file),"long RAW save");
        }
        require(spectral.save(QDir(directory).filePath(QString::fromLatin1(band)+".png")),"spectral PNG failed");
        std::sort(samples.begin(),samples.end());
        std::sort(totals.begin(),totals.end());
        std::sort(frames.begin(),frames.end());
        Json stageMetrics=Json::array();
        if(!gpuStages.empty())for(size_t stage=0;stage<gpuStages.front().size();++stage) {
            std::vector<double> values;for(const auto& sample:gpuStages)values.push_back(sample.at(stage));
            std::sort(values.begin(),values.end());stageMetrics.push_back({{"median_ms",values[values.size()/2]},
                {"p95_ms",values[size_t(std::ceil(values.size()*.95))-1]}});
        }
        Json hostMetrics=Json::array();
        if(!hostStages.empty())for(size_t stage=0;stage<hostStages.front().size();++stage) {
            std::vector<double> values;for(const auto& sample:hostStages)values.push_back(sample.at(stage));
            std::sort(values.begin(),values.end());hostMetrics.push_back({{"median_ms",values[values.size()/2]},
                {"p95_ms",values[size_t(std::ceil(values.size()*.95))-1]}});
        }
        report["bands"][band]={{"host_stages_submit_readback_convert",hostMetrics},{"gpu_stages_trace_shade_lens_detector_isp",stageMetrics},{"environment",Json::parse(view.property("spectralEnvironmentParameters").toString().toStdString())},{"sensor",Json::parse(view.property("spectralSensorParameters").toString().toStdString())},
            {"tick",view.property("spectralSceneTick").toULongLong()},
            {"first_sensor_frame_ms",firstSensorMs},{"first_viewport_frame_ms",firstViewportMs},
            {"viewport_frame_median_ms",frames[frames.size()/2]},{"viewport_frame_p95_ms",frames[size_t(std::ceil(frames.size()*.95))-1]},{"total_preview_median_ms",totals[totals.size()/2]},{"total_preview_p95_ms",totals[size_t(std::ceil(totals.size()*.95))-1]},
            {"render_readback_median_ms",samples[samples.size()/2]},
            {"render_readback_p95_ms",samples[size_t(std::ceil(samples.size()*.95))-1]},{"size",{spectral.width(),spectral.height()}}};
    }
    if(voxel->snapshot()->objects.contains("air-f16")&&voxel->snapshot()->objects.contains("ah64-body")) {
        const auto before=voxel->snapshot();auto* runtime=const_cast<VoxelSceneFeature*>(voxel)->runtime();
        runtime->setPaused(false);runtime->advanceTo(before->fixedStep,1);runtime->setPaused(true);
        const auto after=runtime->snapshot();require(after->tick==1,"airborne scene did not advance one authoritative tick");
        for(const auto* id:{"air-f16","ah64-body"}) {
            const auto& old=before->objects.at(id);const auto& moved=after->objects.at(id);
            const auto p=old.pose(0,before->fixedStep)*glm::dvec3();
            const auto q=moved.pose(1,after->fixedStep)*glm::dvec3();
            require(glm::length(q-p-old.velocity*before->fixedStep)<1e-8,"aircraft motion lost scene time or metre units");
        }
        for(const auto* id:{"ah64-main-rotor","ah64-tail-rotor"}) {
            const auto& part=after->objects.at(id);const auto& drive=*part.rotor;
            const auto pose=part.pose(after->tick,after->fixedStep);
            const auto expected=after->objects.at(drive.carrier).pose(after->tick,after->fixedStep)*vsgraysim::earth::spatial::translation(drive.pivot)*
                vsgraysim::earth::spatial::rotation(glm::radians(drive.phaseDeg)+after->timeSeconds()*drive.rpm*(glm::pi<double>()/30.),drive.axis);
            for(int c=0;c<4;++c)for(int r=0;r<4;++r)require(std::abs(pose[c][r]-expected[c][r])<1e-8,"rotor pose disagrees with scene clock");
            const auto& skin=part.surface();unsigned hits=0;
            for(size_t i=0;i+2<skin.indices().size()&&hits<3;i+=3*std::max(size_t(1),skin.indices().size()/120)) {
                const auto a=skin.vertices()[skin.indices()[i]],b=skin.vertices()[skin.indices()[i+1]],c=skin.vertices()[skin.indices()[i+2]];
                const auto point=(a+b+c)/3.;const auto cross=glm::cross(b-a,c-a);
                if(glm::length(cross)<1e-10||glm::length(point)<1.)continue;
                const auto n4=pose*glm::dvec4(glm::normalize(cross),0.);const glm::dvec3 normal(n4.x,n4.y,n4.z);
                const auto origin=pose*point+normal*.15;
                const auto occupied=runtime->raycast(origin,-normal,.3),collision=runtime->rigidRaycast(origin,-normal,.3);
                if(occupied&&collision&&occupied->object==id&&collision->object==id&&std::abs(occupied->distance-collision->distance)<.003)++hits;
            }
            require(hits==3,"rotating airframe optical surface and collision queries disagreed");
            report["motion_check"][id]={{"rpm",drive.rpm},{"matched_rays",hits}};
        }
        const auto moving=view.renderAndGrabFrame();
        require(!moving.isNull()&&view.property("spectralSceneTick").toULongLong()==1,"sensor did not consume advanced rotor snapshot");
        require(moving.save(QDir(directory).filePath("LWIR-motion.png")),"cannot save moving snapshot");
        report["motion_check"]["tick"]=1;
    }
    installNativeVoxelOutput(view);
    QElapsedTimer restoreTimer;restoreTimer.start();
    QImage restored;
    while(restoreTimer.elapsed()<30000) {
        view.renderFrame();pump(20);
        if(view.property("renderBackend").toString()=="native_vulkan") {
            restored=view.renderAndGrabFrame();
            if(!restored.isNull())break;
        }
    }
    if(restored.isNull()||view.property("renderBackend").toString()!="native_vulkan") {
        std::cerr<<"Restore state ready="<<view.isReady()<<" visible="<<view.isVisible()<<" backend="
            <<view.property("renderBackend").toString().toStdString()<<" detail="
            <<view.property("nativeRenderError").toString().toStdString()<<'\n';
        for(auto* window:QGuiApplication::allWindows())std::cerr<<"window "<<window->objectName().toStdString()
            <<" exposed="<<window->isExposed()<<" visible="<<window->isVisible()<<" width="<<window->width()<<'\n';
    }
    require(!restored.isNull()&&view.property("renderBackend").toString()=="native_vulkan",
        "failed to restore native scene after spectral preview");
    report["native_restore_verified"]=true;
    report["native_restore_ms"]=restoreTimer.elapsed();
    if(recordMotion) {
        Json motionCameras;
        std::ifstream(std::filesystem::path(topic.toStdString()).parent_path()/"capture-cameras.json")>>motionCameras;
        auto* runtime=const_cast<VoxelSceneFeature*>(voxel)->runtime();
        const auto origin=runtime->snapshot();
        require(origin->objects.contains("vessel")&&origin->ocean,"motion capture needs the shared sea and vessel");
        const auto frames=QDir(directory).filePath("frames");require(QDir().mkpath(frames),"motion directory failed");
        std::vector<double> simulationTimes,renderTimes,combinedTimes;
        const std::array<std::string,4> names{"overview","fighter","helicopter","ship"};
        for(int frame=0;frame<300;++frame) {
            const int segment=frame/75;
            const auto& name=names[segment];
            const auto& shot=motionCameras.at(name);
            const auto vector=[](const auto& p){return vsg::dvec3(p[0].template get<double>(),p[1].template get<double>(),p[2].template get<double>());};
            motionEye=vector(shot.at("eye_m"));motionTarget=vector(shot.at("target_m"));motionCamera=true;
            followObject=shot.value("follow_object",std::string{});
            if(!followObject.empty())followOrigin=simcore::toScene(origin->objects.at(followObject).pose(origin->tick,origin->fixedStep)*glm::dvec3{});
            QElapsedTimer clock;clock.start();
            runtime->setPaused(false);const auto step=runtime->advanceTo(origin->timeSeconds()+(frame+1)*.04,4);runtime->setPaused(true);
            require(!step.pendingSteps,"motion footage lost a fixed simulation step");
            simulationTimes.push_back(clock.nsecsElapsed()*1e-6);
            clock.restart();const auto pixels=view.renderAndGrabFrame();renderTimes.push_back(clock.nsecsElapsed()*1e-6);
            combinedTimes.push_back(simulationTimes.back()+renderTimes.back());
            require(!pixels.isNull()&&view.property("renderBackend").toString()=="native_vulkan","native motion frame failed");
            require(pixels.save(QDir(frames).filePath(QString("frame-%1.png").arg(frame,4,10,QChar('0')))),"motion frame save failed");
        }
        const auto moving=runtime->snapshot();
        require(!moving->ocean->wakes.empty()&&!moving->ocean->foam.empty(),"vessel did not generate wake and foam history");
        report["motion_video"]={{"fps",25},{"frames",300},{"time_seconds",moving->timeSeconds()},
            {"wakes",moving->ocean->wakes.size()},{"foam",moving->ocean->foam.size()},{"segments",names}};
        for(size_t segment=0;segment<names.size();++segment) {
            const auto stats=[&](const std::vector<double>& values) {
                std::vector<double> samples(values.begin()+segment*75+3,values.begin()+(segment+1)*75);
                std::sort(samples.begin(),samples.end());
                return Json{{"median_ms",samples[36]},{"p95_ms",samples[68]},{"samples",72}};
            };
            report["motion_video"]["by_segment"][names[segment]]={{"simulation_40ms",stats(simulationTimes)},
                {"native_frame",stats(renderTimes)},{"simulation_plus_capture",stats(combinedTimes)}};
        }
        std::sort(simulationTimes.begin(),simulationTimes.end());std::sort(renderTimes.begin(),renderTimes.end());
        std::sort(combinedTimes.begin(),combinedTimes.end());
        report["motion_video"]["simulation_40ms_step_median_ms"]=simulationTimes[150];
        report["motion_video"]["simulation_40ms_step_p95_ms"]=simulationTimes[284];
        report["motion_video"]["native_frame_median_ms"]=renderTimes[150];
        report["motion_video"]["native_frame_p95_ms"]=renderTimes[284];
        report["motion_video"]["simulation_plus_capture_median_ms"]=combinedTimes[150];
        report["motion_video"]["simulation_plus_capture_p95_ms"]=combinedTimes[284];
        for(const auto* band:{"TV","SWIR","MWIR","LWIR"}) {
            installSceneSpectralOutput(view,band);
            const auto pixels=view.renderAndGrabFrame();
            require(!pixels.isNull()&&view.property("spectralSceneTick").toULongLong()==moving->tick,"moving spectrum did not use the final shared snapshot");
            require(pixels.save(QDir(directory).filePath(QString("wake-%1.png").arg(band))),"moving spectrum image save failed");
        }
    }
    if(recordSequence) {
        Json cameras;std::ifstream(std::filesystem::path(topic.toStdString()).parent_path()/"sequence-cameras.json")>>cameras;
        auto* runtime=const_cast<VoxelSceneFeature*>(voxel)->runtime();
        const auto initial=runtime->snapshot();
        const auto frames=QDir(directory).filePath("frames");require(QDir().mkpath(frames),"sequence frame directory failed");
        const std::map<int,std::string> stages{{33,"01-ship-launch"},{78,"02-air-launch"},{121,"03-first-flash"},
            {132,"04-breakup"},{175,"05-falling"},{230,"06-descending"},{295,"07-water"}};
        Json evidence=Json::array();std::vector<double> simulation,rendering,breaks;
        size_t initialCells=initial->objects.at("ah64-body").volume->occupiedCount();
        double initialMass=initial->objects.at("ah64-body").massKg();
        size_t maximumPieces=0;double finalHeight=100.;
        for(int frame=0;frame<300;++frame) {
            const char* shot=frame<50?"ship-launch":frame<100?"air-launch":frame<200?"impact":"falling";
            const auto& camera=cameras.at(shot);const auto vector=[](const auto& p){return vsg::dvec3(p[0].template get<double>(),p[1].template get<double>(),p[2].template get<double>());};
            motionEye=vector(camera.at("eye_m"));motionTarget=vector(camera.at("target_m"));motionCamera=true;
            followObject=camera.at("follow_object").get<std::string>();
            followOrigin=simcore::toScene(initial->objects.at(followObject).pose(initial->tick,initial->fixedStep)*glm::dvec3{});
            QElapsedTimer clock;clock.start();runtime->setPaused(false);
            const auto advanced=runtime->advanceTo(initial->timeSeconds()+(frame+1)*.04,16);runtime->setPaused(true);
            require(!advanced.pendingSteps,"visual sequence skipped authoritative fixed steps");
            const double stepMs=clock.nsecsElapsed()*1e-6;simulation.push_back(stepMs);
            if(advanced.events)breaks.push_back(stepMs);
            const auto state=runtime->snapshot();
            size_t cells=0,pieces=0;double mass=0.;
            for(const auto& [id,body]:state->objects)if(id=="ah64-body"||body.parentId=="ah64-body") {
                cells+=body.volume->occupiedCount();mass+=body.massKg();if(body.massKg()>1.)++pieces;
            }
            require(cells==initialCells&&std::abs(mass-initialMass)<1e-5*initialMass,"authored structural cut lost material");
            maximumPieces=std::max(maximumPieces,pieces);
            finalHeight=(state->objects.at("ah64-body").pose(state->tick,state->fixedStep)*glm::dvec3{}).y;
            clock.restart();auto image=view.renderAndGrabFrame();rendering.push_back(clock.nsecsElapsed()*1e-6);
            require(!image.isNull()&&view.property("renderBackend").toString()=="native_vulkan","sequence native frame failed");
            require(image.save(QDir(frames).filePath(QString("frame-%1.png").arg(frame,4,10,QChar('0')))),"sequence PNG failed");
            if(const auto stage=stages.find(frame);stage!=stages.end()) {
                const auto folder=QDir(directory).filePath(QString::fromStdString(stage->second));QDir().mkpath(folder);
                image.save(QDir(folder).filePath("RGB.png"));
                Json record={{"stage",stage->second},{"tick",state->tick},{"time_seconds",state->timeSeconds()},
                    {"pieces",pieces},{"height_m",finalHeight},{"simulation_ms",stepMs}};
                vsgraysim::earth::NativeEarthCamera stageCamera;
                require(view.readPresentationCamera(stageCamera),"missing sequence camera");
                record["camera"]={{"eye",stageCamera.eye},{"target",stageCamera.target},{"up",stageCamera.up}};
                for(const auto* band:{"TV","SWIR","MWIR","LWIR"}) {
                    installSceneSpectralOutput(view,band);view.setProperty("spectralCaptureProducts",true);
                    clock.restart();image=view.renderAndGrabFrame();view.setProperty("spectralCaptureProducts",false);
                    const double firstMs=clock.nsecsElapsed()*1e-6;
                    require(!image.isNull()&&view.property("spectralSceneTick").toULongLong()==state->tick,"sequence spectral time mismatch");
                    vsgraysim::earth::NativeEarthCamera spectralCamera;
                    require(view.readPresentationCamera(spectralCamera)&&spectralCamera.eye==stageCamera.eye&&
                        spectralCamera.target==stageCamera.target&&spectralCamera.up==stageCamera.up,"sequence spectral camera changed");
                    for(const auto& [key,suffix]:{std::pair{"spectralP0","-p0-rgba32f.bin"},std::pair{"spectralRaw","-raw-rgba32f.bin"}}) {
                        const auto values=view.property(key).toByteArray();
                        require(values.size()==image.width()*image.height()*16,"sequence diagnostic dimensions mismatch");
                        std::ofstream file(QDir(folder).filePath(QString(band)+suffix).toStdString(),std::ios::binary);
                        file.write(values.data(),values.size());require(bool(file),"sequence diagnostic write failed");
                    }
                    require(image.save(QDir(folder).filePath(QString(band)+".png")),"sequence spectral PNG failed");
                    record["bands"][band]={{"first_viewport_ms",firstMs},{"sensor",Json::parse(view.property("spectralSensorParameters").toString().toStdString())}};
                }
                evidence.push_back(record);installNativeVoxelOutput(view);
                QElapsedTimer restoring;restoring.start();
                do {view.renderFrame();pump(20);}while(view.property("renderBackend").toString()!="native_vulkan"&&restoring.elapsed()<30000);
                require(view.property("renderBackend").toString()=="native_vulkan","sequence native restore failed");
            }
        }
        const auto state=runtime->snapshot();
        require(maximumPieces>=2&&finalHeight<50.,"helicopter did not separate and fall under gravity");
        require(state->objects.at("ship-prop").massKg()==0.&&state->objects.at("air-prop").massKg()==0.,"cinematic props survived their authored end time");
        require(state->objects.at("ah64-tail-rotor").rotor->carrier!="ah64-body","tail rotor did not follow the separated tail");
        require(state->objects.at("ah64-main-rotor").rotor->rpmAt(state->timeSeconds())==0.,"damaged rotor failed to spin down");
        const auto sensor=vsgraysim::earth::makeVoxelSceneSensorData(state);
        for(const auto& [id,body]:state->objects)if(body.parentId=="ah64-body"||id=="ah64-body") {
            const auto hit=std::find_if(sensor.instances.begin(),sensor.instances.end(),[&](const auto& instance){return instance.id==id;});
            require(hit!=sensor.instances.end()&&hit->transform==(body.pose(state->tick,state->fixedStep)),"debris sensor transform disagreed with physics");
        }
        const auto statistics=[](std::vector<double> a){std::sort(a.begin(),a.end());return Json{{"median_ms",a[a.size()/2]},{"p95_ms",a[size_t(std::ceil(a.size()*.95))-1]},{"max_ms",a.back()}};};
        report["visual_sequence"]={{"frames",300},{"fps",25},{"maximum_pieces",maximumPieces},{"mass_conserved",true},
            {"simulation_40ms",statistics(simulation)},{"native_frame",statistics(rendering)},{"event_updates",breaks},{"stages",evidence}};
    }
    std::ofstream(QDir(directory).filePath("spectral.json").toStdString())<<report.dump(2);
}

void captureNativeProject(const QString& topic,const QString& directory,const QString& statusFile={},bool inspectMaterials=false) {
    using namespace vsgraysim::viewport3d;
    using Json=nlohmann::json;
    Json document;
    std::ifstream(topic.toStdString())>>document;
    auto config=ViewportConfig::fromTopicFile(topic.toStdString());
    vsgraysim::earth::VoxelSceneSnapshotPtr published;
    if(!statusFile.isEmpty()) {
        Json status;
        std::ifstream(statusFile.toStdString())>>status;
        vsgraysim::VoxelSceneReadView read;
        published=read.update(status.at("earth").at("voxel_scene"));
        require(bool(published->publishedCloud),"backend scene has no cloud volume");
    }
    bool bound=false;
    const auto entries=config.entries();
    for(const auto& entry:entries)if(entry.id==VoxelSceneFeature::kId) {
        auto params=entry.params;
        params["paused"]=true;
        if(published)params["external_only"]=true;
        config.add(entry.id,params);
    }
    for(const auto* layer:{"reference_grid","trajectory","trail","sensor_fov","engagement_visual"})
        config.setEnabled(layer,false);
    const auto camera=document.at("camera");
    const auto local=[&](const char* key) {
        const auto point=camera.at(key).get<std::array<double,3>>();
        return vsg::dvec3(point[0],point[1],point[2]);
    };

    Viewport3DView view;
    view.resize(1440,900);
    installNativeVoxelOutput(view);
    view.applyConfig(config);
    QElapsedTimer elapsed;
    elapsed.start();
    std::optional<simcore::geo::CameraPose> matchedPose;
    QObject::connect(&view,&Viewport3DView::beforeFrameTick,&view,[&] {
        auto* feature=view.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
        if(published&&!bound&&view.isReady()&&feature){feature->bindSnapshot(published);bound=true;}
        const auto scene=feature?feature->snapshot():nullptr;
        if(!scene||!view.camera())return;
        const auto target=local("target_m");
        matchedPose=simcore::geo::workspaceEarthCamera(scene->anchor,false,{},target,local("eye_m")-target);
        if(auto look=view.camera()->viewMatrix.cast<vsg::LookAt>()) {
            look->eye=matchedPose->eye;
            look->center=matchedPose->center;
            look->up=matchedPose->up;
        }
        if(auto projection=view.camera()->projectionMatrix.cast<vsg::Perspective>()) {
            const auto clip=simcore::geo::cameraClip(*matchedPose);
            projection->fieldOfViewY=60.;
            projection->nearDistance=clip.first;
            projection->farDistance=clip.second;
        }
    });
    view.show();
    view.setAutoFrame(true,30);
    while(elapsed.elapsed()<55000) {
        pump(20);
        const auto* feature=view.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
        if(feature&&!feature->lastError().empty())throw std::runtime_error(feature->lastError());
        if(matchedPose&&view.property("renderBackend").toString()==QStringLiteral("native_vulkan")&&
           view.property("nativePresentedRevision").toULongLong()>0) break;
    }
    require(matchedPose&&view.property("renderBackend").toString()==QStringLiteral("native_vulkan"),
        "Qt did not present the project through native Vulkan");
    const auto firstFrameMs=elapsed.elapsed();
    view.setAutoFrame(false);
    for(int i=0;i<12;++i) {view.renderFrame();pump(35);}
    QElapsedTimer terrainDeadline;
    terrainDeadline.start();
    while(view.property("nativeTerrainPending").toBool()&&terrainDeadline.elapsed()<20000) {
        view.renderFrame();
        pump(75);
    }
    const auto image=view.renderAndGrabFrame();
    const auto stem=inspectMaterials?QStringLiteral("qt-project"):QStringLiteral("qt-taipei");
    require(!image.isNull()&&QDir().mkpath(directory)&&image.save(QDir(directory).filePath(stem+".png")),
        "cannot save Qt project native Vulkan output");
    const auto* voxel=view.featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
    require(voxel->snapshot()->tick==(published?published->tick:0),"Qt authoring scene advanced during the matched-camera capture");
    vsgraysim::earth::NativeEarthCamera rendered;
    require(view.readPresentationCamera(rendered),"cannot read back Qt presentation camera");
    Json report={{"backend","native_vulkan"},{"first_frame_ms",firstFrameMs},{"tick",voxel->snapshot()->tick},
        {"eye",rendered.eye},{"target",rendered.target},{"up",rendered.up},{"fov_rad",rendered.verticalFovRadians},
        {"size",{image.width(),image.height()}},{"scene_revision",voxel->snapshot()->revision},
        {"ground_revision",view.property("nativeGroundRevision").toULongLong()},
        {"terrain_pending",view.property("nativeTerrainPending").toBool()},
        {"terrain_tiles",view.property("nativeTerrainTiles").toUInt()}};
    if(published) {
        report["cloud_sha256"]=view.property("nativePresentedCloudHash").toString().toStdString();
        require(report["cloud_sha256"]==published->publishedCloud->sha256,"Qt cloud publication missing from presentation");
        report["cloud_revision"]=published->publishedCloud->revision;
        report["cloud_field_tick"]=published->publishedCloud->fieldTick;
    }
    if(inspectMaterials) {
        using M=vsgraysim::render::MaterialView;
        for(const auto [mode,layer]:{std::pair{M::BaseColor,6}, {M::Roughness,9}, {M::Metalness,10},
                {M::Occlusion,11}, {M::Normal,12}, {M::GeometricNormal,13}, {M::Shaded,0}}) {
            require(view.setMaterialView(mode),"view rejected material layer");
            for(int n=0;n<30;++n) {
                view.renderFrame();
                pump(15);
                if(view.property("nativePresentedLayer").toInt()==layer)break;
            }
            require(view.property("renderBackend").toString()=="native_vulkan"&&
                    view.property("nativePresentedLayer").isValid()&&view.property("nativePresentedLayer").toInt()==layer,
                    "material view left native Vulkan");
            auto channel=view.grabFrame();
            require(!channel.isNull()&&channel.size()==image.size(),"invalid material capture");
            if(layer==6||layer==12)require(channel.save(QDir(directory).filePath(stem+QString("-%1.png").arg(layer))),
                                          "cannot save native diagnostic");
            report["layers"].push_back(layer);
        }
    }
    std::ofstream(QDir(directory).filePath(stem+".json").toStdString())<<report.dump(2)<<'\n';
    std::cout<<"PASS: Qt project native Vulkan first frame in "<<firstFrameMs<<" ms\n";

    if(published||inspectMaterials)return;
    using namespace vsgraysim::earth;
    NativeEarthViewSession trackView;
    auto initial=std::make_shared<VoxelSceneSnapshot>(*voxel->snapshot());
    initial->objects.at("aircraft").provenance["visual_flight_trail"]=true;
    initial->objects.at("aircraft").velocity={20.,0.,0.};
    NativeEarthViewRequest trackRequest{initial,initial->anchor,rendered,false,false};
    trackRequest.overlays.observedTracks=true;
    require(trackView.prepare(trackRequest).view.overlayLines.empty(),"observed route drew a future segment");
    auto advanced=std::make_shared<VoxelSceneSnapshot>(*initial);
    advanced->tick+=5;
    ++advanced->revision;
    trackRequest.snapshot=advanced;
    const auto route=trackView.prepare(trackRequest).view.overlayLines;
    require(route.size()==1&&route.front().to[0]-route.front().from[0]==2.f,
        "observed route segment did not use two published positions");
    require(trackView.prepare(trackRequest).view.overlayLines==route,"paused rendering duplicated the observed route");
    trackRequest.snapshot=initial;
    require(trackView.prepare(trackRequest).view.overlayLines.empty(),"rewind kept an old observed route segment");
}

void captureNativeFlightHud(const QString& topic,const QString& directory) {
    using namespace vsgraysim::viewport3d;
    vsgraysim::gui::SceneDesignerWindow window({}, {}, nullptr,topic);
    window.resize(1200,800);
    window.show();
    require(QDir().mkpath(directory),"cannot create cockpit capture directory");
    QElapsedTimer timer;
    timer.start();
    Viewport3DView* viewport=nullptr;
    VoxelSceneFeature* voxel=nullptr;
    while(!viewport&&timer.elapsed()<60000) {
        pump(40);
        for(auto* view:window.findChildren<Viewport3DView*>()) {
            auto* scene=view->featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
            if(scene&&!scene->lastError().empty())throw std::runtime_error(scene->lastError());
            if(view->isVisible()&&scene&&scene->runtime()&&scene->snapshot()->objects.count("aircraft")) {
                viewport=view;
                voxel=scene;
                break;
            }
        }
    }
    require(viewport&&voxel,"Cockpit fixture did not load");
    std::cout<<"Qt cockpit scene ready after "<<timer.elapsed()<<" ms\n";
    viewport->setAutoFrame(false);
    voxel->runtime()->setPaused(true);
    const auto snapshot=voxel->snapshot();
    const auto& aircraft=snapshot->objects.at("aircraft");
    vsg::dvec3 position,scale;
    vsg::dquat rotation;
    require(vsg::decompose(simcore::toScene(aircraft.pose(snapshot->tick,snapshot->fixedStep)),position,rotation,scale),
        "invalid published aircraft pose");
    const auto angles=simcore::headingAngles(rotation);
    const auto& v=aircraft.velocity;
    const auto id=AircraftCockpitFeature::kId;
    require(viewport->addFeature(id,{{"view_mode","pilot"},{"scene_exterior",true},{"cockpit_category","fighter"}}),
        "could not attach flight HUD");
    auto* cockpit=viewport->featureAs<AircraftCockpitFeature>(id);
    require(cockpit!=nullptr,"flight HUD feature missing");
    const nlohmann::json telemetry={{"scene_object","aircraft"},{"position",{position.x,position.y,position.z}},
        {"velocity",{v.x,v.y,v.z}},{"speed",glm::length(v)},{"yaw",angles.x},{"pitch",angles.y},{"roll",angles.z},
        {"sim_time",snapshot->timeSeconds()}};
    cockpit->setAircraft(telemetry,true);
    cockpit->configure({{"look_yaw_deg",21.},{"look_pitch_deg",-13.}});
    vsgraysim::earth::NativeEarthCamera camera;
    require(cockpit->readNativeCamera(camera),"could not build the native cockpit camera");
    const auto old=AircraftCockpitFeature::pilotCamera(snapshot->anchor,telemetry,21.,-13.);
    const auto vector=[](const auto& p){return vsg::dvec3(p[0],p[1],p[2]);};
    require(vsg::length(vector(camera.eye)-old.eye)<1.e-5&&vsg::length(vector(camera.target)-old.center)<1.e-5&&
        vsg::length(vector(camera.up)-old.up)<1.e-8,"native camera changed the published pose or head axes");
    cockpit->configure({{"look_yaw_deg",0.},{"look_pitch_deg",0.}});
    const auto draw=[&](bool visible,const QString& name) {
        cockpit->configure({{"hud",visible}});
        QElapsedTimer frameDeadline;
        frameDeadline.start();
        while(frameDeadline.elapsed()<15000) {
            viewport->renderFrame();
            pump(30);
            if(viewport->property("renderBackend").toString()==QStringLiteral("native_vulkan")&&
               viewport->property("nativePresentedHudLines").isValid()&&
               (viewport->property("nativePresentedHudLines").toULongLong()>50)==visible) {
                const auto shot=viewport->renderAndGrabFrame();
                require(!shot.isNull()&&shot.save(QDir(directory).filePath(name)),"cannot read back flight HUD");
                return shot;
            }
        }
        throw std::runtime_error("native Vulkan swapchain did not display the requested flight HUD state");
    };
    const auto on=draw(true,QStringLiteral("flight-hud-on.png"));
    const auto off=draw(false,QStringLiteral("flight-hud-off.png"));
    require(on!=off&&voxel->snapshot()==snapshot&&snapshot->objects.count("aircraft"),
        "HUD visibility did not change pixels independently from simulation truth");
    std::cout<<"PASS: Qt native Vulkan flight HUD on/off with unchanged world snapshot\n";

    using namespace vsgraysim;
    auto& broker=BrokerNet::instance();
    BrokerNet::Config brokerConfig;
    brokerConfig.enabled=false;
    broker.startSimRole(brokerConfig);
    SimDataBroker::instance().serverOnline(true);
    broker.setFlightControlAvailable(true);
    PhysicsEngine physics;
    platform::PlatformManager manager;
    require(manager.initialize({}),"cannot initialize authoritative cockpit controls");
    manager.setPhysicsEngine(&physics);
    platform::MotionState initial;
    initial.position=simcore::toBody(position);
    initial.velocity={v.x,v.y,v.z};
    initial.rotation=simcore::toBody(rotation);
    initial.yaw=angles.x;initial.pitch=angles.y;initial.roll=angles.z;
    const auto platformId=manager.createPlatform("座舱验证",platform::PlatformCategory::AIRCRAFT,{},initial);
    manager.onStart();
    const auto time=snapshot->timeSeconds();
    broker.setSimMeta("native_cockpit_acceptance",time,20,false);

    // Use the original operator panel and its input filter over the native
    // native viewport. Moving it outside the capture leaves all scene pixels
    // available for comparison.
    gui::display::AircraftCockpitPanel controls(&window);
    controls.move(-2000,-2000);
    controls.show();
    controls.setSharedSceneTarget(nullptr,viewport);
    auto* mode=controls.findChild<QComboBox*>("cockpit_view_mode");
    require(mode,"could not open the operator's original cockpit view");
    mode->setCurrentIndex(mode->findData("hud"));
    const auto publishControls=[&] {
        auto samples=manager.getAllPlatformsSnapshot();
        for(auto& sample:samples) {
            sample["scene_object"]="aircraft";
            sample["sim_time"]=time;
        }
        broker.setPlatformTelemetry(samples.dump());
        controls.updateState({},samples,time,true,false,broker.flightSessionId(),true,platformId);
    };
    publishControls();
    const auto photo=draw(false,QStringLiteral("f16c-native-photo.png"));
    require(cockpit->spatialPanelActive()&&cockpit->cabinTriangles()>4500,"native F-16 photo and spatial cabin are missing");
    const auto windows=QGuiApplication::allWindows();
    const auto native=std::find_if(windows.begin(),windows.end(),[](QWindow* candidate) {
        return candidate->objectName()==QStringLiteral("nativeVoxelWindow")&&candidate->isExposed();
    });
    require(native!=windows.end(),"native cockpit window was not exposed");
    auto* nativeWindow=*native;
    const auto click=[&](CabinAction action,double headPitch=0.) {
        const auto& switches=fighterCabinControls();
        const auto target=std::find_if(switches.begin(),switches.end(),[&](const auto& item){return item.action==action;});
        require(target!=switches.end(),"unregistered native cockpit button");
        vsgraysim::earth::NativeEarthCamera input;
        require(cockpit->readNativeCamera(input),"invalid native camera when clicking cockpit switch");
        const double width=nativeWindow->width(),height=nativeWindow->height();
        const auto p=vsg::inverse(vsg::rotate(simcore::headingRotation(0.,headPitch)))*vsg::dvec3(target->center);
        const auto focal=height*.5/std::tan(input.verticalFovRadians*.5);
        const QPointF at(width*.5-p.x*focal/p.z,height*.5+p.y*focal/p.z);
        require(cockpit->cabinPick(at.x(),at.y(),width,height)==action,"native geometry and clickable switch do not align");
        for(const auto eventType:{QEvent::MouseButtonPress,QEvent::MouseButtonRelease}) {
            QMouseEvent event(eventType,at,nativeWindow->mapToGlobal(at.toPoint()),Qt::LeftButton,
                eventType==QEvent::MouseButtonPress?Qt::LeftButton:Qt::NoButton,Qt::NoModifier);
            QCoreApplication::sendEvent(nativeWindow,&event);
        }
    };
    click(CabinAction::LeftControl);
    const auto controlPage=draw(false,QStringLiteral("f16c-native-mfd-control.png"));
    require(photo!=controlPage,"native MFD button did not change the displayed flight data");
    click(CabinAction::PanelLight);
    const auto lamp=draw(false,QStringLiteral("f16c-native-panel-bright.png"));
    require(controlPage!=lamp,"native panel dimmer did not update instrument luminance");
    FlightControlCommand command;
    click(CabinAction::NavLights);
    require(!broker.pollFlightControl(&command),"native physical switch bypassed the control lease");
    auto* take=controls.findChild<QPushButton*>("flight_take_control");
    require(take&&take->isEnabled(),"native cockpit lost the existing control acquisition flow");
    take->click();
    const auto acknowledge=[&] {
        require(broker.pollFlightControl(&command),"native operator action did not reach the simulation");
        const auto result=manager.applyFlightControl(command,time);
        require(result.stage=="applied","simulation did not apply the cockpit command");
        broker.completeFlightControl(result);
        publishControls();
    };
    acknowledge();
    click(CabinAction::NavLights);
    acknowledge();
    require(command.aircraft_system&&command.aircraft_system->channel=="nav_lights"&&
        manager.getPlatformSnapshot(platformId).at("flight_control").at("systems").at("nav_lights")==true,
        "native switch did not return the authoritative navigation lights state");
    draw(false,QStringLiteral("f16c-native-navigation-lights.png"));
    require(voxel->snapshot()==snapshot&&snapshot->objects.count("aircraft"),
        "native cockpit interaction changed the paused voxel world");
    controls.releaseControl(QStringLiteral("验收完成"));
    for(const auto& path:gui::display::CockpitProfile::builtInProfiles()) {
        const auto profile=gui::display::CockpitProfile::load(path);
        if(profile.id=="f16c")continue;
        QString error;
        require(controls.loadCockpitProfile(path,error),"could not switch the native cockpit profile");
        publishControls();
        const auto image=draw(false,profile.id+"-native-photo.png");
        require(cockpit->photoPanelActive()&&!cockpit->spatialPanelActive()&&image!=photo,
            "alternative cockpit did not render its own native photo and instruments");
    }
    controls.hide();
    manager.shutdown();
    broker.stop();
    SimDataBroker::instance().serverOnline(false);
    std::cout<<"PASS: Qt native Vulkan photo instruments, MFD, panel dimmer and leased navigation-light state\n";
}

void captureSolidWindow(const QString& topic,const QString& output,bool section=false) {
    vsgraysim::gui::SceneDesignerWindow window({}, {}, nullptr,topic);
    window.resize(1100,760);
    window.show();
    QElapsedTimer deadline;deadline.start();
    while(deadline.elapsed()<45000) {
        pump(40);
        for(auto* view:window.findChildren<vsgraysim::viewport3d::Viewport3DView*>()) {
            const auto count=view->property("nativePresentedSolidInstances").toUInt();
            if(!count)continue;
            const auto capture=view->renderAndGrabFrame();
            require(!capture.isNull()&&capture.save(output),"Qt solid viewport could not save its Vulkan frame");
            if(section) {
                const auto allWindows=QGuiApplication::allWindows();
                const auto native=std::find_if(allWindows.begin(),allWindows.end(),[](QWindow* candidate) {
                    return candidate->objectName()==QStringLiteral("nativeVoxelWindow")&&candidate->isExposed();
                });
                require(native!=allWindows.end(),"Qt native window for section interaction was missing");
                const auto mid=QPoint((*native)->width()/2,(*native)->height()/2);
                bool selected=false;
                QTimer::singleShot(0,qApp,[&] {
                    if(auto* menu=qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                        for(auto* action:menu->actions())if(action->text().contains(QStringLiteral("X 轴"))) {
                            action->trigger();
                            selected=true;
                            break;
                        }
                        menu->close();
                    }
                });
                QMouseEvent open(QEvent::MouseButtonPress,mid,(*native)->mapToGlobal(mid),
                    Qt::RightButton,Qt::RightButton,Qt::AltModifier);
                QApplication::sendEvent(*native,&open);
                require(selected,"Qt section axis was not available through the native context menu");
                pump(300);
                const auto sectionImage=view->renderAndGrabFrame();
                require(!sectionImage.isNull()&&sectionImage!=capture&&sectionImage.save(output+".section.png"),
                    "Qt section did not change the completed Vulkan image");
                QMouseEvent pick(QEvent::MouseButtonPress,mid,(*native)->mapToGlobal(mid),
                    Qt::LeftButton,Qt::LeftButton,Qt::AltModifier);
                QApplication::sendEvent(*native,&pick);
                require(!view->property("nativeSectionPick").toString().isEmpty(),"Qt did not pick the presented section");
                std::cout<<"Qt section pick "<<view->property("nativeSectionPick").toString().toStdString()<<'\n';
            }
            std::cout<<"PASS: Qt Vulkan swapchain presented "<<count<<" solid instances at tick "
                     <<view->property("nativePresentedTick").toULongLong()<<'\n';
            return;
        }
    }
    throw std::runtime_error("Qt Vulkan swapchain did not present a solid voxel frame");
}

void testAtlasNormals() {
    using namespace vsgraysim;
    struct Card : earth::EarthSurfaceSnapshot {
        Card(bool collapsed, std::optional<std::array<uint8_t,4>> normal) {
            vertices_={{-1,-1,0},{1,-1,0},{1,1,0},{-1,1,0}};
            indices_={0,1,2,0,2,3};
            surface_normals.assign(4,{0,0,1});
            imagery_width=imagery_height=2;
            imagery_uv={{0,0},{1,0},{1,1},{0,1}};
            if(collapsed)imagery_uv.assign(4,{.5f,.5f});
            const std::array<uint8_t,4> paint{26,122,220,255},material{255,144,64,255};
            for(int i=0;i<4;++i) {
                imagery_rgba.insert(imagery_rgba.end(),paint.begin(),paint.end());
                mr_rgba.insert(mr_rgba.end(),material.begin(),material.end());
                if(normal)normal_rgba.insert(normal_rgba.end(),normal->begin(),normal->end());
            }
        }
    };
    render::VulkanSceneRenderer renderer(render::VulkanSceneRenderer::createOffscreenDevice(),{64,64},true);
    renderer.camera()->viewMatrix=vsg::LookAt::create(vsg::dvec3(0,0,4),vsg::dvec3{},vsg::dvec3(0,1,0));
    auto sun=vsg::DirectionalLight::create();
    sun->direction=vsg::normalize(vsg::dvec3(-.55,0,-1));
    sun->intensity=3.f;
    uint64_t revision=0;
    const auto capture=[&](bool collapsed,std::optional<std::array<uint8_t,4>> normal) {
        renderer.root()->children={sun,earth::makeTerrainDisplay(Card(collapsed,normal),vsg::vec4(1,1,1,1))};
        renderer.requestCompile();
        render::FramePixels pixels;
        require(renderer.frame({1.f,0.,++revision},true,&pixels)&&pixels.bytes.size()==64*64*4,
            "normal atlas test needs a Vulkan frame");
        return pixels.bytes;
    };
    const auto flat=capture(true,{});
    const auto neutral=capture(true,std::array<uint8_t,4>{128,128,255,255});
    const auto tilted=std::array<uint8_t,4>{224,128,211,255};
    const auto collapsed=capture(true,tilted),textured=capture(false,tilted);
    const auto difference=[&](const std::vector<uint8_t>& pixels) {
        int total=0;
        for(int y=24;y<40;++y)for(int x=24;x<40;++x)for(int channel=0;channel<3;++channel) {
            const int k=(y*64+x)*4+channel;
            total+=std::abs(int(flat[k])-int(pixels[k]));
        }
        return total/(16.*16.*3.);
    };
    require(difference(neutral)<=1.&&difference(collapsed)<=1.,
        "collapsed atlas coordinates changed the original shading normal");
    require(difference(textured)>5.,"a valid normal atlas chart did not perturb the normal");
}

void runRadioFormalCapture(const QString& directory) {
    using namespace vsgraysim::viewport3d;
    using nlohmann::json;
    require(QApplication::platformName()=="xcb","radio acceptance requires the native Vulkan surface");
    vsgraysim::gui::display::EarthPanel panel;
    panel.setFixedSize(1060,720);
    panel.show();
    QDir root(directory);
    auto timings=json::array();
    for (const auto* mode:{"free","ridge","rain-blocked","weather","air-ground","terrestrial","air-ridge","sea-reflection"}) {
        json status;
        std::ifstream input(root.filePath(QString::fromUtf8(mode)+".json").toStdString());
        if (!input) continue;
        input>>status;
        const auto& published=status.at("radio_validation");
        require(published.at("mode")==mode,"capture file does not match its propagation mode");
        if (std::string_view(mode)=="sea-reflection") {
            require(published.at("status")=="reflection_geometry_only" && published.at("iq").empty() &&
                published.at("loss_db").is_null(),"sea reflection must be published as reference geometry only");
            const auto& overlay=published.at("overlay");
            const auto segment=[&](const char* kind) -> const json& {
                const auto position=std::find_if(overlay.begin(),overlay.end(),[&](const json& candidate) {
                    return candidate.at("kind")==kind;
                });
                require(position!=overlay.end(),"required sea reflection stage missing");
                return *position;
            };
            const auto& incident=segment("sea_reflection_incident");
            const auto& outgoing=segment("sea_reflection_outgoing");
            const auto& contact=segment("sea_reflection_point");
            require(incident.at("to")==outgoing.at("from")&&contact.at("from")==incident.at("to"),
                "reflection segments do not meet at the published contact point");
        }
        require(panel.updateContext(status.at("earth"),status.at("sim_time"),true,false),"Qt rejected radio scene context");
        QElapsedTimer deadline; deadline.start();
        Viewport3DView* view=nullptr;
        bool committed=false;
        while (!committed && deadline.elapsed()<60000) {
            pump(20);
            view=panel.findChild<Viewport3DView*>();
            if (!view||!view->isReady()) continue;
            auto* feature=view->featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
            const auto* earth=view->featureAs<EarthView>(EarthView::kId);
            committed=feature&&feature->radioValidation()==published&&earth&&earth->surfaceSnapshot();
        }
        if(!committed) {
            const auto* statusLabel=panel.findChild<QLabel*>("earth_context_status");
            std::cerr<<"Expected propagation mode="<<mode
                <<"; status="<<(statusLabel?statusLabel->text().toStdString():"unavailable");
            if(view) {
                const auto* feature=view->featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
                std::cerr<<"; ready="<<view->isReady()<<"; automatic frames="<<view->autoFrame()
                    <<"; archive error="<<view->property("publishedVoxelReadError").toString().toStdString()
                    <<"; Earth error="<<view->widget()->property("earthLoadError").toString().toStdString()
                    <<"; rendered propagation packet="<<(feature?feature->radioValidation().dump():"feature unavailable");
            }
            std::cerr<<'\n';
            throw std::runtime_error("Qt scene did not publish the matching propagation snapshot");
        }
        view->setAutoFrame(false);
        pump(20);
        if (status.at("earth").contains("voxel_camera")) {
            const auto* feature=view->featureAs<VoxelSceneFeature>(VoxelSceneFeature::kId);
            const auto local=status.at("earth").at("voxel_camera").at("eye_m").get<std::array<double,3>>();
            const auto eye=simcore::geo::makeEnuToWorldMatrix(feature->snapshot()->anchor)*
                vsg::dvec3(local[0],local[1],local[2]);
            const auto look=view->camera()->viewMatrix.cast<vsg::LookAt>();
            require(look&&vsg::length(look->eye-eye)<1e-3,"Qt viewport did not apply the propagation scene camera");
        }
        auto* readout=panel.findChild<QWidget*>("earth_radio_validation");
        require(readout&&readout->isVisible(),"Qt I/Q panel did not bind the rendered packet");
        require(view->geometry().bottom()<readout->geometry().top(),"Qt I/Q panel overlaps the native scene");
        std::vector<double> renderMs;
        for (int i=0;i<35;++i) {
            QThread::msleep(18); // VsgQtWidget skips starts within 16 ms of the last submission.
            const auto serial=view->widget()->property("renderFrameSerial").toULongLong();
            QElapsedTimer timer;timer.start();
            view->markActivity();view->renderFrame();view->context().viewer()->deviceWaitIdle();
            require(view->widget()->property("renderFrameSerial").toULongLong()>serial,"benchmark skipped a Vulkan submission");
            if (i>=5) renderMs.push_back(timer.nsecsElapsed()/1e6);
        }
        std::sort(renderMs.begin(),renderMs.end());
        QElapsedTimer readback;readback.start();
        const auto image=view->renderAndGrabFrame();
        const double readbackMs=readback.nsecsElapsed()/1e6;
        require(!image.isNull(),"radio Vulkan image unavailable");
        const auto trace=readout->grab();
        QImage capture(image.width(),image.height()+trace.height(),QImage::Format_RGB32);
        QPainter painter(&capture);
        painter.drawImage(0,0,image);
        painter.drawPixmap(QRect(0,image.height(),image.width(),trace.height()),trace);
        painter.end();
        require(capture.save(root.filePath(QString("qt-%1.png").arg(QString::fromUtf8(mode)))),
            "could not save radio validation Vulkan capture");
        timings.push_back({{"mode",mode},{"tick",published.at("tick")},{"selection_revision",published.at("selection_revision")},
            {"loss_db",published.at("loss_db")},{"render_ms_p50",(renderMs[14]+renderMs[15])*.5},
            {"render_ms_p95",renderMs[28]},{"render_and_readback_ms",readbackMs}});
    }
    require(!timings.empty(),"no propagation snapshots found for capture");
    std::ofstream(root.filePath("qt-timings.json").toStdString())<<timings.dump(2)<<'\n';
    panel.hide();
    pump(20);
}
// A Qt timer cannot interrupt a synchronous Vulkan call. Bound this optional
// manual acceptance run even if driver initialization or a frame blocks.
class NativeDeadline {
    std::mutex mutex_;std::condition_variable changed_;bool finished_=false;
    std::thread watchdog_;
public:
    explicit NativeDeadline(int recordingAllowance=0):watchdog_([this,recordingAllowance]{
        std::unique_lock<std::mutex> lock(mutex_);
        const int seconds=120+recordingAllowance+(std::getenv("VSGRAYSIM_SOAK_SECONDS")?std::stoi(std::getenv("VSGRAYSIM_SOAK_SECONDS")):0);
        if(!changed_.wait_for(lock,std::chrono::seconds(seconds),[this]{return finished_;})){
            std::fprintf(stderr,"FAIL: native Earth GUI acceptance exceeded %d seconds\n",seconds);std::fflush(stderr);std::_Exit(EXIT_FAILURE);
        }
    }){}
    ~NativeDeadline(){
        {std::lock_guard<std::mutex> lock(mutex_);finished_=true;}changed_.notify_one();watchdog_.join();
    }
};
void navigation() {
    using namespace simcore::geo;
    for(double lat:{-89.9,-65.,0.,65.,89.9})for(double lon:{-179.9,0.,121.772,179.9}) {
        GeoAnchor anchor;anchor.lat_deg=lat;anchor.lon_deg=lon;anchor.heading_deg=37;
        auto pose=initialCamera(anchor,900.);
        require(vsg::length(vsg::cross(vsg::normalize(pose.center-pose.eye),pose.up))>.99,"initial globe camera basis is degenerate");
        auto orbitalPan=panCamera(initialCamera(anchor,18000000.),750000.,-250000.);
        require(vsg::length(vsg::cross(vsg::normalize(orbitalPan.center-orbitalPan.eye),orbitalPan.up))>.99,
                "pan from a nadir orbit collapsed the camera basis");
        pose=orbitCamera(pose,.1,-.3);
        require(vsg::length(vsg::cross(vsg::normalize(pose.center-pose.eye),pose.up))>.1,"geographic orbit lost tangent basis");
        const auto before=ecefToGeodetic(pose.center.x,pose.center.y,pose.center.z);
        pose=panCamera(pose,100.,60.);
        const auto after=ecefToGeodetic(pose.center.x,pose.center.y,pose.center.z);
        require(std::abs(before.z-after.z)<1e-5,"globe panning changed focus height");
        const auto clip=cameraClip(pose);require(clip.first>0&&clip.second>clip.first&&std::isfinite(clip.second),"invalid globe depth interval");
    }
    static_assert(!std::is_same_v<vsgraysim::TerrainSystem,vsgraysim::TerrainSubsystem>);
    vsgraysim::TerrainSubsystem subsystem;
    require(subsystem.initialize(nlohmann::json::object()),"product terrain subsystem initialization");
    subsystem.shutdown();
}
void packageRoundtrip(const std::filesystem::path& root) {
    namespace fs=std::filesystem;
    using namespace vsgraysim;
    using namespace viewport3d;
    std::vector<double> heights(33*33);
    for(int z=0;z<33;++z)for(int x=0;x<33;++x)heights[z*33+x]=10+.005*(-500+x*1000./32)+.01*(-500+z*1000./32);
    GeoTerrainExportParams params;params.heights=&heights;params.n=33;params.extent_m=1000;
    params.anchor.lat_deg=65;params.anchor.lon_deg=121;params.anchor.alt_m=100;params.anchor.heading_deg=37;
    params.out_dir=(root/"original").string();params.name="rotated";
    const auto result=exportGeoTerrainPackage(params);require(result.ok,result.error.c_str());
    nlohmann::json manifest;{std::ifstream input(result.map_json_path);input>>manifest;}
    for(const auto& layer:manifest["layers"])require(fs::path(layer["uri"].get<std::string>()).is_relative(),"export retained machine-specific asset paths");
    GDALAllRegister();auto image=GDALOpen(result.imagery_path.c_str(),GA_ReadOnly);
    require(image&&GDALGetRasterCount(image)==4,"rotated terrain image needs a real validity alpha channel");GDALClose(image);
    fs::copy(root/"original",root/"moved",fs::copy_options::recursive);
    fs::rename(root/"original",root/"archived");
    const auto moved=(root/"moved/rotated.map.json").string();
    auto surface=earth::EarthDataService::loadMap(moved,params.anchor);
    require(surface&&surface->valid_samples>0,"moved terrain package failed to load");
    auto context=earth::makeTerrainContextDisplay(*surface,params.anchor,{{{-50,-1000,-50},{50,1000,50}}});
    auto hole=vsg::LineSegmentIntersector::create(vsg::dvec3(0,500,0),vsg::dvec3(0,-500,0));context->accept(*hole);
    require(hole->intersections.empty(),"Earth preview context still covers the authoritative damage window");
    auto outside=vsg::LineSegmentIntersector::create(vsg::dvec3(100,500,100),vsg::dvec3(100,-500,100));context->accept(*outside);
    require(!outside->intersections.empty(),"Earth context clipping removed valid surrounding terrain");
    for(double x:{-250.,0.,250.})for(double z:{-250.,0.,250.}) {
        const auto sample=surface->sampleLocal(x,z);
        require(sample.status!=earth::SurfaceStatus::NoData,"export lost a declared interior sample");
        require(std::abs(sample.height-(10+.005*x+.01*z))<.12,"heading or WGS84 height was lost during terrain export");
    }
    nlohmann::json scenario={{"terrain_ref",moved},{"geo_anchor",{{"lat",65},{"lon",121},{"alt",100},{"heading_deg",37}}}};
    RockyMapFeature globe;std::string error;
    require(globe.loadEarthScenario(scenario,(root/"scene.json").string(),error),error.c_str());
    require(globe.surfaceSnapshot()->revision==surface->revision,"GUI and core earth snapshots differ");
    const auto previous=globe.surfaceSnapshot();scenario["terrain_ref"]="missing.map.json";
    require(!globe.loadEarthScenario(scenario,(root/"scene.json").string(),error),"invalid package was accepted by GUI handoff");
    require(globe.surfaceSnapshot()==previous,"failed earth handoff discarded the previous world");
    const auto voxelPath=root/"terrace.map.json";
    std::ofstream(voxelPath) << nlohmann::json({{"format","voxel-terrain-v1"},{"origin_m",{0,0,0}},
        {"dimensions",{1,1,1}},{"cell_size_m",10},{"occupied",{{0,0,0}}}});
    auto voxelScene=scenario;
    voxelScene["earth"]={{"backend","voxel"},{"map",voxelPath.string()}};
    require(globe.loadEarthScenario(voxelScene,{},error),error.c_str());
    const auto pinned=globe.surfaceSnapshot();
    require(pinned->backend()==earth::EarthBackend::Voxel && globe.earthConfiguration()==pinned->declaration,
            "Earth view did not publish the voxel declaration");
    voxelScene["surface_revision"]=pinned->revision+1;
    require(!globe.loadEarthScenario(voxelScene,{},error) && globe.surfaceSnapshot()==pinned,
            "stale display handoff replaced the active terrain");
    scenario["terrain_ref"]=moved;
    require(globe.loadEarthScenario(scenario,{},error) && globe.surfaceSnapshot()->revision==previous->revision,
            "switching back to the Rocky package failed");
}
void nativeStreamBenchmark(const std::filesystem::path& root,bool orbital=false) {
    using namespace vsgraysim::viewport3d;
    require(QGuiApplication::platformName()=="xcb","native stream benchmark requires X11");
    NativeDeadline deadline;
    Viewport3DView view;
    view.resize(960,640);
    view.setAutoFrame(false);
    auto config=ViewportConfig::fromPreset("earth_display");
    config.add(EarthView::kId,{{"map_json",terrain_benchmark::scenario().at("earth").at("map")}});
    if(const auto* disabled=std::getenv("VSGRAYSIM_EARTH_PROBE_DISABLE")){const std::string list=disabled;for(const auto& item:{std::pair{"cloud", "rocky_cloud"},std::pair{"ocean", "rocky_ocean"},std::pair{"sky", "rocky_sky"}})if(list.find(item.first)!=std::string::npos)config.remove(item.second);}
    view.applyConfig(config);
    view.show();
    QElapsedTimer waiting;waiting.start();
    while(!view.isReady() && waiting.elapsed()<45000) pump(10);
    require(view.isReady(),"native Earth viewport initialization");
    auto* globe=view.featureAs<EarthView>(EarthView::kId);
    require(globe,"native Earth view unavailable");
    view.renderFrame();
    auto viewer=view.context().viewer();
    auto device=view.context().window()->getOrCreateDevice();
    size_t observerFrames=0,frame=0;
    std::set<std::array<int,3>> observerKeys;
    std::vector<double> bindings,draws,completions;
    terrain_benchmark::run(root,device,globe->captureViewPreparation(),[&](const auto& sim) {
        // Include queued Qt work, surface installation, actual draw/present and GPU completion.
        QCoreApplication::processEvents(QEventLoop::AllEvents,1);
        auto snapshot=sim.earthSurface();
        const bool switched=globe->surfaceSnapshot()!=snapshot;
        const auto start=std::chrono::steady_clock::now();
        if(switched) globe->bindSurface(snapshot,false);
        const auto bound=std::chrono::steady_clock::now();
        auto* camera=dynamic_cast<vsg::LookAt*>(view.context().camera()->viewMatrix.get());
        const auto pos=sim.physics()->snapshot()->bodies.at("survey").position;
        camera->center=simcore::geo::localToECEF(snapshot->anchor,{pos.x,0,pos.z});
        camera->eye=simcore::geo::localToECEF(snapshot->anchor,{pos.x,pos.y+3000,pos.z+2500});
        camera->up=simcore::geo::geoUp(snapshot->anchor.lat_deg,snapshot->anchor.lon_deg);
        if(orbital) {
            require(bool(snapshot->orbital),"orbital benchmark requires a native global catalog");
            // Cross Asia and Europe looking down from orbit, descend to the Alps,
            // then pan on the ground before climbing back to the published scene.
            const double t=double(frame%700);
            const double crossing=std::min(t/135.,1.);
            const double descent=std::clamp((t-135.)/135.,0.,1.);
            const double ascent=std::clamp((t-460.)/135.,0.,1.);
            const double away=crossing*(1.-std::clamp((t-595.)/105.,0.,1.));
            simcore::geo::GeoAnchor focus;
            focus.lat_deg=snapshot->anchor.lat_deg+((frame/700%2 ? 42. : 46.)-snapshot->anchor.lat_deg)*away;
            focus.lon_deg=snapshot->anchor.lon_deg+(8.-snapshot->anchor.lon_deg)*away;
            focus.lon_deg+=std::clamp((t-290.)/150.,0.,1.)*.12*away;
            const double range=18000000.*std::pow(650./18000000.,descent*(1.-ascent));
            double elevation=0;
            if(view.context().geoQuery()->groundElevation(focus.lat_deg,focus.lon_deg,elevation)) focus.alt_m=std::max(0.,elevation);
            const auto pose=simcore::geo::initialCamera(focus,range);
            camera->center=pose.center;camera->eye=pose.eye;camera->up=pose.up;
            ++frame;
        }
        view.context().setSimulationTime(simcore::toSeconds(sim.physics()->snapshot()->time));
        const auto prior=viewer->getFrameStamp()->frameCount;
        QElapsedTimer submitTimeout;
        submitTimeout.start();
        do {
            view.renderFrame();
            if(viewer->getFrameStamp()->frameCount>prior) break;
            QThread::msleep(1);
        } while(submitTimeout.elapsed()<2000);
        const auto submitted=std::chrono::steady_clock::now();
        require(viewer->getFrameStamp()->frameCount>prior,"viewport did not submit a frame within two seconds");
        const auto fence = viewer->waitForFences(0,5000000000ULL);
        if(fence != VK_SUCCESS) throw std::runtime_error("viewport completion fence VkResult="+std::to_string(int(fence)));
        if(orbital) {
            require(globe->surfaceSnapshot()==snapshot && sim.physics()->snapshot()->surface_revision==snapshot->revision,
                    "orbit camera replaced the authoritative terrain");
            if(auto observer=view.featureAs<RockyMapFeature>(EarthView::kId)->observerSnapshot()) {
                require(observer->orbital==snapshot->orbital && std::abs(observer->anchor.lon_deg-8.)<1.,
                        "observer used a different dataset or failed to recenter");
                observerKeys.insert(observer->declaration.at("tile").get<std::array<int,3>>());
                ++observerFrames;
            }
        }
        if(switched && prior>2) {
            auto ms=[](auto d){return std::chrono::duration<double,std::milli>(d).count();};
            bindings.push_back(ms(bound-start));draws.push_back(ms(submitted-bound));
            completions.push_back(ms(std::chrono::steady_clock::now()-submitted));
        }
        require(globe->surfaceSnapshot()==snapshot,"viewport consumed different terrain");
    },orbital ? std::function<uint64_t()>([&]{
        auto observer=view.featureAs<RockyMapFeature>(EarthView::kId)->observerSnapshot();
        return observer ? observer->revision : 0;
    }) : std::function<uint64_t()>{}, orbital ? std::function<float()>([&] {
        auto* w=view.featureAs<RockyMapFeature>(EarthView::kId)->weather();
        require(w && w->clouds && w->ocean,"missing planet weather");
        require(std::abs(w->seconds-view.context().simulationTime())<1e-6,"planet weather clock drift");
        return w->detail;
    }) : std::function<float()>{});
    if(orbital) {
        require(observerKeys.size()>=3 && observerFrames>50,"cross-continent observer LOD handoff missing");
        std::cout<<"Orbital route frames="<<frame<<" resident observer frames="<<observerFrames<<" distinct observer windows="<<observerKeys.size()<<"\n";
    }
    auto p95=[](auto& samples){std::sort(samples.begin(),samples.end());return samples.at(size_t(std::ceil(samples.size()*.95))-1);};
    std::cout<<"Native switch stages p95_ms bind="<<p95(bindings)<<" through_present="<<p95(draws)<<" fence="<<p95(completions)<<"\n";
}
void nativeCapture(const QString& path, bool voxel,bool tiled,bool volume,bool orbit=false,const std::string& preset="earth_display",bool weatherCapture=false,bool lightCapture=false,bool cloudCapture=false,bool descentCapture=false,bool viewpointsCapture=false) {
    using namespace vsgraysim::viewport3d;
    require(QGuiApplication::platformName()==QStringLiteral("xcb") || QGuiApplication::platformName()==QStringLiteral("offscreen"),
            "--native-capture requires a native X11 display or QT_QPA_PLATFORM=offscreen (headless Vulkan)");
    NativeDeadline deadline;
    Viewport3DView view;view.resize(960,640);view.setWindowTitle(QStringLiteral("Earth native acceptance"));
    bool ready=false;int frames=0;
    QObject::connect(&view,&Viewport3DView::vsgReady,&view,[&]{ready=true;});
    QObject::connect(&view,&Viewport3DView::frameTick,&view,[&](const FrameTick&){++frames;});
    auto config=ViewportConfig::fromPreset(preset);
    if(volume || tiled) {
        auto map=volume && !std::getenv("VSGRAYSIM_BENCH_EARTH_SCENE") ?
            std::filesystem::absolute("config/earth/native-volume.map.json").string() :
            terrain_benchmark::scenario().at("earth").at("map").get<std::string>();
        config.add(EarthView::kId,{{"map_json",map},{"view_height",1400.}});
    }
    if(voxel) config.add(EarthView::kId,{{"map_json",std::filesystem::absolute("config/earth/voxel-terraces.map.json").string()},{"view_height",550.}});
    view.applyConfig(config);
    view.show();
    QElapsedTimer waiting;waiting.start();
    while(!ready&&waiting.elapsed()<45000)pump(10);
    require(ready&&view.isReady(),"native Earth viewport did not emit vsgReady within 45 seconds");
    auto* globe=view.featureAs<RockyMapFeature>("rocky_map");
    require(globe,"earth_display did not install the shared Earth feature");
    const auto snapshot=globe->surfaceSnapshot();
    if(volume) require(snapshot &&
            snapshot->occupiedGeodetic(snapshot->anchor.lat_deg,snapshot->anchor.lon_deg,0).has_value(),"native volume view did not load independently");
    if(tiled || volume) require(snapshot && snapshot->resident_tiles==9 && !snapshot->imagery_rgba.empty(), "native view did not bind tiled DEM imagery");
    if(voxel) require(snapshot && snapshot->backend()==vsgraysim::earth::EarthBackend::Voxel && snapshot->sampleLocal(1,1).height==120, "native view did not bind voxel terraces");
    require(snapshot&&snapshot->revision&&snapshot->valid_samples&&!snapshot->indices().empty(),"native default Earth dataset is unavailable or has no valid triangles");
    if(lightCapture) {
        auto* sky=view.featureAs<SkyFeature>(SkyFeature::kId);
        auto* camera=dynamic_cast<vsg::LookAt*>(view.context().camera()->viewMatrix.get());
        view.context().setSimulationTime(0.);
        const auto capture=[&](const QString& name) {
            int first=frames; waiting.restart();
            while(frames-first<20 && waiting.elapsed()<5000) {pump(10);view.renderFrame();}
            QImage image;waiting.restart();
            while(image.isNull() && waiting.elapsed()<3000) {pump(50);image=view.grabFrame();}
            require(!image.isNull() && image.save(path+"-"+name+".png"),"celestial capture failed");
            return image;
        };
        auto focus=snapshot->anchor;focus.alt_m=0;
        for(auto [name,hour] : {std::pair{"day",4.},{"dusk",10.},{"night",16.}}) {
            view.configureFeature(SkyFeature::kId,{{"year",2026},{"month",9},{"day",26},{"hours_utc",hour}});
            auto pose=simcore::geo::initialCamera(focus,18000000.);
            camera->eye=pose.eye;camera->center=pose.center;camera->up=pose.up;
            capture(name);
        }
        auto pose=simcore::geo::initialCamera(focus,500000.);
        camera->eye=pose.eye;
        auto observer=focus;observer.alt_m=500000.;
        const auto model=simcore::geo::makeEnuToWorldMatrix(observer);
        auto* perspective=dynamic_cast<vsg::Perspective*>(view.context().camera()->projectionMatrix.get());
        perspective->fieldOfViewY=1.6;
        for(auto name : {"sun","moon","quarter"}) {
            const bool sun=std::string_view(name)=="sun";
            const bool quarter=std::string_view(name)=="quarter";
            const int month=quarter?10:9,day=quarter?4:26;
            const double hours=sun?4.:(quarter?0.:16.);
            view.configureFeature(SkyFeature::kId,{{"year",2026},{"month",month},{"day",day},{"hours_utc",hours}});
            sky->sunProvider()->syncDateTime(2026,month,day,hours);
            rockyenv::EnvSunInfo body;float phase;
            require(sun ? sky->sunProvider()->sunInfo(model,body) : sky->sunProvider()->moonInfo(model,body,phase),"celestial ephemeris unavailable");
            camera->eye=pose.eye;
            camera->center=camera->eye+vsg::dvec3(body.dirECEF)*1e7;
            camera->up=simcore::geo::geoUp(focus.lat_deg,focus.lon_deg);
            auto image=capture(name).convertToFormat(QImage::Format_RGB32);
            int litPixels=0;
            for(int y=0;y<image.height();++y) for(int x=0;x<image.width();++x)
                litPixels+=qGray(image.pixel(x,y))>80;
            require(litPixels>100,"celestial disc invisible outside atmosphere");
            std::cout<<name<<" bright_pixels="<<litPixels<<"\n";
        }
        return;
    }
    if (cloudCapture) {
        auto* camera=dynamic_cast<vsg::LookAt*>(view.context().camera()->viewMatrix.get());
        require(camera && view.featureAs<CloudFeature>(CloudFeature::kId),"voxel cloud capture requires the shared cloud feature");
        // Isolate volumetric weather from the separate ocean stage while
        // comparing cloud optical depth at different camera heights.
        if(!descentCapture)view.setFeatureEnabled(OceanFeature::kId,false);
        view.context().setSimulationTime(1234.5);
        for(int i=0;i<4;++i){pump(20);view.renderFrame();}
        const auto* weather=globe->weather();
        require(weather && weather->clouds && weather->cloudHeight>weather->cloudBase,"native volume weather unavailable");
        auto target=snapshot->anchor;target.alt_m=0;
        float best=-1,bestScore=10;
        for(double lat=20;lat<=30;lat+=.5)for(double lon=115;lon<=130;lon+=.5) {
            auto value=vsgraysim::earth::cloudFraction(*weather,simcore::geo::geoUp(lat,lon));
            const float density=descentCapture ? vsgraysim::earth::cloudDensity(*weather,
                simcore::geo::geodeticToECEF(lat,lon,
                    weather->cloudBase+.45*(weather->cloudHeight-weather->cloudBase))) : 0.f;
            const float score=descentCapture ?
                18.f*std::abs(density-.0025f)+.3f*std::abs(value-.40f) : std::abs(value-.68f);
            if(value>.30f && (!descentCapture || density>.0002f) && score<bestScore){bestScore=score;best=value;target.lat_deg=lat;target.lon_deg=lon;}
        }
        require(best>.25f,"no dense three-dimensional cloud column in validation area");
        std::cout<<"cloud capture lat="<<target.lat_deg<<" lon="<<target.lon_deg
                 <<" fraction="<<best<<" mid_density="
                 <<vsgraysim::earth::cloudDensity(*weather,simcore::geo::geodeticToECEF(
                       target.lat_deg,target.lon_deg,
                       weather->cloudBase+.45*(weather->cloudHeight-weather->cloudBase)))
                 <<" base="<<weather->cloudBase<<" top="<<weather->cloudHeight<<"\n";
        if(viewpointsCapture) {
            // Six fixed camera heights x three times of day, at the densest
            // resolved cloud column. Orbit/high look down through the column,
            // cloud_top straddles the top, cloud_inside is inside the volume,
            // cloud_base sits below the base looking up, ground looks across.
            const auto up=simcore::geo::geoUp(target.lat_deg,target.lon_deg);
            const auto east=simcore::geo::geoEast(target.lat_deg,target.lon_deg);
            const double cloudMid=.5*(weather->cloudBase+weather->cloudHeight);
            const auto cloudPoint=simcore::geo::geodeticToECEF(target.lat_deg,target.lon_deg,cloudMid);
            auto* sky=view.featureAs<SkyFeature>(SkyFeature::kId);
            for(auto [tname,hour] : {std::pair{"noon",4.},{"dusk",10.},{"night",16.}}) {
                if(sky)view.configureFeature(SkyFeature::kId,{{"year",2026},{"month",9},{"day",26},{"hours_utc",hour}});
                for(auto [vname,altitude,lookUp] : {std::tuple{"orbit",300000.,false},
                                                    {"high",30000.,false},
                                                    {"cloud_top",double(weather->cloudHeight+800.),false},
                                                    {"cloud_inside",cloudMid,true},
                                                    {"cloud_base",std::max(120.,double(weather->cloudBase)-300.),true},
                                                    {"ground",30.,true}}) {
                    auto focus=target;focus.alt_m=0;
                    auto pose=simcore::geo::initialCamera(focus,altitude);
                    camera->eye=pose.eye;
                    camera->up=up;
                    camera->center=lookUp ? cloudPoint : pose.center;
                    const int before=frames;QElapsedTimer timer;timer.start();
                    while(frames-before<16 && timer.elapsed()<6000){pump(10);view.renderFrame();}
                    QImage image;timer.restart();
                    while(image.isNull() && timer.elapsed()<3000){pump(30);image=view.grabFrame();}
                    const auto filename=path+QString("-%1-%2.png").arg(tname).arg(vname);
                    require(!image.isNull() && image.save(filename),"cloud viewpoint screenshot failed");
                    // Log the pixel statistics that actually describe cloud
                    // realism: brightness spread and sky/cloud contrast.
                    const auto rgb=image.convertToFormat(QImage::Format_RGB32);
                    long sum=0,sum2=0;int bright=0,dark=0;
                    for(int y=0;y<rgb.height();++y)for(int x=0;x<rgb.width();++x){
                        const int l=qGray(rgb.pixel(x,y));sum+=l;sum2+=l*l;
                        if(l>150)++bright;if(l<40)++dark;
                    }
                    const double n=double(rgb.width())*rgb.height();
                    const double mean=sum/n,sd=std::sqrt(std::max(0.,sum2/n-mean*mean));
                    std::cout<<"cloud_view "<<tname<<"/"<<vname<<" alt="<<altitude
                             <<" mean="<<int(mean)<<" sd="<<int(sd)<<" bright="<<int(100.*bright/n)
                             <<"% dark="<<int(100.*dark/n)<<"% file="<<filename.toStdString()<<"\n";
                }
            }
            return;
        }
        if(descentCapture) {
            constexpr int steps=97;
            int insideSamples=0,saved=0;float maximumRouteDensity=0.f;
            std::vector<double> frameTimes;
            const auto up=simcore::geo::geoUp(target.lat_deg,target.lon_deg);
            const auto east=simcore::geo::geoEast(target.lat_deg,target.lon_deg);
            for(int i=0;i<steps;++i) {
                const double progress=double(i)/(steps-1);
                const double altitude=std::exp(std::log(16000000.)+
                    (std::log(120.)-std::log(16000000.))*progress);
                auto focus=target;
                focus.lon_deg+=2.*std::clamp((altitude-100000.)/16000000.,0.,1.);
                auto pose=simcore::geo::initialCamera(focus,altitude);
                camera->eye=pose.eye;camera->center=pose.center;camera->up=pose.up;
                const double approach=std::clamp((18000.-altitude)/
                    (18000.-weather->cloudHeight),0.,1.);
                const double penetration=std::clamp((weather->cloudHeight-altitude)/
                    (weather->cloudHeight-weather->cloudBase),0.,1.);
                const double tilt=.92*approach+.18*penetration;
                if(tilt>0.) {
                    camera->center=camera->eye+vsg::normalize(-up*(1.-1.2*tilt)+east*(.85*tilt))*10000.;
                    camera->up=vsg::normalize(pose.up*(1.-tilt)+up*tilt);
                }
                const auto before=frames;
                QElapsedTimer timer;timer.start();
                while(frames==before && timer.elapsed()<3000){pump(8);view.renderFrame();}
                require(frames>before,"cloud descent viewport stopped submitting frames");
                require(view.context().viewer()->waitForFences(0,5000000000ULL)==VK_SUCCESS,
                        "cloud descent GPU frame did not complete");
                frameTimes.push_back(timer.nsecsElapsed()/1e6);
                if(altitude>weather->cloudBase && altitude<weather->cloudHeight) {
                    const float routeDensity=vsgraysim::earth::cloudDensity(*weather,camera->eye);
                    maximumRouteDensity=std::max(maximumRouteDensity,routeDensity);
                    if(routeDensity>.05f)++insideSamples;
                }
                if(i%8==0 || i==steps-1) {
                    QImage image;timer.restart();
                    while(image.isNull() && timer.elapsed()<3000){pump(20);image=view.grabFrame();}
                    const auto filename=path+QString("-%1.png").arg(i,3,10,QChar('0'));
                    require(!image.isNull() && image.save(filename),"cloud descent screenshot failed");
                    ++saved;
                    std::cout<<"cloud descent frame="<<i<<" altitude_m="<<altitude
                             <<" image="<<filename.toStdString()<<"\n";
                }
            }
            std::cout<<"cloud descent maximum_route_density="<<maximumRouteDensity<<"\n";
            require(insideSamples>1 && saved>=13,"cloud descent did not cross a resolved volume");
            std::sort(frameTimes.begin(),frameTimes.end());
            const double p95=frameTimes[size_t(std::ceil(frameTimes.size()*.95))-1];
            std::cout<<"cloud descent completed frames="<<steps<<" inside_samples="<<insideSamples
                     <<" render_fence_p95_ms="<<p95<<" max_ms="<<frameTimes.back()<<"\n";
            // After the continuous descent, inspect the cloud wall from the
            // clearest nearby column. A vertical route through a cloud is
            // necessarily foggy and cannot by itself reveal cloud parallax.
            auto vantage=target;float clearest=1.f;
            // Stay in the committed sparse-cloud workspace while moving far
            // enough to expose side parallax. A 0.12 degree jump changed the
            // workspace itself and compared a different cloud revision.
            for(double dlat=-.018;dlat<=.018;dlat+=.006)
                for(double dlon=-.018;dlon<=.018;dlon+=.006) {
                    if(std::abs(dlat)+std::abs(dlon)<.008)continue;
                    const float fraction=vsgraysim::earth::cloudFraction(*weather,
                        simcore::geo::geoUp(target.lat_deg+dlat,target.lon_deg+dlon));
                    if(fraction<clearest) {clearest=fraction;vantage.lat_deg=target.lat_deg+dlat;vantage.lon_deg=target.lon_deg+dlon;}
                }
            const auto cloudPoint=simcore::geo::geodeticToECEF(target.lat_deg,target.lon_deg,
                weather->cloudBase+.55*(weather->cloudHeight-weather->cloudBase));
            for(auto [name,altitude] : {std::pair{"side_above",6000.},
                                        {"side_below",std::max(100.,double(weather->cloudBase)-150.)}}) {
                auto pose=simcore::geo::initialCamera(vantage,altitude);
                camera->eye=pose.eye;
                camera->center=cloudPoint;
                camera->up=simcore::geo::geoUp(vantage.lat_deg,vantage.lon_deg);
                const int before=frames;QElapsedTimer timer;timer.start();
                while(frames==before && timer.elapsed()<3000){pump(8);view.renderFrame();}
                require(frames>before && view.context().viewer()->waitForFences(0,5000000000ULL)==VK_SUCCESS,
                        "cloud side probe GPU frame did not complete");
                QImage image;timer.restart();
                while(image.isNull() && timer.elapsed()<3000){pump(20);image=view.grabFrame();}
                require(!image.isNull() && image.save(path+"-"+name+".png"),"cloud side probe screenshot failed");
            }
            std::cout<<"cloud side vantage lat="<<vantage.lat_deg<<" lon="<<vantage.lon_deg
                     <<" fraction="<<clearest<<"\n";
            return;
        }
        const auto capture=[&](const QString& label) {
            int first=frames;QElapsedTimer timer;timer.start();
            while(frames-first<12 && timer.elapsed()<5000){pump(10);view.renderFrame();}
            QImage image;timer.restart();
            while(image.isNull() && timer.elapsed()<3000){pump(50);image=view.grabFrame();}
            require(!image.isNull() && image.save(path+"-"+label+".png"),"voxel cloud altitude screenshot failed");
            return image.convertToFormat(QImage::Format_RGB32);
        };
        for(auto [name,altitude] : {std::pair{"below",double(std::max(100.f,weather->cloudBase-250.f))},
                                    {"inside",double((weather->cloudBase+weather->cloudHeight)*.5f)},
                                    {"above",double(weather->cloudHeight+2000.f)},
                                    {"high",15000.},{"orbit",16000000.}}) {
            auto pose=simcore::geo::initialCamera(target,altitude);
            camera->eye=pose.eye;camera->center=pose.center;camera->up=pose.up;
            if(std::string_view(name)=="below" || std::string_view(name)=="inside") {
                auto up=simcore::geo::geoUp(target.lat_deg,target.lon_deg);
                auto east=simcore::geo::geoEast(target.lat_deg,target.lon_deg);
                camera->center=camera->eye+east*16000.+up*(std::string_view(name)=="below"?10000.:1200.);
                camera->up=up;
            }
            view.setFeatureEnabled(CloudFeature::kId,false);
            auto clear=capture(QString::fromUtf8(name)+"-clear");
            view.setFeatureEnabled(CloudFeature::kId,true);
            auto cloudy=capture(QString::fromUtf8(name)+"-cloud");
            int changed=0;
            int brightened=0;
            for(int y=80;y<560;++y)for(int x=100;x<860;++x) {
                const auto a=clear.pixel(x,y),b=cloudy.pixel(x,y);
                if(std::abs(qRed(a)-qRed(b))+std::abs(qGreen(a)-qGreen(b))+
                   std::abs(qBlue(a)-qBlue(b))>24)++changed;
                if(qRed(b)+qGreen(b)+qBlue(b)>qRed(a)+qGreen(a)+qBlue(a)+80 &&
                   qRed(b)>55 && qGreen(b)>55 && qBlue(b)>55)++brightened;
            }
            require(changed>1000,"cloud volume made no visible contribution at this altitude");
            if(std::string_view(name)=="orbit")
                require(brightened>5000,"orbital cloud depth failed against the globe surface");
            std::cout<<"cloud altitude "<<name<<" metres="<<altitude<<" changed_pixels="<<changed
                     <<" brightened_pixels="<<brightened<<"\n";
        }
        return;
    }
    if (weatherCapture) {
        const bool clearWeather=std::getenv("VSGRAYSIM_CAPTURE_CLEAR")!=nullptr;
        if(clearWeather)view.setFeatureEnabled(CloudFeature::kId,false);
        for(int i=0;i<3;++i) {pump(20);view.renderFrame();}
        struct InspectShadowMaps : vsg::Visitor {
            vsg::Camera* camera; unsigned maps=0;
            explicit InspectShadowMaps(vsg::Camera* value):camera(value){}
            void apply(vsg::Node& node) override { node.traverse(*this); }
            void apply(vsg::View& view) override {
                if(view.camera.get()==camera && view.viewDependentState)
                    maps=view.viewDependentState->shadowMaps.size();
            }
        } inspect(view.context().camera());
        for(const auto& task:view.context().viewer()->recordAndSubmitTasks)
            for(const auto& graph:task->commandGraphs) graph->accept(inspect);
        if(std::getenv("VSGRAYSIM_DUMP_PIPELINES")) {
            struct Dump : vsg::Visitor {
                uint32_t device,view=0;
                explicit Dump(uint32_t id):device(id){}
                void apply(vsg::Node& n) override {n.traverse(*this);}
                void apply(vsg::View& n) override {view=n.viewID;n.traverse(*this);}
                void apply(vsg::StateGroup& n) override {
                    for(auto& c:n.stateCommands) {
                        if(auto p=c.cast<vsg::BindGraphicsPipeline>()) {
                            std::cout<<"PIPE "<<p->pipeline->validated_vk(view)<<" layout "<<p->pipeline->layout->vk(device)<<" ranges";
                            for(auto r:p->pipeline->layout->pushConstantRanges)std::cout<<" "<<r.stageFlags<<"/"<<r.offset<<"/"<<r.size;
                            std::cout<<" source "<<p->pipeline->stages.front()->module->source.substr(0,80)<<"\n";
                        }
                        if(auto b=c.cast<vsg::BindDescriptorSet>())std::cout<<"SET "<<b->firstSet<<" layout "<<b->layout->vk(device)<<"\n";
                    }
                    n.traverse(*this);
                }
            } dump(view.context().window()->getOrCreateDevice()->deviceID);
            for(const auto& task:view.context().viewer()->recordAndSubmitTasks)
                for(const auto& graph:task->commandGraphs)graph->accept(dump);
        }
        require(inspect.maps>=3,"solar cascades or lunar shadow map missing from the actual view");

        auto* camera=dynamic_cast<vsg::LookAt*>(view.context().camera()->viewMatrix.get());
        auto coast=snapshot->anchor; coast.lat_deg=25.35; coast.lon_deg=122.2; coast.alt_m=0;
        view.context().setSimulationTime(1234.5);
        for(auto [name,altitude] : {std::pair{"orbit",16000000.},{"overlap",10000.},{"surface",950.}}) {
            auto pose=simcore::geo::initialCamera(coast,altitude);
            camera->eye=pose.eye; camera->center=pose.center; camera->up=pose.up;
            int first=frames;
            waiting.restart();
            while(frames-first<25 && waiting.elapsed()<5000) { pump(10); view.renderFrame(); }
            auto* w=globe->weather();
            require(w && w->seconds==1234.5 && std::abs(w->detail-vsgraysim::earth::localWeatherDetail(altitude))<.001,
                    "weather altitude or frozen time mismatch");
            require(w->ocean && w->clouds!=clearWeather,"incomplete planet weather stack");
            if(altitude<20000) require(bool(globe->observerSnapshot()),"coastal observer snapshot missing");
            QImage image;waiting.restart();
            while(image.isNull() && waiting.elapsed()<3000) { pump(50); image=view.grabFrame(); }
            require(!image.isNull() && image.save(path+"-"+name+".png"),"weather capture failed");
            std::cout<<preset<<" "<<name<<" near="<<w->detail<<" t="<<w->seconds
                     <<" cloud_base="<<w->cloudBase<<" cloud_top="<<w->cloudHeight
                     <<" cloud_fraction="<<vsgraysim::earth::cloudFraction(*w,simcore::geo::geoUp(coast.lat_deg,coast.lon_deg))
                     <<" revision="<<snapshot->revision<<"\n";
        }
        return;
    }
    if(orbit) {
        auto* camera=dynamic_cast<vsg::LookAt*>(view.context().camera()->viewMatrix.get());
        auto send=[&](Qt::Key key) {
            QKeyEvent event(QEvent::KeyPress,key,Qt::NoModifier);
            QApplication::sendEvent(view.context().widget(),&event);
        };
        send(Qt::Key_Home);
        require(vsg::length(camera->eye-camera->center)>1.e7,"Home did not reach orbit");
        send(Qt::Key_End);
        require(vsg::length(camera->eye-camera->center)<1.e6,"End did not return to the working surface");
        send(Qt::Key_Home);
        const auto side=simcore::geo::geoEast(snapshot->anchor.lat_deg,snapshot->anchor.lon_deg);
        const auto direction=vsg::normalize(camera->center-camera->eye+side*2200000.);
        double lat,lon,alt;
        require(view.context().geoQuery()->intersectRayGeo(camera->eye,direction,lat,lon,alt) &&
                std::abs(std::remainder(lon-snapshot->anchor.lon_deg,360.))<90 && std::abs(alt)<16000,
                "orbital picking missed the visible hemisphere");
    }
    for(int frame=0;frame<24;++frame) {
        if((tiled || volume) && frame==8) {
            auto next=vsgraysim::earth::EarthDataService::selectTiles(snapshot,snapshot->anchor.lat_deg,snapshot->anchor.lon_deg,snapshot->declaration.at("initial_lod").get<int>()-1);
            globe->bindSurface(next,false);
            require(next!=snapshot && globe->surfaceSnapshot()==next,"viewport failed to switch tile LOD");
        }
        if((tiled || volume) && frame==16) globe->bindSurface(snapshot,false);
        pump(10);view.renderFrame();
    }
    require(frames==24&&view.isReady(),"native Earth viewport did not complete 24 feature/render ticks");
    require(globe->surfaceSnapshot()==snapshot,"native frame loop replaced its pinned Earth snapshot");
    // grabFrame deliberately throttles captures shortly after a presentation.
    // Wait for that interval, retaining a bounded retry for X11 exposure.
    QImage capture;waiting.restart();
    while(capture.isNull()&&waiting.elapsed()<3000){pump(50);capture=view.grabFrame();}
    require(!capture.isNull()&&capture.width()>=320&&capture.height()>=240,"native Earth framebuffer capture is empty or undersized");
    require(QDir().mkpath(QFileInfo(path).absolutePath())&&capture.save(path,"PNG"),"native Earth screenshot could not be saved");
    const auto pixels=capture.convertToFormat(QImage::Format_RGB32);
    std::array<bool,4096> colors{};int distinct=0,minLuma=255,maxLuma=0;
    // Ignore window edges so decorations cannot make a blank viewport pass.
    for(int y=pixels.height()/10;y<pixels.height()*9/10;y+=2){
        const auto* row=reinterpret_cast<const QRgb*>(pixels.constScanLine(y));
        for(int x=pixels.width()/10;x<pixels.width()*9/10;x+=2){
            const int red=qRed(row[x]),green=qGreen(row[x]),blue=qBlue(row[x]);
            const int color=((red>>4)<<8)|((green>>4)<<4)|(blue>>4);if(!colors[color]){colors[color]=true;++distinct;}
            const int luma=(54*red+183*green+19*blue)/256;minLuma=std::min(minLuma,luma);maxLuma=std::max(maxLuma,luma);
        }
    }
    if(orbit) {
        require(snapshot->orbital && qGray(pixels.pixel(pixels.width()/2,pixels.height()/2))>12 &&
                qGray(pixels.pixel(pixels.width()/8,pixels.height()/8))<12,"orbital screenshot missing Earth disk or space");
    }
    require(distinct>=8&&maxLuma-minLuma>=12,"native Earth screenshot is blank or effectively monochrome");
    std::cout<<"PASS: native "<<preset<<" frames="<<frames<<" revision="<<snapshot->revision<<" valid="<<snapshot->valid_samples
             <<" triangles="<<snapshot->indices().size()/3<<" source="<<snapshot->source<<" colors="<<distinct<<" capture="<<path.toStdString()<<'\n';
    view.hide();pump(20);
}
}
void topicContracts(const QString& root){
    namespace fs=std::filesystem;const fs::path directory=root.toStdString();nlohmann::json scene={{"format","voxel-scene-v1"},{"geo_anchor",{{"lat",25.22},{"lon",121.8},{"alt",19.8}}},{"utc_origin",{{"year",2026},{"month",9},{"day",10},{"hours_utc",4}}},{"objects",nlohmann::json::array()}};
    {std::ofstream file(directory/"scene.vscene.json");file<<scene.dump();}{std::ofstream file(directory/"map.json");file<<"{}";}
    nlohmann::json topic={{"format","earth-scene-topic-v1"},{"scene","scene.vscene.json"},{"earth_map","map.json"},{"clouds",{{"cover",.55}}},{"camera",{{"eye_m",{160,58,200}},{"target_m",{0,10,0}}}}};const auto path=directory/"scene.vtopic.json";{std::ofstream file(path);file<<topic.dump();}
    auto config=vsgraysim::viewport3d::ViewportConfig::fromTopicFile(path.string());bool cloud=false,runtime=false,map=false;for(const auto& entry:config.entries()){require(entry.id!="rocky_ocean","topic duplicated the authoritative scene ocean");if(entry.id=="rocky_cloud")cloud=entry.params.at("cover")==.55;if(entry.id=="rocky_map")map=entry.params.at("cloud_objects")==true&&entry.params.at("scene_context")==true;if(entry.id=="voxel_scene")runtime=entry.params.at("background_loading")==true&&entry.params.at("scene_json")==fs::weakly_canonical(directory/"scene.vscene.json").string();}
    require(cloud&&runtime&&map,"topic lost shared cloud/terrain/background-scene configuration");
    config.useWorkspaceGlobe();
    bool orbitalClouds=false;
    for(const auto& entry:config.entries()) {
        require(entry.id!="rocky_cloud","globe configured a second standalone cloud renderer");
        if(entry.id=="rocky_map") {
            const auto& settings=entry.params.at("orbital_clouds");
            orbitalClouds=settings.at("enabled")==true&&settings.at("cover")==.55;
        }
    }
    require(orbitalClouds,"globe did not preserve the topic's authored cloud settings");
    topic["earth"]["scene_context"]=false;
    {std::ofstream file(path);file<<topic.dump();}
    const auto offshore=vsgraysim::viewport3d::ViewportConfig::fromTopicFile(path.string());
    for(const auto& entry:offshore.entries())if(entry.id=="rocky_map")
        require(entry.params.at("scene_context")==false,"offshore topic lost its explicit global context exclusion");
    topic["unexpected"]=1;{std::ofstream file(path);file<<topic.dump();}bool rejected=false;try{vsgraysim::viewport3d::ViewportConfig::fromTopicFile(path.string());}catch(const std::exception&){rejected=true;}require(rejected,"unknown topic field was silently ignored");std::cout<<"PASS: unified scene topic paths, GPU cloud configuration, background staging and schema validation\n";
}
int main(int argc,char** argv){
    if(argc>1&&std::string_view(argv[1])=="--native-flight")return captureNativeEarth(argc-1,argv+1);
    QApplication application(argc,argv);QTemporaryDir root;
    if(std::getenv("VSGRAYSIM_GPU_DEBUG"))vsg::Logger::instance()->level=vsg::Logger::LOGGER_DEBUG;
    try{
        const auto arguments=application.arguments();if(arguments.size()==1)topicContracts(root.path());
        if(arguments.size()==3&&arguments[1]=="--native-roam")return roamNativeEarthArchive(arguments[2]);
        if(arguments.size()==2&&arguments[1]=="--topic-contracts"){topicContracts(root.path());return 0;}
        if(arguments.size()==5&&arguments[1]=="--published-cloud-capture") {
            captureNativeProject(arguments[2],arguments[3],arguments[4]);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--native-material-capture") {
            captureNativeProject(arguments[2],arguments[3],{},true);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--native-project-capture") {
            captureNativeProject(arguments[2],arguments[3]);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--native-hud-capture") {
            captureNativeFlightHud(arguments[2],arguments[3]);
            return 0;
        }
        if(arguments.size()==4&&(arguments[1]=="--solid-native-window-capture"||
           arguments[1]=="--solid-native-section-capture")){
            captureSolidWindow(arguments[2],arguments[3],arguments[1]=="--solid-native-section-capture");return 0;
        }
        if(arguments.size()==2&&arguments[1]=="--atlas-normals"){testAtlasNormals();return 0;}
        if(arguments.size()==3&&arguments[1]=="--aviation-fx-capture"){NativeDeadline deadline;runEarthAviationCapture(arguments[2]);return 0;}
        if(arguments.size()==3&&arguments[1]=="--aviation-video-frames"){NativeDeadline deadline(180);runEarthAviationCapture(arguments[2],true);return 0;}
        if(arguments.size()==3&&arguments[1]=="--aircraft-debris-capture"){NativeDeadline deadline;runEarthAircraftDebrisCapture(arguments[2]);return 0;}
        if(arguments.size()==3&&arguments[1]=="--aircraft-impact-capture"){NativeDeadline deadline(180);runEarthAircraftDebrisCapture(arguments[2],true);return 0;}
        if(arguments.size()==4&&arguments[1]=="--ah64-rotor-capture"){
            NativeDeadline deadline(180);runEarthAh64RotorCapture(arguments[2],arguments[3]);return 0;
        }
        if(arguments.size()>=4&&arguments.size()<=5&&arguments[1]=="--platform-motion-capture"){
            NativeDeadline deadline(180);
            // A shared asset directory can still be used for a compact capture command.
            if(arguments.size()==4)runEarthPlatformMotionCapture(arguments[2],arguments[3],arguments[2]);
            else runEarthPlatformMotionCapture(arguments[2],arguments[4],arguments[3]);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--published-platform-motion-capture"){
            NativeDeadline deadline(180);runEarthPublishedMotionCapture(arguments[2],arguments[3]);return 0;
        }
        if(arguments.size()==5&&(arguments[1]=="--formal-platform-motion-capture"||arguments[1]=="--formal-platform-motion-broker")){
            NativeDeadline deadline(180);runEarthFormalPlatformCapture(arguments[2],arguments[3],arguments[4],arguments[1]=="--formal-platform-motion-broker");return 0;
        }
        if(arguments.size()==3&&arguments[1]=="--vehicle-effects-capture"){
            NativeDeadline deadline;runEarthPlatformMotionCapture({},arguments[2],{},true);return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--m1a2-motion-capture"){
            NativeDeadline deadline;runEarthPlatformMotionCapture(arguments[2],arguments[3]);return 0;
        }
        if(arguments.size()==2&&arguments[1]=="--scene-detail-view") {
            runEarthDetailCapture({},true);return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-flight-capture") {
            NativeDeadline deadline;runEarthDetailCapture(arguments[2],false,EarthDetailRoute::Ascent);return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-cloud-pass-capture") {
            NativeDeadline deadline;runEarthDetailCapture(arguments[2],false,EarthDetailRoute::CloudPass);return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-cloud-wind-capture") {
            NativeDeadline deadline;runEarthDetailCapture(arguments[2],false,EarthDetailRoute::CloudWind);return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-cloud-edge-capture") {
            NativeDeadline deadline;runEarthDetailCapture(arguments[2],false,EarthDetailRoute::CloudWindEdge);return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-cloud-sea-flight-capture") {
            NativeDeadline deadline;runEarthDetailCapture(arguments[2],false,EarthDetailRoute::CloudSeaFlight);return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-sky-day-cycle-capture") {
            NativeDeadline deadline;
            runEarthDetailCapture(arguments[2],false,EarthDetailRoute::SkyDayCycle);
            return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-sky-light-timelapse") {
            NativeDeadline deadline;
            runEarthDetailCapture(arguments[2],false,EarthDetailRoute::SkyLightTimelapse);
            return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-sky-disc-capture") {
            NativeDeadline deadline;
            runEarthDetailCapture(arguments[2],false,EarthDetailRoute::SkyDiscDetail);
            return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-atmosphere-light-capture") {
            NativeDeadline deadline;
            runEarthDetailCapture(arguments[2],false,EarthDetailRoute::AtmosphereLight);
            return 0;
        }
        if(arguments.size()==3 && arguments[1]=="--scene-overcast-capture") {
            NativeDeadline deadline;
            runEarthDetailCapture(arguments[2],false,EarthDetailRoute::Overcast);
            return 0;
        }
        if((arguments.size()==3||arguments.size()==4) && arguments[1]=="--scene-cloud-object-wind-flight") {
            NativeDeadline deadline;
            runEarthDetailCapture(arguments[2],false,EarthDetailRoute::ObjectCloudWindFlight,
                                  CloudRegionWeather::Many,arguments.value(3));
            return 0;
        }
        if(arguments.size()==4 && arguments[1]=="--scene-cloud-object-capture") {
            require(arguments[3]=="objects"||arguments[3]=="voxels","cloud benchmark mode must be objects or voxels");
            const auto method=arguments[3]=="objects" ? EarthDetailRoute::ObjectCloudBenchmark :
                EarthDetailRoute::VoxelCloudBenchmark;
            NativeDeadline deadline;runEarthDetailCapture(arguments[2],false,method);return 0;
        }
        if(arguments.size()==4 && arguments[1]=="--scene-cloud-region-capture") {
            const auto name=arguments[3];
            require(name=="white"||name=="storm"||name=="sunset"||name=="many",
                    "cloud region weather must be white, storm, sunset or many");
            const auto weather=name=="storm" ? CloudRegionWeather::Storm :
                name=="sunset" ? CloudRegionWeather::Sunset :
                name=="many" ? CloudRegionWeather::Many : CloudRegionWeather::White;
            NativeDeadline deadline;runEarthDetailCapture(arguments[2],false,EarthDetailRoute::CloudRegion,weather);return 0;
        }
        if(arguments.size()==3&&arguments[1]=="--scene-detail-capture") {
            NativeDeadline deadline;runEarthDetailCapture(arguments[2],false);return 0;
        }
        if(arguments.size()==3&&arguments[1]=="--scene-terrain-region-capture") {
            NativeDeadline deadline;runEarthTerrainRegionCapture(arguments[2]);return 0;
        }
        if(arguments.size()==3&&arguments[1]=="--scene-terrain-hires-capture") {
            NativeDeadline deadline;runEarthTerrainRegionCapture(arguments[2],true);return 0;
        }
        if(arguments.size()==5&&arguments[1]=="--scene-urban-capture") {
            NativeDeadline deadline;runEarthUrbanCapture(arguments[2],arguments[3],arguments[4]);return 0;
        }
        if(arguments.size()==6&&arguments[1]=="--scene-street-capture") {
            NativeDeadline deadline;runEarthUrbanCapture(arguments[2],arguments[3],arguments[5],arguments[4]);return 0;
        }
        if(arguments.size()==5&&arguments[1]=="--scene-cluster-capture") {
            NativeDeadline deadline;runEarthUrbanCapture(arguments[2],arguments[2],arguments[4],arguments[3],true);return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--scene-spectral-sequence") {
            NativeDeadline deadline(1200);captureSpectralProject(arguments[2],arguments[3],false,true);return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--scene-spectral-motion") {
            NativeDeadline deadline(600);captureSpectralProject(arguments[2],arguments[3],true);return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--scene-spectral-capture") {
            NativeDeadline deadline;captureSpectralProject(arguments[2],arguments[3]);return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--equipment-capture"){NativeDeadline deadline;return vsgraysim::gui::display::runVoxelEquipmentWorkbench(QFileInfo(arguments[2]).absoluteFilePath(),QFileInfo(arguments[3]).absoluteFilePath());}
        if(arguments.size()==4&&arguments[1]=="--earth-g63-motion"){
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::G63Motion);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--earth-deck-takeoff"){
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::DeckTakeoff);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--earth-sonar-crossing"){
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::SonarCrossing);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--earth-diesel-propeller"){
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::DieselPropeller);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--earth-environment-motion"){
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::EnvironmentMotion);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--earth-marine-audio"){
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::MarineAudio);
            return 0;
        }
        if(arguments.size()==4&&(arguments[1]=="--scene-topic-capture"||arguments[1]=="--scene-topic-demo")){qputenv("VSGRAYSIM_SCENE_TOPIC",QFileInfo(arguments[2]).absoluteFilePath().toUtf8());NativeDeadline deadline;runEarthOceanCapture(arguments[3],arguments[1]=="--scene-topic-demo");return 0;}
        if(arguments.size()==3&&arguments[1]=="--scene-ocean-capture") {NativeDeadline deadline;runEarthOceanCapture(arguments[2]);return 0;}
        if(arguments.size()==3&&arguments[1]=="--radio-formal-capture") {NativeDeadline deadline(90);runRadioFormalCapture(arguments[2]);return 0;}
        if(arguments.size()==2&&arguments[1]=="--scene-ocean-demo") {runEarthOceanCapture({},true);return 0;}
        if(arguments.size()>=4&&arguments.size()<=6&&arguments[1]=="--earth-compare-model"){
            NativeDeadline deadline(180);
            bool valid=true;
            const double scale=arguments.size()>=5?arguments[4].toDouble(&valid):1.;
            require(valid&&scale>0.,"comparison assets require a positive metre scale");
            const int dimension=arguments.size()==6?arguments[5].toInt():180;
            runEarthTargetDestruction(arguments[3],dimension,arguments[2],scale);return 0;
        }
        if((arguments.size()==3||arguments.size()==4)&&arguments[1]=="--scene-target-destruction-capture") {
            NativeDeadline deadline;runEarthTargetDestruction(arguments[2],arguments.size()==4?arguments[3].toInt():512);return 0;
        }
        if (arguments.size()==4 && arguments[1]=="--scene-topic-still") {
            NativeDeadline deadline;
            runEarthTopicStillCapture(arguments[2], arguments[3]);
            return 0;
        }
        if (arguments.size()==4 && arguments[1]=="--scene-render-flight") {
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::RenderFlight);
            return 0;
        }
        if (arguments.size()==4 && arguments[1]=="--scene-sky-lighting-capture") {
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::SkyLighting);
            return 0;
        }
        if (arguments.size()==4 && arguments[1]=="--scene-local-lighting-capture") {
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::LocalLighting);
            return 0;
        }
        if (arguments.size()==4 && arguments[1]=="--scene-local-reflection-capture") {
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::LocalReflection);
            return 0;
        }
        if (arguments.size()==5 && arguments[1]=="--scene-material-capture") {
            NativeDeadline deadline(240);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::Material,arguments[4]);
            return 0;
        }
        if (arguments.size()==5 && arguments[1]=="--scene-lighting-parity") {
            NativeDeadline deadline(240);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::LightingParity,arguments[4]);
            return 0;
        }
        if (arguments.size()==4 && arguments[1]=="--scene-city-orbit") {
            NativeDeadline deadline(240);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::CityOrbit);
            return 0;
        }
        if (arguments.size()==5 && arguments[1]=="--scene-frame-resources") {
            NativeDeadline deadline(220);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::FrameResources,arguments[4]);
            return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--scene-environment-resources") {
            NativeDeadline deadline(120);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::EnvironmentResources);
            return 0;
        }
        if (arguments.size()==4&&arguments[1]=="--scene-shadow-attachments") {
            NativeDeadline deadline(120);
            runEarthShadowAttachments(arguments[2],arguments[3]);
            return 0;
        }
        if (arguments.size()==4&&arguments[1]=="--scene-local-lighting-attachments") {
            NativeDeadline deadline(120);
            runEarthLocalLightingAttachments(arguments[2],arguments[3]);
            return 0;
        }
        if (arguments.size()==4&&arguments[1]=="--scene-local-lighting-residency") {
            NativeDeadline deadline(450);
            runEarthLocalLightingResidency(arguments[2],arguments[3]);
            return 0;
        }
        if (arguments.size()==4&&arguments[1]=="--scene-device-pages") {
            NativeDeadline deadline(460);
            runEarthDevicePages(arguments[2],arguments[3]);
            return 0;
        }
        if (arguments.size()==4&&arguments[1]=="--scene-geometry-pages") {
            NativeDeadline deadline(180);
            runEarthGeometryPages(arguments[2],arguments[3]);
            return 0;
        }
        if (arguments.size()==4&&arguments[1]=="--scene-texture-pages") {
            NativeDeadline deadline(190);
            runEarthTexturePages(arguments[2],arguments[3]);
            return 0;
        }
        if (arguments.size()==4 && arguments[1]=="--scene-terrain-page-traverse") {
            NativeDeadline deadline;
            runEarthTopicStillCapture(arguments[2], arguments[3], EarthTopicCapture::TerrainTraverse);
            return 0;
        }
        if (arguments.size()==4 && arguments[1]=="--scene-terrain-collision-capture") {
            NativeDeadline deadline(180);
            runEarthTopicStillCapture(arguments[2],arguments[3],EarthTopicCapture::TerrainCollision);
            return 0;
        }
        if (arguments.size()==4 && arguments[1]=="--scene-thermal-capture") {
            NativeDeadline deadline;
            runEarthTopicStillCapture(arguments[2], arguments[3], EarthTopicCapture::Thermal);
            return 0;
        }
        if(arguments.size()==5&&arguments[1]=="--unified-scene-capture") {
            NativeDeadline deadline;runUnifiedEarth(arguments[3],arguments[4],arguments[2],false);return 0;
        }
        if(arguments.size()==4&&arguments[1]=="--unified-scene-view") {
            runUnifiedEarth(arguments[2],arguments[3],{},true);return 0;
        }
        if(arguments.size()==2 && (arguments[1]=="--native-stream-benchmark" || arguments[1]=="--orbital-stream-benchmark")) {
            nativeStreamBenchmark(root.path().toStdString(),arguments[1]=="--orbital-stream-benchmark");
            return 0;
        }
        if(arguments.size()==4 && (arguments[1]=="--orbital-capture" || arguments[1]=="--weather-capture" || arguments[1]=="--lighting-capture" || arguments[1]=="--cloud-volume-capture" || arguments[1]=="--cloud-descent-capture" || arguments[1]=="--cloud-viewpoints-capture")) {
            const auto preset=arguments[3].toStdString();
            require(preset=="earth_display" || preset=="scene_designer" || preset=="simulation_display","unknown Earth viewport");
            nativeCapture(arguments[2],false,false,true,true,preset,arguments[1]=="--weather-capture",arguments[1]=="--lighting-capture",arguments[1]=="--cloud-volume-capture" || arguments[1]=="--cloud-descent-capture" || arguments[1]=="--cloud-viewpoints-capture",arguments[1]=="--cloud-descent-capture",arguments[1]=="--cloud-viewpoints-capture");
            return 0;
        }
        require(arguments.size()==1||(arguments.size()==3&&(arguments[1]==QStringLiteral("--native-capture")||arguments[1]==QStringLiteral("--native-voxel-capture")||arguments[1]==QStringLiteral("--native-tiled-capture")||(arguments[1]==QStringLiteral("--native-volume-capture")||arguments[1]=="--orbital-capture"))&&!arguments[2].isEmpty()),"usage: sim_earth_gui_tests [--native-capture PATH]");
        require(root.isValid(),"Earth GUI fixture temporary directory unavailable");
        navigation();packageRoundtrip(root.path().toStdString());std::cout<<"PASS: geographic camera, distinct terrain types, rotated portable export, GUI/core revision and transactional handoff\n";
        if(arguments.size()==3)nativeCapture(arguments[2],arguments[1]==QStringLiteral("--native-voxel-capture"),arguments[1]==QStringLiteral("--native-tiled-capture"),arguments[1]==QStringLiteral("--native-volume-capture")||arguments[1]=="--orbital-capture",arguments[1]=="--orbital-capture");
        return 0;
    }
    catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';return 1;}
}
