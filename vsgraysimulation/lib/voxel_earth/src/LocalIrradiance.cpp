#include <vsgraysim/scene_adapter/GeoFrame.h>
#include <vsgraysim/render/LocalLightingBudget.h>
#include <vsgraysim/earth/LocalIrradiance.h>
#include <vsgraysim/earth/SceneTasks.h>
#include <vsgraysim/render/LocalLightingAttachments.h>
#include <vsgraysim/earth/VoxelEarthPatch.h>
#include <rocky_env/EnvApi.h>
#include "EarthShader.h"
#include "LocalSurfaceQuery.h"
#include <vsg/all.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <map>

namespace vsgraysim::earth {
namespace {
using Clock=std::chrono::steady_clock;
using Key=std::array<int,3>;
constexpr int width=9,height=5,depth=9;
constexpr int probes=width*height*depth, rays=24, batchSize=40;
constexpr double spacing=5., shadowReach=80.;
// Include surfaces across the full horizontal probe footprint. Constant
// radiance travels without distance falloff along these solid-angle samples.
const double reach=std::getenv("VSGRAYSIM_REFERENCE_LOCAL_BOUNCE_DISTANCE")?20.:(width-1)*spacing;

struct Ray {
    vsg::vec4 normal;
    vsg::vec4 material;
    vsg::vec4 emission;
};
using Transfer=std::array<Ray,rays>;
struct Probe {
    uint64_t stamp=0;
    bool valid=false;
    Transfer transfer{};
};
struct Request {Key key; uint64_t stamp;};
struct Result {
    std::vector<std::pair<Request,Transfer>> values;
    uint64_t contentRevision=0;
    double ms=0.;
    size_t hits=0;
};
vsg::dvec3 point(const Key& key) {return {spacing*key[0],spacing*key[1],spacing*key[2]};}

using namespace local_surface;

Result build(VoxelSceneSnapshotPtr scene,std::vector<Request> requests,
             const vsg::dvec3& sun,const vsg::dvec3& moon) {
    const auto started=Clock::now();
    Result result;
    result.contentRevision=scene->contentRevision;
    vsg::dbox work;
    const auto margin=vsg::dvec3(reach+shadowReach,reach+shadowReach,reach+shadowReach);
    for(const auto& request:requests){work.add(point(request.key)-margin);work.add(point(request.key)+margin);}
    std::vector<Entity> entities;
    for(const auto& [id,o]:scene->objects) {
        auto pose=simcore::toScene(o.pose(scene->tick,scene->fixedStep));
        auto bounds=worldBounds(o.localBounds(),pose);
        if(overlaps(bounds,work)&&!o.surface().indices().empty())
            entities.push_back({&o,pose,vsg::inverse(pose),bounds,tint(o)});
    }
    result.values.reserve(requests.size());
    for(const auto& request:requests) {
        Transfer transfer{};
        for(int i=0;i<rays;++i) {
            const double y=1.-2.*(i+.5)/rays;
            const double phi=6.283185307179586*std::fmod(.61803398875*i,1.);
            const double radius=std::sqrt(1.-y*y);
            const vsg::dvec3 ray(radius*std::cos(phi),y,radius*std::sin(phi));
            const auto hit=trace(entities,point(request.key),ray,reach);
            if(!hit.entry)continue;
            ++result.hits;
            auto& sample=transfer[i];
            const bool backFace=vsg::dot(hit.normal,ray)>=0.;
            sample.normal=vsg::vec4(vsg::vec3(hit.normal),backFace?2.f:1.f);
            if(backFace)continue;
            const auto origin=hit.position+hit.normal*.025;
            const auto visible=[&](const vsg::dvec3& light) {
                return vsg::dot(light,hit.normal)>0.&&!trace(entities,origin,light,shadowReach).entry;
            };
            sample.material=vsg::vec4(vsg::vec3(hit.albedo.xyz),float((visible(sun)?1:0)|(visible(moon)?2:0)));
            sample.emission=vsg::vec4(hit.emission,0.f);
        }
        result.values.emplace_back(request,std::move(transfer));
    }
    result.ms=std::chrono::duration<double,std::milli>(Clock::now()-started).count();
    return result;
}
}

vsg::ref_ptr<vsg::ImageInfo> makeLocalIrradianceResult() {
    if(std::getenv("VSGRAYSIM_REFERENCE_INDIRECT_LIGHTING"))return {};
    // Six directional bounce layers and six sky transmission layers per depth slice.
    return render::makeLocalLightingResult(width,height,depth*12,VK_IMAGE_VIEW_TYPE_2D_ARRAY,
                                           VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE);
}

struct LocalIrradiance::Impl {
    Impl(std::shared_ptr<rockyenv::CloudGpuResources> resources,render::LightingFrameContext frame)
        :cloud(std::move(resources)),attachments(std::move(frame)){}
    std::shared_ptr<rockyenv::CloudGpuResources> cloud;
    render::LocalLightingAttachments attachments;
    vsg::ref_ptr<vsg::Switch> pass;
    vsg::ref_ptr<vsg::vec4Array> samples;
    vsg::ref_ptr<vsg::ComputePipeline> pipeline;
    vsg::Descriptors inputs;
    std::map<Key,Probe> cache;
    std::optional<Key> base;
    std::future<Result> pending;
    std::future<std::optional<vsg::dvec3>> pendingFocus;
    std::optional<vsg::dvec3> visibleFocus;
    vsg::dvec3 focusEye,focusTarget;
    uint64_t focusRevision=0;
    bool hasFocusRequest=false;
    VoxelSceneSnapshotPtr observed;
    vsg::dmat4 observedChart;
    vsg::dvec3 sampledSun{},sampledMoon{};
    float skyRevision=-1.f;
    uint64_t nextStamp=1,traceBatches=0,published=0,uploads=0,invalidated=0,rejected=0,dispatches=0;
    uint64_t pendingRevision=0;
    size_t resident=0,hits=0,lastDirty=0;
    double lastTraceMs=0.,peakTraceMs=0.;
    bool stopped=false,eligible=false,needsPublish=false,needsTrace=false,needsGpu=false;
    vsg::dmat4 gpuChart;

    void initialize();
    vsg::ref_ptr<vsg::Commands> encode(const vsg::ImageInfo&);
    void invalidate(const vsg::dbox&,const vsg::dvec3& sun,const vsg::dvec3& moon);
    void compare(VoxelSceneSnapshotPtr,const vsg::dvec3& sun,const vsg::dvec3& moon);
    void disable();
};

void LocalIrradiance::Impl::initialize() {
    if(!cloud->localLightingSurface)return;
    samples=vsg::vec4Array::create(probes*rays*3,vsg::vec4{});
    samples->properties.dataVariance=vsg::DYNAMIC_DATA;
    pass=vsg::Switch::create();
    cloud->localIrradiancePass->addChild(pass);
}

vsg::ref_ptr<vsg::Commands> LocalIrradiance::Impl::encode(const vsg::ImageInfo& scratch) {
    if(!pipeline) {
        auto bindings=vsg::DescriptorSetLayout::create(vsg::DescriptorSetLayoutBindings{
        {0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {4,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr},
        {5,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,1,VK_SHADER_STAGE_COMPUTE_BIT,nullptr}});
        auto layout=vsg::PipelineLayout::create(vsg::DescriptorSetLayouts{bindings},vsg::PushConstantRanges{});
        pipeline=vsg::ComputePipeline::create(layout,earthShader("local_irradiance.comp"));
        inputs={vsg::DescriptorBuffer::create(cloud->localIrradianceState,0),
            vsg::DescriptorBuffer::create(samples,1,0,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER),
            vsg::DescriptorImage::create(cloud->skyLighting,2),
            vsg::DescriptorImage::create(cloud->reflection,3),
            vsg::DescriptorBuffer::create(cloud->reflectionState,4)};
    }
    auto descriptors=inputs;
    auto storage=vsg::ImageInfo::create(vsg::ref_ptr<vsg::Sampler>{},scratch.imageView,VK_IMAGE_LAYOUT_GENERAL);
    descriptors.push_back(vsg::DescriptorImage::create(storage,5,0,VK_DESCRIPTOR_TYPE_STORAGE_IMAGE));
    const auto& layout=pipeline->layout;
    auto set=vsg::DescriptorSet::create(layout->setLayouts.front(),descriptors);
    auto commands=vsg::Commands::create();
    commands->addChild(vsg::BindComputePipeline::create(pipeline));
    commands->addChild(vsg::BindDescriptorSet::create(VK_PIPELINE_BIND_POINT_COMPUTE,layout,0,set));
    commands->addChild(vsg::Dispatch::create((width+3)/4,(height+3)/4,depth*6));
    return commands;
}

void LocalIrradiance::Impl::invalidate(const vsg::dbox& bounds,const vsg::dvec3& sun,const vsg::dvec3& moon) {
    if(!bounds.valid())return;
    const vsg::dvec3 margin(reach,reach,reach);
    const vsg::dbox affected(bounds.min-margin,bounds.max+margin);
    for(auto& [key,probe]:cache) {
        const auto p=point(key);
        // The bounce origin may be anywhere within reach of the probe. Test
        // that footprint along each light ray, without joining the sweeps.
        if(!rayOverlaps(affected,p,sun,shadowReach)&&!rayOverlaps(affected,p,moon,shadowReach))continue;
        if(probe.valid)++invalidated;
        probe.valid=false;
        probe.stamp=nextStamp++;
    }
}

void LocalIrradiance::Impl::compare(VoxelSceneSnapshotPtr scene,const vsg::dvec3& sun,const vsg::dvec3& moon) {
    if(scene==observed)return;
    if(!observed){observed=std::move(scene);return;}
    if(scene->contentRevision==observed->contentRevision&&scene->tick>=observed->tick&&
       scene->timeSeconds()-observed->timeSeconds()<.16)return;
    auto prior=observed;
    observed=scene;
    auto bound=[&](const auto& state,const auto& object) {
        return worldBounds(object.localBounds(),simcore::toScene(object.pose(state.tick,state.fixedStep)));
    };
    for(const auto& [id,old]:prior->objects) {
        auto next=scene->objects.find(id);
        if(next==scene->objects.end()){invalidate(bound(*prior,old),sun,moon);continue;}
        const auto& object=next->second;
        const auto pose=simcore::toScene(object.pose(scene->tick,scene->fixedStep));
        const bool samePose=pose==simcore::toScene(old.pose(prior->tick,prior->fixedStep));
        const bool sameTint=tint(old)==tint(object);
        if(samePose&&sameTint) {
            if(&old.surface()==&object.surface())continue;
            if(visitVoxelEarthDisplayChanges(old,object,[&](const VoxelChangeRegion& region) {
                VoxelBounds changed{{region.min[0],region.min[1],region.min[2]},
                                  {region.max[0],region.max[1],region.max[2]}};
                // The column visitor locates the horizontal footprint only.
                changed.min.y=std::min(old.localBounds().min.y,object.localBounds().min.y);
                changed.max.y=std::max(old.localBounds().max.y,object.localBounds().max.y);
                invalidate(worldBounds(changed,pose),sun,moon);
            }))continue;
        }
        auto affected=bound(*prior,old);
        const auto updated=bound(*scene,object);
        affected.add(updated.min);
        affected.add(updated.max);
        invalidate(affected,sun,moon);
    }
    for(const auto& [id,object]:scene->objects)
        if(prior->objects.find(id)==prior->objects.end())invalidate(bound(*scene,object),sun,moon);
}

void LocalIrradiance::Impl::disable() {
    if(pass)pass->setAllChildren(false);
    auto& state=*cloud->localIrradianceState;
    if(state[9].w!=0.f){state[9].w=0.f;state.dirty();}
}

LocalIrradiance::LocalIrradiance(std::shared_ptr<rockyenv::CloudGpuResources> cloud,render::LightingFrameContext frame)
    :impl_(std::make_unique<Impl>(std::move(cloud),std::move(frame))) {impl_->initialize();}
LocalIrradiance::~LocalIrradiance() {
    auto& state=*impl_;
    // Worker futures come from SceneTasks, so their destructors do not join.
    // Finish the CPU traces before viewport teardown can reach cache shutdown.
    if(state.pending.valid())state.pending.wait();
    if(state.pendingFocus.valid())state.pendingFocus.wait();
    state.disable();
    if(state.pass)state.attachments.reset(*state.pass);
    auto& commands=state.cloud->localIrradiancePass->children;
    commands.erase(std::remove(commands.begin(),commands.end(),state.pass),commands.end());
}

void LocalIrradiance::resetScene() {
    auto& s=*impl_;
    s.cache.clear();
    s.observed.reset();
    s.base.reset();
    s.visibleFocus.reset();
    s.hasFocusRequest=false;
    s.resident=0;
    s.needsPublish=s.needsTrace=s.needsGpu=false;
    s.eligible=false;
    s.disable();
    if(s.pass)s.attachments.reset(*s.pass);
}

void LocalIrradiance::setResident(bool resident) {
    auto& s=*impl_;
    if(!s.pass)return;
    s.needsPublish=true;
    if(!resident) {
        s.disable();
        s.eligible=false;
        s.attachments.reset(*s.pass);
    }
}

void LocalIrradiance::update(VoxelSceneSnapshotPtr scene,const vsg::Camera& camera,const rockyenv::AtmosphereState& light,
                             const std::function<bool()>& mayRefresh) {
    auto& s=*impl_;
    s.eligible=false;
    const auto* look=camera.viewMatrix.cast<vsg::LookAt>().get();
    if(!s.pass||s.cloud->localIrradiance->imageLayout!=VK_IMAGE_LAYOUT_GENERAL||!scene||scene->ocean||s.stopped||!look||vsg::length(look->eye-look->center)>320.||
       (*s.cloud->reflectionState)[0].y<=0.f) {s.disable();return;}
    const auto chart=simcore::geo::makeEnuToWorldMatrix(scene->anchor);
    const auto worldToChart=vsg::inverse(chart);
    const auto target=worldToChart*look->center;
    if(!std::isfinite(vsg::length(target))||vsg::length(target)>120000.) {
        s.disable();return;
    }
    s.eligible=true;
    const auto eye=worldToChart*look->eye;
    static SceneTasks workers(2,1);
    if(chart!=s.observedChart||(s.observed&&s.observed->contentRevision!=scene->contentRevision)) {
        s.hasFocusRequest=false;
        s.visibleFocus.reset();
    }
    if(s.pendingFocus.valid()&&s.pendingFocus.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        const auto result=s.pendingFocus.get();
        if(s.hasFocusRequest&&s.focusRevision==scene->contentRevision&&
           vsg::length(target-s.focusTarget)<spacing&&vsg::length(eye-s.focusEye)<spacing)
            s.visibleFocus=result;
    }
    const auto viewRay=target-eye;
    const double focusDistance=vsg::length(viewRay);
    const bool focusMoved=!s.hasFocusRequest||s.focusRevision!=scene->contentRevision||
        vsg::length(target-s.focusTarget)>spacing*.5||vsg::length(eye-s.focusEye)>spacing*.5;
    if(focusMoved&&!s.pendingFocus.valid()&&focusDistance>1.e-3&&mayRefresh()) {
        s.focusEye=eye;s.focusTarget=target;s.focusRevision=scene->contentRevision;s.hasFocusRequest=true;
        if(s.visibleFocus&&vsg::length(*s.visibleFocus-target)>50.)s.visibleFocus.reset();
        s.pendingFocus=workers.submit(SceneTaskKind::Scene,[scene,eye,viewRay,focusDistance]() -> std::optional<vsg::dvec3> {
            // The camera pivot may be in empty space. A few central view rays
            // can still encounter a visible facade beside it.
            const double begin=std::max(0.,focusDistance-12.);
            const auto forward=viewRay/focusDistance;
            const auto horizontal=vsg::cross(forward,vsg::dvec3(0.,1.,0.));
            for(const double offset:{0.,-.12,.12,-.24,.24}) {
                const auto direction=vsg::normalize(forward+horizontal*offset);
                const auto hit=raycastVoxelScene(*scene,simcore::toBody(eye+direction*begin),simcore::toBody(direction),focusDistance-begin+40.);
                if(hit)return simcore::toScene(hit->position);
            }
            return std::nullopt;
        });
    }
    const auto focus=s.visibleFocus.value_or(target);
    Key base{int(std::floor(focus.x/spacing))-width/2,int(std::floor(focus.y/spacing))-height/2,
             int(std::floor(focus.z/spacing))-depth/2};
    bool changed=s.base!=base||chart!=s.observedChart;
    s.lastDirty=0;
    if(chart!=s.observedChart){s.cache.clear();s.observed.reset();s.observedChart=chart;}
    s.base=base;
    const auto sun=vsg::dvec3(light.sun_dir_enu),moon=vsg::dvec3(light.moon_dir_enu);
    const vsg::dvec3 traceSun=vsg::length(light.sun_light)>1.e-5f?sun:vsg::dvec3{};
    const vsg::dvec3 traceMoon=vsg::length(light.moon_light)>1.e-5f?moon:vsg::dvec3{};
    const auto invalidated=s.invalidated;
    if(vsg::length(traceSun-s.sampledSun)>.006||vsg::length(traceMoon-s.sampledMoon)>.008) {
        for(auto& [key,p]:s.cache) {
            if(p.valid)++s.invalidated;
            p.valid=false;
            p.stamp=s.nextStamp++;
        }
        s.sampledSun=traceSun;s.sampledMoon=traceMoon;
    }
    s.compare(scene,s.sampledSun,s.sampledMoon);
    s.lastDirty=s.invalidated-invalidated;
    changed|=s.lastDirty>0;

    if(s.pending.valid()&&s.pending.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        try {
            auto baked=s.pending.get();
            s.lastTraceMs=baked.ms;s.peakTraceMs=std::max(s.peakTraceMs,baked.ms);s.hits+=baked.hits;
            for(auto& [request,transfer]:baked.values) {
                auto probe=s.cache.find(request.key);
                if(baked.contentRevision!=scene->contentRevision||probe==s.cache.end()||
                   probe->second.stamp!=request.stamp){++s.rejected;continue;}
                probe->second.transfer=std::move(transfer);
                probe->second.valid=true;
                ++s.published;
                changed=true;
            }
        } catch(const std::exception&) {
            s.stopped=true;s.disable();return;
        }
    }

    const auto index=[](int x,int y,int z){return ((z*height+y)*width+x)*3*rays;};
    std::vector<Request> next;
    s.resident=0;
    for(int z=0;z<depth;++z)for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
        const Key key{base[0]+x,base[1]+y,base[2]+z};
        auto [it,inserted]=s.cache.try_emplace(key);
        if(inserted)it->second.stamp=s.nextStamp++;
        const auto& probe=it->second;
        if(probe.valid)++s.resident;
        else if(!s.pending.valid())next.push_back({key,probe.stamp});
        if(changed) {
            const int at=index(x,y,z);
            if(!probe.valid){(*s.samples)[at].w=-1.f;continue;}
            for(int i=0;i<rays;++i) {
                (*s.samples)[at+3*i]=probe.transfer[i].normal;
                (*s.samples)[at+3*i+1]=probe.transfer[i].material;
                (*s.samples)[at+3*i+2]=probe.transfer[i].emission;
            }
        }
    }
    s.needsTrace=!next.empty()||(focusMoved&&focusDistance>1.e-3);
    if(!next.empty()&&mayRefresh()) {
        const auto closest=[&](const Request& a,const Request& b) {
            return vsg::length(point(a.key)-focus)<vsg::length(point(b.key)-focus);
        };
        if(next.size()>batchSize) {
            std::nth_element(next.begin(),next.begin()+batchSize,next.end(),closest);
            next.resize(batchSize);
        }
        s.pendingRevision=scene->contentRevision;
        s.pending=workers.submit(SceneTaskKind::Scene,[scene,requests=std::move(next),sun=s.sampledSun,moon=s.sampledMoon]() mutable {
            return build(scene,std::move(requests),sun,moon);
        });
        ++s.traceBatches;
    }
    if(s.cache.size()>probes*3) {
        for(auto it=s.cache.begin();it!=s.cache.end();) {
            const auto& key=it->first;
            const bool outside=key[0]<base[0]-1||key[0]>base[0]+width||
                key[1]<base[1]-1||key[1]>base[1]+height||key[2]<base[2]-1||key[2]>base[2]+depth;
            if(outside)it=s.cache.erase(it);
            else ++it;
        }
    }

    auto& state=*s.cloud->localIrradianceState;
    const auto view=worldToChart*vsg::inverse(camera.viewMatrix->transform());
    std::array<vsg::vec4,14> data;
    for(int i=0;i<4;++i){data[i]=vsg::vec4(view[i]);data[4+i]=vsg::vec4(chart[i]);}
    data[8]=vsg::vec4(vsg::vec3(point(base)),float(spacing));
    data[9]=vsg::vec4(width,height,depth,s.resident?1.f:0.f);
    data[10]=vsg::vec4(vsg::vec3(sun),0.f);data[11]=vsg::vec4(light.sun_light,0.f);
    data[12]=vsg::vec4(vsg::vec3(moon),0.f);data[13]=vsg::vec4(light.moon_light,0.f);
    const auto skyRevision=(*s.cloud->reflectionState)[0].w;
    const bool lightingChanged=!std::equal(data.begin()+10,data.end(),state.data()+10)||
        s.skyRevision!=skyRevision||state[9].w==0.f;
    s.needsPublish|=changed;
    s.needsGpu=s.resident&&(s.needsPublish||lightingChanged);
    const bool dispatch=s.needsGpu&&mayRefresh();
    if(!dispatch) {
        std::copy(state.data()+8,state.data()+14,data.begin()+8);
        if(!s.resident||s.gpuChart!=chart||s.attachments.revision()!=scene->contentRevision)data[9].w=0.f;
    }
    if(!std::equal(data.begin(),data.end(),state.begin())) {
        std::copy(data.begin(),data.end(),state.begin());
        state.dirty();
    }
    if(dispatch) {
        if(s.needsPublish){s.samples->dirty();++s.uploads;}
        s.attachments.dispatch(*s.pass,scene->contentRevision,{s.cloud->localIrradiance},
            [&](const auto& images,auto){return s.encode(*images[0]);});
        s.needsPublish=s.needsGpu=false;
        s.gpuChart=chart;
        s.skyRevision=skyRevision;
        ++s.dispatches;
    } else s.pass->setAllChildren(false);
}

bool LocalIrradiance::refreshing() const {
    const auto& s=*impl_;
    return s.eligible&&!s.stopped&&(s.pending.valid()||s.pendingFocus.valid()||s.needsTrace||s.needsGpu);
}

nlohmann::json LocalIrradiance::stats() const {
    const auto& s=*impl_;
    nlohmann::json focus;
    if(s.visibleFocus)focus={s.visibleFocus->x,s.visibleFocus->y,s.visibleFocus->z};
    return {{"active",(*s.cloud->localIrradianceState)[9].w>0.f},{"resident",s.resident},{"surface_focus_m",focus},
        {"capacity",probes},{"scene_content_revision",s.observed?s.observed->contentRevision:0},
        {"gpu_work_revision",s.attachments.revision()},
        {"pending_content_revision",s.pending.valid()?s.pendingRevision:0},
        {"ray_hits",s.hits},{"published",s.published},{"invalidated",s.invalidated},
        {"invalidated_last_update",s.lastDirty},{"stale_results",s.rejected},{"trace_batches",s.traceBatches},
        {"uploads",s.uploads},{"dispatches",s.dispatches},{"pending",s.pending.valid()},
        {"last_trace_ms",s.lastTraceMs},{"peak_trace_ms",s.peakTraceMs},{"failed",s.stopped}};
}
}
