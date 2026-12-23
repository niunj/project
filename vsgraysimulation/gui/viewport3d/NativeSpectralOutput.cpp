#include <rocky_env/NativeSensorPreview.h>
#include <simcore/NativeSensorCamera.h>
#include "NativeViewEnvironment.h"
#include "NativeSpectralOutput.h"
#include "ViewportConfig.h"
#undef slots
#include "../../src/earth/VoxelEquipmentEnvironment.h"
#include "../../src/earth/VoxelSensorMaterials.h"
#include <vsgraysim/adapters/NativeViewService.h>
#include <vsgraysim/render/NativeCloud.h>
#include <vsgraysim/earth/VoxelSceneSensors.h>
#include <vsgraysim/earth/VoxelOcean.h>
#include <vsgraysim/earth/VoxelExhaust.h>
#include <rocky_env/SpectralAtmosphere.h>
#include <rocky_env/SensorSky.h>
#include <QLabel>
#include <QEvent>
#include <QVariant>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <cmath>

namespace vsgraysim::viewport3d {
namespace {
using namespace rockyenv::sensor;
class SensorImage final : public QLabel {
public:
    explicit SensorImage(SpectralViewportHost& view):QLabel(&view.owner),view_(view) {
        setAlignment(Qt::AlignCenter); setStyleSheet("background:#080b10;color:white");
        setFocusPolicy(Qt::StrongFocus); setMouseTracking(true);
    }
protected:
    bool event(QEvent* e) override {
        switch(e->type()) {
        case QEvent::MouseButtonPress: case QEvent::MouseButtonRelease: case QEvent::MouseMove:
        case QEvent::Wheel: case QEvent::KeyPress: case QEvent::KeyRelease: {
            std::unique_ptr<QEvent> copy(e->clone());
            view_.forwardInput(copy.get());
            return copy->isAccepted();
        }
        default:return QLabel::event(e);
        }
    }
private:
    SpectralViewportHost& view_;
};
class SceneSpectralOutput final : public Viewport3DOutput {
public:
    SceneSpectralOutput(SpectralViewportHost host,const std::string& band):view_(std::move(host)),label_(new SensorImage(view_)) {
        profile_.band=BandSpec::make(band=="TV"?BandType::TV:band=="SWIR"?BandType::SWIR:band=="MWIR"?BandType::MWIR:BandType::LWIR);
        profile_.width=640; profile_.height=400;
        profile_.optics.psf_sigma_px=.45;
        profile_.visibleCamera.emplace();
        auto& camera=*profile_.visibleCamera;
        camera.monochrome=true; camera.lens.edgePsfSigmaPx=.8; camera.lens.diffraction=true;
        camera.lens.emissivity=.04; camera.readout.quantumEfficiency.fill(.62);
        camera.readout.darkElectronsPerSecond=35; camera.readout.photoResponseStdDev=.006;
        camera.readout.darkOffsetStdDevElectrons=1.8;
        profile_.detector.bits=14;
        if(band=="TV") {profile_.detector.pixel_pitch_um=4.8;profile_.detector.integration_ms=.065;profile_.detector.well_ke=54;camera.isp.displayGain=2;}
        else if(band=="SWIR") {profile_.detector.integration_ms=.2;profile_.detector.well_ke=1000;camera.isp.displayGain=2;}
        else if(band=="MWIR") {profile_.detector.integration_ms=4;camera.isp.displayGain=8;}
        else {profile_.detector.integration_ms=.2;camera.isp.displayGain=1.3;}
        profile_.detector.netd_mk=band=="MWIR"||band=="LWIR"?35:0;
        band_=band; nominalExposureMs_=profile_.detector.integration_ms; clock_.start();
    }
    void adoptResources(Viewport3DOutput& previous) override {
        auto* old=dynamic_cast<SceneSpectralOutput*>(&previous);
        if(!old||&old->view_.owner!=&view_.owner||!old->pipeline_)return;
        pipeline_=std::move(old->pipeline_);
        data_=std::move(old->data_);
        preparedWorld_=std::move(old->preparedWorld_);
        oceanTick_=old->oceanTick_;
        // Leave revision_ invalid until this band's camera is installed.
    }
    ~SceneSpectralOutput() override {
        view_.showOutput(nullptr);
        view_.cancelInteraction();
        delete label_;
    }
    void configure(const ViewportConfig& config) override {
        const auto width=profile_.width,height=profile_.height;
        for(const auto& entry:config.entries()) {
            if(entry.id=="voxel_scene"&&entry.params.contains("camera_local")) {
                const auto& camera=entry.params.at("camera_local");
                if(camera.contains("sensor_resolution")) {
                    const auto size=camera.at("sensor_resolution").get<std::array<uint32_t,2>>();
                    if(size[0]<128||size[1]<128||size[0]>2048||size[1]>2048||uint64_t(size[0])*size[1]>1048576)
                        throw std::invalid_argument("sensor preview resolution exceeds the 1 MP budget");
                    profile_.width=size[0];profile_.height=size[1];
                }
            }
        }
        settings_.apply(*environment_,config);
        // Weather-only edits invalidate the sky and cloud field at the
        // current tick, without republishing all meshes and the TLAS.
        if(profile_.width!=width||profile_.height!=height)revision_=UINT64_MAX;
        environmentTick_=environmentVersion_=UINT64_MAX;
    }
    void setEnabled(bool on) override {enabled_=on;if(!on)view_.showOutput(nullptr);}
    bool pendingWork() const override {return false;}
    bool canDeferCompatibilityScene() const override {return enabled_;}
    bool nativeWindow() const override {return enabled_;}
    Viewport3DOutputFrame render(bool capture) override {
        if(!enabled_)return {};
        const auto snapshot=view_.snapshot();
        if(!snapshot)return {};
        view_.showOutput(label_);
        QElapsedTimer wholeFrame;wholeFrame.start();
        try {
            earth::NativeEarthCamera camera;
            if(!view_.camera(camera))return {true,{},false};
            const auto& anchor=snapshot->anchor;
            const auto chart=render::nativeEarthChart({anchor.lat_deg,anchor.lon_deg,anchor.alt_m,anchor.heading_deg});
            const auto vector=[](const auto& v){return glm::dvec3(v[0],v[1],v[2]);};
            const auto position=vector(chart.toLocal(camera.eye));
            const auto eye=position;
            const auto forward=vector(chart.toLocal(camera.target))-position;
            const auto axis=vector(camera.up);
            const glm::dvec3 up{glm::dot(axis,vector(chart.east)),glm::dot(axis,vector(chart.up)),glm::dot(axis,vector(chart.south))};
            const double aspect=double(profile_.width)/profile_.height;
            const double fov=camera.verticalFovRadians*180./3.141592653589793;
            const double horizontal=2*std::atan(std::tan(camera.verticalFovRadians*.5)*aspect)*180/3.141592653589793;
            if(snapshot->ocean && eye.y<snapshot->ocean->surface(eye.x,eye.z,snapshot->timeSeconds()).height)
                throw std::runtime_error("水下视点需要折射传输链，当前预览支持水面上方");
            if(!pipeline_||revision_!=snapshot->contentRevision||(snapshot->ocean && oceanTick_!=snapshot->tick)||std::abs(horizontal-profile_.fov_deg)>.001) {
                rebuild(snapshot,horizontal);
            }
            std::vector<glm::dmat4> transforms;std::vector<bool> visible;
            for(const auto& instance:data_.instances) {
                transforms.push_back(instance.id=="__sensor_ocean"?glm::dmat4(1.):snapshot->objects.at(instance.id).pose(snapshot->tick,snapshot->fixedStep));
                visible.push_back(instance.visible);
            }
            pipeline_->setTransforms(transforms,visible);
            const auto aperture=simcore::sensorCamera(position,forward,up,camera.verticalFovRadians,aspect,.1,1e6);
            pipeline_->setSensorView(aperture.projection,aperture.view,eye,.1,1e6,fov,aspect);
            auto atmosphere=earth::sampleEquipmentAtmosphere(*snapshot,position,snapshot->timeSeconds(),30000,profile_.band);
            atmosphere.thermal_local_hour=std::fmod(snapshot->utcOrigin.at("hours_utc").get<double>()+
                snapshot->timeSeconds()*snapshot->utcOrigin.value("time_scale",1.)/3600.+snapshot->anchor.lon_deg/15.+24.,24.);
            atmosphere.thermal_scene_seconds=snapshot->timeSeconds();
            if(snapshot->weather.enabled) {
                atmosphere.thermal_air_delta_k=earth::surfaceAir(snapshot->weather,snapshot->timeSeconds(),900.)-293.15;
                atmosphere.thermal_wetness=snapshot->weather.surface(snapshot->timeSeconds()).wetness;
            }
            pipeline_->setEnv(atmosphere);
            if(environmentTick_!=snapshot->tick||environmentEye_!=eye||environmentVersion_!=snapshot->revision) {
                earth::NativeEarthViewRequest request{snapshot,snapshot->anchor,camera,false,false};
                const auto prepared=environment_->prepare(request);
                updateEnvironment(*snapshot,eye,atmosphere,prepared);
                glm::mat4 transform(1.f);std::vector<float> objects;
                if(const auto& clouds=prepared.view.clouds) {
                    const std::array axes{clouds->east,clouds->up,clouds->north};
                    for(int r=0;r<3;++r) {
                        for(int c=0;c<3;++c)transform[c][r]=axes[r][c];
                        transform[3][r]=-(axes[r][0]*clouds->origin[0]+axes[r][1]*clouds->origin[1]+axes[r][2]*clouds->origin[2]);
                    }
                    for(const auto* selected:earth::sensorClouds(*clouds,eye)) {
                        const auto& object=*selected;
                        objects.insert(objects.end(),object.centerAndDensity.begin(),object.centerAndDensity.end());
                        objects.insert(objects.end(),object.radiiAndReach.begin(),object.radiiAndReach.end());
                        objects.insert(objects.end(),{clouds->wind[0],object.stratiform,clouds->wind[2],object.ageSeconds});
                        objects.insert(objects.end(),object.shape.begin(),object.shape.end());
                    }
                }
                pipeline_->setNativeCloudField(&transform[0][0],objects.data(),objects.size()/16);
                environmentTick_=snapshot->tick;
                environmentVersion_=snapshot->revision;
                environmentEye_=eye;
            }
            if(snapshot->ocean) {
                std::vector<float> harmonics;
                for(const auto& h:snapshot->ocean->harmonics)harmonics.insert(harmonics.end(),{
                    float(h.amplitude),float(h.k),float(h.dx),float(h.dz),float(h.omega),float(h.phase)});
                pipeline_->setSceneOceanSpectrum(harmonics.data(),uint32_t(harmonics.size()/6),
                    float(snapshot->timeSeconds()),float(snapshot->ocean->windSpeed));
                std::vector<float> wakes;
                for(const auto& w:snapshot->ocean->wakes)wakes.insert(wakes.end(),{
                    float(w.x),float(w.z),float(w.birth),float(w.amplitude),float(w.width),
                    float(w.speed),float(w.lifetime),float(w.k)});
                pipeline_->setSceneOceanWakes(wakes.data(),uint32_t(wakes.size()/8));
                std::vector<float> foam;
                for(const auto& f:snapshot->ocean->foam)foam.insert(foam.end(),{
                    float(f.x),float(f.z),float(f.birth),float(f.length),float(f.width),float(f.dirX),float(f.dirZ),float(f.strength),
                    float(f.lifetime),float(f.seed%4096),0,0});
                pipeline_->setOceanFoam(foam.data(),uint32_t(foam.size()/12),float(snapshot->timeSeconds()),
                    float(snapshot->ocean->current.x),float(snapshot->ocean->current.z));
            }
            auto exhaust=earth::sampleVoxelExhaust(*snapshot);
            earth::sortOpticalMedia(exhaust,eye);
            pipeline_->setExhaustMedia(exhaust.empty()?nullptr:exhaust.front().data(),uint32_t(exhaust.size()));
            QElapsedTimer timer; timer.start();
            pipeline_->render(float(snapshot->tick&0xffffff));
            const double submissionMs=timer.nsecsElapsed()*1e-6;
            const auto gpuTimes=pipeline_->gpuStageMilliseconds();
            view_.owner.setProperty("spectralGpuStagesMs",QString::fromStdString(nlohmann::json(gpuTimes).dump()));
            pipeline_->read(ProductStage::Image,pixels_);
            const double readbackMs=timer.nsecsElapsed()*1e-6-submissionMs;
            image_=QImage(profile_.width,profile_.height,QImage::Format_RGB32);
            for(uint32_t y=0;y<profile_.height;++y) {
                auto* row=reinterpret_cast<QRgb*>(image_.scanLine(y));
                for(uint32_t x=0;x<profile_.width;++x) {
                    const auto value=pixels_[4*(y*profile_.width+x)];
                    if(!std::isfinite(value))throw std::runtime_error("nonfinite spectral image");
                    const int gray=std::lround(255*std::clamp(value,0.f,1.f));row[x]=qRgb(gray,gray,gray);
                }
            }
            const double frameMs=timer.nsecsElapsed()*1e-6;
            view_.owner.setProperty("spectralHostStagesMs",QString::fromStdString(nlohmann::json{
                submissionMs,readbackMs,frameMs-submissionMs-readbackMs}.dump()));
            view_.owner.setProperty("spectralFrameMs",frameMs);
            view_.owner.setProperty("spectralSceneTick",qulonglong(snapshot->tick));
            view_.owner.setProperty("spectralBand",QString::fromStdString(band_));
            label_->setPixmap(QPixmap::fromImage(image_).scaled(label_->size(),Qt::KeepAspectRatio,Qt::SmoothTransformation));
            view_.status("spectral_vulkan",QString::fromStdString(band_));
            view_.owner.setProperty("spectralTotalMs",wholeFrame.nsecsElapsed()*1e-6);
            if(capture&&view_.owner.property("spectralCaptureProducts").toBool()) {
                auto parameters=nlohmann::json::parse(view_.owner.property("spectralSensorParameters").toString().toStdString());
                std::array<float,4> bounds{};
                if(pipeline_->readWindow(bounds)) {
                    const auto& values=bounds;
                    parameters["window_low"]=values[0];parameters["window_high"]=values[1];
                    parameters["window_sample_count"]=values[2];
                    view_.owner.setProperty("spectralSensorParameters",QString::fromStdString(parameters.dump()));
                }
                view_.owner.setProperty("spectralLongRaw",QByteArray{});
                std::vector<float> values;
                if(pipeline_->readLongRaw(values)) {
                    view_.owner.setProperty("spectralLongRaw",QByteArray(reinterpret_cast<const char*>(values.data()),qsizetype(values.size()*sizeof(float))));
                }
                for(const auto& [stage,key]:{std::pair{ProductStage::Scene,"spectralP0"},std::pair{ProductStage::Raw,"spectralRaw"}}) {
                    pipeline_->read(stage,values);
                    view_.owner.setProperty(key,QByteArray(reinterpret_cast<const char*>(values.data()),qsizetype(values.size()*sizeof(float))));
                }
            }
            clock_.restart();return {true,capture?image_:QImage{},true};
        } catch(const std::exception& error) {
            image_=QImage();label_->setText(QString::fromUtf8(error.what()));
            view_.status("spectral_error",label_->text());return {true,{},false};
        }
    }
private:
    std::vector<float> pixels_; // reuse host storage; Native receiver retains mapped staging and completion timeline
    void rebuild(earth::VoxelSceneSnapshotPtr snapshot,double fov) {
        const bool sameWorld=pipeline_&&preparedWorld_.lock()==snapshot;
        profile_.fov_deg=fov;
        if(!sameWorld) {
            preparedWorld_.reset();
            data_=earth::makeVoxelSceneSensorData(snapshot);
            if(snapshot->ocean)appendOcean(*snapshot);
        }
        if(!lut_.build(profile_.band))throw std::runtime_error("spectral LUT failed");
        if(profile_.band.type==BandType::MWIR||profile_.band.type==BandType::LWIR) {
            profile_.detector.integration_ms=nominalExposureMs_;
            double hottest=340;
            const auto consider=[&](const nlohmann::json& material) {
                const auto response=material.value("thermal_response",nlohmann::json::object());
                hottest=std::max(hottest,material.value("temperature_k",293.15)+response.value("source_gain_k",0.)+response.value("solar_gain_k",0.));
            };
            for(const auto& [id,object]:snapshot->objects) {
                consider(object.material);
                if(object.sensorMaterials)for(const auto& material:object.sensorMaterials->palette())consider(material);
            }
            const auto exhaust=earth::sampleVoxelExhaust(*snapshot);
            for(const auto& medium:exhaust) {
                double radiance=0;
                const double step=(profile_.band.lambda_max-profile_.band.lambda_min)/6.;
                for(int i=0;i<6;++i) {
                    const double wavelength=profile_.band.lambda_min+(i+.5)*step;
                    radiance+=1.191042972e-16/(std::pow(wavelength,5)*std::expm1(.01438776877/(wavelength*medium[8])))*step;
                }
                const double opticalDepth=medium[12+int(profile_.band.type)]*(medium[7]+2*medium[3]);
                const double exitance=radiance*(-std::expm1(-opticalDepth))*3.141592653589793;
                double lo=340,hi=1500;
                for(int n=0;n<20;++n) {const double mid=(lo+hi)*.5;if(lut_.exitance(mid)<exitance)lo=mid;else hi=mid;}
                hottest=std::max(hottest,hi);
            }
            const bool hotScene=hottest>380;
            const double highK=hotScene?std::ceil(hottest/25)*25:340;
            profile_.detector.bits=hotScene?16:14;
            const auto signalAt=[&](double temperature) {
                const double radiance=(profile_.optics.transmission*lut_.exitance(temperature)+
                    profile_.visibleCamera->lens.emissivity*lut_.exitance(profile_.visibleCamera->lens.temperatureK))/3.141592653589793;
                const double energy=1.98644586e-25/(.5*(profile_.band.lambda_min+profile_.band.lambda_max));
                const double pitch=profile_.detector.pixel_pitch_um*1e-6;
                return radiance*.78539816339/std::pow(profile_.optics.f_number,2)*pitch*pitch*
                    profile_.detector.integration_ms*.001*.62/energy/(profile_.detector.well_ke*1000.);
            };
            auto& isp=profile_.visibleCamera->isp;
            // Exposure protects the physical RAW from hot-engine saturation.
            // The monotonic log curve is applied only after ADC, never to P0/RAW.
            if(hotScene) {
                profile_.detector.integration_ms*=std::min(1.,.8/signalAt(highK));
            }
            isp.windowLow=signalAt(180);isp.windowHigh=signalAt(highK);isp.displayGain=1;
            isp.logStrength=0;
            isp.gpuPercentileWindow=true;isp.histogramContrast=.40;
            // Preserve the short RAW hot range; a second independent detector
            // readout uses longer integration for background precision. Shared
            // focal snapshot: not sequential acquisition/motion HDR.
            isp.dualExposureRatio=hotScene?std::clamp(std::min(nominalExposureMs_/profile_.detector.integration_ms,
                .7/std::max(1e-12,signalAt(340))),1.,4096.):1.;
        }
        const auto& camera=*profile_.visibleCamera;
        const nlohmann::json parameters={{"band",band_},{"width",profile_.width},{"height",profile_.height},
            {"integration_ms",profile_.detector.integration_ms},{"bits",profile_.detector.bits},
            {"well_ke",profile_.detector.well_ke},{"pixel_pitch_um",profile_.detector.pixel_pitch_um},
            {"f_number",profile_.optics.f_number},{"window_low",camera.isp.windowLow},
            {"window_high",camera.isp.windowHigh},{"log_strength",camera.isp.logStrength},
            {"display_agc",camera.isp.gpuPercentileWindow?"GPU histogram percentiles 0.5 / 99.5; no local enhancement":"fixed"},
            {"dual_exposure_ratio",camera.isp.dualExposureRatio},{"histogram_contrast",camera.isp.histogramContrast},
            {"long_integration_ms",profile_.detector.integration_ms*camera.isp.dualExposureRatio},
            {"hdr_acquisition",camera.isp.dualExposureRatio>1?"two independent ADC readouts, frozen shared focal snapshot":"single exposure"}};
        view_.owner.setProperty("spectralSensorParameters",QString::fromStdString(parameters.dump()));
        if(!pipeline_)pipeline_=std::make_unique<NativeSensorPreview>();
        const bool reused=sameWorld&&pipeline_->rebindCamera(profile_);
        if(!reused)pipeline_->rebuild(profile_,data_.instances,data_.materials,data_.textures);
        preparedWorld_=snapshot;
        view_.owner.setProperty("spectralReusedGeometry",reused);
        pipeline_->setSpectralCloudReference(qEnvironmentVariableIntValue("VSGRAYSIM_SPECTRAL_REFERENCE_CLOUD")!=0);
        revision_=snapshot->contentRevision;environmentTick_=environmentVersion_=UINT64_MAX;
    }
    void updateEnvironment(const earth::VoxelSceneSnapshot& snapshot,const glm::dvec3& eye,
                           const EnvAnswer& environment,const earth::NativeEarthViewFrame& prepared) {
        auto* rt=pipeline_.get();
        const auto& weather=prepared.scene.weather;
        const SkyConditions sky{environment.sun_el_deg,environment.is_day,weather.visibilityM};
        const bool tv=profile_.band.type==BandType::TV;
        const uint32_t channels=tv?4:1;
        std::vector<float> skyPixels(256*128*channels);
        SpectralAtmosphere thermalSky;
        thermalSky.airK=snapshot.weather.enabled?snapshot.weather.sample(snapshot.timeSeconds()).temperature:293.15;
        double reference=0,sigma=0,sun=0;
        const bool thermal=profile_.band.type==BandType::MWIR||profile_.band.type==BandType::LWIR;
        if(!sampleSkyBand(sky,profile_.band.lambda_min,profile_.band.lambda_max,90,reference,sigma,sun))
            throw std::runtime_error("invalid spectral sky inputs");
        const auto B=[&](double temperature){return lut_.exitance(temperature)/3.141592653589793;};
        const auto& column=environment.spectral_path;
        if(column[0]) {
            thermalSky.extinctionPerM=earth::sampleColumn(column,-column[1],1000).first*.001;
            const auto upper=earth::sampleColumn(column,3000-column[1],1000).first*.001;
            thermalSky.scaleHeightM=3000./std::max(.1,std::log(thermalSky.extinctionPerM/std::max(1.e-12,upper)));
        }else if(thermal)thermalSky.calibrateZenith(reference,B);
        else thermalSky.extinctionPerM=std::max(0.,sigma)*.001;
        if(!tv)rt->setSpectralEnvironment(float(thermalSky.airK),float(thermalSky.lapseKPerM),
            float(thermalSky.extinctionPerM),float(thermalSky.scaleHeightM),.85f);
        view_.owner.setProperty("spectralEnvironmentParameters",QString::fromStdString(nlohmann::json{
            {"air_temperature_k",thermalSky.airK},{"lapse_k_per_m",thermalSky.lapseKPerM},
            {"air_extinction_per_m",thermalSky.extinctionPerM},{"scale_height_m",thermalSky.scaleHeightM},
            {"infrared_column",bool(column[0])},{"cloud_swir_albedo_assumed",.85},{"ocean_harmonics",snapshot.ocean?snapshot.ocean->harmonics.size():0},
            {"ocean_wakes",snapshot.ocean?snapshot.ocean->wakes.size():0}}.dump()));
        for(uint32_t y=0;y<128;++y) {
            std::array<float,4> radiance{};
            for(uint32_t c=0;c<(tv?3u:1u);++c) {
                const double lo=tv?(c==0?.38e-6:c==1?.50e-6:.59e-6):profile_.band.lambda_min;
                const double hi=tv?(c==0?.50e-6:c==1?.59e-6:.78e-6):profile_.band.lambda_max;
                double l=0,sigma=0,sun=0;
                if(!thermal && sampleSkyBand(sky,lo,hi,(y+.5)*90/128.,l,sigma,sun))radiance[c]=float(l);
                if(thermal) {
                    const double sine=std::sin((y+.5)*1.5707963267948966/128.);
                    const double origin=std::max(0.,eye.y);
                    if(!column[0])radiance[c]=float(thermalSky.radiance(origin,sine,B));
                    else {
                        double length=thermalSky.distanceToTop(origin,sine),trans=1.,sum=0.;
                        for(int i=0;i<16;++i){
                            double a=length*i*i/256.,b=length*(i+1)*(i+1)/256.;
                            double h=thermalSky.height(origin,sine,(a+b)*.5);
                            auto [od,fraction]=earth::sampleColumn(column,h,length);
                            double absorbed=-std::expm1(-od*(b-a)/std::clamp(length,15.625,256000.));
                            sum+=trans*absorbed*fraction*B(std::max(193.,thermalSky.airK-.0065*std::clamp(h+column[1],0.,11000.)));
                            trans*=1.-absorbed;
                        }
                        radiance[c]=float(sum);
                    }
                }
            }
            if(tv)radiance[3]=.0722f*radiance[0]+.7152f*radiance[1]+.2126f*radiance[2];
            for(uint32_t x=0;x<256;++x)for(uint32_t c=0;c<channels;++c)skyPixels[(y*256+x)*channels+c]=radiance[c];
        }
        rt->updateSkyMap(skyPixels);
        const float base=weather.cloudBaseM,top=weather.cloudTopM;
        const float cover=prepared.view.clouds?weather.cloudCover:0.f;
        const double wind=weather.windSpeedMps,angle=weather.windAzimuthDegrees*.0174532925199433;
        const float temperature=std::clamp(float(thermalSky.airK)-.0065f*base,210.f,310.f);
        rt->setCloudVolume(base,top,cover,1,std::sin(angle),std::cos(angle),wind,snapshot.timeSeconds(),
            lut_.exitance(temperature)/3.141592653589793,.8f,3);
    }
    void appendOcean(const earth::VoxelSceneSnapshot& snapshot) {
        const auto& water=*snapshot.ocean;
        constexpr uint32_t side=257;
        auto draw=std::make_shared<SensorMesh>();
        draw->positions.resize(side*side);
        draw->thermal.resize(side*side);
        draw->material.resize(side*side);
        const auto coord=[&](uint32_t i) {
            const double u=2.*i/(side-1)-1.;
            return std::copysign(2.*std::expm1(std::abs(u)*std::log1p(water.halfExtent/2.)),u);
        };
        const uint32_t material=data_.materials.size();
        RadarMaterial response;response.emissivity=.98f;response.eps_mwir=.98f;response.eps_lwir=.98f;
        response.rho_tv=.02f;response.rho_swir=.005f;response.dielectric_model=1;
        response.spec_strength=1;response.spec_roughness=.18f;data_.materials.push_back(response);
        for(uint32_t z=0;z<side;++z)for(uint32_t x=0;x<side;++x) {
            const uint32_t i=z*side+x;const double px=coord(x),pz=coord(z);
            draw->positions[i]={float(px),float(water.surface(px,pz,snapshot.timeSeconds()).height),float(pz)};
            draw->thermal[i]={float(water.temperature),.98f};draw->material[i]=material;
        }
        draw->indices.reserve((side-1)*(side-1)*6);
        for(uint32_t z=0;z<side-1;++z)for(uint32_t x=0;x<side-1;++x) {
            const uint32_t a=z*side+x;
            for(const auto index:{a,a+side,a+1,a+1,a+side,a+side+1})draw->indices.push_back(index);
        }
        data_.instances.push_back({"__sensor_ocean",draw,glm::dmat4(1.),true});oceanTick_=snapshot.tick;
    }
    NativeViewEnvironment settings_;

    std::unique_ptr<engine::IViewService> environment_=engine::createView();uint64_t environmentVersion_=UINT64_MAX;
    BandRadianceLut lut_;
    uint64_t environmentTick_=UINT64_MAX;glm::dvec3 environmentEye_;
    uint64_t oceanTick_=UINT64_MAX;
    SpectralViewportHost view_;SensorImage* label_;
    bool enabled_=true;uint64_t revision_=UINT64_MAX;
    double nominalExposureMs_=0;
    std::string band_;SensorProfile profile_;QImage image_;QElapsedTimer clock_;
    std::weak_ptr<const earth::VoxelSceneSnapshot> preparedWorld_;
    earth::VoxelSceneSensorData data_;
    std::unique_ptr<NativeSensorPreview> pipeline_;
};
}
std::unique_ptr<Viewport3DOutput> makeNativeSpectralOutput(SpectralViewportHost host,const std::string& band) {
    if(band!="TV"&&band!="SWIR"&&band!="MWIR"&&band!="LWIR")throw std::invalid_argument("invalid scene sensor band");
    return std::make_unique<SceneSpectralOutput>(std::move(host),band);
}
}
