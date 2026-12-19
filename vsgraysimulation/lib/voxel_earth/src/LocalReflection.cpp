#include <vsgraysim/render/LocalLightingBudget.h>
#include <vsgraysim/earth/LocalReflection.h>
#include <vsgraysim/earth/SceneTasks.h>
#include <vsgraysim/render/LocalLightingAttachments.h>
#include <rocky_env/EnvApi.h>
#include <rocky_env/VoxelWeather.h>
#include "EarthShader.h"
#include "LocalSurfaceQuery.h"
#include <vsg/all.h>
#include <chrono>
#include <cstdlib>

namespace vsgraysim::earth {
namespace {
using namespace local_surface;
using Clock=std::chrono::steady_clock;
constexpr int width=96,height=48,levels=5,rowsPerTask=12;
constexpr double reach=52.,shadowReach=80.;
const vsg::dvec3 halfExtent(30.,12.,30.);

struct Capture {
    VoxelSceneSnapshotPtr scene;
    vsg::dmat4 chart;
    vsg::dvec3 origin,sun,moon;
    uint64_t stamp=0;
};
struct Rows {
    uint64_t stamp=0;
    int first=0;
    std::vector<vsg::vec4> transfer;
    uint32_t hits=0;
    double ms=0.;
};

Rows traceRows(const Capture& capture,int first) {
    const auto started=Clock::now();
    Rows rows;
    rows.stamp=capture.stamp;
    rows.first=first;
    rows.transfer.resize(rowsPerTask*width*3);
    const vsg::dvec3 radius(reach+shadowReach,reach+shadowReach,reach+shadowReach);
    const vsg::dbox neighborhood(capture.origin-radius,capture.origin+radius);
    std::vector<Entity> objects;
    for(const auto& [id,object]:capture.scene->objects) {
        if(object.surface().indices().empty())continue;
        const auto pose=simcore::toScene(object.pose(capture.scene->tick,capture.scene->fixedStep));
        const auto bound=worldBounds(object.localBounds(),pose);
        if(overlaps(bound,neighborhood))objects.push_back({&object,pose,vsg::inverse(pose),bound,tint(object)});
    }

    const bool solar=vsg::length(capture.sun)>.5;
    const bool lunar=vsg::length(capture.moon)>.5;
    for(int y=0;y<rowsPerTask;++y) {
        const double latitude=vsg::PI*((first+y+.5)/height-.5);
        for(int x=0;x<width;++x) {
            const double azimuth=2.*vsg::PI*(x+.5)/width;
            const vsg::dvec3 ray(std::cos(azimuth)*std::cos(latitude),std::sin(latitude),
                                std::sin(azimuth)*std::cos(latitude));
            const auto hit=trace(objects,capture.origin+ray*.05,ray,reach-.05);
            if(!hit.entry)continue;
            ++rows.hits;
            const auto normal=vsg::dot(hit.normal,ray)<=0.?hit.normal:-hit.normal;
            const auto probe=hit.position+normal*.04;
            const auto visible=[&](const vsg::dvec3& light) {
                return vsg::dot(normal,light)>0.&&!trace(objects,probe,light,shadowReach).entry;
            };
            const auto at=3*(y*width+x);
            const float distance=float(vsg::length(hit.position-capture.origin));
            rows.transfer[at]=vsg::vec4(vsg::vec3(normal),distance);
            rows.transfer[at+1]=vsg::vec4(vsg::vec3(hit.albedo.xyz),float(
                (solar&&visible(capture.sun)?1:0)|(lunar&&visible(capture.moon)?2:0)));
            rows.transfer[at+2]=vsg::vec4(hit.emission,0.f);
        }
    }
    rows.ms=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
    return rows;
}

bool localGeometryChanged(const Capture& capture,const VoxelSceneSnapshot& next,bool checkPose) {
    const auto& old=*capture.scene;
    if(&old==&next||old.revision==next.revision||
       (!checkPose&&old.contentRevision==next.contentRevision))return false;
    const vsg::dvec3 reachVector(reach+shadowReach,reach+shadowReach,reach+shadowReach);
    const vsg::dbox area(capture.origin-reachVector,capture.origin+reachVector);
    const auto near=[&](const auto& object,const auto& pose) {
        return overlaps(area,worldBounds(object.localBounds(),pose));
    };
    for(const auto& [id,object]:old.objects) {
        const auto pose=simcore::toScene(object.pose(old.tick,old.fixedStep));
        const auto found=next.objects.find(id);
        if(found==next.objects.end()) {
            if(near(object,pose))return true;
            continue;
        }
        const auto& current=found->second;
        const auto nextPose=simcore::toScene(current.pose(next.tick,next.fixedStep));
        const bool appearance=&current.surface()!=&object.surface()||tint(current)!=tint(object);
        const bool moved=checkPose&&(vsg::length(vsg::dvec3(nextPose[3].xyz)-vsg::dvec3(pose[3].xyz))>.18||
            vsg::length(vsg::dvec3(nextPose[0].xyz)-vsg::dvec3(pose[0].xyz))>.04||
            vsg::length(vsg::dvec3(nextPose[1].xyz)-vsg::dvec3(pose[1].xyz))>.04);
        if((appearance||moved)&&(near(object,pose)||near(current,nextPose)))return true;
    }
    for(const auto& [id,object]:next.objects)
        if(old.objects.find(id)==old.objects.end()&&near(object,simcore::toScene(object.pose(next.tick,next.fixedStep))))return true;
    return false;
}
}

vsg::ImageInfoList makeLocalReflectionResults() {
    if(std::getenv("VSGRAYSIM_REFERENCE_LOCAL_REFLECTION"))return {};
    return {render::makeLocalLightingResult(width,height,1,VK_IMAGE_VIEW_TYPE_2D,VK_SAMPLER_ADDRESS_MODE_REPEAT),
            render::makeLocalLightingResult(width,height,levels,VK_IMAGE_VIEW_TYPE_2D_ARRAY,VK_SAMPLER_ADDRESS_MODE_REPEAT)};
}

struct LocalReflection::Impl {
    Impl(std::shared_ptr<rockyenv::CloudGpuResources> resources,render::LightingFrameContext);
    vsg::ref_ptr<vsg::Commands> encode(const vsg::ImageInfoList&,vsg::ref_ptr<vsg::Command>);
    void disable();
    std::shared_ptr<rockyenv::CloudGpuResources> resources;
    render::LocalLightingAttachments attachments;
    vsg::ref_ptr<vsg::Switch> pass;
    vsg::ref_ptr<vsg::vec4Array> transfer;
    std::array<vsg::ref_ptr<vsg::ComputePipeline>,2> pipelines;
    vsg::Descriptors captureInputs;
    vsg::ref_ptr<vsg::DescriptorBuffer> filterState;
    std::future<Rows> worker;
    std::optional<Capture> draft,published;
    std::vector<vsg::vec4> staged;
    vsg::dvec3 desiredOrigin;
    vsg::dmat4 desiredChart;
    Clock::time_point lastDispatch{},lastPoseCheck{};
    uint64_t stamps=0,traceBatches=0,publications=0,dispatches=0,discarded=0,sceneRevision=0;
    uint32_t stagedHits=0,hits=0;
    int nextRow=0;
    float skyRevision=-1.f;
    double lastTraceMs=0.,draftTraceMs=0.,maxBatchMs=0.;
    bool failed=false,eligible=false,needsUpload=false,needsGpu=false;
    vsg::dmat4 gpuChart;
    uint64_t gpuValidatedRevision=0;
};

LocalReflection::Impl::Impl(std::shared_ptr<rockyenv::CloudGpuResources> shared,render::LightingFrameContext frame)
    :resources(std::move(shared)),attachments(std::move(frame)) {
    if(!resources->localLightingSurface)return;
    transfer=vsg::vec4Array::create(width*height*3,vsg::vec4{});
    transfer->properties.dataVariance=vsg::DYNAMIC_DATA;
    captureInputs={vsg::DescriptorBuffer::create(resources->localReflectionState,0),
        vsg::DescriptorBuffer::create(transfer,1,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
        vsg::DescriptorImage::create(resources->skyLighting,2),vsg::DescriptorImage::create(resources->reflection,3),
        vsg::DescriptorBuffer::create(resources->reflectionState,4)};
    filterState=vsg::DescriptorBuffer::create(resources->localReflectionState,2);
    pass=vsg::Switch::create();
    resources->localReflectionPass->addChild(pass);
    staged.resize(width*height*3);
}

vsg::ref_ptr<vsg::Commands> LocalReflection::Impl::encode(const vsg::ImageInfoList& scratch,
                                                        vsg::ref_ptr<vsg::Command> filterBarrier) {
    auto nodes=vsg::Commands::create();
    const auto binding=[](uint32_t slot,VkDescriptorType type) {
        return VkDescriptorSetLayoutBinding{slot,type,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr};
    };
    const auto storage=[](const auto& info,uint32_t slot) {
        auto output=vsg::ImageInfo::create(vsg::ref_ptr<vsg::Sampler>{},info->imageView,VK_IMAGE_LAYOUT_GENERAL);
        return vsg::DescriptorImage::create(output,slot,0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE);
    };
    const auto addPass=[&](size_t index,std::string_view shader,const vsg::DescriptorSetLayoutBindings& slots,
                           const vsg::Descriptors& descriptors,uint32_t layers) {
        auto& pipeline=pipelines[index];
        if(!pipeline) {
            auto layout=vsg::DescriptorSetLayout::create(slots);
            auto pipelineLayout=vsg::PipelineLayout::create(vsg::DescriptorSetLayouts{layout},vsg::PushConstantRanges{});
            pipeline=vsg::ComputePipeline::create(pipelineLayout,earthShader(shader));
        }
        const auto& pipelineLayout=pipeline->layout;
        auto set=vsg::DescriptorSet::create(pipelineLayout->setLayouts.front(),descriptors);
        nodes->addChild(vsg::BindComputePipeline::create(pipeline));
        nodes->addChild(vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_COMPUTE,pipelineLayout,0,set));
        nodes->addChild(vsg::Dispatch::create(width/8,height/8,layers));
    };
    auto capture=captureInputs;
    capture.push_back(storage(scratch[0],5));
    addPass(0,"local_reflection_capture.comp",
        {binding(0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),binding(1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
         binding(2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),binding(3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),
         binding(4,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER),binding(5,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE)},
        capture,1);
    nodes->addChild(std::move(filterBarrier));
    addPass(1,"local_reflection_filter.comp",
        {binding(0,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER),binding(1,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE),
         binding(2,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER)},
        {vsg::DescriptorImage::create(scratch[0],0),storage(scratch[1],1),filterState},levels);
    return nodes;
}

void LocalReflection::Impl::disable() {
    if(pass)pass->setAllChildren(false);
    auto& state=*resources->localReflectionState;
    if(state[8].w!=0.f){state[8].w=0.f;state.dirty();}
}

LocalReflection::LocalReflection(std::shared_ptr<rockyenv::CloudGpuResources> resources,render::LightingFrameContext frame)
    :impl_(std::make_unique<Impl>(std::move(resources),std::move(frame))) {}
LocalReflection::~LocalReflection() {
    if(impl_->worker.valid())impl_->worker.wait();
    impl_->disable();
    if(impl_->pass)impl_->attachments.reset(*impl_->pass);
    auto& children=impl_->resources->localReflectionPass->children;
    children.erase(std::remove(children.begin(),children.end(),impl_->pass),children.end());
}

void LocalReflection::resetScene() {
    auto& s=*impl_;
    s.draft.reset();
    s.published.reset();
    s.sceneRevision=0;
    s.gpuValidatedRevision=0;
    s.needsUpload=s.needsGpu=false;
    s.eligible=false;
    s.disable();
    if(s.pass)s.attachments.reset(*s.pass);
}

void LocalReflection::setResident(bool resident) {
    auto& s=*impl_;
    if(!s.pass)return;
    s.needsUpload=bool(s.published);
    if(!resident) {
        s.disable();
        s.eligible=false;
        s.gpuValidatedRevision=0;
        s.attachments.reset(*s.pass);
    }
}

void LocalReflection::update(VoxelSceneSnapshotPtr scene,const vsg::Camera& camera,
                             const rockyenv::AtmosphereState& atmosphere,const std::function<bool()>& mayRefresh) {
    auto& s=*impl_;
    s.eligible=false;
    const auto* look=camera.viewMatrix.cast<vsg::LookAt>().get();
    if(!s.pass||s.resources->localReflection->imageLayout!=VK_IMAGE_LAYOUT_GENERAL||s.failed||!scene||scene->ocean||!look||vsg::length(look->eye-look->center)>240.||
       (*s.resources->reflectionState)[0].y<=0.f) {s.disable();return;}
    s.sceneRevision=scene->contentRevision;
    const auto chart=simcore::geo::makeEnuToWorldMatrix(scene->anchor);
    const auto toScene=vsg::inverse(chart);
    const auto focus=toScene*look->center;
    if(!std::isfinite(vsg::length(focus))||vsg::length(focus)>120000.) {s.disable();return;}
    s.eligible=true;
    const auto now=Clock::now();
    auto observer=toScene*look->eye-focus;
    observer.y=0.;
    const double distance=vsg::length(observer);
    const auto target=focus+observer*std::min(.5,8./std::max(distance,.01))+vsg::dvec3(0,2.5,0);
    const auto offset=target-s.desiredOrigin;
    if(!s.stamps||s.desiredChart!=chart||std::abs(offset.x)>8.||std::abs(offset.z)>8.||std::abs(offset.y)>3.5) {
        // Preserve the clearance above the focus when quantizing altitude.
        s.desiredOrigin={std::round(target.x/8.)*8.,std::ceil(target.y/4.)*4.,std::round(target.z/8.)*8.};
        s.desiredChart=chart;
    }
    const auto sun=vsg::dvec3(atmosphere.sun_dir_enu),moon=vsg::dvec3(atmosphere.moon_dir_enu);
    const auto querySun=vsg::length(atmosphere.sun_light)>1.e-5f?sun:vsg::dvec3{};
    const auto queryMoon=vsg::length(atmosphere.moon_light)>1.e-5f?moon:vsg::dvec3{};
    const auto goalChanged=[&](const Capture& capture) {
        return capture.chart!=chart||capture.origin!=s.desiredOrigin||
            vsg::length(capture.sun-querySun)>.035||vsg::length(capture.moon-queryMoon)>.055;
    };
    if(s.draft&&(goalChanged(*s.draft)||s.draft->scene->contentRevision!=scene->contentRevision))s.draft.reset();
    if(s.published&&s.published->scene->contentRevision!=scene->contentRevision) {
        if(localGeometryChanged(*s.published,*scene,false)) {
            s.published.reset();
            s.gpuValidatedRevision=0;
        } else {
            if(s.gpuValidatedRevision==s.published->scene->contentRevision&&!s.needsUpload)
                s.gpuValidatedRevision=scene->contentRevision;
            s.published->scene=scene; // unchanged geometry throughout the capture footprint
        }
    }
    bool upload=false;
    if(s.worker.valid()&&s.worker.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {
            const auto batch=s.worker.get();
            if(s.draft&&s.draft->stamp==batch.stamp) {
                std::copy(batch.transfer.begin(),batch.transfer.end(),s.staged.begin()+batch.first*width*3);
                s.stagedHits+=batch.hits;
                s.draftTraceMs+=batch.ms;
                s.maxBatchMs=std::max(s.maxBatchMs,batch.ms);
                s.nextRow+=rowsPerTask;
                if(s.nextRow==height) {
                    std::copy(s.staged.begin(),s.staged.end(),s.transfer->begin());
                    s.needsUpload=true;
                    s.lastTraceMs=s.draftTraceMs;
                    s.hits=s.stagedHits;
                    s.published=std::move(s.draft);
                    s.draft.reset();
                    ++s.publications;
                    upload=true;
                }
            } else ++s.discarded;
        } catch(const std::exception&) {
            s.failed=true;s.disable();return;
        }
    }

    if(!s.draft&&!upload) {
        const bool checkPose=now-s.lastPoseCheck>=std::chrono::milliseconds(250);
        if(checkPose)s.lastPoseCheck=now;
        if(!s.published||goalChanged(*s.published)||localGeometryChanged(*s.published,*scene,checkPose)) {
            s.draft=Capture{scene,chart,s.desiredOrigin,querySun,queryMoon,++s.stamps};
            s.nextRow=0;
            s.stagedHits=0;
            s.draftTraceMs=0.;
        }
    }
    if(s.draft&&!s.worker.valid()&&mayRefresh()) {
        static SceneTasks workers(2,1);
        s.worker=workers.submit(SceneTaskKind::Scene,[capture=*s.draft,first=s.nextRow] {return traceRows(capture,first);});
        ++s.traceBatches;
    }

    if(!s.published||s.published->chart!=chart) {s.needsGpu=false;s.disable();return;}
    auto& state=*s.resources->localReflectionState;
    const auto view=toScene*vsg::inverse(camera.viewMatrix->transform());
    std::array<vsg::vec4,14> next;
    for(int i=0;i<4;++i){next[i]=vsg::vec4(view[i]);next[4+i]=vsg::vec4(chart[i]);}
    next[8]=vsg::vec4(vsg::vec3(s.published->origin),s.hits?1.f:0.f);
    next[9]=vsg::vec4(vsg::vec3(halfExtent),float(reach));
    next[10]=vsg::vec4(vsg::vec3(sun),0.f);next[11]=vsg::vec4(atmosphere.sun_light,0.f);
    next[12]=vsg::vec4(vsg::vec3(moon),0.f);next[13]=vsg::vec4(atmosphere.moon_light,0.f);
    const bool exposureChanged=!std::equal(next.begin()+10,next.end(),state.data()+10);
    const float skyRevision=(*s.resources->reflectionState)[0].w;
    s.needsGpu=s.needsUpload||((s.skyRevision!=skyRevision||exposureChanged||(state[8].w==0.f&&s.hits))&&
        now-s.lastDispatch>=std::chrono::milliseconds(180));
    const bool relight=s.needsGpu&&mayRefresh();
    if(!relight) {
        std::copy(state.data()+8,state.data()+14,next.begin()+8);
        if(s.gpuChart!=chart||s.gpuValidatedRevision!=scene->contentRevision)next[8].w=0.f;
    }
    if(!std::equal(next.begin(),next.end(),state.begin())) {
        std::copy(next.begin(),next.end(),state.begin());
        state.dirty();
    }
    if(relight) {
        if(s.needsUpload)s.transfer->dirty();
        s.attachments.dispatch(*s.pass,scene->contentRevision,{s.resources->localReflectionCapture,s.resources->localReflection},
            [&](const auto& images,auto barrier){return s.encode(images,std::move(barrier));});
        s.needsUpload=s.needsGpu=false;
        s.gpuChart=chart;
        s.gpuValidatedRevision=scene->contentRevision;
        s.lastDispatch=now;s.skyRevision=skyRevision;++s.dispatches;
    } else s.pass->setAllChildren(false);
}

bool LocalReflection::refreshing() const {
    const auto& s=*impl_;
    return s.eligible&&!s.failed&&(s.draft||s.worker.valid()||s.needsGpu);
}

nlohmann::json LocalReflection::stats() const {
    const auto& s=*impl_;
    return {{"active",(*s.resources->localReflectionState)[8].w>0.f},{"capture_size",{width,height}},
        {"scene_content_revision",s.sceneRevision},
        {"gpu_work_revision",s.attachments.revision()},
        {"published_content_revision",s.published?s.published->scene->contentRevision:0},
        {"pending_content_revision",s.draft?s.draft->scene->contentRevision:0},
        {"origin_m",{s.desiredOrigin.x,s.desiredOrigin.y,s.desiredOrigin.z}},
        {"hits",s.hits},{"trace_batches",s.traceBatches},{"publications",s.publications},
        {"dispatches",s.dispatches},{"stale_rows",s.discarded},{"pending",bool(s.draft)},
        {"last_trace_ms",s.lastTraceMs},{"max_trace_batch_ms",s.maxBatchMs},{"failed",s.failed}};
}
}
