#include <vsgraysim/engine/Engine.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <iostream>
#include <fstream>
#include <limits>
#include <stdexcept>

using namespace vsgraysim::sdk;
struct Report { uint64_t hash; uint32_t sent; };
static Camera coastCamera(){
    Camera camera;
    camera.width=480;camera.height=270;
    camera.eye={-147.5,85,64.5};
    camera.target={-228,49.713478565216064,281};
    camera.verticalFovDegrees=52;
    return camera;
}

static int adaptive(const char* topic) {
    Simulation run(topic);
    World world;
    run.bind(world);
    Viewport source,view;
    const auto capture=std::getenv("VSGRAYSIM_TEST_QUALITY_CAPTURE");
    auto camera=coastCamera();
    if(capture) {
        camera.width=1280;camera.height=720;
        camera.eye={-147.5,37,85};
        camera.target={-181,17,174};
    }
    source.setCamera(camera);
    const auto origin=source.render(world.pin());
    source.waitForSurfacePrewarm();
    view.setResourcePriority(ResourcePriority::Foreground);
    try {
        view.setFrameBudgetMs(std::numeric_limits<float>::quiet_NaN());
        throw std::runtime_error("accepted a nonfinite frame deadline");
    } catch(const std::invalid_argument&) {}
    // Deliberately generous and tight budgets exercise transitions. Neither
    // is a performance target. Freeze the source so tile changes cannot
    // accidentally masquerade as extra samples.
    Viewport reference;
    reference.setResourcePriority(ResourcePriority::Foreground);
    ShadingFrame pass;
    auto replay=[&](){
        auto f=view.renderFrom(source,origin.serial);
        auto q=view.adaptiveQuality(f.serial).value();
        const auto shading=view.shading(f.serial).value();pass=shading;
        if(view.shading(f.serial-1))throw std::runtime_error("stale pass data");
        float measured=0;
        for(unsigned i=0;i<ShadingFrame::Count;++i){
            measured+=shading.gpuMs[i];
            if(shading.coverage[i]<0||shading.coverage[i]>1||shading.gpuMs[i]<0||
               shading.tier[i]>2||(!q.budgetMs&&shading.tier[i]))
                throw std::runtime_error("invalid shading feedback");
        }
        if(q.budgetMs&&q.gpuMs>0&&(!(measured>0)||measured>q.gpuMs+.1))
            throw std::runtime_error("pass timing missing or counted twice");
        if(view.adaptiveQuality(f.serial-1)||f.width!=origin.width||f.height!=origin.height||
           f.rgba.size()!=origin.rgba.size()||!f.terrainError.empty())
            throw std::runtime_error("invalid adaptive frame identity or size");
        std::cout<<"serial="<<f.serial<<" tier="<<unsigned(q.tier)<<" budget="<<q.budgetMs
                 <<" groups="<<q.brickPartitions<<" disk="<<q.solarDiskRangeM
                 <<" edges="<<q.expandedEdgeSampling<<" fullCloud="<<q.cloudFullRate
                 <<" upload="<<view.dynamicPages(f.serial)->solidUploadBytes<<std::endl;
        if(capture&&q.budgetMs==1000){
            const auto base=reference.renderFrom(source,origin.serial);
            if(q.tier==2) {
                auto write=[&](const Frame& image,const char* name){
                    std::ofstream raw(std::string(capture)+name+".rgba",std::ios::binary);
                    raw.write(reinterpret_cast<const char*>(image.rgba.data()),image.rgba.size());
                    if(!raw)throw std::runtime_error("could not save comparison");
                };
                write(base,"baseline");
                write(f,"promoted");
            }
        }else if(capture&&f.serial==1)reference.renderFrom(source,origin.serial);
        return q;
    };
    if(replay().tier)throw std::runtime_error("default quality changed");
    view.setFrameBudgetMs(1000);
    bool intermediate=false,promoted=false;
    for(int i=0;i<24;++i){
        auto q=replay();
        if(q.gpuMs<=0)return 77;
        intermediate|=q.tier==1;
        if(q.tier==2){
            promoted=pass.tier[ShadingFrame::Ground]||pass.tier[ShadingFrame::Solid]||
                     pass.tier[ShadingFrame::Lighting]||pass.tier[ShadingFrame::Clouds]||pass.tier[ShadingFrame::Ocean];
            promoted=promoted&&(q.solarDiskRangeM==400||q.expandedEdgeSampling||q.cloudFullRate);
            if(!promoted)continue;
            break;
        }
    }
    if(!intermediate||!promoted)throw std::runtime_error("no adaptive sampling promotion");
    view.setFrameBudgetMs(.01f);
    if(replay().tier)throw std::runtime_error("deadline change retained old promotion");
    view.setFrameBudgetMs(0);
    if(replay().budgetMs||source.adaptiveQuality(origin.serial)->tier)
        throw std::runtime_error("quality settings leaked between viewports");
    return 0;
}

int main(int argc,char** argv) try {
    if(argc==3&&std::string(argv[2])=="--quality")return adaptive(argv[1]);
    const bool fallback=argc==3&&std::string(argv[2])=="--fallback";
    const bool buffer=argc==3&&std::string(argv[2])=="--buffer";
    if(buffer)setenv("VSGRAYSIM_BUFFER_PRODUCTS","1",1);
    const bool pressure=argc==3&&std::string(argv[2])=="--pressure";
    if(pressure)setenv("VSGRAYSIM_RESIDENCY_MIB","64",1);
    const bool local=pressure||fallback;
    const bool independent=argc==3&&std::string(argv[2])=="--independent";
    const bool parallel=independent||(argc==3&&std::string(argv[2])=="--parallel");
    const bool automatic=parallel||local||buffer||(argc==3&&std::string(argv[2])=="--auto");
    if(fallback)setenv("VSGRAYSIM_COMPUTE_WAIT_US","0",1);
    int peer[2]{-1,-1},result[2],done[2];
    if(argc<2||(!automatic&&socketpair(AF_UNIX,SOCK_SEQPACKET,0,peer))||pipe(result)||pipe(done))return 1;
    setenv("VSGRAYSIM_COMPUTE_GROUP",std::to_string(getpid()).c_str(),1);
    alarm(150);
    const pid_t child=fork();
    if(child<0)return 1;
    const bool sender=child==0;
    if(!automatic)close(peer[!sender]);
    close(done[sender]);
    close(result[!sender]);
    Report ref{};
    if(!sender&&read(result[0],&ref,sizeof(ref))!=sizeof(ref))throw std::runtime_error("producer failed");
    Simulation run(argv[1]);
    World world;
    run.bind(world);
    auto camera=coastCamera();
    Viewport view;
    view.setCamera(camera);
    if(parallel&&!sender)view.setResourcePriority(independent?ResourcePriority::Independent:ResourcePriority::Foreground);
    if(!automatic){
        view.connectProducts(peer[sender],sender);
        close(peer[sender]);
    }
    view.prepareDevice();
    const auto frozen=world.pin();
    const auto frame=view.render(frozen);
    view.waitForSurfacePrewarm();
    const auto products=view.computedResources(frame.serial).value();
    const auto residency=view.residency(frame.serial).value();
    const auto pages=view.sharedPages(frame.serial).value();
    const auto dynamic=view.dynamicPages(frame.serial).value();
    const auto plan=view.resourcePlan(frame.serial).value();
    if(view.resourcePlan(frame.serial+1))throw std::runtime_error("resource plan serial mismatch");
    if(view.dynamicPages(frame.serial+1)||view.sharedPages(frame.serial+1)||view.residency(frame.serial+1))throw std::runtime_error("residency serial mismatch");
    uint64_t hash=14695981039346656037ull;
    for(uint8_t v:frame.rgba)hash=(hash^v)*1099511628211ull;
    std::cout<<"publisher="<<sender<<" hash="<<hash<<" sent="<<products.exportedImages
             <<" imported="<<products.importedImages<<" bytes="<<products.importedImageBytes
             <<" clients="<<products.computeClients<<" budget="<<products.globalComputeBudgetBytes
             <<" fallback="<<products.discoveryFallbacks<<" wait_us="<<products.discoveryWaitUs
             <<" requests="<<residency.asyncRequests<<" ready="<<residency.readyOnArrival
             <<" direct="<<residency.directImages<<" avoided="<<residency.avoidedCopyBytes
             <<" resident="<<residency.globalResidentBytes<<" limit="<<residency.globalResidencyLimit
             <<" members="<<residency.residencyMembers<<" pressure="<<residency.residencyPressure
             <<" terrain="<<residency.terrainCacheBytes<<" geometry="<<residency.geometryCacheBytes
             <<" texture="<<residency.textureCacheBytes<<" lighting="<<residency.lightingCacheBytes
             <<" geometryPages="<<pages.importedGeometryPages<<" terrainPages="<<pages.importedTerrainPages
             <<" texturePages="<<pages.importedTexturePages<<" uploadSaved="<<pages.pageUploadBytesSaved
             <<" publisherSaved="<<pages.publisherCopyBytesSaved<<" shared="<<pages.sharedPageCount
             <<" timelineWaits="<<pages.pageTimelineWaits<<" assetWaitUs="<<pages.assetWaitUs
             <<" copyWaits="<<plan.readReplicaWaits<<" replicaBytes="<<plan.readReplicaBytes
             <<" replicaLimit="<<plan.readReplicaBudget<<" weatherVersions="<<plan.weatherCacheVersions
             <<" probeVersions="<<plan.probeCacheVersions
             <<" bank="<<dynamic.adoptedSolidBytes<<" chart="<<dynamic.adoptedChartBytes
             <<" spatial="<<dynamic.adoptedSpatialBytes<<" probes="<<dynamic.adoptedProbeBlocks
             <<" sharedProbes="<<dynamic.sharedSolidProbes<<" brickUpload="<<dynamic.solidUploadBytes
             <<" chartUpload="<<dynamic.chartUploadBytes<<" demPages="<<dynamic.terrainDevicePages
             <<" groups="<<view.adaptiveQuality(frame.serial)->brickPartitions<<" modelPages="<<plan.modelDevicePages
             <<" demMisses="<<dynamic.terrainDeviceMisses
             <<" terrainProbesReused="<<products.terrainProbesReused<<" opticsUpload="<<products.opticalUploadBytes<<std::endl;
    if(sender){
        const unsigned generated=unsigned(products.sky==ProductUse::Generated)+
            unsigned(products.spectrum==ProductUse::Generated)+unsigned(products.cloudShadow==ProductUse::Generated);
        ref={hash,automatic?generated:products.exportedImages};
        if(write(result[1],&ref,sizeof(ref))!=sizeof(ref))return 1;
        char ack{};
        if(automatic&&read(done[0],&ack,1)!=1)return 1;
        if(ack=='r'){
            // Exercise the reverse ownership transition while the consumer
            // also submits another frame on its own logical device.
            Viewport reverse;
            auto again=reverse.renderFrom(view,frame.serial);
            auto reversePages=reverse.sharedPages(again.serial).value();
            if(again.rgba!=frame.rgba||!reversePages.pageTimelineWaits||!reversePages.localPageHits)
                throw std::runtime_error("producer failed to reacquire shared pages");
            std::cout<<"producer replay identical=1 waits="<<reversePages.pageTimelineWaits<<std::endl;
        }
        return 0;
    }
    const bool shared=pages.publisherCopyBytesSaved!=0;
    if(automatic&&write(done[1],shared?"r":"x",1)!=1)return 1;
    if(shared){
        Viewport overlap;
        auto again=overlap.renderFrom(view,frame.serial);
        auto hit=overlap.sharedPages(again.serial).value();
        const auto warm=overlap.resourcePlan(again.serial).value();
        std::cout<<"overlapWaits="<<hit.pageTimelineWaits<<" warmCopies="<<warm.readReplicaBytes<<std::endl;
        if(independent&&std::getenv("VSGRAYSIM_TEST_REQUIRE_INDEPENDENT")&&hit.pageTimelineWaits)
            throw std::runtime_error("parallel reader still requires ownership handoff");
        if(again.rgba!=frame.rgba||(!parallel&&!hit.pageTimelineWaits)||!hit.localPageHits||
           (parallel&&(warm.readReplicaBytes||hit.pageTimelineWaits>=plan.readReplicaWaits)))
            throw std::runtime_error("overlapping page replay mismatch");
    }
    int status=0;
    if(waitpid(child,&status,0)!=child||status||ref.sent!=3||
       products.importedImages!=(local?0u:ref.sent)||
       !residency.globalResidentBytes||!residency.globalResidencyLimit||!residency.lightingCacheBytes||
       (automatic&&residency.residencyMembers<2)||residency.asyncRequests!=(automatic&&!local?3u:0u)||
       (parallel&&(!plan.readReplicaBytes||!plan.readReplicaWaits||
           plan.readReplicaBytes>plan.readReplicaBudget||!plan.weatherCacheVersions))||
       (pressure&&(!residency.residencyPressure||residency.globalResidencyLimit!=(64ull<<20)))||
       residency.readyOnArrival>residency.asyncRequests||
       ((buffer||!automatic||local)&&residency.directImages)||
       (!parallel&&residency.directImages&&(residency.directImages!=3||residency.avoidedCopyBytes!=5406720))||
       (!residency.directImages&&residency.avoidedCopyBytes)||
       (std::getenv("VSGRAYSIM_TEST_REQUIRE_DIRECT")&&residency.directImages!=3)||
       (std::getenv("VSGRAYSIM_TEST_REQUIRE_DYNAMIC")&&(!dynamic.adoptedSolidBytes||
            !dynamic.adoptedSpatialBytes||!dynamic.adoptedProbeBlocks||!dynamic.sharedSolidProbes||
            dynamic.solidUploadBytes))||
       (std::getenv("VSGRAYSIM_TEST_REQUIRE_PAGES")&&(!shared||!pages.importedGeometryPages||
            !pages.importedTerrainPages||!pages.importedTexturePages||!pages.pageUploadBytesSaved||
            pages.publisherCopyBytesSaved!=5406720||pages.pageTimelineWaits<6))||
       (automatic&&(products.computeClients<2||products.discoveryFallbacks!=(fallback?3u:0u)||!products.globalComputeBudgetBytes))||
       products.opticalUploadBytes||products.importedImageBytes!=(local?0u:5406720u)||hash!=ref.hash)
        throw std::runtime_error("GPU product reuse mismatch");
    if(residency.directImages||parallel){
        // The producer and its VkDevice are now gone. Reuse the same image
        // without a socket, keeping the physical reservation alive.
        Viewport replay;
        const auto same=replay.renderFrom(view,frame.serial);
        const auto reuse=replay.computedResources(same.serial).value();
        const auto after=replay.residency(same.serial).value();
        const auto replayPages=replay.sharedPages(same.serial).value();
        const auto localDynamic=replay.dynamicPages(same.serial).value();
        if(std::getenv("VSGRAYSIM_TEST_REQUIRE_DYNAMIC")&&
           (!localDynamic.adoptedSolidBytes||!localDynamic.adoptedSpatialBytes||
            !localDynamic.sharedSolidProbes||localDynamic.solidUploadBytes))
            throw std::runtime_error("dynamic page replay lost residency after publisher exit");
        std::cout<<"localPageHits="<<replayPages.localPageHits<<" uploadSaved="<<replayPages.pageUploadBytesSaved<<std::endl;
        std::cout<<"replay identical="<<(same.rgba==frame.rgba)<<" members="<<after.residencyMembers
                 <<" async="<<after.asyncRequests<<" imported="<<reuse.importedImages
                 <<" sky="<<int(reuse.sky)<<" waves="<<int(reuse.spectrum)<<" shadow="<<int(reuse.cloudShadow)
                 <<" terrain="<<after.terrainCacheBytes<<" geometry="<<after.geometryCacheBytes
                 <<" textures="<<after.textureCacheBytes<<std::endl;
        if((shared&&(!replayPages.localPageHits||(!parallel&&!replayPages.pageTimelineWaits)))||same.rgba!=frame.rgba||after.asyncRequests||reuse.importedImages||
           reuse.sky!=ProductUse::Reused||reuse.spectrum!=ProductUse::Reused||
           reuse.cloudShadow!=ProductUse::Reused||after.residencyMembers>=residency.residencyMembers)
            throw std::runtime_error("lost shared image after publisher shutdown");
        std::cout<<"publisher retired, exact replay, members="<<after.residencyMembers
                 <<" imports="<<reuse.importedImages<<" requests="<<after.asyncRequests<<std::endl;
        // A fresh preparation may incorporate the asynchronously loaded
        // regional water chart, changing sky upwelling but not waves/shadow.
        const auto again=view.render(frozen);
        const auto next=view.computedResources(again.serial).value();
        if(view.residency(frame.serial)||next.importedImages||next.spectrum!=ProductUse::Reused||
           next.cloudShadow!=ProductUse::Reused)
            throw std::runtime_error("unrelated products invalidated by terrain streaming");
        std::cout<<"fresh preparation sky="<<int(next.sky)<<" waves="<<int(next.spectrum)
                 <<" shadow="<<int(next.cloudShadow)<<std::endl;
    }
    view.connectProducts(-1,false);
    return 0;
} catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
