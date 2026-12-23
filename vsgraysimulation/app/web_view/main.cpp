#include <vsgraysim/render/VulkanPlatform.h>
#include <vsgraysim/engine/VideoInterop.h>
#include <vsgraysim/render/ExternalDisplayBuffer.h>
#include <vsgraysim/engine/GpuViewGroup.h>
#include <vsgraysim/process/Mailbox.h>
#include <vsgraysim/engine/Project.h>
#include <vsgraysim/engine/SceneReadView.h>
#include <vsgraysim/earth/EarthDataService.h>
#include <vsgraysim/engine/OffscreenQueue.h>
#include <vsgraysim/engine/VideoEncoder.h>
#include <QFileSystemWatcher>
#include <cstdio>
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <vsgraysim/render/PublishedCloudVolume.h>
#include <VoxelDeploymentAdapter.h>
#include "viewport3d/ViewportConfig.h"
#include "viewport3d/NativeViewEnvironment.h"
#include <simcore/NativeNavigation.h>
#include "ModelSensorPreview.h"
#include "ModelObservation.h"
#include "NativeModelStudio.h"

#include <sys/stat.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <QApplication>
#include <QBuffer>
#include <QElapsedTimer>
#include <QFile>
#include <QSocketNotifier>
#include <QTimer>
#include <QImage>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <future>
#include <functional>
#include <iostream>
#include <optional>
#include <unistd.h>

namespace {
using Json = nlohmann::json;
using Vec = glm::dvec3;
using namespace vsgraysim;
using namespace vsgraysim::viewport3d;

Json read(const QString& file) {
    QFile source(file);
    if (!source.open(QIODevice::ReadOnly) || source.size() > 1024 * 1024) return nullptr;
    const auto data = source.readAll();
    return Json::parse(data.begin(), data.end(), nullptr, false);
}

Vec vector(const Json& a) {
    return {a.at(0).get<double>(), a.at(1).get<double>(), a.at(2).get<double>()};
}

simcore::geo::nativegeo::CameraPose earthCameraPose(simcore::geo::GeoAnchor anchor,const Json& control,const Json& sceneCamera) {
    const auto mode = control.at("preset").get<std::string>();
    const simcore::geo::nativegeo::EarthNavigation input{control.at("yaw_deg").get<double>(), control.at("pitch_deg").get<double>(),
        control.at("zoom").get<double>(), control.value("pan_x",0.), control.value("pan_y",0.)};
    const Vec defaultOffset{8400.,7900.,-10300.};
    Vec aim{0.,500.,0.}, offset=defaultOffset;
    if (mode != "globe" && sceneCamera.is_object()) {
        aim = vector(sceneCamera.at("target_m"));
        offset = vector(sceneCamera.at("eye_m")) - aim;
    }
    if (control.contains("focus_m")) aim = vector(control.at("focus_m"));
    return simcore::geo::nativegeo::navigateEarth(anchor,input,aim,offset,mode=="globe",mode=="workspace");
}

constexpr VkExtent2D nativeFrameExtent{engine::stream::groupWidth,engine::stream::groupHeight};
constexpr float earthFov=1.0471975511965977f;

earth::NativeEarthCamera nativeCamera(const simcore::geo::nativegeo::CameraPose& pose) {
    const auto components=[](const Vec& p){return render::NativeEarthVector{p.x,p.y,p.z};};
    const auto clip=simcore::geo::nativegeo::cameraClip(pose);
    return {components(pose.eye),components(pose.center),components(pose.up),earthFov,
        clip.first,clip.second,nativeFrameExtent.width,nativeFrameExtent.height};
}

struct NativeWebCapture {
    VoxelSceneProject project;
    NativeViewEnvironment environment;
    ViewportConfig config;
    bool globeConfig=false;
    simcore::geo::GeoAnchor projectAnchor;
    std::unique_ptr<engine::IViewService> session=engine::createView();

    earth::VoxelSceneSnapshotPtr snapshot;
    earth::VoxelSceneSnapshotPtr displayedSnapshot;
    Json sectionPick;
    std::optional<bool> showingGlobe;
    bool retryTiles=false;
    bool refiningLight=false;
    bool streamingGeometry=false;
    std::future<earth::NativeEarthViewFrame> preparing;
    earth::NativeEarthViewRequest submitted;
    QElapsedTimer prepareClock;
    ~NativeWebCapture(){if(preparing.valid())preparing.wait();}
};

struct SceneInput {
    std::unique_ptr<engine::IWorldSession> world=engine::createWorld();
    std::unique_ptr<AsyncVoxelSceneReadView> remote;
    earth::VoxelSceneSnapshotPtr authored,deployed;
    Json appliedDeployment;
    int64_t layoutRevision=-1;
    bool layoutApplied=false,overlaysApplied=false;
    // Engine workers publish via atomic rename. Poll only metadata between
    // publications instead of decoding the entire status at every GPU wakeup.
    struct stat observed{};
    bool firstBinding=true;
    void sample(const QString& path) {
        struct stat current{};
        if(::stat(QFile::encodeName(path).constData(),&current))return;
        if(current.st_ino==observed.st_ino && current.st_dev==observed.st_dev &&
           current.st_mtim.tv_sec==observed.st_mtim.tv_sec &&
           current.st_mtim.tv_nsec==observed.st_mtim.tv_nsec && remote->error().empty())return;
        const auto status=read(path);
        if(!status.contains("earth")||!status.at("earth").contains("voxel_scene"))return;
        remote->submit(status.at("earth").at("voxel_scene"));
        observed=current;
    }
};

// A group is scoped to one scene publication or one live simulation run.
// The renderer owns all GPU page maps. Each view keeps its own pick history.
struct SceneOwner {
    engine::OffscreenQueue queue{nativeFrameExtent};
    std::shared_ptr<SceneInput> source=std::make_shared<SceneInput>();
    bool sampled=false;
    uint64_t submissions=0;
    unsigned active=0;
    bool matching=false;
    uint64_t lastSerial=0;
#if defined(__GLIBC__)
    uint64_t trimmedContent=0;
#endif
};
struct FrameCodec {
    std::unique_ptr<engine::IVideoEncoder> encoder_;
    bool videoFailed_=false,avc=false;
    QByteArray encode(const QImage& image,bool video,foundation::DeviceId adapter,bool strict=false){
        QByteArray payload;
        if(video&&!videoFailed_) {
            try {
                if(!encoder_)encoder_=engine::createNvencAvc(adapter,image.width(),image.height());
                const auto bytes=encoder_->encodeRgba({image.constBits(),size_t(image.sizeInBytes())},image.bytesPerLine());
                payload=QByteArray(reinterpret_cast<const char*>(bytes.data()),qsizetype(bytes.size()));
            } catch(const std::exception& e) {
                std::cerr<<"NVENC unavailable: "<<e.what()<<'\n';
                videoFailed_=true;
                encoder_.reset();
            }
        }
        avc=!payload.isEmpty();
        if(strict&&!avc)throw std::runtime_error("NVENC AVC unavailable");
        if(!avc) {
            QBuffer buffer(&payload);
            if(!buffer.open(QIODevice::WriteOnly)||!image.save(&buffer,"JPEG",86))throw std::runtime_error("JPEG conversion failed");
        }
        return payload;
    }
};

#include "ExternalVideo.inc"

class Capture {
    ExternalVideo external_;
    vsgraysim::view_runtime::PreviewAdmission admission_;
    int videoSocket() const {return 5+4*engine::stream::groupSlots+slot_;}
public:
    Capture(QString directory,process::Mailbox* output,SceneOwner* group=nullptr,unsigned slot=0)
        : directory_(std::move(directory)),output_(output),group_(group),slot_(slot) {}

    bool matchesCamera(const Json& request)const {
        return request.at("epoch")==epoch_&&request.at("camera_revision")==cameraRevision_;
    }
    bool awaitingReturn()const{return external_.pending();}
    void update(const Json& request,const std::function<bool()>& newer={}) {
        if (!request.is_object()) return;
        parked_=request.value("parked",false);
        if(parked_)return;
        if(native_&&native_->preparing.valid()&&
           native_->preparing.wait_for(std::chrono::seconds(0))!=std::future_status::ready)return;
        const bool globe = request.at("camera").at("preset") == "globe";
        const auto& input=request.at("camera");
        const bool visible=input.value("lighting_visible",true);
        if(viewId_.empty()) {
            if(!visible)return;
            load(request,globe);
        } else if(request.at("epoch")!=epoch_) {
            if(!visible)return;
            // A new lease always drops camera, picks, pending frames and temporal
            // history. Only the service can authorize reuse of an identical scene.
            if(!native_ || request.at("model").is_object()) {QCoreApplication::quit();return;}
            if(request.value("resume_from",std::string{})==epoch_) {
                external_=ExternalVideo{};
                viewId_=request.at("id").get<std::string>();
                epoch_=request.at("epoch").get<std::string>();
                native_->preparing={};
                native_->submitted={};
                native_->sectionPick=nullptr;
                native_->session->retain(0,{},{}); // invalidate retained picks
                native_->showingGlobe.reset();
                native_->displayedSnapshot.reset();
                cameraRevision_=-1;
                pendingFrames_=4;
                captureClock_.invalidate();
            } else {
                // Renderer stays on its owner thread while the world is replaced.
                auto gpu=std::move(renderer_);
                auto encoder=std::move(codec_);
                *this=Capture(directory_,output_,group_,slot_);
                renderer_=std::move(gpu);
                codec_=std::move(encoder);
                load(request,globe);
            }
        }
        video_=request.value("video",false);
        rtcOnly_=request.value("rtc_only",false);
        if(group_&&external_.pending()){
            if(!external_.available(videoSocket()))return;
            if(external_.disabled){cameraRevision_=-1;pendingFrames_=4;}
        }
        frameIntervalMs_=request.value("frame_interval_ms",33);
        if(!visible)return;
        if (native_) {
            updateNative(request,globe,newer);
            return;
        }
        if (nativeModel_) {
            updateNativeModel(request);
            return;
        }
        if (sensorPreview_) {
            const auto revision=request.at("camera_revision").get<int64_t>();
            if (revision==cameraRevision_) return;
            if (captureClock_.isValid() && captureClock_.elapsed()<50) return;
            QElapsedTimer clock;
            clock.start();
            const auto image=sensorPreview_->render(request.at("camera"));
            cameraRevision_=revision;
            cameraInputRevision_=request.at("camera").value("input_revision",int64_t(-1));
            writeFrame(image,0,0,clock.nsecsElapsed()/1e6);
            captureClock_.start();
            return;
        }
    }

    int pollInterval() const { return parked_?500:12; }
private:
    bool parked_=false,asyncTerrain_=false,lateCamera_=false;
    void updateNativeScene(const Json& request,bool needsLocal) {
        auto& native=*native_;
        auto& world=*source_->world;
        if (source_->remote) {
            // All cameras in the batch observe the very same immutable tick.
            if(!group_||!group_->sampled){
                source_->sample(statusPath_);
                if (auto snapshot=source_->remote->take()){
                    world.bind(std::move(snapshot));
#if defined(__GLIBC__)
                    // The decode arena is no longer needed. Reclaim it once,
                    // before allocating the offscreen scene and its staging pages.
                    if(source_->firstBinding)::malloc_trim(0);
#endif
                    source_->firstBinding=false;
                }
                if(group_)group_->sampled=true;
            }
            native.snapshot=world.snapshot();
            return;
        }
        if (!world.localScene()) {
            if (!needsLocal) return;
            // This is already a dedicated, disposable process. Avoid launching
            // a second scene worker and serializing then rebuilding the world.
            if (native.project.document.contains("checkpoint"))
                world.open({{"checkpoint",native.project.document.at("checkpoint")},{"source_path",native.project.path}});
            else world.open({{"scene_json",native.project.scenePath}});
        }
        auto& runtime=*world.localScene();
        if (sharedEarth_) {
            applySharedLayout(runtime,request);
        } else if (!source_->layoutApplied) {
            const auto deployment=request.value("deployment",Json(nullptr));
            if (deployment.is_object()) {
                earth::deployment::Adapter adapter(deployment.at("catalog").get<std::string>());
                adapter.applyInWorker(runtime,projectDocument_,deployment.at("plan"),native.project.path);
            }
            engine::projects().applyLayout(runtime,request.at("positions"),request.value("model_bindings",Json::object()));
            source_->layoutApplied=true;
        }
        native.snapshot=world.snapshot();
    }

    void updateNative(const Json& request,bool globe,const std::function<bool()>& newer) {
        auto& native=*native_;
        const auto& camera=request.at("camera");
        const double zoom=camera.at("zoom").get<double>();
        const bool orbital=globe||(sharedEarth_&&zoom>=52.);
        QElapsedTimer stage;
        stage.start();
        if(native.globeConfig!=globe) {
            native.preparing={};
            native.submitted={};
            native.environment.apply(*native.session,native.config,globe);
            native.globeConfig=globe;
        }
        updateNativeScene(request,!orbital);
        if(first_) loadMs_+=stage.nsecsElapsed()/1e6;
        if (!orbital&&!native.snapshot) return;
        const auto revision=request.at("camera_revision").get<int64_t>();
        const bool projectionChanged=native.showingGlobe!=orbital;
        const bool changed=projectionChanged||revision!=cameraRevision_||native.snapshot!=native.displayedSnapshot;
        // Finish the camera requested by the user before refining an older
        // pose. Start the grace period at delivery, not GPU submission.
        if(!changed&&settleClock_.isValid()&&settleClock_.elapsed()<(group_?120:75))return;
        if (changed) pendingFrames_=4;
        if (!pendingFrames_&&!native.retryTiles&&!native.refiningLight&&!native.streamingGeometry) return;
        if (!native.preparing.valid()&&captureClock_.isValid()) {
            const auto minimum=(native.retryTiles||native.refiningLight||native.streamingGeometry)&&!changed?
                std::max(frameIntervalMs_,100):frameIntervalMs_;
            // A paused environment intervention changes revision without
            // advancing time. Deliver it ahead of background refinements.
            const bool intervention=native.snapshot&&native.displayedSnapshot&&
                native.snapshot->tick==native.displayedSnapshot->tick&&
                native.snapshot->revision!=native.displayedSnapshot->revision;
            const bool interactive=revision!=cameraRevision_&&frameIntervalMs_<=33;
            if (!intervention&&!interactive&&captureClock_.elapsed()<minimum) return;
        }
        captureClock_.start();

        QElapsedTimer time;
        time.start();
        const auto anchor=native.snapshot?native.snapshot->anchor:native.projectAnchor;
        const bool authoredHome=sharedEarth_||source_->remote||camera.at("preset")=="scene";
        const auto pose=earthCameraPose(anchor,camera,authoredHome?camera_:Json(nullptr));
        const auto cameraInput=nativeCamera(pose);
        earth::NativeEarthViewRequest viewRequest{native.snapshot,anchor,cameraInput,globe};
        if(const auto flags=camera.find("scene_overlays");flags!=camera.end()) {
            viewRequest.overlays.referenceGrid=flags->value("reference_grid",false);
            viewRequest.overlays.poseTracks=flags->value("pose_tracks",false);
            viewRequest.overlays.observedTracks=flags->value("observed_tracks",false);
        }
        if(!orbital&&camera.contains("section")) {
            const auto& section=camera.at("section");
            viewRequest.section=render::NativeVoxelSection{section.at("object").get<std::string>(),
                section.at("axis").get<uint32_t>(),section.at("position").get<float>(),section.at("reverse").get<bool>()};
        }
        if(camera.contains("section_pick")) {
            const auto& input=camera.at("section_pick");
            const auto sequence=input.at("seq");
            if(!native.sectionPick.is_object()||native.sectionPick.at("seq")!=sequence) {
                const auto serial=input.at("frame_serial").get<uint64_t>();
                native.sectionPick={{"seq",sequence},{"frame_serial",serial},{"status","expired"}};
                const auto pick=native.session->pickDisplayed(serial,{input.at("x").get<double>(),input.at("y").get<double>()});
                if(pick.status!=engine::PickResult::Status::Expired) {
                    native.sectionPick["status"]="miss";
                    native.sectionPick["snapshot_revision"]=std::to_string(pick.revision);
                    if(pick.status==engine::PickResult::Status::Hit)
                        native.sectionPick.update({{"status","hit"},{"object",pick.object},{"cell",pick.cell},
                                                   {"cap",pick.cap},{"rgba",pick.rgba}});
                }
            }
        }
        viewRequest.navigating=group_&&video_&&!projectionChanged&&cameraRevision_>=0&&
            revision!=cameraRevision_&&!viewRequest.section&&!camera.contains("section_pick");
        auto delivery=[&] {
            QElapsedTimer renderReadback;
            renderReadback.start();
            return [this,cameraInput,orbital,revision,zoom,changed,
                      input=camera.value("input_revision",int64_t(-1)),time,renderReadback]
                     (earth::NativeEarthViewFrame& prepared,render::NativeVoxelFrame&& frame) {
                auto& native=*native_;
                const double renderReadbackMs=renderReadback.nsecsElapsed()/1.e6;
                native.retryTiles=prepared.pendingTiles;
                native.refiningLight=frame.pendingLightingProbes!=0&&frame.refreshedLightingProbes!=0;
                native.streamingGeometry=frame.pendingGeometryPromotions!=0&&
                    (frame.uploadedGeometryPages!=0||frame.retiredGeometryPages!=0||frame.retiredTexturePages!=0);
                const QImage image=frame.externalDisplay?QImage{}:QImage(frame.mappedDisplay?frame.mappedDisplay.get():frame.displayRgba.data(),int(frame.extent.width),int(frame.extent.height),
                    qsizetype(4)*frame.extent.width,QImage::Format_RGBA8888);
                if (!frame.externalDisplay&&image.isNull()) return;

                native.showingGlobe=orbital;
                native.displayedSnapshot=native.snapshot;
                groundRevision_=prepared.groundRevision;
                cameraRevision_=revision;
                cameraInputRevision_=input;
                cameraZoom_=zoom;
                prepared.solidFallbackObjects=frame.solidFallbackObjects;
                if(!writeFrame(image,frame.tick,frame.contentRevision,time.nsecsElapsed()/1e6,&frame,&prepared,renderReadbackMs))return;
                if(changed)settleClock_.start();
                native.session->retain(frame.serial,cameraInput,std::move(prepared));
#if defined(__GLIBC__)
                // Cold publication allocates transient decode and mesh scratch.
                // Trim once after initial upload, never on ordinary ticks.
                if(group_&&source_->remote&&group_->trimmedContent==0&&frame.contentRevision){
                    group_->trimmedContent=frame.contentRevision;
                    ::malloc_trim(0);
                }
#endif
            };
        };
        if(group_&&video_)external_.prepare(group_->queue);
        std::function<void()> arm;
        if(group_&&video_&&external_.surface())
            arm=[this]{external_.submitted(videoSocket(),epoch_,sequence_+1,group_->queue.deviceId());};
        // Observation trails accumulate independently in each session.
        const bool match=group_&&group_->matching&&(!video_||external_.surface())&&native.snapshot&&
                         !orbital&&!viewRequest.section&&!viewRequest.overlays.observedTracks;
        viewPrepareMs_=0;
        bool asyncPrepared=false,lateCamera=false;
        asyncTerrain_=lateCamera_=false;
        if(match&&!native.preparing.valid()&&group_->queue.join(slot_,viewRequest,delivery(),video_?external_.surface():nullptr,arm))return;
        stage.restart();
        earth::NativeEarthViewFrame prepared;
        const bool background=group_&&video_&&native.snapshot&&!orbital&&!match&&!viewRequest.section&&
            !camera.contains("section_pick")&&!source_->remote&&viewRequest.navigating;
        if(native.preparing.valid()){
            auto previous=std::exchange(native.submitted,{});
            auto frame=native.preparing.get();
            if(background&&previous.snapshot==viewRequest.snapshot&&previous.overlays==viewRequest.overlays) {
                lateCamera=previous.camera!=cameraInput&&earth::lateLatchNativeCamera(frame,previous.camera,cameraInput);
                asyncPrepared=previous.camera==cameraInput||lateCamera;
                if(asyncPrepared)prepared=std::move(frame);
            }
            // Teleports and edits rebuild immediately. Never label old pixels
            // with a newer camera revision, even during a continuous drag.
        }else if(background){
            native.submitted=viewRequest;
            native.prepareClock.start();
            native.preparing=group_->queue.prepareAsync(*native.session,viewRequest);
            return;
        }
        if(!asyncPrepared)
            prepared=group_?group_->queue.prepare(*native.session,viewRequest):native.session->prepare(viewRequest);
        asyncTerrain_=asyncPrepared;
        lateCamera_=lateCamera;
        viewPrepareMs_=(asyncPrepared?native.prepareClock:stage).nsecsElapsed()/1e6;
        if(asyncPrepared)time=native.prepareClock;
        if(first_) prepareMs_+=viewPrepareMs_;
        native.retryTiles=prepared.pendingTiles;
        if(!prepared.drawable) {
            if(!prepared.terrainError.empty())throw std::runtime_error(prepared.terrainError);
            return;
        }
        if(!group_&&!renderer_){
            stage.restart();
            renderer_=std::make_unique<render::NativeVoxelRenderer>(nativeFrameExtent);
            deviceMs_=stage.nsecsElapsed()/1e6;
        }
        // Scene preparation can take longer than an input interval. Cancel
        // speculative work before Vulkan submission. Progressively moving
        // cameras still get previews, even if the user never stops dragging.
        if(newer&&!match&&(!changed||viewRequest.navigating)){
            const bool superseded=newer();
            if(admission_.defer(viewRequest.navigating,viewPrepareMs_,superseded)||
               (!changed&&superseded)) {
                captureClock_.invalidate();
                return;
            }
        }
        auto deliver=delivery();
        if(group_){
            if(match){
                group_->queue.stage(slot_,std::move(prepared),projectionChanged,std::move(deliver),
                                    video_?external_.surface():nullptr,viewRequest,arm);
            } else {
                group_->queue.submit(slot_,std::move(prepared),projectionChanged,std::move(deliver),
                                     video_?external_.surface():nullptr);
                if(video_&&external_.surface())arm();
            }
        }
        else {
            if(projectionChanged)renderer_->resetHistory();
            deliver(prepared,native.session->capture(*renderer_,prepared));
        }
    }

    void updateNativeModel(const Json& request) {
        const auto& camera=request.at("camera");
        const auto revision=request.at("camera_revision").get<int64_t>();
        const bool changed=revision!=cameraRevision_;
        const bool animating=gui::NativeModelStudio::animates(camera);
        if(!changed&&!pendingFrames_&&!animating&&!streamingModelPages_)return;
        if(captureClock_.isValid()&&captureClock_.elapsed()<frameIntervalMs_)return;
        QElapsedTimer clock;
        clock.start();
        auto frame=nativeModel_->render(camera,laboratoryClock_.nsecsElapsed()/1.e9);
        if(!frame||frame->displayRgba.empty())return;
        captureClock_.start();
        cameraRevision_=revision;
        cameraInputRevision_=camera.value("input_revision",int64_t(-1));
        if(changed)pendingFrames_=2;
        streamingModelPages_=frame->pendingGeometryPromotions!=0&&
            (frame->uploadedGeometryPages||frame->retiredGeometryPages||frame->retiredTexturePages);
        pickedCell_=nativeModel_->pick();
        const QImage image(frame->displayRgba.data(),int(frame->extent.width),int(frame->extent.height),
            qsizetype(4)*frame->extent.width,QImage::Format_RGBA8888);
        writeFrame(image,frame->tick,frame->contentRevision,clock.nsecsElapsed()/1e6,&*frame);
    }

    bool writeFrame(const QImage& image,uint64_t tick,uint64_t contentRevision,double ms,
                    const render::NativeVoxelFrame* native=nullptr,
                    const earth::NativeEarthViewFrame* world=nullptr,double renderReadbackMs=0.) {
        QElapsedTimer time;
        time.start();
        QByteArray payload;
        if(!group_) {
            if(video_&&sensorPreview_&&!previewDevice_.valid()){
                render::VulkanInstance vk;
                const auto gpu=render::selectVulkanAdapter(vk.vk());
                VkPhysicalDeviceIDProperties ids{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
                VkPhysicalDeviceProperties2 properties{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,&ids};
                vkGetPhysicalDeviceProperties2(gpu.physical,&properties);
                std::copy_n(ids.deviceUUID,VK_UUID_SIZE,previewDevice_.uuid.begin());
            }
            auto adapter=nativeModel_?nativeModel_->deviceId():renderer_?renderer_->deviceId():previewDevice_;
            payload=codec_.encode(image,video_,adapter,rtcOnly_);
        }
        Json stamp = {{"view_id",viewId_},{"epoch",epoch_},{"sequence",std::to_string(++sequence_)},
                      {"tick",std::to_string(tick)},{"render_ms",ms},{"encode_ms",time.nsecsElapsed()/1e6}};
        stamp["codec"]=codec_.avc?"h264":"jpeg";
        stamp["first_stage_ms"]={{"load",loadMs_},{"prepare",prepareMs_},{"device",deviceMs_}};
        first_=false;
        if (native) {
            stamp["frame_output"]="vulkan_offscreen";
            stamp["internal_width"]=native->renderExtent.width;
            stamp["internal_height"]=native->renderExtent.height;
            stamp["terrain_async"]=asyncTerrain_;
            stamp["late_camera"]=lateCamera_;
            stamp["render_backend"]="native_voxel";
            stamp["frame_serial"]=std::to_string(native->serial);
            if(native->gpuMs>0.)stamp["gpu_ms"]=native->gpuMs;
            for(const auto& pass:native->gpuPassTimings) {
                if(pass.name.find("cloud")!=std::string::npos)
                    stamp["cloud_pass_ms"][pass.name]=pass.gpuMs;
                if(native->cpuTiming)stamp["gpu_stages"][pass.name]=pass.gpuMs;
            }
            if(renderReadbackMs>0.)stamp["render_readback_ms"]=renderReadbackMs;
            stamp["snapshot_revision"]=std::to_string(native->revision);
            if(world&&world->view.publishedCloud) {
                const auto& field=*world->view.publishedCloud;
                stamp["cloud_field"]={{"generation",field.generation},{"revision",std::to_string(field.revision)},
                    {"field_tick",std::to_string(field.fieldTick)},{"sha256",field.sha256}};
            }
            if(world) {
                auto solids=Json::array();
                if(native_&&native_->snapshot)for(const bool terrain:{false,true})
                    for(const auto& [id,object]:native_->snapshot->objects)
                        if((object.role=="terrain")==terrain&&object.volume&&solids.size()<24)solids.push_back(id);
                stamp["section_objects"]=std::move(solids);
                if(world->view.section)
                    if(const auto* selected=render::nativeSectionTarget(world->scene,*world->view.section))
                        stamp["section_target"]=selected->object;
            }
            if(native_&&native_->sectionPick.is_object())stamp["section_pick"]=native_->sectionPick;
            stamp["native_voxel"]={{"draws",native->draws},{"reserved_bytes",native->gpuReservedBytes},
                {"terrain_texture_reused",native->terrainTextureReused},{"terrain_texture_uploads",native->terrainTextureUploads},{"gpu_ms",native->gpuMs},{"opaque_temporal",native->temporalResolved},
                {"host_readback_bytes",native->hostReadbackBytes},{"gpu_display_conversion",native->gpuDisplayConversion},
                {"solid_instances",native->solidInstances},{"solid_pages_uploaded",native->solidPagesUploaded},
                {"solid_pages_reused",native->solidPagesReused},{"solid_upload_bytes",native->solidUploadBytes},
                {"solid_fallback_objects",native->solidFallbackObjects},{"solid_pool_bytes",native->solidPoolBytes},
                {"solid_pool_peak_bytes",native->solidPoolPeakBytes},{"solid_page_budget_bytes",native->solidPageBudgetBytes},
                {"solid_working_set_bytes",native->solidWorkingSetBytes},{"solid_pages_resident",native->solidPagesResident},
                {"solid_pages_evicted",native->solidPagesEvicted},{"solid_pool_copy_bytes",native->solidPoolCopyBytes},
                {"solid_hit_buffer_bytes",native->solidHitBufferBytes},
                {"cloud_temporal",native->cloudTemporalResolved},{"cloud_history_reused",native->cloudHistoryReused},
                {"cloud_checkerboard",native->cloudCheckerboard},
                {"hybrid_lighting",native->hybridLighting},{"gpu_cluster_candidates",native->gpuClusterCandidates},
                {"gpu_indirect_slots",native->gpuIndirectSlots},{"planned_geometry_upload_bytes",native->plannedGeometryUploadBytes},
                {"geometry_budget_overflow",native->geometryBudgetOverflow},
                {"pending_geometry_promotions",native->pendingGeometryPromotions},
                {"uploaded_geometry_pages",native->uploadedGeometryPages},{"uploaded_texture_pages",native->uploadedTexturePages},
                {"retired_geometry_pages",native->retiredGeometryPages},{"retired_texture_pages",native->retiredTexturePages},
                {"geometry_upload_bytes",native->geometryUploadBytes},{"texture_upload_bytes",native->textureUploadBytes},
                {"graph_hit",native->graphCacheHit},{"async_earth",native->asyncEarth},{"earth_graph_hit",native->earthGraphCacheHit},
                {"compute_family",native->computeFamily},{"shared_probes",native->sharedLightingProbes},
                {"cloud_shadow_reused",native->cloudShadowReused},{"sky_radiance_reused",native->skyRadianceReused},
                {"pending_lighting_probes",native->pendingLightingProbes},{"refreshed_lighting_probes",native->refreshedLightingProbes}};
            stamp["native_shadow_pages"]={{"requested",native->shadowPagesRequested},{"redrawn",native->shadowPagesRedrawn},
                {"reused",native->shadowPagesReused},{"lit",native->shadowPagesLit},
                {"missing",native->shadowPagesMissing},{"evicted",native->shadowPagesEvicted}};
            if(world&&world->tiles) {
                const auto& tiles=*world->tiles;
                stamp["native_voxel"]["shared_meshes"]=tiles.sharedMeshes;
                stamp["native_voxel"]["shared_working_set"]=tiles.sharedWorkingSet;
                stamp["native_voxel"]["merged_requests"]=tiles.mergedRequests;
                stamp["native_earth"]={{"tiles",tiles.tiles},{"triangles",tiles.triangles},
                    {"requests",tiles.requests},{"resident_fallbacks",tiles.residentFallbacks},
                    {"budget_fallbacks",tiles.budgetFallbacks},{"seam_fallbacks",tiles.seamFallbacks}};
            }
            if(world&&world->publication) {
                const auto& pages=*world->publication;
                stamp["world_publication"]={{"geometry_built",pages.geometryPagesBuilt},{"geometry_reused",pages.geometryPagesReused},
                    {"textures_built",pages.texturePagesBuilt},{"textures_reused",pages.texturePagesReused},
                    {"solid_pages_built",pages.solidPagesBuilt},{"solid_pages_reused",pages.solidPagesReused},
                    {"terrain_blocks_rebuilt",pages.terrainBlocksRebuilt},{"terrain_blocks_reused",pages.terrainBlocksReused}};
            }
        }
        if(contentRevision)stamp["content_revision"]=std::to_string(contentRevision);
        if (cameraInputRevision_ >= 0) stamp["camera_input_revision"] = cameraInputRevision_;
        if (groundRevision_) stamp["ground_revision"] = groundRevision_;
        if (sharedEarth_) stamp["layout_revision"] = source_->layoutRevision;
        if (sharedEarth_) stamp["camera_zoom"] = cameraZoom_;
        if (pickedCell_.is_object()) stamp["cell_pick"]=pickedCell_;
        if (world&&source_->remote&&world->radioValidation.is_object())
            stamp["radio_validation"]=world->radioValidation;
        if(group_){
            stamp["gpu_owner"]=getpid();
            if(group_->lastSerial!=native->serial)++group_->submissions;
            group_->lastSerial=native->serial;
            stamp["gpu_submission"]=group_->submissions;
            stamp["shared_scene_output"]=native->sharedSceneOutput;
            stamp["gpu_slot"]=slot_;
            if(native->cpuTiming) {
                const auto& timing=*native->cpuTiming;
                stamp["cpu_stages"]={{"view_ms",viewPrepareMs_},{"setup_ms",timing.setupMs},
                    {"uploads_ms",timing.uploadsMs},{"history_ms",timing.historyMs},{"retire_ms",timing.retireMs},
                    {"page_index_ms",timing.pageIndexMs},{"prepare_ms",timing.prepareMs},{"solid_demand_ms",timing.solidDemandMs},
                    {"solid_trace_ms",timing.solidTraceMs},{"lighting_ms",timing.lightingMs},
                    {"geometry_plan_ms",timing.geometryPlanMs},{"shadow_plan_ms",timing.shadowPlanMs},
                    {"schedule_ms",timing.scheduleMs},{"record_ms",timing.recordMs},{"submit_ms",timing.submitMs},
                    {"fence_wait_ms",timing.fenceWaitMs},{"readback_ms",timing.readbackMs}};
            }
            stamp["in_flight"]=native->framesInFlight;
            stamp["adapter"]=group_->queue.deviceId().uuid;
            stamp["video"]=video_;
            stamp["rtc_only"]=rtcOnly_;
            if(native->externalDisplay){
                if(!external_.publish(videoSocket(),stamp)){
                    cameraRevision_=-1;
                    pendingFrames_=4;
                    return false;
                }
                if(pendingFrames_>0)--pendingFrames_;
                return true;
            }
            stamp["video_path"]="host";
            if(image.sizeInBytes()!=engine::stream::rgbaBytes)throw std::runtime_error("invalid group frame");
            try {
                output_->publish(stamp.dump(),{reinterpret_cast<const char*>(image.constBits()),size_t(image.sizeInBytes())});
            } catch(const std::system_error& error) {
                // A suspended encoder may hold its own slot. Drop the preview
                // instead of terminating the owner and all other cameras.
                if(error.code().value()!=ETIMEDOUT)throw;
                return false;
            }
            if(pendingFrames_>0)--pendingFrames_;
            return true;
        }
        // Volatile, single-writer mailbox. Replace atomically without a durable
        // checkpoint fsync on each frame. Readers keep their previous open fd.
        QFile output(directory_ + "/next.frame");
        const auto header = QByteArray::fromStdString(stamp.dump() + "\n");
        if(!engine::stream::validRecord(header.size(),payload.size()))
            throw std::runtime_error("viewport packet exceeds protocol limits");
        if(output_){
            output_->publish({header.constData(),size_t(header.size())},{payload.constData(),size_t(payload.size())});
            if(pendingFrames_>0)--pendingFrames_;
            return true;
        }
        if (!output.open(QIODevice::WriteOnly) || output.write(header) != header.size() ||
            output.write(payload) != payload.size() || !output.flush())return false;
        output.close();
        if(std::rename(QFile::encodeName(output.fileName()).constData(),
                       QFile::encodeName(directory_+"/latest.frame").constData()))return false;
        if(pendingFrames_>0)--pendingFrames_;
        return true;
    }

    bool applySharedLayout(earth::VoxelScene& runtime,const Json& request) {
        const auto revision = request.at("layout_revision").get<int64_t>();
        if (source_->layoutApplied && revision == source_->layoutRevision) return false;
        if (!source_->authored) {
            auto terrain = Json::array();
            for (const auto& [id,object] : runtime.snapshot()->objects)
                if (object.earth && object.terrainMode != "voxel" &&
                    !object.provenance.value("native_voxel_surface",false))
                    terrain.push_back({{"kind","terrain_mode"},{"object",id},{"mode","voxel"}});
            if (!terrain.empty()) runtime.edit(terrain,runtime.snapshot()->revision);
            source_->authored = runtime.snapshot();
        }
        const auto deployment = request.value("deployment",Json(nullptr));
        if (deployment != source_->appliedDeployment) {
            // Rebuild changed definitions from the original authored scene.
            // Retaining a snapshot with old additions would defeat a restore.
            if (runtime.snapshot()!=source_->authored) runtime.restoreAuthored(source_->authored,runtime.snapshot()->revision);
            if (deployment.is_object()) {
                auto document=projectDocument_;
                earth::deployment::Adapter adapter(deployment.at("catalog").get<std::string>());
                adapter.applyInWorker(runtime,document,deployment.at("plan"),request.at("topic").get<std::string>());
            }
            source_->deployed=runtime.snapshot();
            source_->appliedDeployment=deployment;
        } else if (source_->overlaysApplied) {
            runtime.restoreAuthored(source_->deployed?source_->deployed:source_->authored,runtime.snapshot()->revision);
        }
        const auto& positions = request.at("positions");
        const auto& materials = request.at("model_bindings");
        engine::projects().applyLayout(runtime,positions,materials);
        source_->overlaysApplied = !positions.empty() || !materials.empty();
        source_->layoutApplied = true;
        source_->layoutRevision = revision;
        return true;
    }

    void load(const Json& request,bool globe) {
        viewId_ = request.at("id").get<std::string>();
        epoch_ = request.at("epoch").get<std::string>();
        if (request.at("model").is_object()) {
            if (request.at("model").contains("sensor_preview")) {
                sensorPreview_=std::make_unique<gui::ModelSensorPreview>(request.at("model"));
                return;
            }
            nativeModel_=std::make_unique<gui::NativeModelStudio>(request.at("model"));
            laboratoryClock_.start();
            pendingFrames_=2;
            return;
        }
        if(group_)group_->queue.warmup();
        const auto topic = request.at("topic").get<std::string>();
        auto config = ViewportConfig::fromTopicFile(topic, "earth_display");
        const auto project = engine::projects().open(topic);
        sharedEarth_ = request.value("shared_earth",false);
        projectDocument_ = project.document;
        camera_ = project.document.value("camera", Json(nullptr));
        statusPath_ = QString::fromStdString(request.at("status_path").get<std::string>());
        source_=group_?group_->source:std::make_shared<SceneInput>();
        {
            native_=std::make_unique<NativeWebCapture>();
            native_->project=project;
            auto& anchor=native_->projectAnchor;
            native_->config=std::move(config);
            native_->environment.apply(*native_->session,native_->config,globe);
            native_->globeConfig=globe;
            const auto& local=native_->environment.localSources();
            anchor.lat_deg=local.value("lat",anchor.lat_deg);
            anchor.lon_deg=local.value("lon",anchor.lon_deg);
            anchor.alt_m=local.value("alt",anchor.alt_m);
            anchor.heading_deg=local.value("heading_deg",anchor.heading_deg);
            earth::EarthDataService::configureLocalSources(local);
            if (!statusPath_.isEmpty()&&!source_->remote) {
                source_->world->follow();
                source_->remote=std::make_unique<AsyncVoxelSceneReadView>();
            }
            pendingFrames_=4;
            return;
        }
    }

    std::unique_ptr<render::NativeVoxelRenderer> renderer_;
    FrameCodec codec_;
    double viewPrepareMs_=0;
    bool rtcOnly_=false,video_=false,first_=true;
    foundation::DeviceId previewDevice_;
    double loadMs_=0,prepareMs_=0,deviceMs_=0;
    QString directory_, statusPath_;
    vsgraysim::process::Mailbox* output_;
    SceneOwner* group_;
    unsigned slot_;
    std::unique_ptr<NativeWebCapture> native_;
    std::unique_ptr<gui::NativeModelStudio> nativeModel_;
    std::unique_ptr<gui::ModelSensorPreview> sensorPreview_;
    QElapsedTimer laboratoryClock_;
    bool streamingModelPages_=false;
    Json pickedCell_;
    std::shared_ptr<SceneInput> source_;
    std::string viewId_, epoch_;
    Json camera_, projectDocument_;
    uint64_t sequence_=0,groundRevision_=0;
    int64_t cameraRevision_ = -1;
    int64_t cameraInputRevision_ = -1;
    double cameraZoom_ = 1.;
    QElapsedTimer captureClock_,settleClock_;
    int frameIntervalMs_ = 33;
    int pendingFrames_ = 0;
    bool sharedEarth_ = false;
};

#include "GpuViewHost.inc"
}

int main(int argc, char** argv) {
#ifdef QT6_PLUGIN_PATH
    qputenv("QT_PLUGIN_PATH", QT6_PLUGIN_PATH);
#endif
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    std::unique_ptr<vsgraysim::process::Mailbox> channel,requests;
    if(argc==3&&std::string_view(argv[2])=="--gpu-owner")return runGpuOwner(app);
    if(argc==3&&std::string_view(argv[2])=="--encode-ipc")return runEncoder(app);
    if(argc==3&&std::string_view(argv[2])=="--frame-ipc"){
        using namespace vsgraysim::engine::stream;
        channel=std::make_unique<vsgraysim::process::Mailbox>(3,4,maxPayload+maxMetadata);
        requests=std::make_unique<vsgraysim::process::Mailbox>(5,6,maxViewRequest);
    } else if(argc!=2)return 64;
    Capture capture(QString::fromUtf8(argv[1]),channel.get());
    QTimer heartbeat;
    if(channel) {
        QObject::connect(&heartbeat,&QTimer::timeout,&app,[&]{
            const uint64_t one=1;
            while(::write(channel->notification(),&one,sizeof(one))<0&&errno==EINTR){}
        });
        heartbeat.start(2000);
    }
    QSocketNotifier parent(STDIN_FILENO, QSocketNotifier::Read);
    QObject::connect(&parent, &QSocketNotifier::activated, &app, &QCoreApplication::quit);
    const QString path=QString::fromUtf8(argv[1])+"/request.json";
    vsgraysim::process::Mailbox::Record latest;
    Json request;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &app, [&] {
        try {
            if(!requests)request=read(path);
            else if(requests->read(latest)){
                if(latest.header!="view-v1")throw std::runtime_error("unknown view request");
                request=Json::parse(latest.payload);
            }
            capture.update(request);
        } catch (const std::exception& error) {
            std::cerr << "web viewport: " << error.what() << '\n';
            app.exit(2);
        }
    });
    timer.setTimerType(Qt::PreciseTimer);
    std::unique_ptr<QSocketNotifier> incoming;
    QFileSystemWatcher files;
    if(requests){
        incoming=std::make_unique<QSocketNotifier>(requests->notification(),QSocketNotifier::Read);
        QObject::connect(incoming.get(),&QSocketNotifier::activated,&app,[&]{
            requests->acknowledge();
            if(timer.remainingTime()!=0)timer.start(1);
        });
    }else{
        files.addPath(path);
        QObject::connect(&files,&QFileSystemWatcher::fileChanged,&app,[&] {timer.start(1);});
    }
    QObject::connect(&timer,&QTimer::timeout,&app,[&] {
        if(!requests&&!files.files().contains(path))files.addPath(path);
        if(timer.interval()!=capture.pollInterval())timer.start(capture.pollInterval());
    });
    timer.start(1);
    return app.exec();
}
