#include "DisplayQueue.h"
#include <vsgraysim/render/NativeVoxelRenderer.h>
#include <stdexcept>
#include <future>
#include <utility>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <unistd.h>

namespace vsgraysim::engine {
struct DisplayQueue::State {
    std::unique_ptr<render::NativeVoxelRenderer> device;
    std::future<decltype(device)> warming;
    std::optional<render::NativeVoxelFrame> completed;
    float scale=1.f;
    unsigned warmWidth=0,warmHeight=0;
    unsigned width=0,height=0,queued=0;
    int peer=-1;
    bool publisher=false;
    ~State(){if(peer>=0)close(peer);}
};
DisplayQueue::DisplayQueue():state_(std::make_unique<State>()){}
DisplayQueue::~DisplayQueue()=default;
void DisplayQueue::connectProducts(int socket,bool publisher){
    auto& s=*state_;
    if(s.queued)throw std::logic_error("GPU product channel changed mid-frame");
    const int copy=socket<0?-1:fcntl(socket,F_DUPFD_CLOEXEC,0);
    if(socket>=0&&copy<0)throw std::invalid_argument("invalid GPU product descriptor");
    try {if(s.device)s.device->connectProducts(copy,publisher);}
    catch(...){if(copy>=0)close(copy);throw;}
    if(s.peer>=0)close(s.peer);
    s.peer=copy;
    s.publisher=publisher;
}
void DisplayQueue::resetHistory() {
    if(state_->queued)throw std::logic_error("history reset while rendering");
    if(state_->device)state_->device->resetHistory();
}
bool DisplayQueue::accepts(unsigned w,unsigned h) const noexcept {
    const auto& s=*state_;
    return !s.queued||(s.queued<2&&s.width==w&&s.height==h);
}
void DisplayQueue::setRenderScale(float scale) {
    if(!(scale>=.5f&&scale<=1.f))throw std::invalid_argument("render scale outside [0.5,1]");
    auto& s=*state_;
    if(s.scale==scale)return;
    if(s.queued)throw std::logic_error("drain frames before changing render scale");
    s.warming={};s.device.reset();s.scale=scale;
}
namespace {
auto createDisplayDevice(unsigned w,unsigned h,float scale) {
    const VkExtent2D source{uint32_t(std::ceil(w*double(scale))),uint32_t(std::ceil(h*double(scale)))};
    return std::make_unique<render::NativeVoxelRenderer>(source,render::NativeVoxelRenderer::DisplayWorker{{w,h}});
}
}
void DisplayQueue::prewarm(unsigned w,unsigned h) {
    auto& s=*state_;
    // At most one speculative device. The worker owns no camera, scene or
    // socket state. Join before consuming the device on the submit thread.
    if(!w||!h||s.device||s.warming.valid()||std::getenv("VSGRAYSIM_SYNC_VIEW_DEVICE"))return;
    try {
        s.warming=std::async(std::launch::async,createDisplayDevice,w,h,s.scale);
        s.warmWidth=w;s.warmHeight=h;
    }catch(const std::system_error&){} // Fall back to synchronous preparation.
}
void DisplayQueue::prepare(unsigned w,unsigned h) {
    auto& s=*state_;
    if(!accepts(w,h))throw std::logic_error("collect pending display frames first");
    if(!s.device||w!=s.width||h!=s.height) {
        decltype(s.device) device;
        if(s.warming.valid()) {
            if(s.warmWidth==w&&s.warmHeight==h)device=s.warming.get();
            else s.warming={}; // release stale extent before allocating a replacement
        }
        if(!device)device=createDisplayDevice(w,h,s.scale);
        if(s.peer>=0)device->connectProducts(s.peer,s.publisher);
        device->prewarmProducts();
        s.device=std::move(device);
        s.width=w;
        s.height=h;
    }
}
void DisplayQueue::submit(const render::NativeVoxelScene& scene,const render::NativeVoxelView& view,unsigned w,unsigned h,const std::function<void()>& ready,Selection* selection) {
    prepare(w,h);
    auto& s=*state_;
    render::NativeVoxelRenderer::CompletionSink sink;
    if(s.queued&&ready&&!s.completed)sink=[&](render::NativeVoxelFrame&& frame) {
        s.completed.emplace(std::move(frame));
        ready();
    };
    if(selection)s.device->enqueueDisplay(scene,view,*selection,sink);
    else s.device->enqueuePipelined(scene,view,render::NativeVoxelReadback::DisplayRgba8,sink);
    ++s.queued;
}
std::optional<std::vector<std::uint8_t>> DisplayQueue::collect(bool wait,sdk::ComputedFrame* products,sdk::ResidencyFrame* residency,sdk::SharedPageFrame* pages,sdk::DynamicPageFrame* dynamic,sdk::ResourcePlanFrame* plan,sdk::AdaptiveQualityFrame* quality,sdk::ShadingFrame* shading) {
    auto& s=*state_;
    if(!s.queued)return {};
    auto out=s.completed?std::exchange(s.completed,std::nullopt):
        wait?std::optional{s.device->collect()}:s.device->tryCollect();
    if(!out)return {};
    --s.queued;
    if(std::getenv("VSGRAYSIM_LOG_VIEW_RESIDENCY")) {
        std::fprintf(stderr,"view frame %llu pending light %u/%u geometry %u uploads %llu/%llu pressure %d probes %u/%u shadows %u tier %u\n",
            static_cast<unsigned long long>(out->serial),out->pendingLightingGeometry,out->pendingLightingProbes,
            out->pendingGeometryPromotions,static_cast<unsigned long long>(out->geometryUploadBytes),
            static_cast<unsigned long long>(out->textureUploadBytes),int(out->residencyPressure),
            out->sharedSolidProbes,out->solidProbeRefreshed,out->sharedShadowPages,unsigned(out->qualityTier));
    }
    if(out->cpuTiming&&std::getenv("VSGRAYSIM_LOG_GPU_PASSES")) {
        const auto& t=*out->cpuTiming;
        std::fprintf(stderr,"host %llu setup %.3f prepare %.3f upload %.3f schedule %.3f record %.3f submit %.3f history %.3f fence %.3f read %.3f retire %.3f index %.3f demand %.3f geometry %.3f light %.3f trace %.3f shadow %.3f\n",
            static_cast<unsigned long long>(out->serial),t.setupMs,t.prepareMs,t.uploadsMs,t.scheduleMs,t.recordMs,
            t.submitMs,t.historyMs,t.fenceWaitMs,t.readbackMs,t.retireMs,t.pageIndexMs,t.solidDemandMs,
            t.geometryPlanMs,t.lightingMs,t.solidTraceMs,t.shadowPlanMs);
    }
    if(!out->gpuPassTimings.empty()&&std::getenv("VSGRAYSIM_LOG_GPU_PASSES")){
        for(const auto& pass:out->gpuPassTimings)if(pass.gpuMs>.05)
            std::fprintf(stderr,"pass %llu %s %.4f\n",static_cast<unsigned long long>(out->serial),pass.name.c_str(),pass.gpuMs);
        std::fprintf(stderr,"opaque %llu %.3f %.3f %.3f tiles %u %u %u sea %u cached %u probes %u shadows %u fit %llu\n",
            static_cast<unsigned long long>(out->serial),out->opaqueStagesMs[0],out->opaqueStagesMs[1],out->opaqueStagesMs[2],
            out->solidTileClasses[0],out->solidTileClasses[1],out->solidTileClasses[2],out->oceanTilesSubmitted,out->cachedModelTiles,
            out->solidProbeRefreshed,out->shadowPagesReused,static_cast<unsigned long long>(out->materialFitBytes));
    }
    if(products){
        using sdk::ProductUse;
        auto use=[](bool active,bool hit){
            return !active?ProductUse::Unused:hit?ProductUse::Reused:ProductUse::Generated;
        };
        *products={use(out->skyRadianceUsed,out->skyRadianceReused),
                   use(out->oceanCompute,out->oceanSpectrumReused),
                   out->computedResidentBytes,out->computedBudgetBytes,
                   use(true,!out->opticalTableUploadBytes),
                   use(out->cloudShadowTilesUpdated||out->cloudShadowReused,out->cloudShadowReused),
                   use(out->cloudDensityUsed,out->cloudDensityReused),
                   use(out->cloudOpticsUsed,out->cloudOpticsReused),
                   out->opticalTableUploadBytes,out->sharedSolidProbes,out->shadowPagesReused,out->sharedShadowPages,
                   out->importedImages,out->exportedImages,out->importedImageBytes,out->terrainProbesReused,
                   out->computeClients,out->discoveryFallbacks,out->discoveryWaitUs,
                   out->globalComputeBudgetBytes,out->autoExportsTotal};
    }
    if(residency){
        residency->globalResidentBytes=out->globalResidentBytes;
        residency->globalResidencyLimit=out->globalResidencyLimit;
        residency->terrainCacheBytes=out->terrainCacheBytes;
        residency->geometryCacheBytes=out->geometryCacheBytes;
        residency->textureCacheBytes=out->textureCacheBytes;
        residency->lightingCacheBytes=out->lightingCacheBytes;
        residency->residencyMembers=out->residencyMembers;
        residency->asyncRequests=out->asyncRequests;
        residency->readyOnArrival=out->readyOnArrival;
        residency->directImages=out->directImages;
        residency->avoidedCopyBytes=out->avoidedCopyBytes;
        residency->residencyPressure=out->residencyPressure;
    }
    if(shading)*shading={out->passTiers,out->passCosts,out->passCoverage,out->passBudgets,
                         out->solarCacheHit,out->retainedProbeBytes};
    if(quality)*quality={out->gpuMs,out->qualityBudgetMs,out->solarDiskRangeM,out->brickPartitions,
                          out->qualityTier,out->expandedEdgeSampling,out->cloudTemporalResolved&&!out->cloudCheckerboard};
    if(plan)*plan={out->privateBrickBytes,out->readReplicaBytes,out->readReplicaBudget,
                   out->modelDevicePages,out->modelDeviceMisses,out->readReplicaWaits,
                   out->weatherCacheVersions,out->probeCacheVersions};
    if(dynamic){
        *dynamic={out->adoptedSolidBytes,out->adoptedChartBytes,out->adoptedSpatialBytes,
                  out->solidCowBytes,out->chartCowBytes,out->solidUploadBytes,out->terrainTextureBytes,
                  out->solidBankDetaches,out->adoptedProbeBlocks,out->sharedSolidProbes,
                  out->terrainDevicePages,out->terrainDeviceMisses,out->terrainDeviceEvicted};
    }
    if(pages){
        pages->pageUploadBytesSaved=out->pageUploadBytesSaved;
        pages->publisherCopyBytesSaved=out->publisherCopyBytesSaved;
        pages->importedGeometryPages=out->importedGeometryPages;
        pages->importedTexturePages=out->importedTexturePages;
        pages->importedTerrainPages=out->importedTerrainPages;
        pages->sharedPageCount=out->sharedPageCount;
        pages->pageTimelineWaits=out->pageTimelineWaits;
        pages->assetWaitUs=out->assetWaitUs;
        pages->localPageHits=out->localPageHits;
    }
    return std::move(out->displayRgba);
}
}
